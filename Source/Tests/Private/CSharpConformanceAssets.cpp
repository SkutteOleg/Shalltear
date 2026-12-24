#include "TestsPCH.h"

#include "CSharpConformance.h"
#include "TerrainFixtures.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Asset/AssetImporter.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/ImageEncoding.h"
#include "Shalltear/Core/Reflection.h"
#include "Shalltear/Core/Scene.h"

#ifndef SHALLTEAR_SHARED
#include "TerrainRuntime.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>

namespace Shalltear::CSharpConformance {

	namespace {

		constexpr const char* WALK = R"({
"length": 1, "frameRate": 30, "loop": "Loop", "additiveReferenceTime": 0, "bakeRootMotionIntoPose": true,
"tracks": [
	{"kind": "Property", "interp": "Linear", "component": 0, "objectPath": "", "componentType": "", "name": "_localPosition",
	 "times": [0, 1], "values": [[0, 0, 0, 0], [2, 0, 0, 0]]},
	{"kind": "Event", "interp": "Step", "component": 255, "objectPath": "", "componentType": "", "name": "Footstep",
	 "times": [0.5], "values": [[1, 2, 3, 4]]}
]
})";

		constexpr const char* MENU = R"(<?xml version="1.0" encoding="UTF-8"?>
<ui version="1">
	<panel id="screen" style="width: 100%; height: 100%; flex-direction: column">
		<panel id="title" class="big">Coins: 0</panel>
		<button id="play" style="width: 200px; height: 40px" text="Play"/>
		<checkbox id="sound"/>
	</panel>
</ui>
)";

		constexpr const char* GLOW = R"({"shader": "0000000000000000-0000000000000000", "floats": {}, "colors": {}, "textures": {}})";

		str Recipe(const Guid& plate) {
			return std::format(R"({{"_type": "Shalltear.Conformance.Recipe", "servings": 4, "title": "Stew", "weight": 2.5, "steps": ["chop", "boil"],
"plate": {{"_handle": true, "pointeeType": "MaterialAsset", "assetId": "{}"}}}})",
							   plate.ToString());
		}

		str Controller(const Guid& clip) {
			return std::format(R"({{
"parameters": [
	{{"name": "Speed", "kind": 0, "default": 0}}, {{"name": "Lives", "kind": 1, "default": 3}},
	{{"name": "Grounded", "kind": 2, "default": 1}}, {{"name": "Jump", "kind": 3, "default": 0}}
],
"nodes": [{{"kind": 0, "clip": "{}", "parameterX": "", "parameterY": "", "children": []}}],
"machines": [{{"name": "Base", "parent": -1, "defaultState": 0, "anyState": []}}],
"states": [
	{{"name": "Idle", "motion": 0, "speed": 1, "speedParameter": "", "machine": 0, "transitions": [
		{{"destination": 1, "exitTime": -1, "duration": 0, "offset": 0, "syncPhase": false,
		 "conditions": [{{"parameter": "Speed", "mode": 0, "threshold": 0.5}}]}}]}},
	{{"name": "Run", "motion": 0, "speed": 1, "speedParameter": "", "machine": 0, "transitions": [
		{{"destination": 0, "exitTime": -1, "duration": 0, "offset": 0, "syncPhase": false,
		 "conditions": [{{"parameter": "Speed", "mode": 1, "threshold": 0.5}}]}}]}}
],
"layers": [{{"name": "Base", "machine": 0, "weight": 1, "blend": 0, "mask": []}}]
}})",
							   clip.ToString());
		}

#ifndef SHALLTEAR_SHARED
		TerrainImpl::IPageSource* MakeGround(const TerrainAsset&, void*) {
			auto* source = New<TerrainTest::FunctionSource>(MemTag::Scene, TerrainTest::ModelGrid(), 1);
			source->SetNormals(false, 0.0);
			source->SetTrees({TerrainTest::FixtureTree{0, 600.5, 600.5}, TerrainTest::FixtureTree{0, 610.5, 600.5}, TerrainTest::FixtureTree{0, 600.5, 640.5}});
			return source;
		}
#endif

		bool StageGround(const std::filesystem::path& root, const void* owner) {
			const TerrainImpl::TerrainGrid grid = TerrainTest::ModelGrid();
			str tiles;
#ifdef SHALLTEAR_SHARED
			(void)owner;
			TerrainTools::TileData tile;
			TerrainTest::FillModelTile(tile, grid, 0, 0);
			for (const auto& [x, z] : {std::pair{600.5, 600.5}, std::pair{610.5, 600.5}, std::pair{600.5, 640.5}}) {
				TerrainTools::TileTree& tree = tile.trees.emplace_back();
				tree.x = static_cast<u16>(x / 1024.0 * 65536.0);
				tree.z = static_cast<u16>(z / 1024.0 * 65536.0);
			}
			str error;
			std::filesystem::create_directories(root / "Assets" / "Ground");
			if (!TerrainTools::SaveTile(Path((root / "Assets" / "Ground" / "x0_z0.slterraintile").generic_string()), tile, error)) {
				return false;
			}
			AssetDatabase::ScanProjectDirectory();
			const Guid placed = AssetDatabase::LookupGuid(Path("project://Assets/Ground/x0_z0.slterraintile"));
			if (!placed.IsValid()) {
				return false;
			}
			tiles = std::format("\"0 0 {}\"", placed.ToString());
#else
			(void)root;
			TerrainImpl::RegisterSourceFactory(&MakeGround, nullptr, owner);
			AssetDatabase::ScanProjectDirectory();
#endif
			const Guid post = AssetDatabase::LookupGuid(Path("project://Assets/Post.prefab"));
			const str trees = post.IsValid() ? std::format(R"({{"_type": "TerrainTreeKind", "prefab": {{"_handle": true, "pointeeType": "PrefabAsset", "assetId": "{}"}}}})", post.ToString()) : str();
			return FileSystem::WriteTextFile(Path("project://Assets/Ground.slterrain"),
											 std::format(R"({{"_type": "TerrainAsset", "spacing": {}, "heightBase": {}, "heightStep": {}, "tilePages": {}, "trees": [{}], "tiles": [{}]}})",
														 grid.spacing, grid.heightBase, grid.heightStep, grid.tilePages, trees, tiles));
		}

	} // anonymous namespace

	StagedAssets::StagedAssets() {
		static std::atomic<u64> counter{0};
		const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
		_root = std::filesystem::temp_directory_path() / ("shalltear_csharp_conformance_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
		std::filesystem::create_directories(_root / "Assets");
		FileSystem::Mount("project", Path(_root.generic_string()));
		AssetDatabase::Initialize();

		Handle<Scene> level = SceneSystem::CreateScene("Level");
		Handle<SceneObject> tower = SceneSystem::CreateObject("Tower", level);
		SceneSystem::CreateObject("Flag", level, tower);
		SceneSystem::CreateObject("Gate", level);
		_staged = SceneSystem::SaveScene(level, Path("project://Assets/Level.scene"));
		SceneSystem::UnloadScene(level);

		Handle<Scene> bench = SceneSystem::CreateScene("Bench");
		Handle<SceneObject> unit = SceneSystem::CreateObject("Unit", bench);
		SceneSystem::CreateObject("Barrel", bench, unit);
		if (const TypeInfo* carrier = TypeRegistry::FindType(StringHash("Shalltear.Conformance.Carrier"))) {
			Handle<Component> script = unit->AddComponent(carrier);
			const Variant cargo(static_cast<i32>(7));
			_staged = script.IsValid() && SetField(script.Get(), carrier, StringHash("cargo"), &cargo) && _staged;
		} else {
			_staged = false;
		}
		_staged = SceneSystem::SavePrefab(unit, Path("project://Assets/Unit.prefab")).IsValid() && _staged;
		Handle<SceneObject> post = SceneSystem::CreateObject("Post", bench);
		if (const TypeInfo* box = TypeRegistry::FindType(StringHash("BoxCollider"))) {
			_staged = post->AddComponent(box).IsValid() && _staged;
		}
		_staged = SceneSystem::SavePrefab(post, Path("project://Assets/Post.prefab")).IsValid() && _staged;
		SceneSystem::UnloadScene(bench);
		SceneSystem::EndFrame();
		if (AssetImporterRegistry::FindByExtension(".physmat")) {
			_staged = AssetDatabase::CreateAsset(Path("project://Assets/Surface.physmat"), StringHash("PhysicsMaterial")).IsValid() && _staged;
		}
		if (AssetImporterRegistry::FindByExtension(".anim") && AssetImporterRegistry::FindByExtension(".controller")) {
			_staged = FileSystem::WriteTextFile(Path("project://Assets/Walk.anim"), WALK) && _staged;
			AssetDatabase::ScanProjectDirectory();
			const Guid walk = AssetDatabase::LookupGuid(Path("project://Assets/Walk.anim"));
			_staged = walk.IsValid() && FileSystem::WriteTextFile(Path("project://Assets/Hero.controller"), Controller(walk)) && _staged;
		}
		if (AssetImporterRegistry::FindByExtension(".slxml")) {
			_staged = FileSystem::WriteTextFile(Path("project://Assets/Menu.slxml"), MENU) && _staged;
		}
		if (AssetImporterRegistry::FindByExtension(".mat")) {
			_staged = FileSystem::WriteTextFile(Path("project://Assets/Glow.mat"), GLOW) && _staged;
		}
#ifdef SHALLTEAR_SHARED
		if (AssetImporterRegistry::FindByExtension(".png")) {
			const u8 pixels[16] = {255, 255, 255, 255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255, 255};
			Vector<u8> png;
			Buffer bytes;
			if (ImageEncoding::EncodePNG(pixels, Vec2I(2, 2), png)) {
				bytes.Allocate(png.size(), MemTag::Unknown);
				std::copy(png.begin(), png.end(), bytes.data);
			}
			_staged = bytes && FileSystem::WriteFile(Path("project://Assets/Dot.png"), bytes) && _staged;
		}
#endif
		if (AssetImporterRegistry::FindByExtension(".slterrain")) {
			_staged = StageGround(_root, this) && _staged;
		}
		AssetDatabase::ScanProjectDirectory();
		if (AssetImporterRegistry::FindByExtension(".recipe")) {
			const Guid glow = AssetDatabase::LookupGuid(Path("project://Assets/Glow.mat"));
			_staged = glow.IsValid() && FileSystem::WriteTextFile(Path("project://Assets/Soup.recipe"), Recipe(glow)) && _staged;
			AssetDatabase::ScanProjectDirectory();
		}
	}

	StagedAssets::~StagedAssets() {
#ifndef SHALLTEAR_SHARED
		TerrainImpl::UnregisterSourceFactoriesOwnedBy(this);
#endif
		AssetDatabase::CollectGarbage();
		AssetDatabase::Terminate();
		FileSystem::Unmount("project");
		std::error_code ec;
		std::filesystem::remove_all(_root, ec);
	}

} // namespace Shalltear::CSharpConformance
