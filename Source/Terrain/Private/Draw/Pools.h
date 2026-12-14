#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/RHITypes.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Draw/TerrainGPU.h"
#include "Store/PageStore.h"

namespace Shalltear::TerrainImpl {

	class TerrainPools : public IPageSink {
	public:
		explicit TerrainPools(const PageStore& store);
		~TerrainPools() override;

		TerrainPools(const TerrainPools&) = delete;
		TerrainPools& operator=(const TerrainPools&) = delete;

		bool Create(u32 slots);
		bool IsReady() const { return _heights.IsValid(); }
		u32 GetSlotCount() const { return _slotCount; }

		void OnUpload(u32 slot, const PageData& page) override;
		void OnEvict(u32 slot, PageKey key) override;

		void Restore();
		void UploadResident();

		RHI::BufferHandle GetHeights() const { return _heights; }
		// address valid for current frame only
		u64 WritePageTable();

		static RHI::BufferHandle AcquireGrid();
		static RHI::BufferHandle GetGrid();
		static void ReleaseGrid();
		static void RestoreGrid();
	private:
		void WriteRecord(u32 slot, PageKey key);

		const PageStore& _store;
		RHI::BufferHandle _heights;
		u32 _slotCount = 0;
		Vector<GPUTerrainPage> _records{GetMemoryResource(MemTag::Graphics)};
		Vector<PageKey> _keys{GetMemoryResource(MemTag::Graphics)};
		Vector<u8> _valid{GetMemoryResource(MemTag::Graphics)};
		bool _gridAcquired = false;
	};

} // namespace Shalltear::TerrainImpl
