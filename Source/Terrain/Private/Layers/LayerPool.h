#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/RHITypes.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Layers/LayerPack.h"

#include <atomic>
#include <memory>
#include <span>

namespace Shalltear {
	class TerrainLayer;
	class TextureAsset;
	namespace RHI {
		class Device;
	}
} // namespace Shalltear

namespace Shalltear::TerrainImpl {

	inline constexpr u8 NO_LAYER_SLOT = 255;
	inline constexpr u32 MIN_LAYER_SLOTS = 4;
	inline constexpr u32 MAX_LAYER_SLOTS = 64;
	// must match TerrainLayers.hlsli
	inline constexpr u32 LAYER_TRIPLANAR = 1;
	inline constexpr u32 LAYER_MISSING_SHIFT = 1;

	class LayerPool {
	public:
		LayerPool();
		~LayerPool();

		LayerPool(const LayerPool&) = delete;
		LayerPool& operator=(const LayerPool&) = delete;

		// palette indices are places in this list
		void SetLayers(std::span<const Handle<TerrainLayer>> layers);
		// wanted: indices in resident pages' palettes
		void Update(std::span<const u8> wanted);
		u8 GetSlot(u8 index) const;
		// ready with no slot = no layer at index (or a failed one)
		bool IsReady(u8 index) const;
		u32 GetPending() const;
		u32 GetSlotCount() const { return _slotCount; }
		u32 GetSide() const { return _side; }
		const LayerFormats& GetFormats() const { return _formats; }
		TextureAsset* GetArray(LayerKind kind) const { return _assets[static_cast<u32>(kind)]; }
		// address valid for current frame only
		u64 WriteTable(RHI::Device& device, const f64 cameraFromTerrain[3]) const;
		void Restore();
	private:
		struct Build {
			LayerInputs inputs;
			LayerPack pack;
			str error;
			bool ok = false;
			std::atomic<bool> done{false};
		};

		struct Entry {
			Handle<TerrainLayer> layer;
			const TextureAsset* textures[3] = {};
			u32 versions[3] = {};
			std::unique_ptr<Build> build;
			JobHandle job;
			std::shared_ptr<const LayerPack> pack;
			bool packed = false;
			bool failed = false;
			bool wanted = false;
			u8 slot = NO_LAYER_SLOT;
		};

		void StartBuild(u8 index, Entry& entry);
		bool TakeCooked(Entry& entry, const TerrainLayer& layer);
		u32 FirstSlotCount() const;
		bool TexturesMoved(const Entry& entry) const;
		bool MakeArrays(u32 slots);
		void Upload(const Entry& entry);
		void FreeSlot(Entry& entry);
		void DestroyArrays();

		Vector<Handle<TerrainLayer>> _layers{GetMemoryResource(MemTag::Graphics)};
		Vector<Entry> _entries{GetMemoryResource(MemTag::Graphics)};
		LayerFormats _formats;
		bool _formatsChosen = false;
		u32 _side = 0;
		u32 _mips = 0;
		u32 _slotCount = 0;
		Vector<u8> _slotUsed{GetMemoryResource(MemTag::Graphics)};
		RHI::TextureHandle _arrays[3];
		TextureAsset* _assets[3] = {};
	};

} // namespace Shalltear::TerrainImpl
