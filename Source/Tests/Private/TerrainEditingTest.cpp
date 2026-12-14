#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "TerrainTilesHarness.h"

#include "Tiles/TileFile.h"

#include <array>
#include <cmath>
#include <filesystem>

using namespace Shalltear;
using namespace TerrainEditorTest;

namespace {

	constexpr const char* GROUND = "project://Assets/New Terrain.slterrain";
	constexpr const char* SCRIPT_MODULE = "ShalltearTerrainScriptModule" SLT_TEST_DLL_SUFFIX;

	using ReadHeightsFn = bool (*)(const char*, i32, i32, i32, i32, f32*);
	using WriteHeightsFn = bool (*)(const char*, i32, i32, i32, i32, const f32*);
	using ReadWeightsFn = bool (*)(const char*, u32, i32, i32, i32, i32, u8*);
	using WriteWeightsFn = bool (*)(const char*, u32, i32, i32, i32, i32, const u8*);
	using ReadHolesFn = bool (*)(const char*, i32, i32, i32, i32, u8*);
	using WriteHolesFn = bool (*)(const char*, i32, i32, i32, i32, const u8*);
	using ReadDensityFn = bool (*)(const char*, u32, i32, i32, i32, i32, u8*);
	using WriteDensityFn = bool (*)(const char*, u32, i32, i32, i32, i32, const u8*);
	using AddGrassFn = bool (*)(const char*, const char*);
	using TileFn = bool (*)(const char*, i32, i32);
	using BeginFn = void (*)(const char*);
	using EndFn = void (*)();

	class TerrainEditingTest : public TerrainTilesFixture {
	protected:
		TerrainEditingTest() { _policy = ModuleLoadPolicy::InPlace; }

		void SetUp() override {
			TerrainTilesFixture::SetUp();
			_script = ModuleSystem::Load(Path(SCRIPT_MODULE));
		}

		template <typename Fn>
		Fn Resolve(const char* name) const {
			void* image = ModuleSystem::IsLoaded(_script) ? ModuleSystem::GetNativeHandle(_script) : nullptr;
			return image ? reinterpret_cast<Fn>(ModuleSystem::FindSymbol(image, name)) : nullptr;
		}

		ModuleHandle _script;
	};

} // anonymous namespace

TEST_F(TerrainEditingTest, SetDetailDensityIsOneUndoStep) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	const auto read = Resolve<ReadDensityFn>("TerrainScriptModuleGetDetailDensity");
	const auto write = Resolve<WriteDensityFn>("TerrainScriptModuleSetDetailDensity");
	const auto add = Resolve<AddGrassFn>("TerrainScriptModuleAddGrass");
	ASSERT_TRUE(read && write && add);
	std::array<u8, 12> painted{};
	painted.fill(200);
	std::array<u8, 12> density{};
	EXPECT_FALSE(write(GROUND, 0, 100, 200, 4, 3, painted.data()));
	EXPECT_FALSE(read(GROUND, 0, 100, 200, 4, 3, density.data()));
	ASSERT_TRUE(add(GROUND, "engine://Terrain/Brushes/Splat.png"));
	ASSERT_TRUE(read(GROUND, 0, 100, 200, 4, 3, density.data()));
	EXPECT_EQ(density, (std::array<u8, 12>{}));
	const u32 depth = UndoSystem::GetUndoDepth();

	ASSERT_TRUE(write(GROUND, 0, 100, 200, 4, 3, painted.data()));
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Set Detail Density");
	ASSERT_TRUE(read(GROUND, 0, 100, 200, 4, 3, density.data()));
	EXPECT_EQ(density, painted);
	std::array<u8, 1> outside{};
	ASSERT_TRUE(read(GROUND, 0, 104, 200, 1, 1, outside.data()));
	EXPECT_EQ(outside[0], 0);

	ASSERT_TRUE(UndoSystem::Undo());
	ASSERT_TRUE(read(GROUND, 0, 100, 200, 4, 3, density.data()));
	EXPECT_EQ(density, (std::array<u8, 12>{}));
}

TEST_F(TerrainEditingTest, SetHeightsIsOneUndoStep) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	const auto read = Resolve<ReadHeightsFn>("TerrainScriptModuleGetHeights");
	const auto write = Resolve<WriteHeightsFn>("TerrainScriptModuleSetHeights");
	const auto begin = Resolve<BeginFn>("TerrainScriptModuleBeginEdit");
	const auto end = Resolve<EndFn>("TerrainScriptModuleEndEdit");
	ASSERT_TRUE(read && write && begin && end);
	std::array<f32, 12> before{};
	std::array<f32, 12> elsewhere{};
	ASSERT_TRUE(read(GROUND, 100, 200, 4, 3, before.data()));
	ASSERT_TRUE(read(GROUND, 600, 700, 4, 3, elsewhere.data()));
	std::array<f32, 12> raised{};
	std::array<f32, 12> lowered{};
	raised.fill(30.0f);
	lowered.fill(-20.0f);
	const u32 depth = UndoSystem::GetUndoDepth();

	begin("Script Edit");
	ASSERT_TRUE(write(GROUND, 100, 200, 4, 3, raised.data()));
	ASSERT_TRUE(write(GROUND, 600, 700, 4, 3, lowered.data()));
	end();
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Script Edit");
	std::array<f32, 12> after{};
	ASSERT_TRUE(read(GROUND, 100, 200, 4, 3, after.data()));
	for (const f32 meters : after) {
		EXPECT_NEAR(meters, 30.0f, 0.01f);
	}
	ASSERT_TRUE(read(GROUND, 600, 700, 4, 3, after.data()));
	for (const f32 meters : after) {
		EXPECT_NEAR(meters, -20.0f, 0.01f);
	}

	ASSERT_TRUE(UndoSystem::Undo());
	ASSERT_TRUE(read(GROUND, 100, 200, 4, 3, after.data()));
	EXPECT_EQ(after, before);
	ASSERT_TRUE(read(GROUND, 600, 700, 4, 3, after.data()));
	EXPECT_EQ(after, elsewhere);
	ASSERT_TRUE(UndoSystem::Redo());
	ASSERT_TRUE(read(GROUND, 100, 200, 4, 3, after.data()));
	EXPECT_NEAR(after[5], 30.0f, 0.01f);

	std::array<f32, 12> broken = raised;
	broken[3] = std::nanf("");
	EXPECT_FALSE(write(GROUND, 100, 200, 4, 3, broken.data()));
	EXPECT_FALSE(write(GROUND, 5000, 5000, 4, 3, raised.data()));
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
}

TEST_F(TerrainEditingTest, CallsGoThroughHotTiles) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	const auto read = Resolve<ReadHeightsFn>("TerrainScriptModuleGetHeights");
	const auto write = Resolve<WriteHeightsFn>("TerrainScriptModuleSetHeights");
	ASSERT_TRUE(read && write);
	const std::shared_ptr<TerrainTools::HotTileSet> hot = HotTilesOf(GROUND);
	ASSERT_NE(hot, nullptr);
	const TerrainTools::TileData saved = FileTile(0, 0);
	ASSERT_FALSE(saved.heights.empty());
	std::array<f32, 9> hill{};
	hill.fill(50.0f);

	ASSERT_TRUE(write(GROUND, 299, 299, 3, 3, hill.data()));
	EXPECT_TRUE(hot->IsHot(0, 0));
	EXPECT_EQ(hot->GetDirtyCount(), 1u);
	EXPECT_EQ(FileTile(0, 0).heights, saved.heights);
	std::array<f32, 9> seen{};
	ASSERT_TRUE(read(GROUND, 299, 299, 3, 3, seen.data()));
	EXPECT_NEAR(seen[4], 50.0f, 0.01f);
	EXPECT_TRUE(FramesUntil([]() { return std::abs(HoverHeight(300.0f, 300.0f) - 50.0f) < 0.1f; }));

	EditorAssetOps::SaveAllDirty();
	EXPECT_EQ(hot->GetDirtyCount(), 0u);
	const TerrainTools::TileData written = FileTile(0, 0);
	ASSERT_EQ(written.heights.size(), saved.heights.size());
	EXPECT_NE(written.heights, saved.heights);
	ASSERT_TRUE(read(GROUND, 299, 299, 3, 3, seen.data()));
	EXPECT_NEAR(seen[4], 50.0f, 0.01f);
}

TEST_F(TerrainEditingTest, AddTileMakesAFile) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	const auto add = Resolve<TileFn>("TerrainScriptModuleAddTile");
	const auto remove = Resolve<TileFn>("TerrainScriptModuleRemoveTile");
	ASSERT_TRUE(add && remove);
	const u32 depth = UndoSystem::GetUndoDepth();

	ASSERT_TRUE(add(GROUND, 1, 0));
	EXPECT_TRUE(std::filesystem::exists(TilePath(1, 0)));
	EXPECT_EQ(TileList().size(), 2u);
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_FALSE(add(GROUND, 1, 0));
	EXPECT_FALSE(add(GROUND, 5, 5));

	ASSERT_TRUE(remove(GROUND, 1, 0));
	EXPECT_FALSE(std::filesystem::exists(TilePath(1, 0)));
	EXPECT_EQ(TileList().size(), 1u);
	EXPECT_FALSE(remove(GROUND, 0, 0));
	ASSERT_TRUE(UndoSystem::Undo());
	EXPECT_TRUE(std::filesystem::exists(TilePath(1, 0)));
	EXPECT_EQ(TileList().size(), 2u);
}

TEST_F(TerrainEditingTest, WeightsAndHolesRoundTrip) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(AddRockLayer());
	const auto readWeights = Resolve<ReadWeightsFn>("TerrainScriptModuleGetWeights");
	const auto writeWeights = Resolve<WriteWeightsFn>("TerrainScriptModuleSetWeights");
	const auto readHoles = Resolve<ReadHolesFn>("TerrainScriptModuleGetHoles");
	const auto writeHoles = Resolve<WriteHolesFn>("TerrainScriptModuleSetHoles");
	ASSERT_TRUE(readWeights && writeWeights && readHoles && writeHoles);
	const std::array<u8, 4> rock{200, 200, 200, 200};
	std::array<u8, 4> seen{};

	ASSERT_TRUE(writeWeights(GROUND, 1, 300, 300, 2, 2, rock.data()));
	ASSERT_TRUE(readWeights(GROUND, 1, 300, 300, 2, 2, seen.data()));
	EXPECT_EQ(seen, rock);
	ASSERT_TRUE(readWeights(GROUND, 0, 300, 300, 2, 2, seen.data()));
	EXPECT_EQ(seen, (std::array<u8, 4>{55, 55, 55, 55}));
	EXPECT_FALSE(writeWeights(GROUND, 2, 300, 300, 2, 2, rock.data()));

	const std::array<u8, 4> holes{1, 0, 0, 7};
	ASSERT_TRUE(writeHoles(GROUND, 400, 400, 2, 2, holes.data()));
	ASSERT_TRUE(readHoles(GROUND, 400, 400, 2, 2, seen.data()));
	EXPECT_EQ(seen, (std::array<u8, 4>{255, 0, 0, 255}));
	ASSERT_TRUE(UndoSystem::Undo());
	ASSERT_TRUE(readHoles(GROUND, 400, 400, 2, 2, seen.data()));
	EXPECT_EQ(seen, (std::array<u8, 4>{0, 0, 0, 0}));
}

#endif
