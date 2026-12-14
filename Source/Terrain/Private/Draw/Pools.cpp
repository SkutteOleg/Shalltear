#include "Draw/Pools.h"

#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Log.h"

#include <cstring>
#include <span>

namespace Shalltear::TerrainImpl {

	namespace {

		struct GridState {
			RHI::BufferHandle buffer;
			u32 users = 0;
		};

		GridState _grid;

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

	} // anonymous namespace

	TerrainPools::TerrainPools(const PageStore& store) : _store(store) {}

	TerrainPools::~TerrainPools() {
		if (RHI::Device* device = RenderSystem::GetDevice(); device && _heights.IsValid()) {
			device->DestroyResource(_heights);
		}
		if (_gridAcquired) {
			ReleaseGrid();
		}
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
		if (!_heights.IsValid()) {
			SLT_LOG_ERROR("Terrain", "couldn't make the height pool ({} pages, {} B)", slots, desc.size);
			return false;
		}
		_slotCount = slots;
		_records.assign(slots, GPUTerrainPage{});
		_keys.assign(slots, PageKey{});
		_valid.assign(slots, u8{0});
		_gridAcquired = AcquireGrid().IsValid();
		return _gridAcquired;
	}

	void TerrainPools::WriteRecord(u32 slot, PageKey key) {
		GPUTerrainPage& record = _records[slot];
		record = GPUTerrainPage{};
		record.flags = static_cast<u32>(key.level) << 16;
		const PageKey parent{key.x >> 1, key.z >> 1, static_cast<u8>(key.level + 1)};
		u32 parentSlot = slot;
		record.parent = _store.GetSlot(parent, parentSlot) ? parentSlot : slot;
		record.parentCellX = static_cast<f32>((key.x & 1) * static_cast<i32>(PAGE_CELLS / 2));
		record.parentCellZ = static_cast<f32>((key.z & 1) * static_cast<i32>(PAGE_CELLS / 2));
		_keys[slot] = key;
		_valid[slot] = 1;
	}

	void TerrainPools::OnUpload(u32 slot, const PageData& page) {
		RHI::Device* device = RenderSystem::GetDevice();
		if (!device || slot >= _slotCount || page.heights.size() != PAGE_SAMPLE_COUNT) {
			return;
		}
		UploadHeights(*device, _heights, slot, page.heights);
		WriteRecord(slot, page.key);
	}

	void TerrainPools::OnEvict(u32 slot, PageKey key) {
		(void)key;
		if (slot < _slotCount) {
			_valid[slot] = 0;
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
		}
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
		auto* out = static_cast<GPUTerrainPage*>(table.cpu);
		for (u32 slot = 0; slot < _slotCount; ++slot) {
			GPUTerrainPage record = _records[slot];
			record.heights = base + HEIGHT_RANGE * slot;
			record.arrival = _valid[slot] ? _store.GetArrival(_keys[slot]) : 1.0f;
			out[slot] = record;
		}
		return device->GetBufferDeviceAddress(table.buffer) + table.offset;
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
