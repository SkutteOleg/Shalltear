#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/InstancedMeshRenderer.h"
#include "Shalltear/Core/Graphics/LODGroup.h"
#include "Shalltear/Core/Graphics/MaterialAsset.h"
#include "Shalltear/Core/Graphics/MeshAsset.h"
#include "Shalltear/Core/Graphics/ShadowCasting.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Jobs/Job.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Math/Matrix.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Types.h"

#include "Pages/PageSource.h"

#include <atomic>
#include <span>

namespace Shalltear {
	struct TerrainTree;
	struct TerrainTreeKind;
} // namespace Shalltear

namespace Shalltear::TerrainImpl {

	inline constexpr u32 TREE_READS_IN_FLIGHT = 4;
	inline constexpr u32 MAX_TREES_PER_PAGE = 65535;
	inline constexpr u32 MAX_TREE_KINDS = 1024;
	// shrink band of a cell's trees, as a share of Tree Distance
	inline constexpr f32 TREE_FADE_SHARE = 0.1f;
	// LOD metric of a 60 degree view with no bias
	inline constexpr f32 DEFAULT_TREE_LOD_SCALE = 0.866f;

	struct TreeView {
		// terrain-local
		Vec3 origin{};
		// |projection(1, 1)| * 0.5 * LOD bias (LOD group's metric)
		f32 lodScale = DEFAULT_TREE_LOD_SCALE;
		bool perspective = true;
	};

	struct TreeSettings {
		// terrain-local meters, LOD bias applied
		f32 distance = 1000.0f;
		bool draw = true;
		bool everywhere = false;
		std::span<const PageKey> collisionPages;
	};

	struct TreeCounters {
		u32 cells = 0;
		u32 trees = 0;
		u32 batches = 0;
		u32 drawnBatches = 0;
		u64 reads = 0;
	};

	struct TreePart {
		Handle<MeshAsset> mesh;
		Vector<Handle<MaterialAsset>> materials{GetMemoryResource(MemTag::Scene)};
		// prefab root's space
		Mat4 local = Mat4::Identity();
		ShadowCasting castShadows = ShadowCasting::On;
		bool receiveShadows = true;
		u32 renderingLayerMask = 1;
		// LOD levels drawing part, all levels when kind has no group
		u64 levels = ~0ull;
	};

	struct TreePrototype {
		Guid prefab;
		Handle<SceneObject> root;
		Vector<TreePart> parts{GetMemoryResource(MemTag::Scene)};
		Handle<LODGroup> group;
		// largest extent of parts' bounds, prefab root's space
		f32 size = 0.0f;
	};

	struct TreeCell {
		PageKey key;
		Vector<PageTree> trees{GetMemoryResource(MemTag::Scene)};
		Vector<u8> hidden{GetMemoryResource(MemTag::Scene)};
		// per batch, kind << 16 | part
		Vector<u32> slots{GetMemoryResource(MemTag::Scene)};
		Vector<InstanceBatch*> batches{GetMemoryResource(MemTag::Scene)};
		// terrain-local x/z of trees' bases
		Vec2 low{};
		Vec2 high{};
		f32 tallest = 1.0f;
		f32 lowY = 0.0f;
		f32 highY = 0.0f;
		f32 fade = -1.0f;
		Vector<LODFadeState> lodStates{GetMemoryResource(MemTag::Scene)};
		u32 wanted = 0;
		bool reading = false;
		bool stale = false;
		bool ready = false;
		bool built = false;
	};

	class TreeField {
	public:
		explicit TreeField(IPageSource& source);
		~TreeField();

		TreeField(const TreeField&) = delete;
		TreeField& operator=(const TreeField&) = delete;

		// views terrain-local, kinds indexed as tiles refer to them
		void Tick(std::span<const TreeView> views, std::span<const TerrainTreeKind> kinds, Handle<SceneObject> owner, const TreeSettings& settings);
		bool Finish(std::span<const TreeView> views, std::span<const TerrainTreeKind> kinds, Handle<SceneObject> owner, const TreeSettings& settings,
					f64 timeoutSeconds);

		// center terrain-local, trees' positions written as local + origin
		void FindTrees(const Vec3& center, f32 radius, const Vec3& origin, Vector<TerrainTree>& out) const;
		bool SetHidden(u64 id, bool hidden);
		bool IsHidden(u64 id) const;
		// terrain-local, page's x/z, trees' heights
		bool GetCellBounds(PageKey key, AABB& out) const;

		const TreeCounters& GetCounters() const { return _counters; }
		u64 GetRevision() const { return _revision; }
		const HashMap<u64, TreeCell>& GetCells() const { return _cells; }
		std::span<const TreePrototype> GetPrototypes() const { return _prototypes; }
		// cells made ready by last Tick
		std::span<const PageKey> GetLoaded() const { return _loaded; }
		void ClearLoaded() { _loaded.clear(); }
		void Clear();
	private:
		struct ReadSlot {
			std::atomic<u8> phase{0};
			JobHandle job;
			PageKey key;
			Vector<PageTree> trees{GetMemoryResource(MemTag::Scene)};
			bool ok = false;
		};

		void NotePrototypes(std::span<const TerrainTreeKind> kinds);
		void DestroyPrototypes();
		void ApplyEdits(Handle<SceneObject> owner);
		void Want(std::span<const TreeView> views, const TreeSettings& settings);
		void StartReads();
		void FinishReads(Handle<SceneObject> owner);
		void Drop();
		void Build(TreeCell& cell, Handle<SceneObject> owner);
		void Release(TreeCell& cell);
		void Place(std::span<const TreeView> views, const TreeSettings& settings);
		Vec3 LocalOf(const TreeCell& cell, const PageTree& tree) const;

		IPageSource& _source;
		HashMap<u64, TreeCell> _cells{GetMemoryResource(MemTag::Scene)};
		Vector<TreePrototype> _prototypes{GetMemoryResource(MemTag::Scene)};
		Vector<PageEdit> _edits{GetMemoryResource(MemTag::Scene)};
		Vector<PageKey> _loaded{GetMemoryResource(MemTag::Scene)};
		Vector<MeshInstance> _scratch{GetMemoryResource(MemTag::Scene)};
		ReadSlot _reads[TREE_READS_IN_FLIGHT];
		Handle<SceneObject> _owner;
		u64 _editSerial = 0;
		u32 _frame = 0;
		u64 _revision = 0;
		TreeCounters _counters;
	};

	u64 PackTreeId(PageKey page, u32 index);
	PageKey TreeIdPage(u64 id);
	u32 TreeIdIndex(u64 id);

} // namespace Shalltear::TerrainImpl
