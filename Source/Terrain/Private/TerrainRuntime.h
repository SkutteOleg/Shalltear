#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/ProceduralRenderer.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Core/Math/Geometry.h"

#include "Details/DetailField.h"
#include "Trees/TreeField.h"
#include "Draw/Selection.h"
#include "Pages/PageSource.h"
#include "Store/PageStore.h"

#include <span>

namespace Shalltear {
	class Terrain;
	class TerrainAsset;
	class TerrainLayer;
} // namespace Shalltear

namespace Shalltear::TerrainImpl {

	inline constexpr u32 MAX_NOTED_VIEWS = 16;
	inline constexpr u32 MAX_CACHED_SELECTIONS = 8;

	// values must match TerrainDebug.hlsl
	enum class TerrainDebugView : u8 {
		None,
		Wireframe,
		Levels,
		Pages,
		Weights,
		Normals,
	};

	class TerrainPools;

	using SourceFactory = IPageSource* (*)(const TerrainAsset& asset, void* user);

	// New'd source or null, owned by caller
	void RegisterSourceFactory(SourceFactory factory, void* user, const void* owner);
	u32 UnregisterSourceFactoriesOwnedBy(const void* owner);
	IPageSource* CreateSource(const TerrainAsset& asset);
	void ReleaseSourceFactories();
	u64 GetSourceFactoryRevision();

	// shorter rings pop (slide band under 2 cells)
	inline constexpr f32 MIN_RING_CELLS = 8.0f;

	f32 ScaledFullDistance(f32 fullDistance, f32 lodBias, f32 spacing);
	SelectionView MakeSelectionView(const ProceduralLODView& lod, const Vec3& origin, f32 fullDistance, f32 pixelError, f32 lodBias,
									i32 maximumLevel, f32 spacing);

	class TerrainRuntime {
	public:
		// source New'd, deleted by runtime
		TerrainRuntime(IPageSource* source, const StoreSettings& settings);
		~TerrainRuntime();

		TerrainRuntime(const TerrainRuntime&) = delete;
		TerrainRuntime& operator=(const TerrainRuntime&) = delete;

		bool Initialize(bool drawing = true);
		bool IsInitialized() const { return _initialized; }
		PageStore& GetStore() { return _store; }
		const PageStore& GetStore() const { return _store; }

		// terrain-local, read by next Tick
		void AddViewer(const StoreViewer& viewer) { _viewers.push_back(viewer); }
		void NoteView(const Vec3& origin, f32 lodScale = DEFAULT_TREE_LOD_SCALE, bool perspective = true);
		// terrain-local
		std::span<const Vec3> GetDrawnViews() const { return {_kept, _keptCount}; }
		void SetCollisionDistance(f32 meters) { _collisionDistance = meters; }
		// packed even when in no resident palette
		void SetHeldLayer(u8 layer) { _heldLayer = layer; }
		bool ReadPage(PageKey key, PageData& out);
		// while drawing, last noted views kept for a tick with none noted
		void Tick(f32 deltaSeconds, bool drawing = true);
		// false at timeout
		bool Finish(f64 timeoutSeconds, bool drawing = true);
		bool LoadRegion(const StoreRegion& region, f64 timeoutSeconds, bool drawing = true);

		// palette indices are places in layers
		bool BeginFrame(std::span<const Handle<TerrainLayer>> layers = {});
		TerrainPools* GetPools() { return _pools; }
		DetailField& GetDetails() { return *_details; }
		const DetailField& GetDetails() const { return *_details; }
		void TickDetails(std::span<const DetailRule> rules, const DetailSettings& settings, bool drawing = true);
		bool FinishDetails(std::span<const DetailRule> rules, const DetailSettings& settings, f64 timeoutSeconds, bool drawing = true);
		TreeField& GetTrees() { return *_trees; }
		const TreeField& GetTrees() const { return *_trees; }
		void TickTrees(std::span<const TerrainTreeKind> kinds, Handle<SceneObject> owner, const TreeSettings& settings);
		bool FinishTrees(std::span<const TerrainTreeKind> kinds, Handle<SceneObject> owner, const TreeSettings& settings, f64 timeoutSeconds);
		u64 GetPageTable() const { return _pageTable; }
		// terrain-local
		bool GetBounds(AABB& out) const;
		// valid until next Select or BeginFrame
		std::span<const SelectedPatch> Select(const SelectionView& view);
		u32 GetSelectionCount() const { return _cacheCount; }
		std::span<const SelectedPatch> GetSelection(u32 index) const { return {_cache[index].patches.data(), _cache[index].patches.size()}; }
		const SelectionView& GetSelectionView(u32 index) const { return _cache[index].view; }
		void RestoreDevice();
	private:
		struct OwnedSource {
			IPageSource* source = nullptr;
			~OwnedSource();
		};

		void MakePools();
		void GatherViewers(bool drawing);
		void GatherTreeViews();

		struct CachedSelection {
			SelectionView view;
			Vector<SelectedPatch> patches{GetMemoryResource(MemTag::Scene)};
		};

		// must outlive _store (reads in flight)
		OwnedSource _source;
		PageStore _store;
		// deleted before _store and _source (jobs read both)
		DetailField* _details = nullptr;
		TreeField* _trees = nullptr;
		Vector<StoreViewer> _viewers{GetMemoryResource(MemTag::Scene)};
		Vec3 _noted[MAX_NOTED_VIEWS];
		TreeView _notedLOD[MAX_NOTED_VIEWS];
		u32 _notedCount = 0;
		Vec3 _kept[MAX_NOTED_VIEWS];
		TreeView _keptLOD[MAX_NOTED_VIEWS];
		u32 _keptCount = 0;
		Vector<Vec3> _lastViewers{GetMemoryResource(MemTag::Scene)};
		Vector<TreeView> _treeViews{GetMemoryResource(MemTag::Scene)};
		f32 _collisionDistance = 0.0f;
		u8 _heldLayer = NO_LAYER;
		TerrainPools* _pools = nullptr;
		bool _initialized = false;
		u64 _pageTable = 0;
		PatchSelector _selector;
		CachedSelection _cache[MAX_CACHED_SELECTIONS];
		u32 _cacheCount = 0;
		u32 _cacheNext = 0;
	};

	struct TerrainAccess {
		static void Tick(Terrain& terrain, f32 deltaSeconds);
		static void Start(Terrain& terrain);
		static TerrainRuntime* GetRuntime(Terrain& terrain);
		// false at timeout
		static bool FinishDetails(Terrain& terrain, f64 timeoutSeconds);
		static bool FinishTrees(Terrain& terrain, f64 timeoutSeconds);
		static void RestoreDevice(Terrain& terrain);
		static void SetCastShadows(Terrain& terrain, ShadowCasting casting);
		static void SetFullResolutionDistance(Terrain& terrain, f32 distance);
		static void SetLayerDistance(Terrain& terrain, f32 distance);
		static void SetHeightTransition(Terrain& terrain, f32 transition);
		static void SetMaterial(Terrain& terrain, const Handle<MaterialAsset>& material);
		static void SetDraw(Terrain& terrain, bool draw);
		static void SetPixelError(Terrain& terrain, f32 pixels);
		static void SetDebugView(Terrain& terrain, TerrainDebugView view);
		static void SetHeldLayer(Terrain& terrain, u8 layer);
		static TerrainDebugView GetDebugView(const Terrain& terrain);
	};

} // namespace Shalltear::TerrainImpl
