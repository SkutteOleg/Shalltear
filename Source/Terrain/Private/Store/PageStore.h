#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Jobs/Job.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Pages/PageFormat.h"
#include "Pages/PageSource.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <span>

namespace Shalltear::TerrainImpl {

	inline constexpr f32 RING_WANT = 1.125f;
	inline constexpr f32 RING_DROP = 1.25f;
	inline constexpr f32 ARRIVAL_SECONDS = 0.25f;
	inline constexpr u32 NO_SLOT = ~0u;
	// frames a GPU may still read an evicted slot
	inline constexpr u64 SLOT_REUSE_TICKS = 3;
	inline constexpr f64 PATCH_BUDGET_SECONDS = 0.004;

	struct StoreSettings {
		f32 fullDistance = 256.0f;
		u32 budget = 128;
		u32 readsInFlight = 4;
		u32 uploadsPerFrame = 2;
	};

	struct StoreViewer {
		// terrain-local
		Vec3 position{};
		f32 radiusScale = 1.0f;
		f32 collisionRadius = 0.0f;
		bool pages = true;
	};

	struct StoreRegion {
		// terrain-local
		f32 x = 0.0f;
		f32 z = 0.0f;
		f32 radius = 0.0f;
		f32 holdSeconds = 0.0f;
	};

	struct RegionChange {
		PageKey key;
		u16 lowest = 0;
		u16 highest = 0;
		bool loaded = false;
		bool changed = false;
	};

	enum class PageState : u8 {
		Requested,
		Read,
		Resident,
		Failed,
	};

	struct StoreCounters {
		u32 wanted = 0;
		u32 resident = 0;
		u32 reading = 0;
		u64 readsStarted = 0;
		u64 readsFailed = 0;
		u64 uploads = 0;
		u64 refreshes = 0;
		u64 patches = 0;
		u64 dropped = 0;
		u64 ticks = 0;
		u32 missingTextures = 0;
	};

	class IPageSink {
	public:
		virtual ~IPageSink() = default;
		virtual void OnUpload(u32 slot, const PageData& page) = 0;
		virtual void OnEvict(u32 slot, PageKey key) = 0;

		virtual void OnPatch(u32 slot, const PageData& page, const PagePatch& patch) {
			(void)patch;
			OnUpload(slot, page);
		}
	};

	struct ResidentPage {
		const PageData* data = nullptr;
		u32 slot = 0;
		f32 arrival = 0.0f;
	};

	class PageStore {
	public:
		// source must outlive store
		PageStore(IPageSource& source, const StoreSettings& settings);
		~PageStore();

		PageStore(const PageStore&) = delete;
		PageStore& operator=(const PageStore&) = delete;

		bool Initialize();
		void SetSink(IPageSink* sink) { _sink = sink; }
		void SetSettings(const StoreSettings& settings);
		const StoreSettings& GetSettings() const { return _settings; }

		void Tick(std::span<const StoreViewer> viewers, f32 deltaSeconds);
		// false at timeout
		bool Finish(std::span<const StoreViewer> viewers, f64 timeoutSeconds = std::numeric_limits<f64>::infinity());
		// true once region's level 0 is resident, held holdSeconds after
		bool LoadRegion(std::span<const StoreViewer> viewers, const StoreRegion& region, f64 timeoutSeconds);
		bool IsRegionResident(f32 x, f32 z, f32 radius) const;
		std::span<const RegionChange> GetRegionChanges() const { return _changes; }
		// sorted by z then x, valid until next Tick
		std::span<const PageKey> GetCollisionKeys() const { return _collisionKeys; }
		void ClearRegionChanges() { _changes.clear(); }
		void RequestTextures();

		const TerrainGrid& GetGrid() const { return _grid; }
		IPageSource& GetSource() const { return _source; }
		u32 GetTopLevel() const { return _topLevel; }
		u32 GetTileLevels() const { return _tileLevels; }
		bool Exists(PageKey key) const;
		bool GetPageRange(u32 level, i32& firstX, i32& firstZ, i32& lastX, i32& lastZ) const;
		f32 GetPageSize(u32 level) const { return static_cast<f32>(PAGE_CELLS) * _grid.spacing * static_cast<f32>(1u << level); }
		u64 GetPageCount() const { return _pageCount; }
		u32 GetSlotCapacity() const;
		u32 GetSlotsInUse() const { return static_cast<u32>(_slots.size() - _freeSlots.size()); }

		// null unless resident, valid until next Tick
		const PageData* FindResident(PageKey key) const;
		f32 GetArrival(PageKey key) const;
		bool GetSlot(PageKey key, u32& outSlot) const;
		// data null unless resident, valid until next Tick
		ResidentPage FindResidentPage(PageKey key) const;

		u32 GetResidentKeys(Vector<PageKey>& out) const;
		u32 GetWantedKeys(Vector<PageKey>& out) const;
		const StoreCounters& GetCounters() const { return _counters; }
		u32 GetPendingPatchCount() const { return static_cast<u32>(_patches.size()); }
	private:
		struct Entry {
			u64 key = 0;
			PageState state = PageState::Requested;
			bool wanted = false;
			u32 index = 0;
			f32 arrival = 0.0f;
			u64 revision = 0;
			u32 refresh = NO_SLOT;
			bool needsTextures = false;
			bool refreshFailed = false;
			bool refreshData = false;
		};

		struct Staging {
			PageData data;
			JobHandle job;
			std::atomic<u8> phase{0};
			bool ok = false;
			// textures epoch when read started
			u64 epoch = 0;
			u64 revision = 0;
		};

		struct PendingPatch {
			u64 key = 0;
			PageEdit edit;
		};

		struct Want {
			u64 key = 0;
			f32 distance = 0.0f;
			u8 level = 0;
		};

		Entry* Find(u64 key);
		const Entry* Find(u64 key) const;
		Entry& Insert(u64 key);
		void Erase(u64 key);

		void CollectFinishedReads();
		void ComputeWanted(std::span<const StoreViewer> viewers);
		void WantTopLevel(std::span<const StoreViewer> viewers);
		void WantRings(u32 level, std::span<const StoreViewer> viewers);
		void WantRegions(u32 level);
		void WantCircle(u32 level, f32 x, f32 z, f32 radius);
		void WantCollision(u32 level, std::span<const StoreViewer> viewers);
		void ListCollision(std::span<const StoreViewer> viewers);
		bool Overlaps(const StoreRegion& region, PageKey key) const;
		bool Settle(std::span<const StoreViewer> viewers, f64 timeoutSeconds, const StoreRegion* region);
		void SettleArrivals(const StoreRegion* region);
		void Release(Entry& entry);
		void StartReads();
		void StartRead(Entry& entry, u32 staging);
		void StartRefresh(Entry& entry, u32 staging);
		void CollectFinishedRefreshes();
		u32 FreeStaging() const;
		void Upload();
		void Advance(f32 deltaSeconds);
		f32 BoxDistance(const StoreViewer& viewer, PageKey key) const;
		u32 AcquireSlot();
		void CountUp();
		void CheckRevisions();
		bool Covers(PageKey key, const PageEdit& edit, i32 margin) const;
		void QueuePatch(u64 key, const PageEdit& edit);
		void QueueMissedEdits(const Entry& entry);
		void ApplyEdits();
		void NoteChanged(const PageEdit& edit);

		IPageSource& _source;
		IPageSink* _sink = nullptr;
		StoreSettings _settings;
		TerrainGrid _grid;
		u32 _tileLevels = 1;
		u32 _topLevel = 0;
		i32 _levelFirstX[MAX_PAGE_LEVELS] = {};
		i32 _levelFirstZ[MAX_PAGE_LEVELS] = {};
		i32 _levelLastX[MAX_PAGE_LEVELS] = {};
		i32 _levelLastZ[MAX_PAGE_LEVELS] = {};

		Vector<u64> _tiles{GetMemoryResource(MemTag::Scene)};
		Vector<u64> _farPages{GetMemoryResource(MemTag::Scene)};
		Vector<Entry> _entries{GetMemoryResource(MemTag::Scene)};
		Vector<Want> _wanted{GetMemoryResource(MemTag::Scene)};
		Vector<PageKey> _collisionKeys{GetMemoryResource(MemTag::Scene)};
		Vector<PageData*> _slots{GetMemoryResource(MemTag::Scene)};
		struct FreeSlot {
			u32 slot = 0;
			u64 tick = 0;
		};
		Vector<FreeSlot> _freeSlots{GetMemoryResource(MemTag::Scene)};
		u64 _pageCount = 0;
		Vector<Staging*> _stagings{GetMemoryResource(MemTag::Scene)};
		Vector<u64> _loggedTiles{GetMemoryResource(MemTag::Scene)};
		Vector<StoreRegion> _regions{GetMemoryResource(MemTag::Scene)};
		Vector<RegionChange> _changes{GetMemoryResource(MemTag::Scene)};
		StoreCounters _counters;
		u32 _inFlight = 0;
		u32 _uploadsThisTick = 0;
		u64 _texturesEpoch = 0;
		bool _editable = false;
		u64 _editSerial = 0;
		Vector<PendingPatch> _patches{GetMemoryResource(MemTag::Scene)};
		Vector<PageEdit> _editScratch{GetMemoryResource(MemTag::Scene)};
		Vector<PageEdit> _finals{GetMemoryResource(MemTag::Scene)};
		f32 _focusX = 0.0f;
		f32 _focusZ = 0.0f;
	};

	u64 PackPageKey(PageKey key);
	PageKey UnpackPageKey(u64 packed);

	// clamped to packed key's range
	inline i32 PageCoordOf(f32 position, f32 pageSize) {
		constexpr f32 LIMIT = 67108864.0f;
		const f32 page = std::floor(position / pageSize);
		return std::isnan(page) ? 0 : static_cast<i32>(std::clamp(page, -LIMIT, LIMIT));
	}

} // namespace Shalltear::TerrainImpl
