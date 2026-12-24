#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "TerrainEditorHarness.h"

#include "Shalltear/Core/Graphics.h"
#include "Shalltear/Core/Graphics/PrimitiveMesh.h"

#include "Shalltear/Editor/AssetBrowserOps.h"
#include "Shalltear/Editor/EditorDragData.h"
#include "Shalltear/Editor/EditorViewportOps.h"

#include "Tiles/TileFile.h"

#include <algorithm>

using namespace Shalltear;
using namespace TerrainEditorTest;

namespace {

	constexpr std::string_view DefaultLayer = "5d3f1e0a7c2b4986-a1e4c7d20b9f3e65";

	class TerrainCreateTest : public TerrainEditorFixture {
	protected:
		static bool HasComponent(Handle<SceneObject> object, std::string_view type) {
			const SceneObject* live = object.Get();
			const TypeInfo* wanted = TypeRegistry::FindType(StringHash(type));
			if (!live || !wanted) {
				return false;
			}
			for (u32 index = 0; index < live->GetComponentCount(); ++index) {
				const Component* component = live->GetComponentAt(index).Get();
				if (component && component->GetType() == wanted) {
					return true;
				}
			}
			return false;
		}

		static u32 Roots(Handle<Scene> scene) {
			const Scene* live = scene.Get();
			return live ? live->GetRootCount() : 0u;
		}
	};

} // anonymous namespace

TEST_F(TerrainCreateTest, MenuMakesAssetTileAndObject) {
	ASSERT_TRUE(Loaded());
	const Handle<SceneObject> made = CreateFromMenu();
	ASSERT_TRUE(made.IsValid());
	EXPECT_EQ(made->name, "Terrain");
	EXPECT_TRUE(HasComponent(made, "Terrain"));
	EXPECT_EQ(HasComponent(made, "TerrainCollider"), TypeRegistry::FindType(StringHash("TerrainCollider")) != nullptr);

	ASSERT_TRUE(std::filesystem::is_regular_file(Physical("Assets/New Terrain.slterrain")));
	ASSERT_TRUE(std::filesystem::is_regular_file(Physical("Assets/New Terrain.tiles/x0_z0.slterraintile")));
	const Guid asset = AssetDatabase::LookupGuid(Path("project://Assets/New Terrain.slterrain"));
	const Guid tile = AssetDatabase::LookupGuid(Path("project://Assets/New Terrain.tiles/x0_z0.slterraintile"));
	ASSERT_TRUE(asset.IsValid());
	ASSERT_TRUE(tile.IsValid());
	const str text = FileSystem::ReadTextFile(Path("project://Assets/New Terrain.slterrain"));
	EXPECT_NE(text.find("0 0 " + tile.ToString()), str::npos);
	EXPECT_NE(text.find(DefaultLayer), str::npos);

	TerrainTools::TileData data;
	str error;
	ASSERT_TRUE(TerrainTools::LoadTile(Path(Physical("Assets/New Terrain.tiles/x0_z0.slterraintile").generic_string()), data, error)) << error;
	EXPECT_EQ(data.tilePages, 4u);
	EXPECT_EQ(data.GetSide(), 1025u);
	EXPECT_TRUE(std::all_of(data.heights.begin(), data.heights.end(), [](u16 sample) { return sample == 16384; }));

	const Handle<SceneObject> second = CreateFromMenu();
	ASSERT_TRUE(second.IsValid());
	EXPECT_TRUE(std::filesystem::is_regular_file(Physical("Assets/New Terrain 1.slterrain")));
	EXPECT_TRUE(std::filesystem::is_directory(Physical("Assets/New Terrain 1.tiles")));
}

TEST_F(TerrainCreateTest, UndoRemovesThem) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(CreateFromMenu().IsValid());
	SceneSystem::EndFrame();
	ASSERT_EQ(Roots(_scene), 1u);
	const Guid asset = AssetDatabase::LookupGuid(Path("project://Assets/New Terrain.slterrain"));
	ASSERT_TRUE(asset.IsValid());

	ASSERT_TRUE(UndoSystem::Undo());
	SceneSystem::EndFrame();
	EXPECT_EQ(Roots(_scene), 0u);
	EXPECT_FALSE(std::filesystem::exists(Physical("Assets/New Terrain.slterrain")));
	EXPECT_FALSE(std::filesystem::exists(Physical("Assets/New Terrain.tiles")));
	EXPECT_FALSE(AssetDatabase::LookupGuid(Path("project://Assets/New Terrain.slterrain")).IsValid());

	ASSERT_TRUE(UndoSystem::Redo());
	SceneSystem::EndFrame();
	EXPECT_EQ(Roots(_scene), 1u);
	EXPECT_TRUE(std::filesystem::is_regular_file(Physical("Assets/New Terrain.tiles/x0_z0.slterraintile")));
	EXPECT_EQ(AssetDatabase::LookupGuid(Path("project://Assets/New Terrain.slterrain")), asset);
}

TEST_F(TerrainCreateTest, DropMakesTheObject) {
	ASSERT_TRUE(Loaded());
	const Guid asset = AssetBrowserOps::RunCreateEntry("Terrain/Terrain", Path("project://Assets"), "Island");
	ASSERT_TRUE(asset.IsValid());
	EXPECT_TRUE(std::filesystem::is_regular_file(Physical("Assets/Island.slterrain")));
	ASSERT_EQ(Roots(_scene), 0u);

	AssetDragData data;
	data.guid = asset;
	data.assetTypeHash = StringHash("TerrainAsset").GetValue();
	UI::DragPayload payload;
	payload.type = "Asset"_hash;
	payload.data = Variant(data);
	ASSERT_TRUE(SceneAssetDrops::Accepts(payload, _scene));
	const Vec3 at(40.0f, 0.0f, -12.0f);
	const Handle<SceneObject> made = SceneAssetDrops::Drop(payload, _scene, {}, &at);
	ASSERT_TRUE(made.IsValid());
	EXPECT_TRUE(HasComponent(made, "Terrain"));
	EXPECT_EQ(made->GetWorldPosition(), at);
}

TEST_F(TerrainCreateTest, NewTerrainDrawsItsDefaultLayer) {
	ASSERT_TRUE(Loaded());
	const Handle<SceneObject> made = CreateFromMenu();
	ASSERT_TRUE(made.IsValid());
	const TypeInfo* viewer = TypeRegistry::FindType(StringHash("TerrainViewer"));
	ASSERT_NE(viewer, nullptr);
	const Handle<SceneObject> eye = SceneSystem::CreateObject("Eye", _scene);
	eye->SetLocalPosition(Vec3(512.0f, 20.0f, 512.0f));
	eye->AddComponent(viewer);
	SceneSystem::EndFrame();

	ASSERT_TRUE(SceneViewTools::Activate("Terrain"));
	SceneViewTools::PointerEvent hover;
	hover.kind = SceneViewTools::PointerKind::Hover;
	hover.ray = Ray(Vec3(512.0f, 100.0f, 512.0f), Vec3(0.0f, -1.0f, 0.0f));
	ASSERT_TRUE(FramesUntil([&]() {
		SceneViewTools::RoutePointer(hover);
		return !SceneViewTools::GetStatus().empty();
	}));
	const str status(SceneViewTools::GetStatus());
	EXPECT_NE(status.find("height 0.00 m"), str::npos) << status;
	EXPECT_NE(status.find("Default"), str::npos) << status;

	Vector<DebugLine> lines{GetMemoryResource(MemTag::Debug)};
	Vector<DebugLine> overlay{GetMemoryResource(MemTag::Debug)};
	GizmoDrawContext draw;
	draw.lines = &lines;
	draw.overlayLines = &overlay;
	SceneViewTools::Draw(draw);
	ASSERT_FALSE(overlay.empty());
	for (const DebugLine& line : overlay) {
		EXPECT_NEAR(line.a.y, 0.0f, 1e-3f);
	}
}

TEST_F(TerrainCreateTest, ToolTakesPressesOnTheGround) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(CreateFromMenu().IsValid());
	const TypeInfo* viewer = TypeRegistry::FindType(StringHash("TerrainViewer"));
	ASSERT_NE(viewer, nullptr);
	const Handle<SceneObject> eye = SceneSystem::CreateObject("Eye", _scene);
	eye->SetLocalPosition(Vec3(512.0f, 20.0f, 512.0f));
	eye->AddComponent(viewer);
	ASSERT_TRUE(SceneViewTools::Activate("Terrain"));
	SceneViewTools::PointerEvent event;
	event.kind = SceneViewTools::PointerKind::Hover;
	event.ray = Ray(Vec3(512.0f, 100.0f, 512.0f), Vec3(0.0f, -1.0f, 0.0f));
	ASSERT_TRUE(FramesUntil([&]() {
		SceneViewTools::RoutePointer(event);
		return !SceneViewTools::GetStatus().empty();
	}));

	SceneViewTools::PointerEvent release;
	release.kind = SceneViewTools::PointerKind::Release;
	event.kind = SceneViewTools::PointerKind::Press;
	EXPECT_TRUE(SceneViewTools::RoutePointer(event));
	EXPECT_TRUE(SceneViewTools::IsStroking());
	EXPECT_TRUE(SceneViewTools::RoutePointer(release));
	event.ray = Ray(Vec3(512.0f, 100.0f, 512.0f), Vec3(0.0f, 1.0f, 0.0f));
	EXPECT_FALSE(SceneViewTools::RoutePointer(event));
	event.ray = Ray(Vec3(-40.0f, 100.0f, 512.0f), Vec3(0.0f, -1.0f, 0.0f));
	EXPECT_FALSE(SceneViewTools::RoutePointer(event));
	EXPECT_FALSE(SceneViewTools::IsStroking());

	MeshAsset* mesh = New<MeshAsset>(MemTag::Asset);
	ASSERT_TRUE(BuildPrimitiveMesh(PrimitiveShape::Cube, *mesh));
	const Handle<SceneObject> box = SceneSystem::CreateObject("Box", _scene);
	box->SetLocalPosition(Vec3(512.0f, 30.0f, 512.0f));
	box->AddComponent<MeshRenderer>()->SetMesh(Handle<MeshAsset>(mesh));
	event.ray = Ray(Vec3(512.0f, 100.0f, 512.0f), Vec3(0.0f, -1.0f, 0.0f));
	EXPECT_FALSE(SceneViewTools::RoutePointer(event));
	event.ray = Ray(Vec3(530.0f, 100.0f, 512.0f), Vec3(0.0f, -1.0f, 0.0f));
	EXPECT_TRUE(SceneViewTools::RoutePointer(event));
	EXPECT_TRUE(SceneViewTools::RoutePointer(release));
	SceneSystem::Destroy(box);
	SceneSystem::EndFrame();
	Delete(mesh);
}

TEST_F(TerrainCreateTest, DropsLandOnTheGround) {
	ASSERT_TRUE(Loaded());
	const Handle<SceneObject> made = CreateFromMenu();
	ASSERT_TRUE(made.IsValid());
	made->SetLocalPosition(Vec3(0.0f, 12.0f, 0.0f));
	const TypeInfo* viewer = TypeRegistry::FindType(StringHash("TerrainViewer"));
	ASSERT_NE(viewer, nullptr);
	const Handle<SceneObject> eye = SceneSystem::CreateObject("Eye", _scene);
	eye->SetLocalPosition(Vec3(512.0f, 40.0f, 512.0f));
	eye->AddComponent(viewer);

	const Ray down(Vec3(512.0f, 100.0f, 512.0f), Vec3(0.0f, -1.0f, 0.0f));
	Vec3 placed;
	ASSERT_TRUE(FramesUntil([&]() { return EditorViewportOps::FindPlacementPoint(down, placed) && placed.y > 1.0f; }));
	EXPECT_NEAR(placed.y, 12.0f, 1e-3f);
	EXPECT_NEAR(placed.x, 512.0f, 1e-3f);
	const Ray outside(Vec3(-40.0f, 100.0f, 512.0f), Vec3(0.0f, -1.0f, 0.0f));
	ASSERT_TRUE(EditorViewportOps::FindPlacementPoint(outside, placed));
	EXPECT_NEAR(placed.y, 0.0f, 1e-3f);
}

TEST_F(TerrainCreateTest, UnloadSweepsTheEditorHalf) {
	ASSERT_TRUE(Loaded());
	const Handle<SceneObject> made = CreateFromMenu();
	ASSERT_TRUE(made.IsValid());
	made->SetLocalPosition(Vec3(0.0f, 12.0f, 0.0f));
	const TypeInfo* viewer = TypeRegistry::FindType(StringHash("TerrainViewer"));
	ASSERT_NE(viewer, nullptr);
	SceneSystem::CreateObject("Eye", _scene)->AddComponent(viewer);
	const Ray down(Vec3(100.0f, 100.0f, 100.0f), Vec3(0.0f, -1.0f, 0.0f));
	Vec3 placed;
	ASSERT_TRUE(FramesUntil([&]() { return EditorViewportOps::FindPlacementPoint(down, placed) && placed.y > 1.0f; }));
	ASSERT_NE(SceneViewTools::FindTool("Terrain"), nullptr);

	EXPECT_GT(EditorExtensions::Unload(_base), 0u);
	_base = nullptr;
	EXPECT_EQ(SceneViewTools::FindTool("Terrain"), nullptr);
	ASSERT_TRUE(EditorViewportOps::FindPlacementPoint(down, placed));
	EXPECT_NEAR(placed.y, 0.0f, 1e-3f);
	Vector<ComponentInspectorSectionDesc> sections{GetMemoryResource(MemTag::Editor)};
	PropertyDrawers::GetComponentInspectorSections(StringHash("Terrain"), sections);
	EXPECT_TRUE(sections.empty());
	EXPECT_FALSE(CreateFromMenu().IsValid());
}

#endif
