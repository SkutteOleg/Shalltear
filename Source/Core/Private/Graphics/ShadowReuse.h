#pragma once

#include "Graphics/ShadowAtlas.h"
#include "Graphics/ShadowCascades.h"
#include "Graphics/ShadowCasterCulling.h"
#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Math/Matrix.h"
#include "Shalltear/Core/Types.h"

#include <span>
#include <type_traits>

namespace Shalltear::GraphicsInternal {

	class KeyMixer {
	public:
		void Add(u64 value) {
			_hash = (_hash ^ value) * 0x9FB21C651E98DF25ull;
			_hash ^= _hash >> 32;
		}

		void AddBytes(std::span<const u8> bytes);

		template <typename T>
			requires std::is_trivially_copyable_v<T>
		void AddValue(const T& value) {
			AddBytes({reinterpret_cast<const u8*>(&value), sizeof(T)});
		}

		u64 Get() const { return _hash | 1ull; }
	private:
		u64 _hash = 0xCBF29CE484222325ull;
	};

	// bits below = 1 per cascade
	inline constexpr u8 LAMP_MAPS = 1u << MAX_SHADOW_CASCADES;
	inline constexpr u8 ALL_MAPS = LAMP_MAPS * 2 - 1;

	struct TrackedCaster {
		u64 id = 0;
		u64 key = 0;
		AABB bounds;
		u32 layers = 0;
		u8 maps = ALL_MAPS;
		// may be drawn outside bounds
		bool looseBounds = false;
	};

	struct CasterChange {
		AABB bounds;
		u8 maps = ALL_MAPS;
		bool looseBounds = false;
	};

	enum class CasterList : u8 {
		Meshes = 0,
		Skinned,
		Batches,
		Procedural,
		Count
	};

	class SHALLTEAR_CORE_API CasterTracker {
	public:
		void Begin(CasterList list, u32 count) { _after[static_cast<u32>(list)].casters.assign(count, TrackedCaster{}); }
		// 1 thread per slot until End
		TrackedCaster& Slot(CasterList list, u32 slot) { return _after[static_cast<u32>(list)].casters[slot]; }
		const TrackedCaster* Last(CasterList list, u32 slot) const {
			const Vector<TrackedCaster>& slots = _before[static_cast<u32>(list)].casters;
			return slot < slots.size() ? &slots[slot] : nullptr;
		}
		void End();

		bool Compares() const { return _tracked > 1; }
		// too many changes cost more than new maps
		bool Crowded() const;
		std::span<const CasterChange> Changes() const { return {_changes.data(), _changes.size()}; }
	private:
		void Compare(Vector<TrackedCaster>& before, Vector<TrackedCaster>& after);
		void Changed(const TrackedCaster& caster);

		struct Slots {
			Vector<TrackedCaster> casters{GetMemoryResource(MemTag::Graphics)};
		};
		Slots _before[static_cast<u32>(CasterList::Count)];
		Slots _after[static_cast<u32>(CasterList::Count)];
		HashMap<u64, u32> _moved{GetMemoryResource(MemTag::Graphics)};
		Vector<u32> _movedSlots{GetMemoryResource(MemTag::Graphics)};
		Vector<CasterChange> _changes{GetMemoryResource(MemTag::Graphics)};
		u32 _tracked = 0;
	};

	// maps drawn whole in vain should wait longer each time
	struct ReuseBackoff {
		u32 uses = 0;
		u32 rest = 0;
		u32 wait = 0;

		SHALLTEAR_CORE_API void Used();
		bool Worthwhile() const;
		void Rest();
	};

	struct ShadowTile : ReuseBackoff {
		RectI rect;
		u64 owner = 0;
		u64 light = 0;
		u32 face = 0;
		u64 frame = 0;
		u64 key = 0;
		// texels match owner's casters as last tracked
		bool current = false;
		bool touched = false;
		bool requested = false;
		// in texels of tile (not atlas), only for current tiles
		RectI repair;
		Sphere reach;
		Mat4 viewProjection;
	};

	struct ShadowTileRequest {
		u64 light = 0;
		u32 face = 0;
		u32 size = 0;
		RectI rect;
	};

	SHALLTEAR_CORE_API CullVolume MapCasters(const Mat4& viewProjection, const RectI& rect, u32 resolution);

	class SHALLTEAR_CORE_API ShadowTiles {
	public:
		// requests must fit in an empty atlas
		bool Place(ShadowAtlasAllocator& allocator, u32 atlasSize, u64 owner, u64 frame, std::span<ShadowTileRequest> requests);

		// valid until next Place/Clear
		ShadowTile* Find(u64 owner, u64 light, u32 face);

		void AddReaches(u64 owner, Vector<Sphere>& out) const;

		void Invalidate(u64 owner, std::span<const CasterChange> changes);
		void InvalidateAll(u64 owner);

		bool AnyCurrent() const;
		void Clear() { _tiles.clear(); }

		std::span<const ShadowTile> Tiles() const { return {_tiles.data(), _tiles.size()}; }
	private:
		enum class Claims : u8 {
			AllTiles = 0,
			RecentTiles,
			OwnTiles,
			Nothing,
			Count
		};

		bool TryPlace(ShadowAtlasAllocator& allocator, u32 atlasSize, u64 owner, u64 frame, std::span<ShadowTileRequest> requests, Claims claims);

		Vector<ShadowTile> _tiles{GetMemoryResource(MemTag::Graphics)};
		Vector<CasterChange> _near{GetMemoryResource(MemTag::Graphics)};
	};

	// rects in meters along right/up (not texels)
	class SHALLTEAR_CORE_API SunChanges {
	public:
		static constexpr u32 MAX_RECTS = 8;

		SunChanges() = default;
		SunChanges(const Vec3& right, const Vec3& up) : _right(right), _up(up) {}

		void Add(const AABB& bounds);

		u32 Count() const { return _count; }

		RectI InMap(u32 index, const CascadeView& map, u32 resolution, u32 padTexels) const;

		bool Covers(const CascadeView& map, u32 resolution, u32 padTexels, f32 share) const;

		CullVolume Casters(u32 index, f32 pad) const;
	private:
		struct Span {
			Vec2 low;
			Vec2 high;
		};

		Vec3 _right;
		Vec3 _up;
		Span _rects[MAX_RECTS];
		u32 _count = 0;
		bool _unbounded = false;
	};

	enum class CascadeStep : u8 {
		Keep = 0,
		// casters of this view only
		Cut,
		Whole
	};

	struct KeptCascade : ReuseBackoff {
		CascadeView view;
		CullVolume casters;
		u64 settings = 0;
		u64 cut = 0;
		// texels match casters as last tracked
		bool current = false;
		bool calm = false;

		struct Wanted {
			u64 settings = 0;
			u64 cut = 0;
			// texels receivers may move by in last map/a new one
			f32 room = -1.0f;
			f32 newRoom = -1.0f;
			bool mayDrawWhole = false;
		};
		SHALLTEAR_CORE_API CascadeStep Next(const Wanted& wanted);

		SHALLTEAR_CORE_API void Compared(bool calmNow);

		SHALLTEAR_CORE_API void Drawn(const CascadeView& drawnView, const CullVolume& drawnCasters, const Wanted& wanted, CascadeStep step);

		SHALLTEAR_CORE_API void Recut(const CullVolume& drawnCasters, const Wanted& wanted);

		SHALLTEAR_CORE_API void Forget();
	};

	SHALLTEAR_CORE_API bool SharesGrid(const CascadeView& a, const CascadeView& b);

	SHALLTEAR_CORE_API Vec3 SteadySunDirection(const Vec3& last, const Vec3& direction, u32 tileResolution);

	// for tests
	SHALLTEAR_CORE_API void SetShadowMapReuse(bool enabled);
	bool ReusesShadowMaps();

} // namespace Shalltear::GraphicsInternal
