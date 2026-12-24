#include "Layers/LayerPool.h"

#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Graphics/TextureCodecs.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Terrain/TerrainLayer.h"

#include "Assets/TileAssetAccess.h"
#include "Draw/TerrainGPU.h"

#include <algorithm>
#include <cmath>

namespace Shalltear::TerrainImpl {

	namespace {

		constexpr const char* ARRAY_NAMES[3] = {"TerrainLayerColors", "TerrainLayerNormals", "TerrainLayerMasks"};

		bool Usable(RHI::Device& device, const LayerFormats& formats) {
			for (const RHI::Format format : formats.kinds) {
				if (!device.SupportsFormat(format, RHI::TextureUsage::Sampled)) {
					return false;
				}
				if (RHI::IsBlockCompressed(format)) {
					const TextureCodec* codec = TextureCodecs::Find(format);
					if (!codec || !codec->encode) {
						return false;
					}
				}
			}
			return true;
		}

		f32 Phase(f64 value) {
			return static_cast<f32>(value - std::floor(value));
		}

	} // anonymous namespace

	LayerPool::LayerPool() = default;

	LayerPool::~LayerPool() {
		for (Entry& entry : _entries) {
			if (entry.job.IsValid()) {
				JobSystem::WaitFor(entry.job);
			}
		}
		DestroyArrays();
	}

	void LayerPool::DestroyArrays() {
		RHI::Device* device = RenderSystem::GetDevice();
		for (u32 kind = 0; kind < 3; ++kind) {
			if (device && _arrays[kind].IsValid()) {
				device->DestroyResource(_arrays[kind]);
			}
			_arrays[kind] = {};
			if (_assets[kind]) {
				_assets[kind]->texture = {};
				Delete(_assets[kind]);
				_assets[kind] = nullptr;
			}
		}
		_slotCount = 0;
		_slotUsed.clear();
	}

	void LayerPool::SetLayers(std::span<const Handle<TerrainLayer>> layers) {
		_layers.assign(layers.begin(), layers.end());
		const size_t count = std::min<size_t>(_layers.size(), NO_LAYER);
		if (_entries.size() < count) {
			_entries.resize(count);
		}
		for (size_t at = 0; at < _entries.size(); ++at) {
			Entry& entry = _entries[at];
			const TerrainLayer* now = at < count ? _layers[at].Get() : nullptr;
			if (entry.layer.Get() == now) {
				continue;
			}
			if (entry.job.IsValid()) {
				JobSystem::WaitFor(entry.job);
				entry.job = {};
			}
			FreeSlot(entry);
			entry.build.reset();
			entry.packed = false;
			entry.failed = false;
			entry.layer = at < count ? _layers[at] : Handle<TerrainLayer>{};
		}
	}

	bool LayerPool::TexturesMoved(const Entry& entry) const {
		const TerrainLayer* layer = entry.layer.Get();
		if (!layer) {
			return false;
		}
		const TextureAsset* textures[3] = {layer->color.Get(), layer->normal.Get(), layer->mask.Get()};
		for (u32 kind = 0; kind < 3; ++kind) {
			if (textures[kind] != entry.textures[kind] || (textures[kind] && textures[kind]->version != entry.versions[kind])) {
				return true;
			}
		}
		return false;
	}

	void LayerPool::StartBuild(u8 index, Entry& entry) {
		(void)index;
		const TerrainLayer* layer = entry.layer.Get();
		if (!layer) {
			entry.failed = true;
			return;
		}
		const TextureAsset* textures[3] = {layer->color.Get(), layer->normal.Get(), layer->mask.Get()};
		for (u32 kind = 0; kind < 3; ++kind) {
			entry.textures[kind] = textures[kind];
			entry.versions[kind] = textures[kind] ? textures[kind]->version : 0;
		}
		if (TakeCooked(entry, *layer)) {
			return;
		}
		auto build = std::make_unique<Build>();
		GatherLayerInputs(*layer, build->inputs);
		if (!_formatsChosen) {
			RHI::Format sample = RHI::Format::Unknown;
			for (const LayerSource& source : build->inputs.kinds) {
				sample = sample == RHI::Format::Unknown && source.present ? source.format : sample;
			}
			_formats = LayerFormatsFor(sample);
			RHI::Device* device = RenderSystem::GetDevice();
			if (!(_formats == PlainLayerFormats()) && (!device || !Usable(*device, _formats))) {
				_formats = PlainLayerFormats();
			}
			_side = LayerSideFor(_formats == MobileLayerFormats());
			_mips = LayerMipCount(_side);
			_formatsChosen = true;
		}
		Build* raw = build.get();
		const u32 side = _side;
		const LayerFormats formats = _formats;
		auto work = [raw, side, formats]() {
			raw->ok = BuildLayerPack(raw->inputs, side, formats, raw->pack, raw->error);
			raw->done.store(true, std::memory_order_release);
		};
		entry.build = std::move(build);
		if (JobSystem::GetWorkerCount() == 0) {
			work();
		} else {
			entry.job = JobSystem::Submit(work, JobType::LongRunning);
		}
	}

	bool LayerPool::TakeCooked(Entry& entry, const TerrainLayer& layer) {
		std::shared_ptr<const LayerPack> cooked = LayerAccess::GetCooked(layer);
		if (!cooked) {
			return false;
		}
		if (!_formatsChosen) {
			_formats = cooked->formats;
			_side = cooked->side;
			_mips = cooked->mips;
			_formatsChosen = true;
		}
		if (!(cooked->formats == _formats) || cooked->side != _side || cooked->mips != _mips) {
			entry.failed = true;
			SLT_LOG_WARN("Terrain", "layer '{}' was cooked at {} texels, the 1st layer at {} (its pages drawn from parents)", layer.virtualPath,
						 cooked->side, _side);
			return true;
		}
		RHI::Device* device = RenderSystem::GetDevice();
		bool usable = device != nullptr;
		for (const RHI::Format format : cooked->formats.kinds) {
			usable = usable && device->SupportsFormat(format, RHI::TextureUsage::Sampled);
		}
		if (!usable) {
			entry.failed = true;
			SLT_LOG_WARN("Terrain", "this GPU can't sample layer '{}' (its pages drawn from parents)", layer.virtualPath);
			return true;
		}
		entry.pack = std::move(cooked);
		entry.packed = true;
		if (entry.slot != NO_LAYER_SLOT) {
			Upload(entry);
		}
		return true;
	}

	bool LayerPool::MakeArrays(u32 slots) {
		RHI::Device* device = RenderSystem::GetDevice();
		if (!device) {
			return false;
		}
		RHI::TextureHandle made[3];
		for (u32 kind = 0; kind < 3; ++kind) {
			const RHI::Format format = _formats.kinds[kind];
			RHI::TextureDesc desc;
			desc.size = Vec2I(static_cast<i32>(_side), static_cast<i32>(_side));
			desc.format = kind == 0 && RenderSystem::GetColorSpace() == ColorSpace::Gamma ? RHI::WithoutSRGB(format) : format;
			desc.usage = RHI::TextureUsage::Sampled | RHI::TextureUsage::TransferDst;
			desc.mipLevels = _mips;
			desc.arrayLayers = slots;
			desc.dimension = RHI::TextureDimension::Texture2DArray;
			desc.debugName = ARRAY_NAMES[kind];
			if (kind == 1 && RHI::IsASTC(format)) {
				desc.swizzle = RHI::TextureSwizzle::GreenFromAlpha;
			}
			made[kind] = device->CreateTextureResource(desc);
			if (!made[kind].IsValid()) {
				SLT_LOG_ERROR("Terrain", "couldn't make the layer arrays ({} layers of {} texels)", slots, _side);
				for (u32 undo = 0; undo <= kind; ++undo) {
					if (made[undo].IsValid()) {
						device->DestroyResource(made[undo]);
					}
				}
				return false;
			}
		}
		for (u32 kind = 0; kind < 3; ++kind) {
			if (_arrays[kind].IsValid()) {
				device->DestroyResource(_arrays[kind]);
			}
			_arrays[kind] = made[kind];
			if (!_assets[kind]) {
				_assets[kind] = New<TextureAsset>(MemTag::Graphics);
			}
			TextureAsset& asset = *_assets[kind];
			asset.settings.sRGB = kind == 0 && RHI::IsSRGB(_formats.kinds[kind]);
			asset.settings.generateMips = false;
			asset.settings.filter = TextureFilter::Trilinear;
			asset.settings.addressMode = RHI::AddressMode::Repeat;
			asset.settings.shape = TextureShape::Texture2DArray;
			asset.size = Vec2I(static_cast<i32>(_side), static_cast<i32>(_side));
			asset.slices = slots;
			asset.format = _formats.kinds[kind];
			asset.storedMipLevels = _mips;
			asset.texture = made[kind];
		}
		_slotCount = slots;
		_slotUsed.resize(slots, u8{0});
		for (const Entry& entry : _entries) {
			if (entry.slot != NO_LAYER_SLOT && entry.packed) {
				Upload(entry);
			}
		}
		return true;
	}

	void LayerPool::Upload(const Entry& entry) {
		RHI::Device* device = RenderSystem::GetDevice();
		if (!device || entry.slot >= _slotCount) {
			return;
		}
		if (!entry.pack) {
			return;
		}
		for (u32 kind = 0; kind < 3; ++kind) {
			const RHI::Format format = _formats.kinds[kind];
			const Vector<u8>& bytes = entry.pack->kinds[kind];
			for (u32 mip = 0; mip < _mips; ++mip) {
				const u64 offset = LayerMipOffset(format, _side, mip);
				const i32 side = std::max(1, static_cast<i32>(_side >> mip));
				const u64 size = RHI::FormatLevelBytes(format, Vec2I(side, side));
				if (offset + size > bytes.size()) {
					break;
				}
				device->UploadTexture(_arrays[kind], {bytes.data() + offset, static_cast<size_t>(size)}, mip, entry.slot);
			}
		}
	}

	void LayerPool::FreeSlot(Entry& entry) {
		if (entry.slot != NO_LAYER_SLOT && entry.slot < _slotUsed.size()) {
			_slotUsed[entry.slot] = 0;
		}
		entry.slot = NO_LAYER_SLOT;
	}

	void LayerPool::Update(std::span<const u8> wanted) {
		for (Entry& entry : _entries) {
			entry.wanted = false;
		}
		for (const u8 index : wanted) {
			if (index < _entries.size()) {
				_entries[index].wanted = true;
			}
		}
		for (Entry& entry : _entries) {
			if (entry.build && entry.build->done.load(std::memory_order_acquire)) {
				entry.job = {};
				if (entry.build->ok) {
					entry.pack = std::make_shared<const LayerPack>(std::move(entry.build->pack));
					entry.packed = true;
					if (entry.slot != NO_LAYER_SLOT) {
						Upload(entry);
					}
				} else {
					entry.failed = true;
					const TerrainLayer* layer = entry.layer.Get();
					SLT_LOG_WARN("Terrain", "layer '{}' can't be used: {} (its pages drawn from parents)", layer ? layer->virtualPath : str("?"),
								 entry.build->error);
				}
				entry.build.reset();
			}
			if (!entry.build && (entry.packed || entry.failed) && TexturesMoved(entry)) {
				entry.failed = false;
				entry.packed = false;
			}
		}
		for (size_t at = 0; at < _entries.size(); ++at) {
			Entry& entry = _entries[at];
			if (entry.wanted && !entry.packed && !entry.build && !entry.failed) {
				StartBuild(static_cast<u8>(at), entry);
			}
			if (!entry.wanted && entry.slot != NO_LAYER_SLOT) {
				FreeSlot(entry);
			}
		}
		for (Entry& entry : _entries) {
			if (!entry.wanted || !entry.packed || entry.slot != NO_LAYER_SLOT) {
				continue;
			}
			u32 free = _slotCount;
			for (u32 slot = 0; slot < _slotCount && free == _slotCount; ++slot) {
				free = _slotUsed[slot] ? free : slot;
			}
			if (free == _slotCount) {
				const u32 grown = _slotCount == 0 ? FirstSlotCount() : std::min(_slotCount * 2, MAX_LAYER_SLOTS);
				if (grown == _slotCount || !MakeArrays(grown)) {
					continue;
				}
				for (u32 slot = 0; slot < _slotCount && free == _slotCount; ++slot) {
					free = _slotUsed[slot] ? free : slot;
				}
			}
			entry.slot = static_cast<u8>(free);
			_slotUsed[free] = 1;
			Upload(entry);
			break;
		}
	}

	u32 LayerPool::FirstSlotCount() const {
		u32 wanted = 0;
		for (const Entry& entry : _entries) {
			wanted += entry.wanted ? 1u : 0u;
		}
		u32 slots = MIN_LAYER_SLOTS;
		while (slots < wanted && slots < MAX_LAYER_SLOTS) {
			slots *= 2;
		}
		return slots;
	}

	u8 LayerPool::GetSlot(u8 index) const {
		return index < _entries.size() ? _entries[index].slot : NO_LAYER_SLOT;
	}

	bool LayerPool::IsReady(u8 index) const {
		if (index >= _entries.size() || !_entries[index].layer.Get() || _entries[index].failed) {
			return true;
		}
		return _entries[index].slot != NO_LAYER_SLOT;
	}

	u32 LayerPool::GetPending() const {
		u32 pending = 0;
		for (const Entry& entry : _entries) {
			pending += entry.wanted && !entry.failed && entry.slot == NO_LAYER_SLOT ? 1u : 0u;
		}
		return pending;
	}

	u64 LayerPool::WriteTable(RHI::Device& device, const f64 cameraFromTerrain[3]) const {
		const u32 count = std::max(_slotCount, 1u);
		RHI::TransientAllocation table = device.AllocateTransient(sizeof(GPUTerrainLayer) * count, 16);
		if (!table.IsValid()) {
			return 0;
		}
		auto* out = static_cast<GPUTerrainLayer*>(table.cpu);
		for (u32 slot = 0; slot < count; ++slot) {
			out[slot] = GPUTerrainLayer{};
		}
		for (const Entry& entry : _entries) {
			const TerrainLayer* layer = entry.layer.Get();
			if (!layer || entry.slot == NO_LAYER_SLOT || entry.slot >= count) {
				continue;
			}
			const f64 sizeX = std::max(static_cast<f64>(layer->size.x), 1e-3);
			const f64 sizeZ = std::max(static_cast<f64>(layer->size.y), 1e-3);
			GPUTerrainLayer& record = out[entry.slot];
			record.tiling = Vec4(static_cast<f32>(1.0 / sizeX), static_cast<f32>(1.0 / sizeZ), Phase((cameraFromTerrain[0] + layer->offset.x) / sizeX),
								 Phase((cameraFromTerrain[2] + layer->offset.y) / sizeZ));
			record.tint = Vec4(layer->tint.r, layer->tint.g, layer->tint.b, layer->normalScale);
			record.average = entry.pack ? entry.pack->average : Vec4(1.0f, 1.0f, 1.0f, 1.0f);
			const u32 flags = (layer->triplanar ? LAYER_TRIPLANAR : 0u) | (entry.pack ? static_cast<u32>(entry.pack->missing) << LAYER_MISSING_SHIFT : 0u);
			record.surface = Vec4(layer->metallic, layer->smoothness, layer->heightBias, static_cast<f32>(flags));
			record.vertical = Vec4(Phase(cameraFromTerrain[1] / sizeZ), 0.0f, 0.0f, 0.0f);
		}
		return device.GetBufferDeviceAddress(table.buffer) + table.offset;
	}

	void LayerPool::Restore() {
		for (const Entry& entry : _entries) {
			if (entry.slot != NO_LAYER_SLOT && entry.packed) {
				Upload(entry);
			}
		}
	}

} // namespace Shalltear::TerrainImpl
