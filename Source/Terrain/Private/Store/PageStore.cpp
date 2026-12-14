#include "Store/PageStore.h"

#include "Shalltear/Core/Assert.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>
#include <utility>

namespace Shalltear::TerrainImpl {

	namespace {

		constexpr i64 COORD_BIAS = i64{1} << 27;
		constexpr u64 COORD_MASK = (u64{1} << 28) - 1;

		constexpr u8 PHASE_IDLE = 0;
		constexpr u8 PHASE_BUSY = 1;
		constexpr u8 PHASE_DONE = 2;

		i32 FloorDiv(i32 value, i32 divisor) {
			const i32 quotient = value / divisor;
			return quotient * divisor > value ? quotient - 1 : quotient;
		}

		u64 PackTile(i32 x, i32 z) {
			return (static_cast<u64>(static_cast<u32>(z) ^ 0x80000000u) << 32) | (static_cast<u32>(x) ^ 0x80000000u);
		}

		bool Contains(const Vector<u64>& sorted, u64 value) {
			return std::binary_search(sorted.begin(), sorted.end(), value);
		}

		PageKey ParentOf(PageKey key) {
			return PageKey{key.x >> 1, key.z >> 1, static_cast<u8>(key.level + 1)};
		}

		void KeepTexturesStaged(PageData& resident, PageData& staged) {
			std::swap(resident.normals, staged.normals);
			std::swap(resident.weights, staged.weights);
			std::swap(resident.wide, staged.wide);
			// reused slot must not show a patched page's damn texels
			resident.normals.clear();
			resident.weights.clear();
			resident.wide.clear();
		}

	} // anonymous namespace

	u64 PackPageKey(PageKey key) {
		return (static_cast<u64>(key.level) << 56) | ((static_cast<u64>(static_cast<i64>(key.z) + COORD_BIAS) & COORD_MASK) << 28) |
			   (static_cast<u64>(static_cast<i64>(key.x) + COORD_BIAS) & COORD_MASK);
	}

	PageKey UnpackPageKey(u64 packed) {
		PageKey key;
		key.level = static_cast<u8>(packed >> 56);
		key.z = static_cast<i32>(static_cast<i64>((packed >> 28) & COORD_MASK) - COORD_BIAS);
		key.x = static_cast<i32>(static_cast<i64>(packed & COORD_MASK) - COORD_BIAS);
		return key;
	}

	PageStore::PageStore(IPageSource& source, const StoreSettings& settings) : _source(source), _settings(settings) {
		_grid = source.GetGrid();
		_tileLevels = TileLevelCount(_grid.tilePages);
		const std::span<const TileCoord> tiles = source.GetTiles();
		_tiles.reserve(tiles.size());
		i32 minX = 0;
		i32 minZ = 0;
		i32 maxX = -1;
		i32 maxZ = -1;
		for (const TileCoord& tile : tiles) {
			_tiles.push_back(PackTile(tile.x, tile.z));
			if (maxX < minX) {
				minX = maxX = tile.x;
				minZ = maxZ = tile.z;
			}
			minX = std::min(minX, tile.x);
			maxX = std::max(maxX, tile.x);
			minZ = std::min(minZ, tile.z);
			maxZ = std::max(maxZ, tile.z);
		}
		std::sort(_tiles.begin(), _tiles.end());
		_tiles.erase(std::unique(_tiles.begin(), _tiles.end()), _tiles.end());
		_editable = source.IsEditable();
		_editSerial = source.GetEditSerial();
		if (_tiles.empty()) {
			return;
		}

		const i32 pages = static_cast<i32>(_grid.tilePages);
		const i32 firstX = minX * pages;
		const i32 firstZ = minZ * pages;
		const i32 lastX = (maxX + 1) * pages - 1;
		const i32 lastZ = (maxZ + 1) * pages - 1;
		_topLevel = TopLevelOf(tiles, _grid.tilePages);
		for (u32 level = 0; level <= _topLevel; ++level) {
			_levelFirstX[level] = firstX >> level;
			_levelFirstZ[level] = firstZ >> level;
			_levelLastX[level] = lastX >> level;
			_levelLastZ[level] = lastZ >> level;
		}

		Vector<PageKey> far{GetMemoryResource(MemTag::Scene)};
		ListFarPages(tiles, _grid.tilePages, _topLevel, far);
		for (const PageKey& key : far) {
			_farPages.push_back(PackPageKey(key));
		}
		std::sort(_farPages.begin(), _farPages.end());

		for (u32 level = 0; level < _tileLevels && level <= _topLevel; ++level) {
			const u64 side = _grid.tilePages >> level;
			_pageCount += _tiles.size() * side * side;
		}
		_pageCount += _farPages.size();
	}

	u32 PageStore::GetSlotCapacity() const {
		return static_cast<u32>(std::min<u64>(_settings.budget, _pageCount));
	}

	PageStore::~PageStore() {
		for (Staging* staging : _stagings) {
			if (staging->job.IsValid()) {
				JobSystem::WaitFor(staging->job);
			}
			Delete(staging);
		}
		for (PageData* slot : _slots) {
			Delete(slot);
		}
	}

	bool PageStore::Initialize() {
		if (_tiles.empty()) {
			return false;
		}
		const u32 stagings = std::max(std::max(_settings.readsInFlight, 1u) * 2, 4u);
		_stagings.reserve(stagings);
		for (u32 index = 0; index < stagings; ++index) {
			_stagings.push_back(New<Staging>(MemTag::Scene));
		}
		_entries.reserve(static_cast<size_t>(_settings.budget) + stagings + 64);
		_wanted.reserve(static_cast<size_t>(_settings.budget) * 4 + 64);
		_slots.reserve(_settings.budget);
		_freeSlots.reserve(_settings.budget);

		u32 started = 0;
		for (i32 z = _levelFirstZ[_topLevel]; z <= _levelLastZ[_topLevel]; ++z) {
			for (i32 x = _levelFirstX[_topLevel]; x <= _levelLastX[_topLevel]; ++x) {
				const PageKey key{x, z, static_cast<u8>(_topLevel)};
				if (!Exists(key) || started >= _stagings.size()) {
					continue;
				}
				Staging& staging = *_stagings[started++];
				staging.data.key = key;
				staging.epoch = _texturesEpoch;
				staging.revision = _source.GetRevision(key);
				staging.ok = false;
				++_counters.readsStarted;
				IPageSource* source = &_source;
				Staging* target = &staging;
				source->Prepare(key);
				if (JobSystem::GetWorkerCount() == 0) {
					target->ok = source->Read(key, target->data);
					continue;
				}
				staging.job = JobSystem::Submit([source, target]() { target->ok = source->Read(target->data.key, target->data); }, JobType::LongRunning);
			}
		}
		for (u32 index = 0; index < started; ++index) {
			Staging& staging = *_stagings[index];
			if (staging.job.IsValid()) {
				JobSystem::WaitFor(staging.job);
				staging.job = JobHandle{};
			}
			const PageKey key = staging.data.key;
			if (!staging.ok) {
				++_counters.readsFailed;
				SLT_LOG_WARN("Terrain", "top page ({}, {}) of level {} couldn't be read (nothing drawn there)", key.x, key.z, _topLevel);
				Entry& entry = Insert(PackPageKey(key));
				entry.state = PageState::Failed;
				entry.revision = _source.GetRevision(key);
				continue;
			}
			const u32 slot = AcquireSlot();
			if (slot == NO_SLOT) {
				break;
			}
			if (_sink) {
				_sink->OnUpload(slot, staging.data);
			}
			const bool stale = staging.data.normals.empty() && staging.epoch != _texturesEpoch;
			PageData& resident = *_slots[slot];
			std::swap(resident, staging.data);
			KeepTexturesStaged(resident, staging.data);
			Entry& entry = Insert(PackPageKey(key));
			entry.state = PageState::Resident;
			entry.needsTextures = stale && _sink != nullptr;
			entry.index = slot;
			entry.arrival = 1.0f;
			entry.revision = staging.revision;
			QueueMissedEdits(entry);
			++_counters.uploads;
		}
		CountUp();
		return true;
	}

	void PageStore::SetSettings(const StoreSettings& settings) {
		const u32 budget = _settings.budget;
		_settings = settings;
		_settings.budget = budget;
		_settings.uploadsPerFrame = std::max(_settings.uploadsPerFrame, 1u);
		if (!_stagings.empty()) {
			while (_stagings.size() < std::max(_settings.readsInFlight, 1u) * 2) {
				_stagings.push_back(New<Staging>(MemTag::Scene));
			}
		}
	}

	bool PageStore::Exists(PageKey key) const {
		if (_tiles.empty() || key.level > _topLevel) {
			return false;
		}
		if (key.level < _tileLevels) {
			const i32 perTile = static_cast<i32>(_grid.tilePages >> key.level);
			return Contains(_tiles, PackTile(FloorDiv(key.x, perTile), FloorDiv(key.z, perTile)));
		}
		return Contains(_farPages, PackPageKey(key));
	}

	bool PageStore::GetPageRange(u32 level, i32& firstX, i32& firstZ, i32& lastX, i32& lastZ) const {
		if (_tiles.empty() || level > _topLevel) {
			return false;
		}
		firstX = _levelFirstX[level];
		firstZ = _levelFirstZ[level];
		lastX = _levelLastX[level];
		lastZ = _levelLastZ[level];
		return true;
	}

	PageStore::Entry* PageStore::Find(u64 key) {
		auto at = std::lower_bound(_entries.begin(), _entries.end(), key, [](const Entry& entry, u64 wanted) { return entry.key < wanted; });
		return at != _entries.end() && at->key == key ? &*at : nullptr;
	}

	const PageStore::Entry* PageStore::Find(u64 key) const {
		auto at = std::lower_bound(_entries.begin(), _entries.end(), key, [](const Entry& entry, u64 wanted) { return entry.key < wanted; });
		return at != _entries.end() && at->key == key ? &*at : nullptr;
	}

	PageStore::Entry& PageStore::Insert(u64 key) {
		auto at = std::lower_bound(_entries.begin(), _entries.end(), key, [](const Entry& entry, u64 wanted) { return entry.key < wanted; });
		if (at != _entries.end() && at->key == key) {
			return *at;
		}
		Entry entry;
		entry.key = key;
		return *_entries.insert(at, entry);
	}

	const PageData* PageStore::FindResident(PageKey key) const {
		const Entry* entry = Find(PackPageKey(key));
		return entry && entry->state == PageState::Resident ? _slots[entry->index] : nullptr;
	}

	f32 PageStore::GetArrival(PageKey key) const {
		const Entry* entry = Find(PackPageKey(key));
		return entry && entry->state == PageState::Resident ? entry->arrival : 0.0f;
	}

	bool PageStore::GetSlot(PageKey key, u32& outSlot) const {
		const Entry* entry = Find(PackPageKey(key));
		if (!entry || entry->state != PageState::Resident) {
			return false;
		}
		outSlot = entry->index;
		return true;
	}

	ResidentPage PageStore::FindResidentPage(PageKey key) const {
		const Entry* entry = Find(PackPageKey(key));
		if (!entry || entry->state != PageState::Resident) {
			return {};
		}
		return ResidentPage{_slots[entry->index], entry->index, entry->arrival};
	}

	u32 PageStore::GetResidentKeys(Vector<PageKey>& out) const {
		out.clear();
		for (const Entry& entry : _entries) {
			if (entry.state == PageState::Resident) {
				out.push_back(UnpackPageKey(entry.key));
			}
		}
		return static_cast<u32>(out.size());
	}

	u32 PageStore::GetWantedKeys(Vector<PageKey>& out) const {
		out.clear();
		for (const Want& want : _wanted) {
			out.push_back(UnpackPageKey(want.key));
		}
		return static_cast<u32>(out.size());
	}

	f32 PageStore::BoxDistance(const StoreViewer& viewer, PageKey key) const {
		const f32 size = GetPageSize(key.level);
		const f32 x0 = static_cast<f32>(key.x) * size;
		const f32 z0 = static_cast<f32>(key.z) * size;
		const f32 dx = std::max({x0 - viewer.position.x, viewer.position.x - (x0 + size), 0.0f});
		const f32 dz = std::max({z0 - viewer.position.z, viewer.position.z - (z0 + size), 0.0f});

		const PageNode* bounds = nullptr;
		if (const PageData* self = FindResident(key)) {
			bounds = &self->nodes[0];
		} else if (key.level < _topLevel) {
			if (const PageData* parent = FindResident(ParentOf(key))) {
				bounds = &parent->nodes[NodeIndex(1, static_cast<u32>(key.x & 1), static_cast<u32>(key.z & 1))];
			}
		}
		f32 dy = 0.0f;
		if (bounds && !bounds->IsEmpty()) {
			const f32 low = _grid.heightBase + static_cast<f32>(bounds->lowest) * _grid.heightStep;
			const f32 high = _grid.heightBase + static_cast<f32>(bounds->highest) * _grid.heightStep;
			dy = std::max({low - viewer.position.y, viewer.position.y - high, 0.0f});
		}
		return std::sqrt(dx * dx + dy * dy + dz * dz);
	}

	void PageStore::WantTopLevel(std::span<const StoreViewer> viewers) {
		const u32 level = _topLevel;
		for (i32 z = _levelFirstZ[level]; z <= _levelLastZ[level]; ++z) {
			for (i32 x = _levelFirstX[level]; x <= _levelLastX[level]; ++x) {
				const PageKey key{x, z, static_cast<u8>(level)};
				if (!Exists(key)) {
					continue;
				}
				f32 nearest = 0.0f;
				for (size_t at = 0; at < viewers.size(); ++at) {
					const f32 distance = BoxDistance(viewers[at], key);
					nearest = at == 0 ? distance : std::min(nearest, distance);
				}
				_wanted.push_back(Want{PackPageKey(key), nearest, static_cast<u8>(level)});
			}
		}
	}

	void PageStore::WantRings(u32 level, std::span<const StoreViewer> viewers) {
		const f32 size = GetPageSize(level);
		for (const StoreViewer& viewer : viewers) {
			if (!viewer.pages) {
				continue;
			}
			const f32 ring = _settings.fullDistance * static_cast<f32>(1u << level) * viewer.radiusScale;
			const f32 reach = ring * RING_DROP;
			if (!(ring > 0.0f)) {
				continue;
			}
			const i32 firstX = std::max(_levelFirstX[level], static_cast<i32>(std::floor((viewer.position.x - reach) / size)));
			const i32 lastX = std::min(_levelLastX[level], static_cast<i32>(std::floor((viewer.position.x + reach) / size)));
			const i32 firstZ = std::max(_levelFirstZ[level], static_cast<i32>(std::floor((viewer.position.z - reach) / size)));
			const i32 lastZ = std::min(_levelLastZ[level], static_cast<i32>(std::floor((viewer.position.z + reach) / size)));
			for (i32 z = firstZ; z <= lastZ; ++z) {
				for (i32 x = firstX; x <= lastX; ++x) {
					const PageKey key{x, z, static_cast<u8>(level)};
					if (!Exists(key) || !FindResident(ParentOf(key))) {
						continue;
					}
					const f32 distance = BoxDistance(viewer, key);
					if (distance >= reach) {
						continue;
					}
					if (distance >= ring * RING_WANT) {
						const Entry* entry = Find(PackPageKey(key));
						if (!entry || entry->state == PageState::Failed) {
							continue;
						}
					}
					_wanted.push_back(Want{PackPageKey(key), distance, static_cast<u8>(level)});
				}
			}
		}
	}

	bool PageStore::Overlaps(const StoreRegion& region, PageKey key) const {
		const f32 size = GetPageSize(key.level);
		const f32 x0 = static_cast<f32>(key.x) * size;
		const f32 z0 = static_cast<f32>(key.z) * size;
		const f32 dx = std::max({x0 - region.x, region.x - (x0 + size), 0.0f});
		const f32 dz = std::max({z0 - region.z, region.z - (z0 + size), 0.0f});
		return dx * dx + dz * dz <= region.radius * region.radius;
	}

	void PageStore::WantRegions(u32 level) {
		for (const StoreRegion& region : _regions) {
			WantCircle(level, region.x, region.z, region.radius);
		}
	}

	void PageStore::WantCollision(u32 level, std::span<const StoreViewer> viewers) {
		for (const StoreViewer& viewer : viewers) {
			if (viewer.collisionRadius > 0.0f) {
				WantCircle(level, viewer.position.x, viewer.position.z, viewer.collisionRadius);
			}
		}
	}

	void PageStore::WantCircle(u32 level, f32 x, f32 z, f32 radius) {
		const f32 size = GetPageSize(level);
		const StoreRegion circle{x, z, radius, 0.0f};
		const i32 firstX = std::max(_levelFirstX[level], PageCoordOf(x - radius, size));
		const i32 lastX = std::min(_levelLastX[level], PageCoordOf(x + radius, size));
		const i32 firstZ = std::max(_levelFirstZ[level], PageCoordOf(z - radius, size));
		const i32 lastZ = std::min(_levelLastZ[level], PageCoordOf(z + radius, size));
		for (i32 pageZ = firstZ; pageZ <= lastZ; ++pageZ) {
			for (i32 pageX = firstX; pageX <= lastX; ++pageX) {
				const PageKey key{pageX, pageZ, static_cast<u8>(level)};
				if (Exists(key) && Overlaps(circle, key) && (level == _topLevel || FindResident(ParentOf(key)))) {
					_wanted.push_back(Want{PackPageKey(key), 0.0f, static_cast<u8>(level)});
				}
			}
		}
	}

	void PageStore::ListCollision(std::span<const StoreViewer> viewers) {
		_collisionKeys.clear();
		const f32 size = GetPageSize(0);
		for (const StoreViewer& viewer : viewers) {
			if (!(viewer.collisionRadius > 0.0f)) {
				continue;
			}
			const StoreRegion circle{viewer.position.x, viewer.position.z, viewer.collisionRadius, 0.0f};
			const i32 firstX = std::max(_levelFirstX[0], PageCoordOf(circle.x - circle.radius, size));
			const i32 lastX = std::min(_levelLastX[0], PageCoordOf(circle.x + circle.radius, size));
			const i32 firstZ = std::max(_levelFirstZ[0], PageCoordOf(circle.z - circle.radius, size));
			const i32 lastZ = std::min(_levelLastZ[0], PageCoordOf(circle.z + circle.radius, size));
			for (i32 pageZ = firstZ; pageZ <= lastZ; ++pageZ) {
				for (i32 pageX = firstX; pageX <= lastX; ++pageX) {
					const PageKey key{pageX, pageZ, 0};
					if (Exists(key) && Overlaps(circle, key)) {
						_collisionKeys.push_back(key);
					}
				}
			}
		}
		std::sort(_collisionKeys.begin(), _collisionKeys.end(),
				  [](const PageKey& a, const PageKey& b) { return a.z != b.z ? a.z < b.z : a.x < b.x; });
		_collisionKeys.erase(std::unique(_collisionKeys.begin(), _collisionKeys.end()), _collisionKeys.end());
	}

	bool PageStore::IsRegionResident(f32 x, f32 z, f32 radius) const {
		const StoreRegion region{x, z, radius, 0.0f};
		const f32 size = GetPageSize(0);
		const i32 firstX = std::max(_levelFirstX[0], PageCoordOf(x - radius, size));
		const i32 lastX = std::min(_levelLastX[0], PageCoordOf(x + radius, size));
		const i32 firstZ = std::max(_levelFirstZ[0], PageCoordOf(z - radius, size));
		const i32 lastZ = std::min(_levelLastZ[0], PageCoordOf(z + radius, size));
		for (i32 pageZ = firstZ; pageZ <= lastZ; ++pageZ) {
			for (i32 pageX = firstX; pageX <= lastX; ++pageX) {
				const PageKey key{pageX, pageZ, 0};
				if (Exists(key) && Overlaps(region, key) && !FindResident(key)) {
					return false;
				}
			}
		}
		return true;
	}

	void PageStore::ComputeWanted(std::span<const StoreViewer> viewers) {
		_wanted.clear();
		for (Entry& entry : _entries) {
			entry.wanted = false;
		}
		ListCollision(viewers);
		for (u32 level = _topLevel + 1; level-- > 0;) {
			const size_t first = _wanted.size();
			if (level == _topLevel) {
				WantTopLevel(viewers);
			} else {
				WantRings(level, viewers);
			}
			WantRegions(level);
			WantCollision(level, viewers);
			std::sort(_wanted.begin() + static_cast<std::ptrdiff_t>(first), _wanted.end(), [](const Want& a, const Want& b) {
				return a.key != b.key ? a.key < b.key : a.distance < b.distance;
			});
			_wanted.erase(std::unique(_wanted.begin() + static_cast<std::ptrdiff_t>(first), _wanted.end(),
									  [](const Want& a, const Want& b) { return a.key == b.key; }),
						  _wanted.end());
			std::sort(_wanted.begin() + static_cast<std::ptrdiff_t>(first), _wanted.end(), [](const Want& a, const Want& b) {
				return a.distance != b.distance ? a.distance < b.distance : a.key < b.key;
			});
		}
		_counters.wanted = static_cast<u32>(_wanted.size());
		if (_wanted.size() > _settings.budget) {
			_wanted.resize(_settings.budget);
		}
		for (const Want& want : _wanted) {
			if (Entry* entry = Find(want.key)) {
				entry->wanted = true;
			}
		}
	}

	u32 PageStore::AcquireSlot() {
		if (!_freeSlots.empty() && _counters.ticks - _freeSlots.front().tick >= SLOT_REUSE_TICKS) {
			const u32 slot = _freeSlots.front().slot;
			_freeSlots.erase(_freeSlots.begin());
			return slot;
		}
		if (_slots.size() >= GetSlotCapacity()) {
			return NO_SLOT;
		}
		_slots.push_back(New<PageData>(MemTag::Scene));
		return static_cast<u32>(_slots.size() - 1);
	}

	void PageStore::Release(Entry& entry) {
		if (entry.state == PageState::Resident) {
			const PageKey key = UnpackPageKey(entry.key);
			if (key.level == 0) {
				const PageNode& root = _slots[entry.index]->nodes[0];
				_changes.push_back(RegionChange{key, root.lowest, root.highest, false});
			}
			if (_sink) {
				_sink->OnEvict(entry.index, key);
			}
			_freeSlots.push_back(FreeSlot{entry.index, _counters.ticks});
			++_counters.dropped;
		} else if (entry.state == PageState::Read) {
			_stagings[entry.index]->phase.store(PHASE_IDLE, std::memory_order_relaxed);
		}
	}

	void PageStore::CollectFinishedReads() {
		for (Entry& entry : _entries) {
			if (entry.state != PageState::Requested) {
				continue;
			}
			Staging& staging = *_stagings[entry.index];
			if (staging.phase.load(std::memory_order_acquire) != PHASE_DONE) {
				continue;
			}
			--_inFlight;
			staging.job = JobHandle{};
			if (staging.ok) {
				entry.state = PageState::Read;
				continue;
			}
			staging.phase.store(PHASE_IDLE, std::memory_order_relaxed);
			const PageKey key = UnpackPageKey(entry.key);
			entry.state = PageState::Failed;
			entry.revision = _source.GetRevision(key);
			++_counters.readsFailed;
			u64 place = PackPageKey(key);
			if (key.level < _tileLevels) {
				const i32 perTile = static_cast<i32>(_grid.tilePages >> key.level);
				place = PackTile(FloorDiv(key.x, perTile), FloorDiv(key.z, perTile));
			}
			if (std::find(_loggedTiles.begin(), _loggedTiles.end(), place) == _loggedTiles.end()) {
				_loggedTiles.push_back(place);
				if (key.level < _tileLevels) {
					const i32 perTile = static_cast<i32>(_grid.tilePages >> key.level);
					SLT_LOG_WARN("Terrain", "tile ({}, {}) couldn't be read (its pages retried when it changes)",
								 FloorDiv(key.x, perTile), FloorDiv(key.z, perTile));
				} else {
					SLT_LOG_WARN("Terrain", "page ({}, {}) of level {} couldn't be read (retried when its tiles change)", key.x, key.z, key.level);
				}
			}
		}
	}

	void PageStore::StartRead(Entry& entry, u32 staging) {
		Staging& slot = *_stagings[staging];
		const PageKey key = UnpackPageKey(entry.key);
		entry.state = PageState::Requested;
		entry.index = staging;
		slot.data.key = key;
		slot.epoch = _texturesEpoch;
		slot.revision = _source.GetRevision(key);
		slot.ok = false;
		slot.phase.store(PHASE_BUSY, std::memory_order_relaxed);
		++_inFlight;
		++_counters.readsStarted;
		IPageSource* source = &_source;
		Staging* target = &slot;
		source->Prepare(key);
		if (JobSystem::GetWorkerCount() == 0) {
			target->ok = source->Read(key, target->data);
			target->phase.store(PHASE_DONE, std::memory_order_release);
			return;
		}
		slot.job = JobSystem::Submit(
			[source, target]() {
				target->ok = source->Read(target->data.key, target->data);
				target->phase.store(PHASE_DONE, std::memory_order_release);
			},
			JobType::LongRunning);
	}

	u32 PageStore::FreeStaging() const {
		for (u32 index = 0; index < _stagings.size(); ++index) {
			if (_stagings[index]->phase.load(std::memory_order_relaxed) == PHASE_IDLE) {
				return index;
			}
		}
		return NO_SLOT;
	}

	void PageStore::RequestTextures() {
		++_texturesEpoch;
		for (Entry& entry : _entries) {
			if (entry.state == PageState::Resident) {
				entry.needsTextures = true;
				entry.refreshFailed = false;
			}
		}
	}

	void PageStore::StartRefresh(Entry& entry, u32 staging) {
		Staging& slot = *_stagings[staging];
		const PageKey key = UnpackPageKey(entry.key);
		entry.refresh = staging;
		slot.data.key = key;
		slot.epoch = _texturesEpoch;
		slot.revision = _source.GetRevision(key);
		slot.ok = false;
		slot.phase.store(PHASE_BUSY, std::memory_order_relaxed);
		++_inFlight;
		++_counters.readsStarted;
		IPageSource* source = &_source;
		Staging* target = &slot;
		source->Prepare(key);
		if (JobSystem::GetWorkerCount() == 0) {
			target->ok = source->Read(key, target->data);
			target->phase.store(PHASE_DONE, std::memory_order_release);
			return;
		}
		slot.job = JobSystem::Submit(
			[source, target]() {
				target->ok = source->Read(target->data.key, target->data);
				target->phase.store(PHASE_DONE, std::memory_order_release);
			},
			JobType::LongRunning);
	}

	void PageStore::CollectFinishedRefreshes() {
		for (Entry& entry : _entries) {
			if (entry.refresh == NO_SLOT) {
				continue;
			}
			Staging& staging = *_stagings[entry.refresh];
			if (staging.phase.load(std::memory_order_acquire) != PHASE_DONE) {
				continue;
			}
			const bool upload = staging.ok && entry.state == PageState::Resident && entry.wanted;
			if (upload && _uploadsThisTick >= _settings.uploadsPerFrame) {
				continue;
			}
			--_inFlight;
			staging.job = JobHandle{};
			if (upload) {
				const bool stale = staging.data.normals.empty() && staging.epoch != _texturesEpoch;
				if (_sink) {
					_sink->OnUpload(entry.index, staging.data);
				}
				if (entry.refreshData) {
					PageData& resident = *_slots[entry.index];
					std::swap(resident, staging.data);
					KeepTexturesStaged(resident, staging.data);
					entry.revision = staging.revision;
					entry.refreshData = false;
					QueueMissedEdits(entry);
				}
				entry.needsTextures = stale;
				++_uploadsThisTick;
				++_counters.refreshes;
			} else if (staging.ok) {
				entry.needsTextures = entry.state == PageState::Resident;
			} else {
				entry.refreshFailed = true;
				entry.revision = _source.GetRevision(UnpackPageKey(entry.key));
				++_counters.readsFailed;
			}
			staging.phase.store(PHASE_IDLE, std::memory_order_relaxed);
			entry.refresh = NO_SLOT;
		}
	}

	void PageStore::StartReads() {
		for (const Want& want : _wanted) {
			if (_inFlight >= _settings.readsInFlight) {
				return;
			}
			Entry* entry = Find(want.key);
			if (entry && entry->state == PageState::Resident) {
				if (!entry->needsTextures || entry->refresh != NO_SLOT ||
					(entry->refreshFailed && _source.GetRevision(UnpackPageKey(want.key)) == entry->revision)) {
					continue;
				}
				const u32 free = FreeStaging();
				if (free == NO_SLOT) {
					return;
				}
				entry->refreshFailed = false;
				StartRefresh(*entry, free);
				continue;
			}
			if (entry) {
				if (entry->state != PageState::Failed || _source.GetRevision(UnpackPageKey(want.key)) == entry->revision) {
					continue;
				}
			}
			const u32 free = FreeStaging();
			if (free == NO_SLOT) {
				return;
			}
			if (!entry) {
				entry = &Insert(want.key);
				entry->wanted = true;
			}
			StartRead(*entry, free);
		}
	}

	void PageStore::Upload() {
		for (const Want& want : _wanted) {
			if (_uploadsThisTick >= _settings.uploadsPerFrame) {
				return;
			}
			Entry* entry = Find(want.key);
			if (!entry || entry->state != PageState::Read) {
				continue;
			}
			Staging& staging = *_stagings[entry->index];
			const u32 slot = AcquireSlot();
			if (slot == NO_SLOT) {
				return;
			}
			if (_sink) {
				_sink->OnUpload(slot, staging.data);
			}
			const bool stale = staging.data.normals.empty() && staging.epoch != _texturesEpoch;
			std::swap(*_slots[slot], staging.data);
			KeepTexturesStaged(*_slots[slot], staging.data);
			staging.phase.store(PHASE_IDLE, std::memory_order_relaxed);
			entry->state = PageState::Resident;
			entry->needsTextures = stale && _sink != nullptr;
			entry->index = slot;
			entry->arrival = 0.0f;
			entry->revision = staging.revision;
			QueueMissedEdits(*entry);
			if (const PageKey key = UnpackPageKey(entry->key); key.level == 0) {
				const PageNode& root = _slots[slot]->nodes[0];
				_changes.push_back(RegionChange{key, root.lowest, root.highest, true});
			}
			++_uploadsThisTick;
			++_counters.uploads;
		}
	}

	void PageStore::Advance(f32 deltaSeconds) {
		for (Entry& entry : _entries) {
			if (entry.state != PageState::Resident || entry.arrival >= 1.0f) {
				continue;
			}
			const PageKey key = UnpackPageKey(entry.key);
			if (key.level < _topLevel && GetArrival(ParentOf(key)) < 1.0f) {
				continue;
			}
			entry.arrival = std::min(1.0f, entry.arrival + deltaSeconds / ARRIVAL_SECONDS);
		}
	}

	void PageStore::CountUp() {
		_counters.resident = 0;
		_counters.missingTextures = 0;
		for (const Entry& entry : _entries) {
			_counters.resident += entry.state == PageState::Resident ? 1u : 0u;
			_counters.missingTextures += entry.state == PageState::Resident && entry.needsTextures ? 1u : 0u;
		}
		_counters.reading = _inFlight;
	}

	void PageStore::CheckRevisions() {
		for (Entry& entry : _entries) {
			if (entry.state != PageState::Resident || entry.refresh != NO_SLOT || entry.refreshData) {
				continue;
			}
			const PageKey key = UnpackPageKey(entry.key);
			if (key.level >= _tileLevels && _source.GetRevision(key) != entry.revision) {
				entry.refreshData = true;
				entry.needsTextures = true;
				entry.refreshFailed = false;
			}
		}
	}

	bool PageStore::Covers(PageKey key, const PageEdit& edit, i32 margin) const {
		const i32 step = 1 << key.level;
		const i32 cells = static_cast<i32>(PAGE_CELLS);
		const i32 firstX = (key.x * cells - margin) * step;
		const i32 firstZ = (key.z * cells - margin) * step;
		const i32 lastX = ((key.x + 1) * cells + margin) * step;
		const i32 lastZ = ((key.z + 1) * cells + margin) * step;
		return edit.firstX <= lastX && edit.lastX >= firstX && edit.firstZ <= lastZ && edit.lastZ >= firstZ;
	}

	void PageStore::QueuePatch(u64 key, const PageEdit& edit) {
		for (PendingPatch& pending : _patches) {
			if (pending.key == key) {
				pending.edit.firstX = std::min(pending.edit.firstX, edit.firstX);
				pending.edit.firstZ = std::min(pending.edit.firstZ, edit.firstZ);
				pending.edit.lastX = std::max(pending.edit.lastX, edit.lastX);
				pending.edit.lastZ = std::max(pending.edit.lastZ, edit.lastZ);
				pending.edit.planes |= edit.planes;
				pending.edit.final = pending.edit.final || edit.final;
				return;
			}
		}
		_patches.push_back(PendingPatch{key, edit});
	}

	void PageStore::QueueMissedEdits(const Entry& entry) {
		const PageKey key = UnpackPageKey(entry.key);
		const PageData& page = *_slots[entry.index];
		if (!_editable || key.level >= _tileLevels || page.editSerial == _source.GetEditSerial()) {
			return;
		}
		Vector<PageEdit> missed{GetMemoryResource(MemTag::Scene)};
		if (!_source.ListEdits(page.editSerial, missed)) {
			PageEdit whole;
			whole.firstX = whole.firstZ = std::numeric_limits<i32>::min() / 2;
			whole.lastX = whole.lastZ = std::numeric_limits<i32>::max() / 2;
			whole.planes = EDIT_HEIGHTS | EDIT_WEIGHTS;
			missed.assign(1, whole);
		}
		for (const PageEdit& edit : missed) {
			if (Covers(key, edit, static_cast<i32>(PAGE_BORDER) + 1)) {
				QueuePatch(entry.key, edit);
			}
		}
	}

	void PageStore::NoteChanged(const PageEdit& edit) {
		for (const Entry& entry : _entries) {
			const PageKey key = UnpackPageKey(entry.key);
			if (entry.state == PageState::Resident && key.level == 0 && Covers(key, edit, 0)) {
				const PageNode& root = _slots[entry.index]->nodes[0];
				_changes.push_back(RegionChange{key, root.lowest, root.highest, true, true});
			}
		}
	}

	void PageStore::ApplyEdits() {
		const u64 serial = _source.GetEditSerial();
		_finals.clear();
		if (serial != _editSerial) {
			const bool kept = _source.ListEdits(_editSerial, _editScratch);
			if (!kept) {
				PageEdit whole;
				whole.firstX = whole.firstZ = std::numeric_limits<i32>::min() / 2;
				whole.lastX = whole.lastZ = std::numeric_limits<i32>::max() / 2;
				whole.planes = EDIT_HEIGHTS | EDIT_WEIGHTS;
				whole.final = true;
				_editScratch.assign(1, whole);
			}
			for (const PageEdit& edit : _editScratch) {
				if ((edit.planes & (EDIT_HEIGHTS | EDIT_WEIGHTS)) == 0) {
					continue;
				}
				for (const Entry& entry : _entries) {
					const PageKey key = UnpackPageKey(entry.key);
					if (entry.state == PageState::Resident && key.level < _tileLevels && Covers(key, edit, static_cast<i32>(PAGE_BORDER) + 1)) {
						QueuePatch(entry.key, edit);
					}
				}
				if (edit.final) {
					_finals.push_back(edit);
				}
				if (kept) {
					_focusX = (static_cast<f32>(edit.firstX) + static_cast<f32>(edit.lastX)) * 0.5f;
					_focusZ = (static_cast<f32>(edit.firstZ) + static_cast<f32>(edit.lastZ)) * 0.5f;
				}
			}
			_editSerial = serial;
		}
		if (!_patches.empty()) {
			const auto distance = [this](const PendingPatch& pending) {
				const PageKey key = UnpackPageKey(pending.key);
				const f32 size = static_cast<f32>(PAGE_CELLS << key.level);
				const f32 dx = (static_cast<f32>(key.x) + 0.5f) * size - _focusX;
				const f32 dz = (static_cast<f32>(key.z) + 0.5f) * size - _focusZ;
				return dx * dx + dz * dz;
			};
			std::stable_sort(_patches.begin(), _patches.end(), [&](const PendingPatch& a, const PendingPatch& b) {
				const u8 levelA = UnpackPageKey(a.key).level;
				const u8 levelB = UnpackPageKey(b.key).level;
				return levelA != levelB ? levelA < levelB : distance(a) < distance(b);
			});
			const auto start = std::chrono::steady_clock::now();
			size_t done = 0;
			for (; done < _patches.size(); ++done) {
				const PendingPatch& pending = _patches[done];
				const PageKey key = UnpackPageKey(pending.key);
				if (key.level > 0 && std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count() > PATCH_BUDGET_SECONDS) {
					break;
				}
				Entry* entry = Find(pending.key);
				if (!entry || entry->state != PageState::Resident) {
					continue;
				}
				PageData& page = *_slots[entry->index];
				PagePatch patch;
				if (_source.Patch(key, pending.edit, page, patch)) {
					if (_sink) {
						_sink->OnPatch(entry->index, page, patch);
					}
					++_counters.patches;
				}
			}
			_patches.erase(_patches.begin(), _patches.begin() + static_cast<std::ptrdiff_t>(done));
		}
		for (const PageEdit& edit : _finals) {
			NoteChanged(edit);
		}
	}

	void PageStore::Tick(std::span<const StoreViewer> viewers, f32 deltaSeconds) {
		if (_tiles.empty()) {
			return;
		}
		_source.Update();
		++_counters.ticks;
		_uploadsThisTick = 0;
		for (StoreRegion& region : _regions) {
			region.holdSeconds -= deltaSeconds;
		}
		std::erase_if(_regions, [](const StoreRegion& region) { return region.holdSeconds <= 0.0f; });
		CollectFinishedReads();
		CollectFinishedRefreshes();
		ComputeWanted(viewers);

		size_t write = 0;
		for (size_t read = 0; read < _entries.size(); ++read) {
			Entry& entry = _entries[read];
			if (entry.wanted || entry.state == PageState::Requested || entry.state == PageState::Failed || entry.refresh != NO_SLOT) {
				_entries[write++] = entry;
			} else {
				Release(entry);
			}
		}
		_entries.resize(write);

		CheckRevisions();
		StartReads();
		CollectFinishedReads();
		CollectFinishedRefreshes();
		Advance(deltaSeconds);
		Upload();
		if (_editable) {
			ApplyEdits();
		}
		CountUp();
	}

	bool PageStore::Finish(std::span<const StoreViewer> viewers, f64 timeoutSeconds) {
		return Settle(viewers, timeoutSeconds, nullptr);
	}

	bool PageStore::LoadRegion(std::span<const StoreViewer> viewers, const StoreRegion& region, f64 timeoutSeconds) {
		auto held = std::find_if(_regions.begin(), _regions.end(), [&region](const StoreRegion& other) {
			return other.x == region.x && other.z == region.z && other.radius == region.radius;
		});
		if (held != _regions.end()) {
			held->holdSeconds = std::max(held->holdSeconds, region.holdSeconds);
		} else {
			_regions.push_back(region);
		}
		return Settle(viewers, timeoutSeconds, &region);
	}

	void PageStore::SettleArrivals(const StoreRegion* region) {
		for (Entry& entry : _entries) {
			if (entry.state == PageState::Resident && (!region || Overlaps(*region, UnpackPageKey(entry.key)))) {
				entry.arrival = 1.0f;
			}
		}
	}

	bool PageStore::Settle(std::span<const StoreViewer> viewers, f64 timeoutSeconds, const StoreRegion* region) {
		const auto start = std::chrono::steady_clock::now();
		const bool timed = timeoutSeconds < std::numeric_limits<f64>::infinity() && JobSystem::GetWorkerCount() > 0;
		for (u32 round = 0; (timed || round < 1000000) && !_stagings.empty(); ++round) {
			const u64 uploads = _counters.uploads;
			Tick(viewers, 0.0f);
			if (region && IsRegionResident(region->x, region->z, region->radius)) {
				SettleArrivals(region);
				return true;
			}
			bool pending = _inFlight > 0 || _counters.uploads != uploads;
			for (const Want& want : _wanted) {
				const Entry* entry = Find(want.key);
				pending = pending || !entry || entry->state == PageState::Requested || entry->state == PageState::Read || entry->refresh != NO_SLOT ||
						  (entry->state == PageState::Resident && entry->needsTextures && !entry->refreshFailed);
			}
			if (!pending) {
				if (region) {
					return false;
				}
				SettleArrivals(nullptr);
				return true;
			}
			if (std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count() >= timeoutSeconds) {
				return false;
			}
			bool busy = false;
			for (Staging* staging : _stagings) {
				if (staging->job.IsValid() && staging->phase.load(std::memory_order_acquire) == PHASE_BUSY) {
					busy = true;
					if (!timed) {
						JobSystem::WaitFor(staging->job);
					}
				}
			}
			if (busy && timed) {
				std::this_thread::yield();
			}
		}
		return false;
	}

} // namespace Shalltear::TerrainImpl
