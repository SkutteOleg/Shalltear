#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "CSharpRuntimeFixture.h"
#include "EditorTestHooks.h"
#include "TerrainFixtures.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Editor/EditorAssetOps.h"
#include "Shalltear/Editor/UndoSystem.h"

#include "Edit/HotTiles.h"
#include "Tiles/TileFile.h"

#include <chrono>
#include <filesystem>
#include <format>

using namespace Shalltear;
using namespace Shalltear::CSharpTests;

namespace {

	class CSharpTerrainEditingTest : public CSharpRuntimeFixture {
	protected:
		std::filesystem::path _root;
		bool _staged = false;

		bool LoadPackages() override { return CSharpConformance::StandUpEditorPackages(); }

		const char* GetConformanceAssembly() const override { return "Shalltear.Conformance.Editor.dll"; }

		void SetUp() override {
			CSharpRuntimeFixture::SetUp();
			const auto get = reinterpret_cast<CSharpEditor::GetEditorTestHooksFn>(
				ModuleSystem::FindSymbol(ModuleSystem::GetNativeHandle(_package), CSharpEditor::EDITOR_TEST_HOOKS_SYMBOL));
			ASSERT_NE(get, nullptr);
			get()->registerEditorBindings();
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() / ("shalltear_csharp_terrain_editing_" + std::to_string(stamp));
			std::filesystem::create_directories(_root / "Assets" / "Edited");
			FileSystem::Mount("project", Path(_root.generic_string()));
			AssetDatabase::Initialize();
			EditorAssetOps::Initialize();
			UndoSystem::Initialize();
			_staged = Stage();
			ASSERT_TRUE(Attach()) << _error;
			ASSERT_TRUE(LoadConformance());
		}

		void TearDown() override {
			UndoSystem::Terminate();
			EditorAssetOps::Terminate();
			TerrainTools::ForgetAllHotTiles();
			AssetDatabase::CollectGarbage();
			AssetDatabase::Terminate();
			FileSystem::Unmount("project");
			CSharpRuntimeFixture::TearDown();
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		bool Stage() const {
			const TerrainImpl::TerrainGrid grid = TerrainTest::ModelGrid();
			TerrainTools::TileData tile;
			TerrainTest::FillModelTile(tile, grid, 0, 0);
			str error;
			if (!TerrainTools::SaveTile(Path((_root / "Assets" / "Edited" / "x0_z0.slterraintile").generic_string()), tile, error)) {
				return false;
			}
			const Guid grass = AssetDatabase::CreateAsset(Path("project://Assets/Grass.slterrainlayer"), StringHash("TerrainLayer"));
			const Guid rock = AssetDatabase::CreateAsset(Path("project://Assets/Rock.slterrainlayer"), StringHash("TerrainLayer"));
			AssetDatabase::ScanProjectDirectory();
			const Guid placed = AssetDatabase::LookupGuid(Path("project://Assets/Edited/x0_z0.slterraintile"));
			if (!grass.IsValid() || !rock.IsValid() || !placed.IsValid()) {
				return false;
			}
			const str layers = std::format(R"({{"_handle": true, "pointeeType": "TerrainLayer", "assetId": "{}"}}, {{"_handle": true, "pointeeType": "TerrainLayer", "assetId": "{}"}})",
										   grass.ToString(), rock.ToString());
			const bool written = FileSystem::WriteTextFile(
				Path("project://Assets/Edited.slterrain"),
				std::format(R"({{"_type": "TerrainAsset", "spacing": {}, "heightBase": {}, "heightStep": {}, "tilePages": {}, "layers": [{}], "tiles": ["0 0 {}"]}})",
							grid.spacing, grid.heightBase, grid.heightStep, grid.tilePages, layers, placed.ToString()));
			AssetDatabase::ScanProjectDirectory();
			return written && AssetDatabase::LookupGuid(Path("project://Assets/Edited.slterrain")).IsValid();
		}
	};

} // anonymous namespace

TEST_F(CSharpTerrainEditingTest, EditingCallsCross) {
	ASSERT_TRUE(_staged);
	for (const char* name : {"TerrainEditingProbe.HeightsCross", "TerrainEditingProbe.WeightsCross", "TerrainEditingProbe.HolesCross", "TerrainEditingProbe.DetailDensityCross", "TerrainEditingProbe.TilesCross"}) {
		str message;
		EXPECT_EQ(Run(name, message), SLT_OK) << name << ": " << message;
	}
	EXPECT_GT(TerrainTools::CountDirtyHotTiles(), 0u);
	EXPECT_FALSE(std::filesystem::exists(_root / "Assets" / "Edited" / "x1_z0.slterraintile"));
}

#endif
