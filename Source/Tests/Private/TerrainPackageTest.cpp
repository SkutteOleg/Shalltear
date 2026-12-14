#include "TestsPCH.h"

#include "Shalltear/Core/Asset/AssetImporter.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Module.h"
#include "Shalltear/Core/Module/ModuleAPI.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/Settings.h"

#include "Shalltear/Editor/PackageOps.h"

#ifndef SHALLTEAR_SHARED
#include "Shalltear/Terrain/Terrain.h"

#include "TerrainPackage.h"
#include "TerrainSystem.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>

using namespace Shalltear;

#ifndef SHALLTEAR_SHARED
SLT_DECLARE_LINKED_PACKAGE(Terrain)
#endif

namespace {

	constexpr const char* PACKAGE_ID = "dev.shalltear.terrain";
	constexpr const char* TOOLS_ID = "dev.shalltear.terraintools";
	constexpr const char* PACKAGE_TARGET = "Terrain";

	bool Has(const Vector<str>& names, std::string_view name) {
		return std::find(names.begin(), names.end(), str(name)) != names.end();
	}

	class TerrainPackageFixture : public ::testing::Test {
	protected:
		std::filesystem::path _root;
		SettingsPaths _paths;
#ifdef SHALLTEAR_SHARED
		ModuleHandle _module;
#else
		char _token = 0;
#endif

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() /
					("shalltear_terrain_package_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			std::filesystem::create_directories(_root);
			_paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			_paths.user = Path((_root / "UserSettings.ini").generic_string());
			_paths.userProject = Path((_root / "UserProjectSettings.ini").generic_string());

			TypeRegistry::InitializePrimitives();
			Settings::Initialize(_paths);
			ModuleSystem::Initialize();
		}

		void TearDown() override {
#ifndef SHALLTEAR_SHARED
			TerrainImpl::ShutdownPackage();
			AssetImporterRegistry::UnregisterOwnedBy(&_token);
			FrameStages::UnregisterOwnedBy(&_token);
#endif
			ModuleSystem::Terminate();
			Settings::Terminate();
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		bool StandUp() {
#ifdef SHALLTEAR_SHARED
			_module = ModuleSystem::Load(Path(str(PACKAGE_TARGET) + SLT_TEST_DLL_SUFFIX));
			return ModuleSystem::IsLoaded(_module);
#else
			SLT_CALL_LINKED_PACKAGE(Terrain, &_token);
			return true;
#endif
		}
	};

} // anonymous namespace

TEST(TerrainManifestTest, TerrainBringsItsTools) {
	Vector<PackageOps::PackageManifest> catalogue;
	Vector<str> diagnostics;
	PackageOps::LoadBuiltInCatalogue(catalogue, diagnostics);

	const PackageOps::PackageManifest* terrain = PackageOps::FindPackage(catalogue, PACKAGE_ID);
	ASSERT_NE(terrain, nullptr);
	EXPECT_EQ(terrain->kind, PackageOps::PackageKind::Engine);
	EXPECT_EQ(terrain->displayName, "Terrain");
	EXPECT_EQ(PackageOps::GetPackageBinaryName(*terrain), PACKAGE_TARGET);

	const PackageOps::PackageManifest* tools = PackageOps::FindPackage(catalogue, TOOLS_ID);
	ASSERT_NE(tools, nullptr);
	EXPECT_EQ(tools->kind, PackageOps::PackageKind::Tool);
	EXPECT_EQ(PackageOps::GetPackageBinaryName(*tools), "TerrainTools");

	Vector<str> stored;
	stored.emplace_back(PACKAGE_ID);
	Vector<PackageOps::ResolvedPackage> resolution;
	PackageOps::ResolveEnabledSet(catalogue, stored, resolution);
	EXPECT_TRUE(PackageOps::IsEnabled(resolution, PACKAGE_ID));
	EXPECT_TRUE(PackageOps::IsEnabled(resolution, TOOLS_ID));

	Vector<str> blockers;
	EXPECT_FALSE(PackageOps::CanDisable(resolution, TOOLS_ID, blockers));
	EXPECT_TRUE(Has(blockers, PACKAGE_ID));

	Vector<str> playerPackages;
	PackageOps::SelectGamePackages(catalogue, resolution, playerPackages);
	EXPECT_TRUE(Has(playerPackages, PACKAGE_ID));
	EXPECT_FALSE(Has(playerPackages, TOOLS_ID));

	PackageOps::ResolveEnabledSet(catalogue, {}, resolution);
	EXPECT_FALSE(PackageOps::IsEnabled(resolution, PACKAGE_ID));
	EXPECT_FALSE(PackageOps::IsEnabled(resolution, TOOLS_ID));
}

TEST_F(TerrainPackageFixture, UnloadSweepsImportersAndTypes) {
#ifdef SHALLTEAR_SHARED
	EXPECT_EQ(AssetImporterRegistry::FindByExtension(".slterrain"), nullptr);
	EXPECT_EQ(TypeRegistry::FindType(StringHash("TerrainAsset")), nullptr);
#endif

	ASSERT_TRUE(StandUp());

	IAssetImporter* terrain = AssetImporterRegistry::FindByExtension(".slterrain");
	IAssetImporter* layer = AssetImporterRegistry::FindByExtension(".slterrainlayer");
	ASSERT_NE(terrain, nullptr);
	ASSERT_NE(layer, nullptr);
	EXPECT_EQ(terrain->GetAssetType(), StringHash("TerrainAsset"));
	EXPECT_EQ(layer->GetAssetType(), StringHash("TerrainLayer"));
	EXPECT_TRUE(layer->CanCreateAsset());
	for (const char* name : {"TerrainAsset", "TerrainTileAsset", "TerrainLayer", "Terrain"}) {
		EXPECT_NE(TypeRegistry::FindType(StringHash(name)), nullptr) << name;
	}

#ifdef SHALLTEAR_SHARED
	IAssetImporter* tile = AssetImporterRegistry::FindByExtension(".slterraintile");
	ASSERT_NE(tile, nullptr);
	EXPECT_EQ(tile->GetAssetType(), StringHash("TerrainTileAsset"));

	ModuleSystem::Unload(_module);
	EXPECT_EQ(AssetImporterRegistry::FindByExtension(".slterrain"), nullptr);
	EXPECT_EQ(AssetImporterRegistry::FindByExtension(".slterrainlayer"), nullptr);
	EXPECT_EQ(AssetImporterRegistry::FindByExtension(".slterraintile"), nullptr);
	for (const char* name : {"TerrainAsset", "TerrainTileAsset", "TerrainLayer", "Terrain"}) {
		EXPECT_EQ(TypeRegistry::FindType(StringHash(name)), nullptr) << name;
	}
#else
	EXPECT_EQ(AssetImporterRegistry::UnregisterOwnedBy(&_token), 2u);
	EXPECT_EQ(AssetImporterRegistry::FindByExtension(".slterrain"), nullptr);
#endif
}

#ifndef SHALLTEAR_SHARED
TEST_F(TerrainPackageFixture, NoTerrainNoStageWork) {
	ASSERT_TRUE(StandUp());
	SceneSystem::Initialize();
	const u64 start = TerrainImpl::GetStageVisits();
	for (u32 frame = 0; frame < 10; ++frame) {
		FrameStages::Run(FrameStage::EndFrame, FrameStageArgs{});
	}
	EXPECT_EQ(TerrainImpl::GetStageVisits(), start);

	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	Handle<SceneObject> object = SceneSystem::CreateObject("Terrain", scene);
	ASSERT_TRUE(object);
	ASSERT_TRUE(object->AddComponent<Terrain>());
	FrameStages::Run(FrameStage::EndFrame, FrameStageArgs{});
	EXPECT_EQ(TerrainImpl::GetStageVisits(), start + 1);

	object->SetActive(false);
	for (u32 frame = 0; frame < 10; ++frame) {
		FrameStages::Run(FrameStage::EndFrame, FrameStageArgs{});
	}
	EXPECT_EQ(TerrainImpl::GetStageVisits(), start + 1);
	EXPECT_TRUE(TerrainImpl::GetEnabledTerrains().empty());
	SceneSystem::Terminate();
}
#endif
