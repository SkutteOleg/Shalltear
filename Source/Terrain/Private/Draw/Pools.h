#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/RHITypes.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Draw/TerrainGPU.h"
#include "Store/PageStore.h"

namespace Shalltear {
	class MaterialAsset;
	class TextureAsset;
	namespace RHI {
		class Device;
	}
} // namespace Shalltear

namespace Shalltear::TerrainImpl {

	inline constexpr const char* NORMALS_SLOT = "pageNormals";
	inline constexpr const char* WEIGHTS_SLOT = "pageWeights";
	inline constexpr const char* WIDE_SLOT = "pageWide";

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

		// textures missing until read again by store
		void Restore();
		void UploadResident();

		RHI::BufferHandle GetHeights() const { return _heights; }
		RHI::TextureHandle GetNormals() const { return _normals; }
		RHI::TextureHandle GetWeights() const { return _weights; }
		RHI::TextureHandle GetWide() const { return _wide; }
		bool HasTextures(u32 slot) const { return slot < _slotCount && _textured[slot] != 0; }
		const GPUTerrainPage& GetTableRecord(u32 slot) const { return _table[slot]; }
		// address valid for current frame only
		u64 WritePageTable();
		// copy of source with page arrays bound, owned by pools
		MaterialAsset* GetMaterial(MaterialAsset* source);

		static RHI::BufferHandle AcquireGrid();
		static RHI::BufferHandle GetGrid();
		static void ReleaseGrid();
		static void RestoreGrid();
	private:
		void WriteRecord(u32 slot, PageKey key, const PageData& page);
		void UploadTextures(RHI::Device& device, u32 slot, const PageData& page);
		bool MakeWide(RHI::Device& device);
		void DestroyTextures();

		const PageStore& _store;
		RHI::BufferHandle _heights;
		RHI::TextureHandle _normals;
		RHI::TextureHandle _weights;
		RHI::TextureHandle _wide;
		TextureAsset* _normalAsset = nullptr;
		TextureAsset* _weightAsset = nullptr;
		TextureAsset* _wideAsset = nullptr;
		Handle<MaterialAsset> _instance;
		Handle<MaterialAsset> _instanceSource;
		u32 _slotCount = 0;
		Vector<GPUTerrainPage> _records{GetMemoryResource(MemTag::Graphics)};
		Vector<GPUTerrainPage> _table{GetMemoryResource(MemTag::Graphics)};
		Vector<PageKey> _keys{GetMemoryResource(MemTag::Graphics)};
		Vector<u8> _valid{GetMemoryResource(MemTag::Graphics)};
		Vector<u8> _textured{GetMemoryResource(MemTag::Graphics)};
		bool _gridAcquired = false;
	};

} // namespace Shalltear::TerrainImpl
