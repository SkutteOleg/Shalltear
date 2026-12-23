#include "Details/DetailField.h"

#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"

#include "Store/PageStore.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <thread>

namespace Shalltear::TerrainImpl {

	namespace {

		constexpr u8 PHASE_IDLE = 0;
		constexpr u8 PHASE_BUSY = 1;
		constexpr u8 PHASE_DONE = 2;

		u64 PackPage(PageKey key) {
			return (static_cast<u64>(static_cast<u32>(key.x)) << 32) | static_cast<u32>(key.z);
		}

		PageKey UnpackPage(u64 packed) {
			return PageKey{static_cast<i32>(static_cast<u32>(packed >> 32)), static_cast<i32>(static_cast<u32>(packed)), 0};
		}

		f32 PatchDistance(const Vec3& view, PageKey page, u32 patchX, u32 patchZ, f32 spacing) {
			const f32 size = static_cast<f32>(DETAIL_PATCH_CELLS) * spacing;
			const f32 x0 = (static_cast<f32>(page.x) * static_cast<f32>(PAGE_CELLS) + static_cast<f32>(patchX * DETAIL_PATCH_CELLS)) * spacing;
			const f32 z0 = (static_cast<f32>(page.z) * static_cast<f32>(PAGE_CELLS) + static_cast<f32>(patchZ * DETAIL_PATCH_CELLS)) * spacing;
			const f32 dx = std::max({x0 - view.x, 0.0f, view.x - (x0 + size)});
			const f32 dz = std::max({z0 - view.z, 0.0f, view.z - (z0 + size)});
			return std::sqrt(dx * dx + dz * dz);
		}

		bool Overlaps(PageKey page, u32 patchX, u32 patchZ, const PageEdit& edit) {
			const i32 firstX = page.x * static_cast<i32>(PAGE_CELLS) + static_cast<i32>(patchX * DETAIL_PATCH_CELLS);
			const i32 firstZ = page.z * static_cast<i32>(PAGE_CELLS) + static_cast<i32>(patchZ * DETAIL_PATCH_CELLS);
			const i32 last = static_cast<i32>(DETAIL_PATCH_CELLS);
			return edit.firstX <= firstX + last && edit.lastX >= firstX && edit.firstZ <= firstZ + last && edit.lastZ >= firstZ;
		}

		bool PageOverlaps(PageKey page, const PageEdit& edit) {
			const i32 firstX = page.x * static_cast<i32>(PAGE_CELLS);
			const i32 firstZ = page.z * static_cast<i32>(PAGE_CELLS);
			const i32 last = static_cast<i32>(PAGE_CELLS);
			return edit.firstX <= firstX + last && edit.lastX >= firstX && edit.firstZ <= firstZ + last && edit.lastZ >= firstZ;
		}

		u64 RuleKey(const DetailRule& rule) {
			const u32 words[] = {std::bit_cast<u32>(rule.density), std::bit_cast<u32>(rule.minWidth), std::bit_cast<u32>(rule.maxWidth),
								 std::bit_cast<u32>(rule.minHeight), std::bit_cast<u32>(rule.maxHeight), std::bit_cast<u32>(rule.noiseSpread),
								 rule.seed, rule.kind};
			u64 key = 0xCBF29CE484222325ull;
			for (const u32 word : words) {
				key = (key ^ word) * 0x100000001B3ull;
			}
			return key;
		}

		u64 PatchMask(const PageDetailPlane& plane) {
			u64 mask = 0;
			for (u32 patchZ = 0; patchZ < DETAIL_PATCHES_PER_PAGE; ++patchZ) {
				for (u32 patchX = 0; patchX < DETAIL_PATCHES_PER_PAGE; ++patchX) {
					bool found = false;
					for (u32 z = patchZ * DETAIL_PATCH_CELLS; z <= (patchZ + 1) * DETAIL_PATCH_CELLS && !found; ++z) {
						const u8* row = plane.density.data() + static_cast<size_t>(z) * PAGE_SAMPLES + patchX * DETAIL_PATCH_CELLS;
						found = std::any_of(row, row + DETAIL_PATCH_CELLS + 1, [](u8 value) { return value != 0; });
					}
					mask |= found ? u64{1} << (patchZ * DETAIL_PATCHES_PER_PAGE + patchX) : u64{0};
				}
			}
			return mask;
		}

	} // anonymous namespace

	u64 PackDetailPatch(PageKey page, u32 patchX, u32 patchZ, u16 kind) {
		return (static_cast<u64>(static_cast<u32>(page.x) & 0xFFFFFFu) << 40) | (static_cast<u64>(static_cast<u32>(page.z) & 0xFFFFFFu) << 16) |
			   (static_cast<u64>(patchX & 7u) << 13) | (static_cast<u64>(patchZ & 7u) << 10) | (kind & 0x3FFu);
	}

	u64 DetailPageInputs::MaskOf(u16 kind) const {
		for (size_t at = 0; at < planes.size() && at < masks.size(); ++at) {
			if (planes[at].kind == kind) {
				return masks[at];
			}
		}
		return 0;
	}

	const PageDetailPlane* DetailPageInputs::Find(u16 kind) const {
		for (const PageDetailPlane& plane : planes) {
			if (plane.kind == kind) {
				return &plane;
			}
		}
		return nullptr;
	}

	DetailField::DetailField(IPageSource& source, PageStore& store) : _source(source), _store(store) {
		_editSerial = source.GetEditSerial();
	}

	DetailField::~DetailField() {
		for (ReadSlot& slot : _reads) {
			if (slot.job.IsValid()) {
				JobSystem::WaitFor(slot.job);
			}
		}
		for (GenerationSlot& slot : _generations) {
			if (slot.job.IsValid()) {
				JobSystem::WaitFor(slot.job);
			}
		}
		if (RHI::Device* device = RenderSystem::GetDevice(); device && _pool.IsValid()) {
			device->DestroyResource(_pool);
		}
	}

	bool DetailField::HasKind(u16 kind) const {
		for (const auto& [id, patch] : _patches) {
			if (patch.kind == kind && patch.ready && patch.instances > 0) {
				return true;
			}
		}
		return false;
	}

	u32 DetailField::CountChunks(u16 kind) const {
		u32 chunks = 0;
		for (const auto& [id, patch] : _patches) {
			chunks += patch.kind == kind && patch.ready ? static_cast<u32>(patch.chunks.size()) : 0u;
		}
		return chunks;
	}

	std::shared_ptr<const DetailPageInputs> DetailField::MakeInputs(PageKey key, Vector<PageDetailPlane>&& planes) const {
		const PageData* page = _store.FindResident(key);
		if (!page || page->heights.size() != PAGE_SAMPLE_COUNT) {
			return {};
		}
		auto inputs = std::allocate_shared<DetailPageInputs>(std::pmr::polymorphic_allocator<DetailPageInputs>(GetMemoryResource(MemTag::Scene)));
		inputs->key = key;
		inputs->heights.assign(page->heights.begin(), page->heights.end());
		inputs->surface.assign(page->surface.begin(), page->surface.end());
		inputs->planes = std::move(planes);
		inputs->masks.reserve(inputs->planes.size());
		for (const PageDetailPlane& plane : inputs->planes) {
			inputs->masks.push_back(plane.density.size() == PAGE_SAMPLE_COUNT ? PatchMask(plane) : 0);
		}
		return inputs;
	}

	bool DetailField::EnsurePool(RHI::Device* device, u32 budget) {
		const u32 capacity = std::min<u32>((budget + DETAIL_CHUNK - 1) / DETAIL_CHUNK, 1u << DETAIL_ENTRY_CHUNK_BITS);
		if (capacity != _capacity) {
			Clear();
			if (_pool.IsValid() && _poolDevice) {
				_poolDevice->DestroyResource(_pool);
			}
			_pool = {};
			_poolDevice = nullptr;
			_capacity = capacity;
			_free.clear();
			_free.reserve(capacity);
			for (u32 chunk = capacity; chunk-- > 0;) {
				_free.push_back(chunk);
			}
		}
		if (device && !_pool.IsValid() && capacity > 0) {
			RHI::BufferDesc desc;
			desc.size = static_cast<u64>(capacity) * DETAIL_CHUNK * sizeof(GPUDetailInstance);
			desc.usage = RHI::BufferUsage::Storage | RHI::BufferUsage::DeviceAddress | RHI::BufferUsage::TransferDst;
			desc.debugName = "TerrainDetails";
			_pool = device->CreateBufferResource(desc);
			_poolDevice = _pool.IsValid() ? device : nullptr;
			for (auto& [id, patch] : _patches) {
				patch.stale = patch.stale || patch.ready;
			}
		}
		return capacity > 0;
	}

	void DetailField::Release(DetailPatch& patch) {
		for (const u32 chunk : patch.chunks) {
			_free.push_back(chunk);
		}
		patch.chunks.clear();
		patch.firsts.clear();
		patch.instances = 0;
	}

	void DetailField::Clear() {
		for (auto& [id, patch] : _patches) {
			Release(patch);
			patch.ready = false;
			patch.stale = false;
			patch.rejected = false;
		}
	}

	void DetailField::RestoreDevice() {
		for (auto& [id, patch] : _patches) {
			patch.stale = patch.stale || patch.ready;
		}
	}

	bool DetailField::Commit(DetailPatch& patch, std::span<const GPUDetailInstance> instances, RHI::Device* device) {
		const u32 needed = static_cast<u32>(instances.size() / DETAIL_CHUNK);
		Release(patch);
		patch.needed = needed;
		if (needed == 0) {
			patch.ready = true;
			patch.rejected = false;
			return true;
		}
		size_t room = _free.size();
		for (const auto& [id, other] : _patches) {
			room += other.distance > patch.distance ? other.chunks.size() : 0;
		}
		while (room >= needed && _free.size() < needed) {
			DetailPatch* farthest = nullptr;
			for (auto& [id, other] : _patches) {
				if (!other.chunks.empty() && (!farthest || other.distance > farthest->distance)) {
					farthest = &other;
				}
			}
			Release(*farthest);
			farthest->ready = false;
			farthest->rejected = !farthest->stale;
			++_counters.dropped;
		}
		if (_free.size() < needed) {
			patch.ready = false;
			patch.rejected = true;
			++_counters.rejected;
			return false;
		}
		patch.chunks.reserve(needed);
		patch.firsts.reserve(needed);
		for (u32 at = 0; at < needed; ++at) {
			patch.chunks.push_back(_free.back());
			_free.pop_back();
			patch.firsts.push_back(instances[static_cast<size_t>(at) * DETAIL_CHUNK].threshold);
		}
		patch.instances = CountDetailInstances(instances);
		patch.ready = true;
		patch.rejected = false;
		if (device && _pool.IsValid()) {
			for (u32 at = 0; at < needed; ++at) {
				device->UploadBuffer(_pool,
									 {reinterpret_cast<const u8*>(instances.data() + static_cast<size_t>(at) * DETAIL_CHUNK), DETAIL_CHUNK * sizeof(GPUDetailInstance)},
									 static_cast<u64>(patch.chunks[at]) * DETAIL_CHUNK * sizeof(GPUDetailInstance));
			}
			++_counters.uploads;
		}
		return true;
	}

	void DetailField::GenerateNow(DetailPatch& patch, std::span<const DetailRule> rules, RHI::Device* device) {
		const auto found = _pages.find(PackPage(patch.page));
		if (found == _pages.end() || !found->second.inputs || patch.kind >= rules.size()) {
			patch.stale = true;
			return;
		}
		const DetailPageInputs& inputs = *found->second.inputs;
		const PageDetailPlane* plane = inputs.Find(patch.kind);
		if (!plane) {
			Release(patch);
			patch.ready = true;
			patch.stale = false;
			return;
		}
		const DetailInputs view{inputs.key, inputs.heights, inputs.surface, plane->density};
		GenerateDetailPatch(view, _source.GetGrid(), patch.patchX, patch.patchZ, rules[patch.kind], _scratch);
		patch.lowY = std::numeric_limits<f32>::max();
		patch.highY = std::numeric_limits<f32>::lowest();
		for (const GPUDetailInstance& instance : _scratch) {
			if ((instance.flags & DETAIL_FLAG_EMPTY) == 0) {
				patch.lowY = std::min(patch.lowY, instance.y);
				patch.highY = std::max(patch.highY, instance.y);
			}
		}
		patch.highY += rules[patch.kind].maxHeight;
		patch.stale = false;
		++_counters.generations;
		Commit(patch, _scratch, device);
	}

	void DetailField::NoteRules(std::span<const DetailRule> rules) {
		if (_ruleKeys.size() != rules.size()) {
			_ruleKeys.resize(rules.size(), 0);
		}
		for (u16 kind = 0; kind < rules.size(); ++kind) {
			const u64 key = RuleKey(rules[kind]);
			if (key == _ruleKeys[kind]) {
				continue;
			}
			_ruleKeys[kind] = key;
			for (auto& [id, patch] : _patches) {
				if (patch.kind == kind) {
					patch.stale = patch.stale || patch.ready || patch.busy;
					patch.rejected = false;
				}
			}
		}
	}

	void DetailField::ApplyEdits(std::span<const DetailRule> rules, RHI::Device* device) {
		const u64 serial = _source.GetEditSerial();
		if (serial == _editSerial) {
			return;
		}
		const bool kept = _source.ListEdits(_editSerial, _edits);
		_editSerial = serial;
		_freshEdits = kept && !_edits.empty();
		for (auto& [packed, page] : _pages) {
			const PageKey key = UnpackPage(packed);
			bool touched = !kept;
			for (const PageEdit& edit : _edits) {
				touched = touched || (kept && PageOverlaps(key, edit));
			}
			if (!touched || page.reading) {
				page.stale = page.stale || touched;
				continue;
			}
			Vector<PageDetailPlane> planes{GetMemoryResource(MemTag::Scene)};
			if (!_source.ReadDetails(key, planes)) {
				page.stale = true;
				continue;
			}
			std::shared_ptr<const DetailPageInputs> inputs = MakeInputs(key, std::move(planes));
			if (!inputs) {
				page.stale = true;
				continue;
			}
			page.inputs = std::move(inputs);
			page.stale = false;
			page.serial = serial;
			for (auto& [id, patch] : _patches) {
				if (patch.page.x != key.x || patch.page.z != key.z) {
					continue;
				}
				bool under = !kept;
				for (const PageEdit& edit : _edits) {
					under = under || (kept && Overlaps(key, patch.patchX, patch.patchZ, edit));
				}
				if (!under) {
					continue;
				}
				if (patch.busy) {
					patch.stale = true;
				} else {
					GenerateNow(patch, rules, device);
				}
			}
		}
	}

	void DetailField::Want(std::span<const Vec3> views, std::span<const DetailRule> rules, const DetailSettings& settings) {
		const TerrainGrid& grid = _source.GetGrid();
		const f32 patchSize = static_cast<f32>(DETAIL_PATCH_CELLS) * grid.spacing;
		const f32 wantReach = settings.distance + patchSize;
		const f32 keepReach = settings.distance + 2.0f * patchSize;
		const f32 pageSize = static_cast<f32>(PAGE_CELLS) * grid.spacing;
		for (const Vec3& view : views) {
			const i32 firstX = static_cast<i32>(std::floor((view.x - keepReach) / pageSize));
			const i32 lastX = static_cast<i32>(std::floor((view.x + keepReach) / pageSize));
			const i32 firstZ = static_cast<i32>(std::floor((view.z - keepReach) / pageSize));
			const i32 lastZ = static_cast<i32>(std::floor((view.z + keepReach) / pageSize));
			for (i32 pageZ = firstZ; pageZ <= lastZ; ++pageZ) {
				for (i32 pageX = firstX; pageX <= lastX; ++pageX) {
					const PageKey key{pageX, pageZ, 0};
					if (!_store.Exists(key)) {
						continue;
					}
					PageState& page = _pages[PackPage(key)];
					page.wanted = _frame;
					if (!page.inputs) {
						continue;
					}
					for (u16 kind = 0; kind < rules.size(); ++kind) {
						if (!(rules[kind].density > 0.0f)) {
							continue;
						}
						const u64 mask = page.inputs->MaskOf(kind);
						if (mask == 0) {
							continue;
						}
						for (u32 patchZ = 0; patchZ < DETAIL_PATCHES_PER_PAGE; ++patchZ) {
							for (u32 patchX = 0; patchX < DETAIL_PATCHES_PER_PAGE; ++patchX) {
								if ((mask & (u64{1} << (patchZ * DETAIL_PATCHES_PER_PAGE + patchX))) == 0) {
									continue;
								}
								const f32 distance = PatchDistance(view, key, patchX, patchZ, grid.spacing);
								if (distance > keepReach) {
									continue;
								}
								const u64 id = PackDetailPatch(key, patchX, patchZ, kind);
								auto found = _patches.find(id);
								if (found == _patches.end()) {
									if (distance > wantReach) {
										continue;
									}
									DetailPatch made;
									made.page = key;
									made.patchX = static_cast<u8>(patchX);
									made.patchZ = static_cast<u8>(patchZ);
									made.kind = kind;
									made.distance = distance;
									found = _patches.emplace(id, std::move(made)).first;
								} else if (found->second.wanted != _frame) {
									found->second.distance = distance;
								} else {
									found->second.distance = std::min(found->second.distance, distance);
								}
								found->second.wanted = _frame;
							}
						}
					}
				}
			}
		}
	}

	void DetailField::GenerateUnderEdits(std::span<const DetailRule> rules, RHI::Device* device) {
		if (!_freshEdits) {
			return;
		}
		_freshEdits = false;
		for (auto& [id, patch] : _patches) {
			if (patch.ready || patch.busy || patch.wanted != _frame) {
				continue;
			}
			for (const PageEdit& edit : _edits) {
				if (Overlaps(patch.page, patch.patchX, patch.patchZ, edit)) {
					GenerateNow(patch, rules, device);
					break;
				}
			}
		}
	}

	void DetailField::Drop(std::span<const DetailRule> rules) {
		for (auto at = _patches.begin(); at != _patches.end();) {
			DetailPatch& patch = at->second;
			const bool kindGone = patch.kind >= rules.size() || !(rules[patch.kind].density > 0.0f);
			if (!patch.busy && (patch.wanted != _frame || kindGone)) {
				Release(patch);
				at = _patches.erase(at);
			} else {
				++at;
			}
		}
		for (auto at = _pages.begin(); at != _pages.end();) {
			if (!at->second.reading && at->second.wanted != _frame) {
				at = _pages.erase(at);
			} else {
				++at;
			}
		}
	}

	void DetailField::StartReads() {
		for (auto& [packed, page] : _pages) {
			if (page.reading || (page.inputs && !page.stale) || page.wanted != _frame) {
				continue;
			}
			const PageKey key = UnpackPage(packed);
			if (!_store.FindResident(key)) {
				continue;
			}
			ReadSlot* slot = nullptr;
			for (ReadSlot& candidate : _reads) {
				slot = !slot && candidate.phase.load(std::memory_order_acquire) == PHASE_IDLE ? &candidate : slot;
			}
			if (!slot) {
				return;
			}
			page.reading = true;
			slot->key = key;
			slot->serial = _editSerial;
			slot->ok = false;
			slot->phase.store(PHASE_BUSY, std::memory_order_relaxed);
			IPageSource* source = &_source;
			ReadSlot* target = slot;
			if (JobSystem::GetWorkerCount() == 0) {
				target->ok = source->ReadDetails(target->key, target->planes);
				target->phase.store(PHASE_DONE, std::memory_order_release);
				continue;
			}
			slot->job = JobSystem::Submit(
				[source, target]() {
					target->ok = source->ReadDetails(target->key, target->planes);
					target->phase.store(PHASE_DONE, std::memory_order_release);
				},
				JobType::LongRunning);
		}
	}

	void DetailField::FinishReads() {
		for (ReadSlot& slot : _reads) {
			if (slot.phase.load(std::memory_order_acquire) != PHASE_DONE) {
				continue;
			}
			slot.job = JobHandle{};
			const auto found = _pages.find(PackPage(slot.key));
			if (found != _pages.end()) {
				PageState& page = found->second;
				page.reading = false;
				if (!slot.ok) {
					SLT_LOG_WARN("Terrain", "details of page ({}, {}) couldn't be read (retried when its tile changes)", slot.key.x, slot.key.z);
					slot.planes.clear();
				}
				std::shared_ptr<const DetailPageInputs> inputs =
					slot.ok || !page.inputs ? MakeInputs(slot.key, std::move(slot.planes)) : page.inputs;
				if (inputs && slot.serial == _editSerial) {
					page.inputs = std::move(inputs);
					page.stale = false;
					page.serial = slot.serial;
					++_counters.reads;
					for (auto& [id, patch] : _patches) {
						if (patch.page.x == slot.key.x && patch.page.z == slot.key.z) {
							patch.stale = patch.stale || patch.ready;
							patch.rejected = false;
						}
					}
				}
			}
			slot.planes.clear();
			slot.phase.store(PHASE_IDLE, std::memory_order_relaxed);
		}
	}

	void DetailField::ListHeldRoom() {
		_heldRoom.clear();
		for (const auto& [id, patch] : _patches) {
			if (!patch.chunks.empty()) {
				_heldRoom.push_back((u64{std::bit_cast<u32>(patch.distance)} << 32) | patch.chunks.size());
			}
		}
		std::sort(_heldRoom.begin(), _heldRoom.end());
		u64 room = _free.size();
		for (auto held = _heldRoom.rbegin(); held != _heldRoom.rend(); ++held) {
			room += *held & 0xFFFFFFFFu;
			*held = (*held & ~u64{0xFFFFFFFFu}) | room;
		}
	}

	u32 DetailField::RoomAt(f32 distance) const {
		const auto farther = std::upper_bound(_heldRoom.begin(), _heldRoom.end(), (u64{std::bit_cast<u32>(distance)} << 32) | 0xFFFFFFFFu);
		return static_cast<u32>(farther == _heldRoom.end() ? _free.size() : *farther);
	}

	void DetailField::StartGenerations(std::span<const DetailRule> rules) {
		if (std::any_of(_patches.begin(), _patches.end(), [](const auto& entry) { return entry.second.rejected; })) {
			ListHeldRoom();
		}
		_order.clear();
		for (const auto& [id, patch] : _patches) {
			const bool waiting = !patch.ready || patch.stale;
			const bool roomy = !patch.rejected || RoomAt(patch.distance) >= patch.needed;
			const auto page = _pages.find(PackPage(patch.page));
			if (waiting && roomy && !patch.busy && patch.wanted == _frame && page != _pages.end() && page->second.inputs) {
				_order.push_back(id);
			}
		}
		std::sort(_order.begin(), _order.end(), [this](u64 a, u64 b) { return _patches.at(a).distance < _patches.at(b).distance; });
		size_t next = 0;
		for (GenerationSlot& slot : _generations) {
			if (next >= _order.size()) {
				return;
			}
			if (slot.phase.load(std::memory_order_acquire) != PHASE_IDLE) {
				continue;
			}
			const u64 id = _order[next++];
			DetailPatch& patch = _patches.at(id);
			slot.inputs = _pages.at(PackPage(patch.page)).inputs;
			slot.rule = rules[patch.kind];
			slot.grid = _source.GetGrid();
			slot.patch = id;
			slot.patchX = patch.patchX;
			slot.patchZ = patch.patchZ;
			patch.busy = true;
			patch.stale = false;
			slot.phase.store(PHASE_BUSY, std::memory_order_relaxed);
			GenerationSlot* target = &slot;
			const u16 kind = patch.kind;
			auto run = [target, kind]() {
				const PageDetailPlane* plane = target->inputs->Find(kind);
				if (plane) {
					const DetailInputs view{target->inputs->key, target->inputs->heights, target->inputs->surface, plane->density};
					GenerateDetailPatch(view, target->grid, target->patchX, target->patchZ, target->rule, target->instances);
				} else {
					target->instances.clear();
				}
				target->phase.store(PHASE_DONE, std::memory_order_release);
			};
			if (JobSystem::GetWorkerCount() == 0) {
				run();
				continue;
			}
			slot.job = JobSystem::Submit(std::move(run), JobType::LongRunning);
		}
	}

	void DetailField::FinishGenerations(RHI::Device* device) {
		for (GenerationSlot& slot : _generations) {
			if (slot.phase.load(std::memory_order_acquire) != PHASE_DONE) {
				continue;
			}
			slot.job = JobHandle{};
			const auto found = _patches.find(slot.patch);
			if (found != _patches.end()) {
				DetailPatch& patch = found->second;
				patch.busy = false;
				patch.lowY = std::numeric_limits<f32>::max();
				patch.highY = std::numeric_limits<f32>::lowest();
				for (const GPUDetailInstance& instance : slot.instances) {
					if ((instance.flags & DETAIL_FLAG_EMPTY) == 0) {
						patch.lowY = std::min(patch.lowY, instance.y);
						patch.highY = std::max(patch.highY, instance.y);
					}
				}
				patch.highY += slot.rule.maxHeight;
				++_counters.generations;
				if (!patch.stale) {
					Commit(patch, slot.instances, device);
				}
			}
			slot.inputs.reset();
			slot.phase.store(PHASE_IDLE, std::memory_order_relaxed);
		}
	}

	void DetailField::Tick(std::span<const Vec3> views, std::span<const DetailRule> rules, const DetailSettings& settings, RHI::Device* device) {
		++_frame;
		_settings = settings;
		EnsurePool(rules.empty() ? nullptr : device, settings.budget);
		FinishReads();
		FinishGenerations(device);
		NoteRules(rules);
		ApplyEdits(rules, device);
		if (settings.draw) {
			Want(views, rules, settings);
			GenerateUnderEdits(rules, device);
		}
		_freshEdits = false;
		Drop(rules);
		if (settings.draw) {
			StartReads();
			StartGenerations(rules);
		}
		_counters.pages = static_cast<u32>(_pages.size());
		_counters.patches = 0;
		_counters.instances = 0;
		for (const auto& [id, patch] : _patches) {
			_counters.patches += patch.ready && patch.instances > 0 ? 1u : 0u;
			_counters.instances += patch.instances;
		}
		_counters.chunks = _capacity - static_cast<u32>(_free.size());
	}

	bool DetailField::Finish(std::span<const Vec3> views, std::span<const DetailRule> rules, const DetailSettings& settings, RHI::Device* device,
							 f64 timeoutSeconds) {
		const auto start = std::chrono::steady_clock::now();
		for (;;) {
			Tick(views, rules, settings, device);
			bool idle = true;
			for (const ReadSlot& slot : _reads) {
				idle = idle && slot.phase.load(std::memory_order_acquire) == PHASE_IDLE;
			}
			for (const GenerationSlot& slot : _generations) {
				idle = idle && slot.phase.load(std::memory_order_acquire) == PHASE_IDLE;
			}
			for (const auto& [packed, page] : _pages) {
				idle = idle && !page.reading && (page.inputs || !_store.FindResident(UnpackPage(packed)));
			}
			for (const auto& [id, patch] : _patches) {
				idle = idle && !patch.busy && (patch.ready || patch.rejected) && !patch.stale;
			}
			if (idle) {
				return true;
			}
			if (std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count() > timeoutSeconds) {
				return false;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}

} // namespace Shalltear::TerrainImpl
