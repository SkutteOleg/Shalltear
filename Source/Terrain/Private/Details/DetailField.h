#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/RHITypes.h"
#include "Shalltear/Core/Jobs/Job.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Details/DetailFormat.h"
#include "Details/DetailGeneration.h"
#include "Pages/PageSource.h"

#include <atomic>
#include <memory>
#include <span>

namespace Shalltear::RHI {
	class Device;
} // namespace Shalltear::RHI

namespace Shalltear::TerrainImpl {

	class PageStore;

	inline constexpr u32 DETAIL_READS_IN_FLIGHT = 4;
	inline constexpr u32 DETAIL_GENERATIONS_IN_FLIGHT = 8;
	inline constexpr u32 DEFAULT_DETAIL_BUDGET = 400000;

	struct DetailSettings {
		// terrain-local meters, LOD bias applied
		f32 distance = 80.0f;
		u32 budget = DEFAULT_DETAIL_BUDGET;
		bool draw = true;
	};

	struct DetailCounters {
		u32 pages = 0;
		u32 patches = 0;
		u32 instances = 0;
		u32 chunks = 0;
		u64 reads = 0;
		u64 generations = 0;
		u64 dropped = 0;
		u64 rejected = 0;
		u64 uploads = 0;
	};

	struct DetailPageInputs {
		PageKey key;
		Vector<u16> heights{GetMemoryResource(MemTag::Scene)};
		Vector<u8> surface{GetMemoryResource(MemTag::Scene)};
		Vector<PageDetailPlane> planes{GetMemoryResource(MemTag::Scene)};
		// per plane, bit z * 8 + x set for a patch with density
		Vector<u64> masks{GetMemoryResource(MemTag::Scene)};

		const PageDetailPlane* Find(u16 kind) const;
		u64 MaskOf(u16 kind) const;
	};

	struct DetailPatch {
		PageKey page;
		u8 patchX = 0;
		u8 patchZ = 0;
		u16 kind = 0;
		// pool chunks in threshold order, then each chunk's 1st threshold
		Vector<u32> chunks{GetMemoryResource(MemTag::Scene)};
		Vector<u8> firsts{GetMemoryResource(MemTag::Scene)};
		u32 instances = 0;
		f32 lowY = 0.0f;
		f32 highY = 0.0f;
		f32 distance = 0.0f;
		u32 wanted = 0;
		u32 needed = 0;
		bool ready = false;
		bool busy = false;
		bool stale = false;
		bool rejected = false;
	};

	class DetailField {
	public:
		DetailField(IPageSource& source, PageStore& store);
		~DetailField();

		DetailField(const DetailField&) = delete;
		DetailField& operator=(const DetailField&) = delete;

		// views terrain-local, rules indexed by kind (density 0 for a free place)
		void Tick(std::span<const Vec3> views, std::span<const DetailRule> rules, const DetailSettings& settings, RHI::Device* device);
		// false at timeout
		bool Finish(std::span<const Vec3> views, std::span<const DetailRule> rules, const DetailSettings& settings, RHI::Device* device,
					f64 timeoutSeconds);

		RHI::BufferHandle GetPool() const { return _pool; }
		const DetailCounters& GetCounters() const { return _counters; }
		const HashMap<u64, DetailPatch>& GetPatches() const { return _patches; }
		u32 GetChunkCapacity() const { return _capacity; }
		bool HasKind(u16 kind) const;
		u32 CountChunks(u16 kind) const;

		void RestoreDevice();
		void Clear();
	private:
		struct ReadSlot {
			std::atomic<u8> phase{0};
			JobHandle job;
			PageKey key;
			Vector<PageDetailPlane> planes{GetMemoryResource(MemTag::Scene)};
			u64 serial = 0;
			bool ok = false;
		};

		struct GenerationSlot {
			std::atomic<u8> phase{0};
			JobHandle job;
			std::shared_ptr<const DetailPageInputs> inputs;
			DetailRule rule;
			TerrainGrid grid;
			u64 patch = 0;
			u8 patchX = 0;
			u8 patchZ = 0;
			Vector<GPUDetailInstance> instances{GetMemoryResource(MemTag::Scene)};
		};

		struct PageState {
			std::shared_ptr<const DetailPageInputs> inputs;
			u64 serial = 0;
			u32 wanted = 0;
			bool reading = false;
			bool stale = false;
		};

		void NoteRules(std::span<const DetailRule> rules);
		void ApplyEdits(std::span<const DetailRule> rules, RHI::Device* device);
		void Want(std::span<const Vec3> views, std::span<const DetailRule> rules, const DetailSettings& settings);
		void GenerateUnderEdits(std::span<const DetailRule> rules, RHI::Device* device);
		void StartReads();
		void FinishReads();
		void ListHeldRoom();
		u32 RoomAt(f32 distance) const;
		void StartGenerations(std::span<const DetailRule> rules);
		void FinishGenerations(RHI::Device* device);
		bool Commit(DetailPatch& patch, std::span<const GPUDetailInstance> instances, RHI::Device* device);
		void Release(DetailPatch& patch);
		void Drop(std::span<const DetailRule> rules);
		bool EnsurePool(RHI::Device* device, u32 budget);
		std::shared_ptr<const DetailPageInputs> MakeInputs(PageKey key, Vector<PageDetailPlane>&& planes) const;
		void GenerateNow(DetailPatch& patch, std::span<const DetailRule> rules, RHI::Device* device);

		IPageSource& _source;
		PageStore& _store;
		HashMap<u64, PageState> _pages{GetMemoryResource(MemTag::Scene)};
		HashMap<u64, DetailPatch> _patches{GetMemoryResource(MemTag::Scene)};
		ReadSlot _reads[DETAIL_READS_IN_FLIGHT];
		GenerationSlot _generations[DETAIL_GENERATIONS_IN_FLIGHT];
		Vector<u32> _free{GetMemoryResource(MemTag::Scene)};
		Vector<PageEdit> _edits{GetMemoryResource(MemTag::Scene)};
		Vector<u64> _order{GetMemoryResource(MemTag::Scene)};
		// distance bits << 32 | chunks free after evicting this patch + farther ones
		Vector<u64> _heldRoom{GetMemoryResource(MemTag::Scene)};
		Vector<GPUDetailInstance> _scratch{GetMemoryResource(MemTag::Scene)};
		Vector<u64> _ruleKeys{GetMemoryResource(MemTag::Scene)};
		RHI::BufferHandle _pool;
		RHI::Device* _poolDevice = nullptr;
		u32 _capacity = 0;
		u32 _frame = 0;
		u64 _editSerial = 0;
		bool _freshEdits = false;
		DetailSettings _settings;
		DetailCounters _counters;
	};

	u64 PackDetailPatch(PageKey page, u32 patchX, u32 patchZ, u16 kind);

} // namespace Shalltear::TerrainImpl
