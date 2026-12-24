#include "Draw/Pools.h"

#include "Shalltear/Core/Asset/PakFormat.h"
#include "Shalltear/Core/Graphics/MaterialAsset.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/StringHash.h"

#if defined(SLT_WITH_EDITOR)
#include "Shalltear/Editor/EditorVariantCompiles.h"
#endif

#include "Pages/CookedPages.h"
#include "TerrainShaders.h"

#include <algorithm>
#include <cstring>
#include <span>

namespace Shalltear::TerrainImpl {

	namespace {

		struct GridState {
			RHI::BufferHandle buffer;
			u32 users = 0;
		};

		GridState _grid;

		constexpr u8 PAGE_ANISOTROPY = 8;
		constexpr u32 VARIANT_SOLID = 1;
		constexpr u32 VARIANT_BRUSH = 2;

		void RequestVariant(ShaderAsset& shader, std::span<const str> keywords) {
#if defined(SLT_WITH_EDITOR)
			EditorVariantCompiles::Request(shader, keywords);
#else
			if (!shader.dependencies.empty()) {
				shader.GetOrCompileVariant(keywords);
			}
#endif
		}

		bool SameParams(const MaterialAsset& a, const MaterialAsset& b) {
			if (a.params.size() != b.params.size()) {
				return false;
			}
			for (size_t at = 0; at < a.params.size(); ++at) {
				const MaterialAsset::Param& mine = a.params[at];
				const MaterialAsset::Param& theirs = b.params[at];
				if (mine.hash != theirs.hash || mine.kind != theirs.kind || mine.integer != theirs.integer ||
					std::memcmp(mine.numbers, theirs.numbers, sizeof(mine.numbers)) != 0) {
					return false;
				}
			}
			return true;
		}

		bool SameKeywords(std::span<const str> mine, std::span<const str> source, std::span<const std::string_view> extras) {
			const auto isMine = [mine](std::string_view keyword) {
				return keyword.empty() || std::find(mine.begin(), mine.end(), keyword) != mine.end();
			};
			if (!std::all_of(source.begin(), source.end(), isMine) || !std::all_of(extras.begin(), extras.end(), isMine)) {
				return false;
			}
			return std::all_of(mine.begin(), mine.end(), [&](const str& keyword) {
				return std::find(source.begin(), source.end(), keyword) != source.end() ||
					   std::find(extras.begin(), extras.end(), std::string_view(keyword)) != extras.end();
			});
		}

		bool HasKeyword(const ShaderAsset* shader, std::string_view keyword) {
			return shader && std::find(shader->keywords.begin(), shader->keywords.end(), keyword) != shader->keywords.end();
		}

		MaterialAsset::Param Vec4Param(f32 x, f32 y, f32 z, f32 w) {
			MaterialAsset::Param param = MaterialAsset::MakeParam(UniformMemberType::Vec4);
			param.numbers[0] = x;
			param.numbers[1] = y;
			param.numbers[2] = z;
			param.numbers[3] = w;
			return param;
		}

		bool Follow(MaterialAsset& instance, const MaterialAsset& source, std::span<const std::string_view> extras) {
			if (!SameParams(instance, source)) {
				instance.params.assign(source.params.begin(), source.params.end());
			}
			for (const MaterialAsset::TextureParam& texture : source.textures) {
				auto mine = std::find_if(instance.textures.begin(), instance.textures.end(),
										 [&](const MaterialAsset::TextureParam& param) { return param.hash == texture.hash; });
				if (mine == instance.textures.end()) {
					instance.textures.push_back(texture);
				} else if (mine->texture != texture.texture || mine->resolved.Get() != texture.resolved.Get()) {
					mine->texture = texture.texture;
					mine->resolved = texture.resolved;
				}
			}
			instance.blend = source.blend;
			instance.cull = source.cull;
			instance.sortingPriority = source.sortingPriority;
			if (instance.alphaClipThreshold != source.alphaClipThreshold) {
				instance.SetAlphaClipThreshold(source.alphaClipThreshold);
			}
			if (SameKeywords(instance.keywords, source.keywords, extras)) {
				return false;
			}
			Vector<str> keywords{source.keywords.begin(), source.keywords.end(), GetMemoryResource(MemTag::Graphics)};
			for (std::string_view extra : extras) {
				keywords.push_back(str(extra));
			}
			instance.SetKeywords({keywords.data(), keywords.size()});
			return true;
		}

		void UploadGrid(RHI::Device& device, RHI::BufferHandle buffer) {
			u16 indices[GRID_INDEX_COUNT];
			u32 at = 0;
			for (u32 z = 0; z + 1 < GRID_SIDE; ++z) {
				for (u32 x = 0; x + 1 < GRID_SIDE; ++x) {
					const u16 corner = static_cast<u16>(z * GRID_SIDE + x);
					const u16 right = static_cast<u16>(corner + 1);
					const u16 below = static_cast<u16>(corner + GRID_SIDE);
					const u16 across = static_cast<u16>(below + 1);
					indices[at++] = corner;
					indices[at++] = below;
					indices[at++] = right;
					indices[at++] = right;
					indices[at++] = below;
					indices[at++] = across;
				}
			}
			device.UploadBuffer(buffer, {reinterpret_cast<const u8*>(indices), sizeof(indices)});
		}

		// uploads take whole 4-byte words (damn WebGPU)
		void UploadHeights(RHI::Device& device, RHI::BufferHandle heights, u32 slot, std::span<const u16> samples) {
			const size_t body = samples.size() & ~size_t{1};
			const u64 offset = HEIGHT_RANGE * slot;
			device.UploadBuffer(heights, {reinterpret_cast<const u8*>(samples.data()), body * sizeof(u16)}, offset);
			if (body < samples.size()) {
				const u16 last[2] = {samples[body], 0};
				device.UploadBuffer(heights, {reinterpret_cast<const u8*>(last), sizeof(last)}, offset + body * sizeof(u16));
			}
		}

		void UploadHeightRange(RHI::Device& device, RHI::BufferHandle heights, u32 slot, std::span<const u16> samples, const PageRect& rect) {
			const size_t first = (static_cast<size_t>(rect.firstZ) * PAGE_SAMPLES + static_cast<size_t>(rect.firstX)) & ~size_t{1};
			const size_t end = std::min(static_cast<size_t>(rect.lastZ) * PAGE_SAMPLES + static_cast<size_t>(rect.lastX) + 1, samples.size());
			if (first >= end) {
				return;
			}
			const size_t count = (end - first + 1) & ~size_t{1};
			Vector<u16> words(count, u16{0}, GetMemoryResource(MemTag::Graphics));
			std::copy_n(samples.begin() + static_cast<std::ptrdiff_t>(first), std::min(count, samples.size() - first), words.begin());
			device.UploadBuffer(heights, {reinterpret_cast<const u8*>(words.data()), count * sizeof(u16)}, HEIGHT_RANGE * slot + first * sizeof(u16));
		}

		void UploadChainRegion(RHI::Device& device, RHI::TextureHandle target, const Vector<u8>& chain, u32 slot, const PageRect& rect) {
			Vector<u8> rows{GetMemoryResource(MemTag::Graphics)};
			for (u32 mip = 0; mip < PAGE_MIPS; ++mip) {
				const i32 side = static_cast<i32>(PageMipSide(mip));
				const i32 firstX = std::min(rect.firstX >> mip, side - 1);
				const i32 firstZ = std::min(rect.firstZ >> mip, side - 1);
				const i32 width = std::min(rect.lastX >> mip, side - 1) - firstX + 1;
				const i32 height = std::min(rect.lastZ >> mip, side - 1) - firstZ + 1;
				const size_t row = static_cast<size_t>(width) * 4;
				rows.resize(row * static_cast<size_t>(height));
				const u8* level = chain.data() + PageMipOffset(mip);
				for (i32 z = 0; z < height; ++z) {
					std::memcpy(rows.data() + row * static_cast<size_t>(z), level + (static_cast<size_t>(firstZ + z) * static_cast<size_t>(side) + static_cast<size_t>(firstX)) * 4,
								row);
				}
				device.UploadTextureRegion(target, rows, RectI(firstX, firstZ, width, height), mip, slot);
			}
		}

		RHI::TextureHandle MakeArray(RHI::Device& device, u32 slots, const char* name, RHI::Format format) {
			RHI::TextureDesc desc;
			desc.size = {static_cast<i32>(PAGE_TEXELS), static_cast<i32>(PAGE_TEXELS)};
			desc.format = format;
			desc.usage = RHI::TextureUsage::Sampled | RHI::TextureUsage::TransferDst | RHI::TextureUsage::TransferSrc;
			desc.mipLevels = PAGE_MIPS;
			desc.arrayLayers = slots;
			desc.dimension = RHI::TextureDimension::Texture2DArray;
			desc.debugName = name;
			return device.CreateTextureResource(desc);
		}

		TextureAsset* MakeArrayAsset(RHI::TextureHandle texture, u32 slots, RHI::Format format) {
			TextureAsset* asset = New<TextureAsset>(MemTag::Graphics);
			asset->settings.sRGB = false;
			asset->settings.generateMips = false;
			asset->settings.filter = TextureFilter::Trilinear;
			asset->settings.addressMode = RHI::AddressMode::ClampToEdge;
			asset->settings.anisoLevel = PAGE_ANISOTROPY;
			asset->settings.shape = TextureShape::Texture2DArray;
			asset->size = Vec2I(static_cast<i32>(PAGE_TEXELS), static_cast<i32>(PAGE_TEXELS));
			asset->slices = slots;
			asset->format = format;
			asset->storedMipLevels = PAGE_MIPS;
			asset->texture = texture;
			return asset;
		}

		void DeleteAsset(TextureAsset*& asset) {
			if (asset) {
				asset->texture = {};
				Delete(asset);
				asset = nullptr;
			}
		}

		void Bind(MaterialAsset& material, const char* slot, TextureAsset* texture) {
			const StringHash hash{std::string_view{slot}};
			const Handle<TextureAsset> resolved = texture ? Handle<TextureAsset>(texture) : Handle<TextureAsset>{};
			for (MaterialAsset::TextureParam& param : material.textures) {
				if (param.hash == hash) {
					param.resolved = resolved;
					return;
				}
			}
			material.textures.push_back({str(slot), hash, Guid{}, resolved});
		}

		bool IsPoolSlot(StringHash hash) {
			for (const char* slot : {NORMALS_SLOT, WEIGHTS_SLOT, WIDE_SLOT, LAYER_SLOTS[0], LAYER_SLOTS[1], LAYER_SLOTS[2], BRUSH_MASK_SLOT}) {
				if (hash == StringHash{std::string_view{slot}}) {
					return true;
				}
			}
			return false;
		}

		void DestroyPoolInstance(Handle<MaterialAsset>& instance) {
			if (MaterialAsset* material = instance.Get()) {
				// unload would release pool-owned textures
				for (MaterialAsset::TextureParam& param : material->textures) {
					if (IsPoolSlot(param.hash)) {
						param.resolved = {};
					}
				}
			}
			MaterialAsset::DestroyInstance(instance);
			instance = {};
		}

	} // anonymous namespace

	TerrainPools::TerrainPools(const PageStore& store) : _store(store) {}

	TerrainPools::~TerrainPools() {
		DestroyPoolInstance(_instance);
		for (Handle<MaterialAsset>& variant : _variants) {
			DestroyPoolInstance(variant);
		}
		DestroyTextures();
		if (RHI::Device* device = RenderSystem::GetDevice(); device && _heights.IsValid()) {
			device->DestroyResource(_heights);
		}
		if (_gridAcquired) {
			ReleaseGrid();
		}
	}

	void TerrainPools::DestroyTextures() {
		RHI::Device* device = RenderSystem::GetDevice();
		for (RHI::TextureHandle* texture : {&_normals, &_weights, &_wide}) {
			if (device && texture->IsValid()) {
				device->DestroyResource(*texture);
			}
			*texture = {};
		}
		DeleteAsset(_normalAsset);
		DeleteAsset(_weightAsset);
		DeleteAsset(_wideAsset);
	}

	bool TerrainPools::Create(u32 slots) {
		RHI::Device* device = RenderSystem::GetDevice();
		if (!device || slots == 0 || _heights.IsValid()) {
			return _heights.IsValid();
		}
		RHI::BufferDesc desc;
		desc.size = HEIGHT_RANGE * slots;
		desc.usage = RHI::BufferUsage::Storage | RHI::BufferUsage::DeviceAddress | RHI::BufferUsage::TransferDst;
		desc.debugName = "TerrainHeights";
		_heights = device->CreateBufferResource(desc);
		_formats = _store.GetSource().GetTextureFormats();
		_formatsUsable = device->SupportsFormat(_formats.normals, RHI::TextureUsage::Sampled) &&
						 device->SupportsFormat(_formats.weights, RHI::TextureUsage::Sampled);
		if (!_formatsUsable) {
			SLT_LOG_ERROR("Terrain", "this GPU can't sample the terrain's page formats {}/{} (pages drawn in the material's color)",
						  static_cast<u32>(_formats.normals), static_cast<u32>(_formats.weights));
			_formats = PageFormats{};
		}
		_normals = MakeArray(*device, slots, "TerrainNormals", _formats.normals);
		_weights = MakeArray(*device, slots, "TerrainWeights", _formats.weights);
		if (!_heights.IsValid() || !_normals.IsValid() || !_weights.IsValid()) {
			SLT_LOG_ERROR("Terrain", "couldn't make the page pools ({} pages, {} B of heights)", slots, desc.size);
			DestroyTextures();
			if (_heights.IsValid()) {
				device->DestroyResource(_heights);
				_heights = {};
			}
			return false;
		}
		_normalAsset = MakeArrayAsset(_normals, slots, _formats.normals);
		_weightAsset = MakeArrayAsset(_weights, slots, _formats.weights);
		_slotCount = slots;
		_records.assign(slots, GPUTerrainPage{});
		_table.assign(slots, GPUTerrainPage{});
		_keys.assign(slots, PageKey{});
		_valid.assign(slots, u8{0});
		_textured.assign(slots, u8{0});
		_gridAcquired = AcquireGrid().IsValid();
		return _gridAcquired;
	}

	bool TerrainPools::MakeWide(RHI::Device& device) {
		if (_wide.IsValid()) {
			return true;
		}
		_wide = MakeArray(device, _slotCount, "TerrainWideWeights", _formats.weights);
		if (!_wide.IsValid()) {
			SLT_LOG_ERROR("Terrain", "couldn't make the 2nd weights array ({} pages)", _slotCount);
			return false;
		}
		_wideAsset = MakeArrayAsset(_wide, _slotCount, _formats.weights);
		return true;
	}

	void TerrainPools::WriteRecord(u32 slot, PageKey key, const PageData& page) {
		GPUTerrainPage& record = _records[slot];
		record = GPUTerrainPage{};
		record.flags = (static_cast<u32>(key.level) << 16) | static_cast<u32>(key.x & 1) | (static_cast<u32>(key.z & 1) << 1);
		record.flags |= (page.flags & PAGE_FLAG_WIDE_WEIGHTS) ? PAGE_RECORD_WIDE : 0u;
		record.flags |= (page.flags & PAGE_FLAG_HOLES) ? PAGE_RECORD_HOLES : 0u;
		const PageKey parent{key.x >> 1, key.z >> 1, static_cast<u8>(key.level + 1)};
		u32 parentSlot = slot;
		record.parent = _store.GetSlot(parent, parentSlot) ? parentSlot : slot;
		for (u32 entry = 0; entry < 4; ++entry) {
			record.palette |= static_cast<u32>(page.palette[entry]) << (entry * 8);
			record.widePalette |= static_cast<u32>(page.palette[entry + 4]) << (entry * 8);
		}
		_keys[slot] = key;
		_valid[slot] = 1;
	}

	void TerrainPools::UploadTextures(RHI::Device& device, u32 slot, const PageData& page) {
		const auto upload = [&](RHI::TextureHandle target, RHI::Format format, const Vector<u8>& chain) {
			for (u32 mip = 0; mip < PAGE_MIPS; ++mip) {
				device.UploadTexture(target, {chain.data() + PageMipOffsetAt(format, mip), static_cast<size_t>(PageMipBytesAt(format, mip))}, mip,
									 slot);
			}
		};
		const bool wide = (page.flags & PAGE_FLAG_WIDE_WEIGHTS) != 0;
		const u64 weightBytes = PageTextureBytes(_formats.weights);
		const bool complete = _formatsUsable && page.normals.size() == PageTextureBytes(_formats.normals) && page.weights.size() == weightBytes &&
							  (!wide || (page.wide.size() == weightBytes && MakeWide(device)));
		if (complete) {
			upload(_normals, _formats.normals, page.normals);
			upload(_weights, _formats.weights, page.weights);
			if (wide) {
				upload(_wide, _formats.weights, page.wide);
			}
		}
		_textured[slot] = complete ? 1 : 0;
	}

	void TerrainPools::OnUpload(u32 slot, const PageData& page) {
		RHI::Device* device = RenderSystem::GetDevice();
		if (!device || slot >= _slotCount || page.heights.size() != PAGE_SAMPLE_COUNT) {
			return;
		}
		UploadHeights(*device, _heights, slot, page.heights);
		UploadTextures(*device, slot, page);
		WriteRecord(slot, page.key, page);
	}

	void TerrainPools::OnPatch(u32 slot, const PageData& page, const PagePatch& patch) {
		RHI::Device* device = RenderSystem::GetDevice();
		if (!device || slot >= _slotCount || page.heights.size() != PAGE_SAMPLE_COUNT) {
			return;
		}
		const bool rgba = _formats.normals == RHI::Format::RGBA8Unorm && _formats.weights == RHI::Format::RGBA8Unorm;
		if (patch.whole || !rgba) {
			OnUpload(slot, page);
			return;
		}
		if (!patch.heights.IsEmpty()) {
			UploadHeightRange(*device, _heights, slot, page.heights, patch.heights);
		}
		if (!patch.weights.IsEmpty()) {
			UploadTextures(*device, slot, page);
		} else if (_textured[slot] && !patch.normals.IsEmpty() && page.normals.size() == PAGE_TEXTURE_BYTES) {
			UploadChainRegion(*device, _normals, page.normals, slot, patch.normals);
		}
		WriteRecord(slot, page.key, page);
	}

	void TerrainPools::OnEvict(u32 slot, PageKey key) {
		(void)key;
		if (slot < _slotCount) {
			_valid[slot] = 0;
			_textured[slot] = 0;
		}
	}

	void TerrainPools::Restore() {
		RHI::Device* device = RenderSystem::GetDevice();
		if (!device || !_heights.IsValid()) {
			return;
		}
		for (u32 slot = 0; slot < _slotCount; ++slot) {
			const PageData* page = _valid[slot] ? _store.FindResident(_keys[slot]) : nullptr;
			if (page && page->heights.size() == PAGE_SAMPLE_COUNT) {
				UploadHeights(*device, _heights, slot, page->heights);
			}
			_textured[slot] = 0;
		}
		_layers.Restore();
	}

	void TerrainPools::UpdateLayers(std::span<const Handle<TerrainLayer>> layers, u8 held) {
		_layers.SetLayers(layers);
		u8 seen[NO_LAYER + 1] = {};
		_wantedLayers.clear();
		for (u32 slot = 0; slot < _slotCount; ++slot) {
			if (!_valid[slot]) {
				continue;
			}
			const u32 words[2] = {_records[slot].palette, _records[slot].widePalette};
			for (const u32 word : words) {
				for (u32 entry = 0; entry < 4; ++entry) {
					const u8 index = static_cast<u8>((word >> (entry * 8)) & 0xFFu);
					if (index != NO_LAYER && !seen[index]) {
						seen[index] = 1;
						_wantedLayers.push_back(index);
					}
				}
			}
		}
		if (held != NO_LAYER && held < layers.size() && !seen[held]) {
			_wantedLayers.push_back(held);
		}
		_layers.Update(_wantedLayers);
	}

	bool TerrainPools::LayersReady(u32 slot) const {
		const u32 words[2] = {_records[slot].palette, _records[slot].widePalette};
		for (const u32 word : words) {
			for (u32 entry = 0; entry < 4; ++entry) {
				const u8 index = static_cast<u8>((word >> (entry * 8)) & 0xFFu);
				if (index != NO_LAYER && !_layers.IsReady(index)) {
					return false;
				}
			}
		}
		return true;
	}

	u32 TerrainPools::MapPalette(u32 palette) const {
		u32 mapped = 0;
		for (u32 entry = 0; entry < 4; ++entry) {
			const u8 index = static_cast<u8>((palette >> (entry * 8)) & 0xFFu);
			const u8 slot = index == NO_LAYER ? NO_LAYER_SLOT : _layers.GetSlot(index);
			mapped |= static_cast<u32>(slot) << (entry * 8);
		}
		return mapped;
	}

	u64 TerrainPools::WriteLayerTable(const f64 cameraFromTerrain[3]) {
		RHI::Device* device = RenderSystem::GetDevice();
		return device ? _layers.WriteTable(*device, cameraFromTerrain) : 0;
	}

	void TerrainPools::UploadResident() {
		Vector<PageKey> resident{GetMemoryResource(MemTag::Graphics)};
		_store.GetResidentKeys(resident);
		for (const PageKey& key : resident) {
			u32 slot = 0;
			if (const PageData* page = _store.FindResident(key); page && _store.GetSlot(key, slot)) {
				OnUpload(slot, *page);
			}
		}
	}

	u64 TerrainPools::WritePageTable() {
		RHI::Device* device = RenderSystem::GetDevice();
		if (!device || !_heights.IsValid()) {
			return 0;
		}
		const u64 base = device->GetBufferDeviceAddress(_heights);
		RHI::TransientAllocation table = device->AllocateTransient(sizeof(GPUTerrainPage) * _slotCount, 16);
		if (!table.IsValid()) {
			return 0;
		}
		_anyHoles = false;
		for (u32 slot = 0; slot < _slotCount; ++slot) {
			GPUTerrainPage record = _records[slot];
			record.heights = base + HEIGHT_RANGE * slot;
			record.arrival = _valid[slot] ? _store.GetArrival(_keys[slot]) : 1.0f;
			u32 data = slot;
			for (u32 step = 0; step < MAX_PAGE_LEVELS && data != NO_PAGE_DATA && (!_textured[data] || !LayersReady(data)); ++step) {
				const GPUTerrainPage& up = _records[data];
				if (!_valid[data] || up.parent == data) {
					data = NO_PAGE_DATA;
					break;
				}
				record.dataOffsetX = static_cast<f32>((up.flags & 1u) * (PAGE_CELLS / 2)) + record.dataOffsetX * 0.5f;
				record.dataOffsetZ = static_cast<f32>(((up.flags >> 1) & 1u) * (PAGE_CELLS / 2)) + record.dataOffsetZ * 0.5f;
				record.dataScale *= 0.5f;
				data = up.parent;
			}
			record.dataSlice = data != NO_PAGE_DATA && _textured[data] && LayersReady(data) ? data : NO_PAGE_DATA;
			if (record.dataSlice != NO_PAGE_DATA) {
				const GPUTerrainPage& source = _records[record.dataSlice];
				record.palette = MapPalette(source.palette);
				record.widePalette = MapPalette(source.widePalette);
				record.flags = (record.flags & ~(PAGE_RECORD_WIDE | PAGE_RECORD_HOLES)) | (source.flags & (PAGE_RECORD_WIDE | PAGE_RECORD_HOLES));
			} else {
				record.palette = ~0u;
				record.widePalette = ~0u;
				record.flags &= ~(PAGE_RECORD_WIDE | PAGE_RECORD_HOLES);
			}
			_anyHoles = _anyHoles || (record.flags & PAGE_RECORD_HOLES) != 0;
			_table[slot] = record;
		}
		std::memcpy(table.cpu, _table.data(), sizeof(GPUTerrainPage) * _slotCount);
		return device->GetBufferDeviceAddress(table.buffer) + table.offset;
	}

	u64 TerrainPools::HashGround() const {
		const RHI::Device* device = RenderSystem::GetDevice();
		if (!device) {
			return 0;
		}
		const u32 versions[] = {device->GetContentVersion(_heights), device->GetContentVersion(_weights), device->GetContentVersion(_wide)};
		return PakContentHash(versions, sizeof(versions), PakContentHash(_table.data(), _table.size() * sizeof(GPUTerrainPage)));
	}

	MaterialAsset* TerrainPools::GetMaterial(MaterialAsset* source) {
		_drawsSolid = false;
		_drawsBrush = false;
		if (!source) {
			return nullptr;
		}
		if (_instanceSource.Get() != source || !_instance.IsValid() || _instance->shaderGuid != source->shaderGuid) {
			DestroyPoolInstance(_instance);
			for (Handle<MaterialAsset>& variant : _variants) {
				DestroyPoolInstance(variant);
			}
			_instance = MaterialAsset::CreateInstance(Handle<MaterialAsset>(source));
			_instanceSource = Handle<MaterialAsset>(source);
		}
		MaterialAsset* instance = _instance.Get();
		if (!instance) {
			return nullptr;
		}
		Follow(*instance, *source, {});
		const ShaderAsset* shader = source->shader.Get();
		const u32 solid = !_anyHoles && HasKeyword(shader, NO_HOLES_KEYWORD) ? VARIANT_SOLID : 0u;
		const u32 brush = _brush.mask.IsValid() && HasKeyword(shader, BRUSH_KEYWORD) ? VARIANT_BRUSH : 0u;
		for (const u32 variant : {solid | brush, solid}) {
			MaterialAsset* made = variant != 0 ? VariantInstance(*source, variant) : nullptr;
			if (made) {
				instance = made;
				_drawsSolid = (variant & VARIANT_SOLID) != 0;
				_drawsBrush = (variant & VARIANT_BRUSH) != 0;
				break;
			}
		}
		if (_drawsBrush) {
			Bind(*instance, BRUSH_MASK_SLOT, _brush.mask.Get());
			instance->SetParam("brushPlace", Vec4Param(_brush.center.x, _brush.center.y, 1.0f / std::max(_brush.radius, 1.0e-3f), 0.0f));
			instance->SetParam("brushTint", Vec4Param(_brush.tint.r, _brush.tint.g, _brush.tint.b, _brush.tint.a));
		}
		Bind(*instance, NORMALS_SLOT, _normalAsset);
		Bind(*instance, WEIGHTS_SLOT, _weightAsset);
		Bind(*instance, WIDE_SLOT, _wideAsset);
		for (u32 kind = 0; kind < 3; ++kind) {
			Bind(*instance, LAYER_SLOTS[kind], _layers.GetArray(static_cast<LayerKind>(kind)));
		}
		return instance;
	}

	MaterialAsset* TerrainPools::VariantInstance(MaterialAsset& source, u32 variant) {
		ShaderAsset* shader = source.shader.Get();
		if (!shader) {
			return nullptr;
		}
		Handle<MaterialAsset>& slot = _variants[variant];
		if (!slot.IsValid()) {
			slot = MaterialAsset::CreateInstance(Handle<MaterialAsset>(&source));
		}
		MaterialAsset* made = slot.Get();
		if (!made) {
			return nullptr;
		}
		std::string_view extras[2];
		size_t count = 0;
		if ((variant & VARIANT_SOLID) != 0) {
			extras[count++] = NO_HOLES_KEYWORD;
		}
		if ((variant & VARIANT_BRUSH) != 0) {
			extras[count++] = BRUSH_KEYWORD;
		}
		if (Follow(*made, source, {extras, count}) && shader->FindVariant(made->keywordHash) == SHADER_BASE_VARIANT) {
			Vector<str> effective{GetMemoryResource(MemTag::Graphics)};
			made->GetEffectiveKeywords(effective);
			RequestVariant(*shader, {effective.data(), effective.size()});
		}
		return shader->FindVariant(made->keywordHash) != SHADER_BASE_VARIANT ? made : nullptr;
	}

	RHI::BufferHandle TerrainPools::AcquireGrid() {
		RHI::Device* device = RenderSystem::GetDevice();
		if (!device) {
			return {};
		}
		if (!_grid.buffer.IsValid()) {
			RHI::BufferDesc desc;
			desc.size = GRID_INDEX_COUNT * sizeof(u16);
			desc.usage = RHI::BufferUsage::Index | RHI::BufferUsage::TransferDst;
			desc.debugName = "TerrainGrid";
			_grid.buffer = device->CreateBufferResource(desc);
			if (!_grid.buffer.IsValid()) {
				return {};
			}
			UploadGrid(*device, _grid.buffer);
		}
		++_grid.users;
		return _grid.buffer;
	}

	RHI::BufferHandle TerrainPools::GetGrid() {
		return _grid.buffer;
	}

	void TerrainPools::ReleaseGrid() {
		if (_grid.users == 0 || --_grid.users > 0) {
			return;
		}
		if (RHI::Device* device = RenderSystem::GetDevice(); device && _grid.buffer.IsValid()) {
			device->DestroyResource(_grid.buffer);
		}
		_grid.buffer = {};
	}

	void TerrainPools::RestoreGrid() {
		if (RHI::Device* device = RenderSystem::GetDevice(); device && _grid.buffer.IsValid()) {
			UploadGrid(*device, _grid.buffer);
		}
	}

} // namespace Shalltear::TerrainImpl
