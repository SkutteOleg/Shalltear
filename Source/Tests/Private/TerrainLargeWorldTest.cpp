#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "TerrainEditorHarness.h"
#include "TerrainFixtures.h"

#include "Shalltear/Editor/EditorTasks.h"

#include "Sources/EditorSource.h"
#include "Tiles/TileFile.h"

#include <chrono>
#include <filesystem>
#include <format>

using namespace Shalltear;
using namespace TerrainEditorTest;

namespace {

	constexpr i32 TILES_SIDE = 8;
	constexpr std::string_view World = "project://Assets/World.slterrain";
	constexpr std::string_view WorldScene = "project://Assets/World.scene";
	constexpr u32 SET_HEIGHT_MODE = 1;

	class TerrainLargeWorldTest : public TerrainEditorFixture {
	protected:
		bool WriteWorld(u32 tilePages, i32 side = TILES_SIDE) {
			_grid = TerrainTest::ModelGrid(tilePages);
			_side = side;
			const Vector<TerrainTools::TileFile> files = TerrainTest::WriteTileFiles(Physical("Assets/World"), _grid, 0, 0, side, side);
			if (files.size() != static_cast<size_t>(side * side)) {
				return false;
			}
			AssetDatabase::ScanProjectDirectory();
			str tiles;
			for (const TerrainTools::TileFile& file : files) {
				const Guid guid = AssetDatabase::LookupGuid(Path(std::format("project://Assets/World/{}", TerrainTest::TileFileName(file.x, file.z))));
				if (!guid.IsValid()) {
					return false;
				}
				tiles += std::format("{}\"{} {} {}\"", tiles.empty() ? "" : ", ", file.x, file.z, guid.ToString());
			}
			if (!FileSystem::WriteTextFile(Path(str(World)),
										   std::format(R"({{"_type": "TerrainAsset", "spacing": {}, "heightBase": {}, "heightStep": {}, "tilePages": {}, "tiles": [{}]}})",
													   _grid.spacing, _grid.heightBase, _grid.heightStep, _grid.tilePages, tiles))) {
				return false;
			}
			AssetDatabase::ScanProjectDirectory();
			if (!SaveWorldScene()) {
				return false;
			}
			std::error_code ec;
			std::filesystem::remove_all(Physical("Library/Terrain"), ec);
			return true;
		}

		bool SaveWorldScene() {
			Asset* asset = AssetDatabase::LoadAssetByGuid(AssetDatabase::LookupGuid(Path(str(World))));
			const TypeInfo* terrain = TypeRegistry::FindType(StringHash("Terrain"));
			const FieldInfo* field = terrain ? FindField(terrain, StringHash("_asset")) : nullptr;
			if (!asset || !field || !field->addrFn) {
				return false;
			}
			Handle<Scene> scene = SceneSystem::CreateScene("World");
			Handle<SceneObject> object = SceneSystem::CreateObject("World", scene);
			object->SetActive(false);
			const Handle<Component> component = object->AddComponent(terrain);
			bool saved = false;
			if (component.IsValid()) {
				*static_cast<Handle<Asset>*>(field->addrFn(component.Get())) = Handle<Asset>(asset);
				object->SetActive(true);
				saved = SceneSystem::SaveScene(scene, Path(str(WorldScene)));
			}
			SceneSystem::UnloadScene(scene);
			SceneSystem::EndFrame();
			AssetDatabase::UnloadAsset(asset);
			return saved;
		}

		static TerrainTools::EditorSource* LiveSource() {
			TerrainTools::EditorSource* found = nullptr;
			TerrainTools::EditorSource::ForEachLive([](TerrainTools::EditorSource& source, void* user) { *static_cast<TerrainTools::EditorSource**>(user) = &source; },
													&found);
			return found;
		}

		static bool Settled() {
			const TerrainTools::EditorSource* source = LiveSource();
			return source && source->IsReady() && !source->IsFarCacheBuilding();
		}

		Handle<Scene> Open() {
			const Handle<Scene> scene = SceneSystem::LoadScene(Path(str(WorldScene)));
			return scene.IsValid() && FramesUntil(&Settled) ? scene : Handle<Scene>{};
		}

		static void Close(Handle<Scene> scene) {
			SceneSystem::UnloadScene(scene);
			SceneSystem::EndFrame();
			Frames(1);
		}

		Handle<SceneObject> Eye(Handle<Scene> scene, Vec3 at) const {
			const TypeInfo* viewer = TypeRegistry::FindType(StringHash("TerrainViewer"));
			const Handle<SceneObject> eye = SceneSystem::CreateObject("Eye", scene);
			eye->SetLocalPosition(at);
			if (viewer) {
				eye->AddComponent(viewer);
			}
			return eye;
		}

		Vector<u16> FileHeights(i32 x, i32 z) const {
			TerrainTools::TileData data;
			str error;
			TerrainTools::LoadTile(Path(Physical(std::format("Assets/World/{}", TerrainTest::TileFileName(x, z))).generic_string()), data, error);
			return data.heights;
		}

		TerrainImpl::TerrainGrid _grid;
		i32 _side = TILES_SIDE;
	};

} // anonymous namespace

TEST_F(TerrainLargeWorldTest, OpenReadsNoTile) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(WriteWorld(1));
	const Handle<Scene> first = Open();
	ASSERT_TRUE(first.IsValid());
	Close(first);

	const u64 decodes = TerrainTools::GetTileDecodeCount();
	AssetDatabase::ScanProjectDirectory();
	const Handle<Scene> second = Open();
	ASSERT_TRUE(second.IsValid());
	Frames(30);
	TerrainTools::EditorSource* source = LiveSource();
	ASSERT_NE(source, nullptr);
	EXPECT_EQ(source->GetReader().GetLoads(), 0u);
	EXPECT_EQ(source->GetFarCache()->GetStats().built, 0u);
	EXPECT_TRUE(source->GetFarCache()->IsBuilt());
	EXPECT_EQ(TerrainTools::GetTileDecodeCount(), decodes);
	Close(second);
}

TEST_F(TerrainLargeWorldTest, FlightReadsOnJobsOnly) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(WriteWorld(1));
	const Handle<Scene> scene = Open();
	ASSERT_TRUE(scene.IsValid());
	const Handle<SceneObject> eye = Eye(scene, Vec3(64.0f, 30.0f, 64.0f));
	TerrainTools::EditorSource* source = LiveSource();
	ASSERT_NE(source, nullptr);
	const auto start = std::chrono::steady_clock::now();
	const f32 across = static_cast<f32>(TILES_SIDE * 256 - 128);
	for (f32 done = 0.0f; done < 1.0f;) {
		done = std::chrono::duration<f32>(std::chrono::steady_clock::now() - start).count() / 2.0f;
		const f32 at = 64.0f + std::min(done, 1.0f) * across;
		eye->SetLocalPosition(Vec3(at, 30.0f, at));
		Frames(1);
	}
	const u64 loads = source->GetReader().GetLoads();
	Frames(10);
	EXPECT_GT(loads, 0u);
	EXPECT_EQ(source->GetReader().GetLoadsOnOwnerThread(), 0u);
	Close(scene);
}

TEST_F(TerrainLargeWorldTest, FarCacheBuildsOncePerCheckout) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(WriteWorld(1));
	const Handle<Scene> first = Open();
	ASSERT_TRUE(first.IsValid());
	const TerrainTools::FarCacheStats built = LiveSource()->GetFarCache()->GetStats();
	EXPECT_GT(built.built, 0u);
	EXPECT_EQ(built.tilesHashed, static_cast<u32>(TILES_SIDE * TILES_SIDE));
	EXPECT_EQ(built.tilesDerived, static_cast<u32>(TILES_SIDE * TILES_SIDE));
	const std::filesystem::path farFile(LiveSource()->GetFarCache()->GetFile().ToString());
	const auto written = std::filesystem::last_write_time(farFile);
	Close(first);

	const Handle<Scene> second = Open();
	ASSERT_TRUE(second.IsValid());
	const TerrainTools::FarCacheStats kept = LiveSource()->GetFarCache()->GetStats();
	EXPECT_EQ(kept.built, 0u);
	EXPECT_EQ(kept.tilesHashed, 0u);
	EXPECT_EQ(kept.pages, built.pages);
	EXPECT_EQ(std::filesystem::last_write_time(farFile), written);
	Close(second);
}

TEST_F(TerrainLargeWorldTest, OutsideChangeRebuildsOneChain) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(WriteWorld(1));
	const Handle<Scene> first = Open();
	ASSERT_TRUE(first.IsValid());
	const u32 all = LiveSource()->GetFarCache()->GetStats().built;
	Close(first);

	TerrainTools::TileData flat;
	TerrainTest::FillModelTile(flat, _grid, 3, 4, true);
	str error;
	ASSERT_TRUE(TerrainTools::SaveTile(Path(Physical("Assets/World/" + TerrainTest::TileFileName(3, 4)).generic_string()), flat, error)) << error;
	const Handle<Scene> second = Open();
	ASSERT_TRUE(second.IsValid());
	const TerrainTools::FarCacheStats changed = LiveSource()->GetFarCache()->GetStats();
	EXPECT_EQ(changed.tilesHashed, 1u);
	EXPECT_GT(changed.built, 0u);
	EXPECT_LT(changed.built, all);
	Close(second);
}

TEST_F(TerrainLargeWorldTest, TaskCancelsBetweenTiles) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(WriteWorld(4, 4));
	const Handle<Scene> scene = Open();
	ASSERT_TRUE(scene.IsValid());
	EditorSelection::Select(Handle<Object>(scene->FindObjectByName("World").Get()));
	ASSERT_TRUE(SetTerrainSetting<f32>("setHeightHeight", 3.0f));
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", SET_HEIGHT_MODE));
	ASSERT_TRUE(FramesUntil([]() {
		SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Hover, 512.0f, 512.0f));
		return !SceneViewTools::GetStatus().empty();
	}));
	UITest::MockFontSystem fonts;
	UI::ContextDesc desc;
	desc.sizePx = {400, 600};
	UI::Context context(desc, &fonts);
	EditorTheme::ApplyToContext(context);
	ASSERT_TRUE(SceneViewTools::BuildPanel(context, context.GetRoot(), &fonts));
	context.Update();
	const UI::ElementHandle button = UITest::FindByText(context, context.GetRoot(), "Flatten All");
	ASSERT_TRUE(context.IsAlive(button));
	UITest::ClickElement(context, button);
	context.Update();
	const UI::ElementHandle accept = UITest::FindByText(context, context.GetRoot(), "Flatten All (cannot be undone)");
	ASSERT_TRUE(context.IsAlive(accept));
	UITest::ClickElement(context, accept);
	Vector<EditorTasks::TaskView> tasks{GetMemoryResource(MemTag::Editor)};
	EditorTasks::GetActive(tasks);
	ASSERT_EQ(tasks.size(), 1u);
	EXPECT_TRUE(tasks[0].cancellable);
	ASSERT_TRUE(EditorTasks::Cancel(tasks[0].id));
	ASSERT_TRUE(FramesUntil([]() {
		Vector<EditorTasks::TaskView> active{GetMemoryResource(MemTag::Editor)};
		EditorTasks::GetActive(active);
		return active.empty();
	}));

	u32 flattened = 0;
	u32 untouched = 0;
	for (i32 z = 0; z < _side; ++z) {
		for (i32 x = 0; x < _side; ++x) {
			const Vector<u16> heights = FileHeights(x, z);
			ASSERT_FALSE(heights.empty());
			TerrainTools::TileData model;
			TerrainTest::FillModelTile(model, _grid, x, z);
			const bool flat = std::all_of(heights.begin(), heights.end(), [&heights](u16 sample) { return sample == heights[0]; });
			flattened += flat ? 1u : 0u;
			untouched += heights == model.heights ? 1u : 0u;
		}
	}
	EXPECT_GT(untouched, 0u);
	EXPECT_EQ(flattened + untouched, static_cast<u32>(_side * _side));
	SceneViewTools::ReleasePanel(&fonts);
	Close(scene);
}

#endif
