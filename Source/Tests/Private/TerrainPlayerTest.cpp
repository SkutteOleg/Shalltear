#include "TestsPCH.h"

#if defined(SHALLTEAR_SHARED)

#include "DeviceLossHarness.h"
#include "ScopedSettingsStore.h"
#include "TerrainFixtures.h"
#include "TestImages.h"
#include "TestPlatform.h"

#include "Android/AndroidBundle.h"
#include "Android/AndroidSteps.h"
#include "Asset/PakReader.h"
#include "Targets/AndroidTarget.h"
#include "Targets/WebTarget.h"
#include "Web/WebToolchain.h"
#include "ZipWriter.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/BuildInfo.h"
#include "Shalltear/Core/Config.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Module/ModuleSystem.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/StringHash.h"

#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/CompileService.h"
#include "Shalltear/Editor/ScriptProjectOps.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <thread>

using namespace Shalltear;
using namespace TerrainTest;

namespace {

	namespace fs = std::filesystem;

	constexpr const char* PROBE = "SHALLTEAR_TERRAIN_PROBE";
	constexpr const char* DRAWN = "SHALLTEAR_TERRAIN_DRAWN";
	constexpr const char* DETAILS = "SHALLTEAR_TERRAIN_DETAILS";
	constexpr const char* TREES = "SHALLTEAR_TERRAIN_TREES";
	constexpr f32 PROBE_X = 300.5f;
	constexpr f32 PROBE_Z = 300.25f;
	constexpr i32 TILES = 2;
	constexpr u32 TILE_PAGES = 2;

	constexpr const char* PROBE_SOURCE = R"(#include "Shalltear.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Physics3D/CharacterController.h"
#include "Shalltear/Physics3D/Physics.h"
#include "Shalltear/Terrain/Terrain.h"

using namespace Shalltear;

namespace {

	u32 _frames = 0;
	u32 _drawn = 0;
	u32 _details = 0;
	bool _answered = false;
	bool _treesReported = false;
	bool _walkReported = false;
	u32 _walked = 0;
	Vec3 _treeBase;
	Handle<SceneObject> _walker;
	bool _reported = false;
	bool _detailsReported = false;

	void OnEndFrame(const FrameStageArgs&, void*) {
		++_frames;
		_drawn = std::max(_drawn, RenderSystem::GetStats().proceduralDrawn);
		Terrain* terrain = Terrain::GetEnabledCount() > 0 ? Terrain::GetEnabled(0) : nullptr;
		const Vec3 at(300.5f, 0.0f, 300.25f);
		f32 height = 0.0f;
		RaycastHit hit;
		if (!_answered && terrain && terrain->SampleHeight(at, height) &&
			Physics::Raycast(Ray(Vec3(at.x, 400.0f, at.z), Vec3(0.0f, -1.0f, 0.0f)), hit)) {
			_answered = true;
			SLT_LOG_INFO("TerrainProbe", "SHALLTEAR_TERRAIN_PROBE height={:.4f} ray={:.4f}", height, hit.point.y);
		}
		_details = terrain ? std::max(_details, terrain->GetDetailInstanceCount()) : _details;
		if (!_detailsReported && (_details > 0 || _frames == 240)) {
			_detailsReported = true;
			SLT_LOG_INFO("TerrainProbe", "SHALLTEAR_TERRAIN_DETAILS {}", _details);
		}
		if (!_treesReported && terrain) {
			Vector<TerrainTree> found{GetMemoryResource(MemTag::Scene)};
			terrain->FindTrees(Vec3(210.5f, 0.0f, 200.5f), 20.0f, found);
			f32 ground = 0.0f;
			RaycastHit top;
			const bool hit = !found.empty() && terrain->SampleHeight(found[0].position, ground) &&
							 Physics::Raycast(Ray(found[0].position + Vec3(0.0f, 50.0f, 0.0f), Vec3(0.0f, -1.0f, 0.0f)), top);
			if ((hit && top.point.y > ground + 1.0f) || _frames == 240) {
				_treesReported = true;
				_treeBase = found.empty() ? Vec3(0.0f, -10000.0f, 0.0f) : found[0].position;
				SLT_LOG_INFO("TerrainProbe", "SHALLTEAR_TERRAIN_TREES count={} top={:.4f}", found.size(), hit ? top.point.y - ground : 0.0f);
			}
		}
		if (_treesReported && !_walkReported && _treeBase.y > -1000.0f) {
			if (!_walker.IsValid()) {
				_walker = SceneSystem::CreateObject("Walker");
				_walker->SetWorldPosition(_treeBase + Vec3(-3.0f, 1.2f, 0.0f));
				Handle<CharacterController> body = _walker->AddComponent<CharacterController>();
				body->SetRadius(0.4f);
				body->SetHeight(1.8f);
			} else if (CharacterController* body = _walker->GetComponent<CharacterController>().Get()) {
				body->Move(Vec3(0.1f, -0.05f, 0.0f));
				if (++_walked == 60) {
					_walkReported = true;
					SLT_LOG_INFO("TerrainProbe", "SHALLTEAR_TERRAIN_WALK gap={:.4f}", _treeBase.x - _walker->GetWorldPosition().x);
				}
			}
		}
		if (!_reported && (_drawn > 0 || _frames == 240)) {
			_reported = true;
			SLT_LOG_INFO("TerrainProbe", "SHALLTEAR_TERRAIN_DRAWN {}", _drawn);
		}
	}

	void RegisterExtensions(const void* owner) {
		FrameStages::Register(FrameStage::EndFrame, FrameStagePosition::Normal, &OnEndFrame, nullptr, owner);
	}

}

SLT_IMPLEMENT_CORE_EXTENSIONS(&RegisterExtensions)
)";

	str Hex(std::string_view name) {
		return std::format("{:016x}", StringHash(name).GetValue());
	}

	str Handle(std::string_view type, const Guid& guid) {
		return std::format(R"({{"_handle": true, "pointeeType": "{}", "assetId": "{}"}})", type, guid.ToString());
	}

	str ObjectRow(u32 id, std::string_view name, std::string_view position, const str& components) {
		return std::format("\t\t{{\n\t\t\t\"id\": {},\n\t\t\t\"parent\": 0,\n\t\t\t\"type\": \"{}\",\n\t\t\t\"fields\": {{\"_type\": \"SceneObject\", \"name\": \"{}\", "
						   "\"_activeSelf\": true, \"_localPosition\": {}, \"_localRotation\": [0.3826834, 0, 0, 0.9238795], \"_localScale\": [1, 1, 1]}},\n"
						   "\t\t\t\"components\": [{}]\n\t\t}}",
						   id, Hex("SceneObject"), name, position, components);
	}

	str SceneText(const Guid& terrain) {
		const str camera = std::format(R"({{"id": 2, "type": "{}", "fields": {{"_type": "Camera", "_enabledSelf": true, "_farPlane": 4000}}}})", Hex("Camera"));
		const str ground = std::format(R"({{"id": 4, "type": "{}", "fields": {{"_type": "Terrain", "_enabledSelf": true, "_asset": {}}}}})", Hex("Terrain"),
									   Handle("TerrainAsset", terrain));
		const str collider =
			std::format(R"({{"id": 5, "type": "{}", "fields": {{"_type": "TerrainCollider", "_enabledSelf": true, "_mode": "Everything"}}}})", Hex("TerrainCollider"));
		return std::format("{{\n\t\"_type\": \"Scene\",\n\t\"formatVersion\": 1,\n\t\"engineHash\": \"{:016x}\",\n\t\"name\": \"Main\",\n\t\"nextLocalId\": 6,\n"
						   "\t\"objects\": [\n{},\n{}\n\t]\n}}\n",
						   BuildInfo::GetEngineHash(), ObjectRow(1, "Camera", "[300, 160, 120]", camera), ObjectRow(3, "Ground", "[0, 0, 0]", ground + ", " + collider));
	}

	str TreePrefabText(const Guid& mesh, const Guid& material) {
		const str box = std::format(R"({{"id": 2, "type": "{}", "fields": {{"_type": "BoxCollider", "_enabledSelf": true, "_center": [0, 2, 0], "_size": [1, 4, 1]}}}})", Hex("BoxCollider"));
		const str renderer = std::format(R"({{"id": 4, "type": "{}", "fields": {{"_type": "MeshRenderer", "_enabledSelf": true, "_mesh": {}, "_materials": [{}]}}}})",
										 Hex("MeshRenderer"), Handle("MeshAsset", mesh), Handle("MaterialAsset", material));
		const str root = std::format(R"({{"id": 1, "parent": 0, "type": "{}", "fields": {{"_type": "SceneObject", "name": "Tree", "_activeSelf": true, "_localPosition": [0, 0, 0], "_localRotation": [0, 0, 0, 1], "_localScale": [1, 1, 1]}}, "components": [{}]}})",
									 Hex("SceneObject"), box);
		const str trunk = std::format(R"({{"id": 3, "parent": 1, "type": "{}", "fields": {{"_type": "SceneObject", "name": "Trunk", "_activeSelf": true, "_localPosition": [0, 2, 0], "_localRotation": [0, 0, 0, 1], "_localScale": [1, 4, 1]}}, "components": [{}]}})",
									  Hex("SceneObject"), renderer);
		return std::format(R"({{"_type": "Prefab", "formatVersion": 1, "engineHash": "{:016x}", "name": "Tree", "nextLocalId": 5, "prefab": {{"base": "0000000000000000-0000000000000000", "overrides": {{}}}}, "objects": [{}, {}]}})",
						   BuildInfo::GetEngineHash(), root, trunk);
	}

	str ReadCacheValue(const fs::path& tree, std::string_view key) {
		std::ifstream stream(tree / "CMakeCache.txt");
		for (str line; std::getline(stream, line);) {
			if (line.starts_with(key)) {
				const size_t equals = line.find('=');
				return equals == str::npos ? str() : line.substr(equals + 1);
			}
		}
		return {};
	}

	str ReadText(const fs::path& file) {
		std::ifstream stream(file, std::ios::binary);
		return str(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
	}

	str FindStaticSibling(std::string_view config) {
		const fs::path tree = fs::path(ScriptProjectOps::GetEditorExecutablePath()).parent_path().parent_path();
		const str own = ReadText(tree / "ShalltearConfig.cmake");
		const size_t at = own.find("set(SHALLTEAR_COMPILER_TARGET ");
		const str target = at == str::npos ? str() : own.substr(at, own.find('\n', at) - at);
		std::error_code ec;
		for (const fs::directory_entry& entry : fs::directory_iterator(tree.parent_path(), ec)) {
			if (!entry.is_directory(ec) || entry.path() == tree) {
				continue;
			}
			const str package = ReadText(entry.path() / "ShalltearConfig.cmake");
			if (package.find("set(SHALLTEAR_LINK_MODE \"STATIC\")") != str::npos && ReadCacheValue(entry.path(), "CMAKE_BUILD_TYPE:") == config &&
				package.find(target) != str::npos && fs::is_regular_file(entry.path() / "lib" / "Terrain.a", ec)) {
				return entry.path().generic_string();
			}
		}
		return {};
	}

	struct Suite {
		fs::path root;
		fs::path project;
		str config;
		str skip;
		str editor;
		std::unique_ptr<ScopedUserDataDirectory> userData;
		int buildExit = -1;
		str buildLog;
		int playerExit = -1;
		str playerLog;
		Guid terrain;
		Vector<Guid> tiles{GetMemoryResource(MemTag::Debug)};
		Guid tree;
	};

	Suite* _suite = nullptr;

	bool WriteTiles(const fs::path& folder) {
		const TerrainImpl::TerrainGrid grid = ModelGrid(TILE_PAGES);
		fs::create_directories(folder);
		TerrainTools::TileData tile;
		str error;
		for (i32 z = 0; z < TILES; ++z) {
			for (i32 x = 0; x < TILES; ++x) {
				FillModelTile(tile, grid, x, z);
				AddModelPlanes(tile, x, z);
				tile.details.clear();
				for (u16 kind = 0; kind < 2; ++kind) {
					TerrainTools::TileDetailDensity& plane = tile.details.emplace_back();
					plane.kind = kind;
					plane.density.assign(static_cast<size_t>(tile.GetSide()) * tile.GetSide(), u8{255});
				}
				if (x == 1 && z == 1) {
					const u32 side = tile.GetSide();
					tile.holes.assign(static_cast<size_t>(side) * side, u8{0});
					for (u32 row = 200; row < 240; ++row) {
						std::fill_n(tile.holes.begin() + static_cast<std::ptrdiff_t>(row * side + 200), 40, u8{255});
					}
				}
				tile.trees.clear();
				for (u32 at = 0; x == 0 && z == 0 && at < 3; ++at) {
					TerrainTools::TileTree& tree = tile.trees.emplace_back();
					tree.x = static_cast<u16>((200.5 + 10.0 * at) / 512.0 * 65536.0);
					tree.z = static_cast<u16>(200.5 / 512.0 * 65536.0);
				}
				if (!TerrainTools::SaveTile(Path((folder / TileFileName(x, z)).generic_string()), tile, error)) {
					return false;
				}
			}
		}
		return true;
	}

	bool StageAssets(const fs::path& project, Guid& outTerrain, Vector<Guid>& outTiles, Guid& outTree) {
		if (!WriteTiles(project / "Assets" / "World" / "Ground")) {
			return false;
		}
		Vector<u8> pixels{GetMemoryResource(MemTag::Debug)};
		for (u32 at = 0; at < 32 * 32; ++at) {
			const u8 texel[4] = {40, static_cast<u8>(120 + at % 64), 60, 255};
			pixels.insert(pixels.end(), std::begin(texel), std::end(texel));
		}
		TestImages::WriteTGA(project / "Assets" / "World" / "Grass.tga", 32, 32, pixels.data());

		SettingsPaths paths;
		paths.project = Path((project.parent_path() / "StageSettings.ini").generic_string());
		paths.user = Path((project.parent_path() / "StageUser.ini").generic_string());
		paths.userProject = Path((project.parent_path() / "StageUserProject.ini").generic_string());
		TypeRegistry::InitializePrimitives();
		Settings::Initialize(paths);
		ModuleSystem::Initialize();
		const ModuleHandle terrain = ModuleSystem::Load(Path("Terrain" SLT_TEST_DLL_SUFFIX), ModuleLoadPolicy::InPlace);
		FileSystem::Mount("project", Path(project.generic_string()));
		FileSystem::Mount("engine", Path(DeviceLossTest::RepoDir("EngineAssets").generic_string()));
		AssetDatabase::Initialize();
		AssetDatabase::ScanProjectDirectory();
		const Guid cube = AssetDatabase::LookupGuid(Path("engine://Meshes/Cube.primitive"));
		const Guid white = AssetDatabase::LookupGuid(Path("engine://Materials/Default.mat"));
		std::ofstream(project / "Assets" / "World" / "Tree.prefab", std::ios::binary) << TreePrefabText(cube, white);
		const Guid lit = AssetDatabase::LookupGuid(Path("engine://Shaders/Lit.hlsl"));
		FileSystem::WriteTextFile(Path("project://Assets/World/Rock.mat"), std::format(R"({{"shader": "{}"}})", lit.ToString()));
		const Guid grass = AssetDatabase::LookupGuid(Path("project://Assets/World/Grass.tga"));
		for (u32 index = 0; index < 3; ++index) {
			const str texture = index == 0 ? str(", \"color\": ") + Handle("TextureAsset", grass) : str();
			FileSystem::WriteTextFile(Path(std::format("project://Assets/World/Layer{}.slterrainlayer", index)),
									  std::format(R"({{"_type": "TerrainLayer", "surface": "Ground{}"{}}})", index, texture));
		}
		AssetDatabase::ScanProjectDirectory();
		str tiles;
		str layers;
		outTree = AssetDatabase::LookupGuid(Path("project://Assets/World/Tree.prefab"));
		const Guid rock = AssetDatabase::LookupGuid(Path("project://Assets/World/Rock.mat"));
		bool found = grass.IsValid() && cube.IsValid() && white.IsValid() && outTree.IsValid() && lit.IsValid() && rock.IsValid() && ModuleSystem::IsLoaded(terrain);
		for (i32 z = 0; z < TILES; ++z) {
			for (i32 x = 0; x < TILES; ++x) {
				const Guid guid = AssetDatabase::LookupGuid(Path(std::format("project://Assets/World/Ground/{}", TileFileName(x, z))));
				found = found && guid.IsValid();
				outTiles.push_back(guid);
				tiles += std::format("{}\"{} {} {}\"", tiles.empty() ? "" : ", ", x, z, guid.ToString());
			}
		}
		for (u32 index = 0; index < 3; ++index) {
			const Guid guid = AssetDatabase::LookupGuid(Path(std::format("project://Assets/World/Layer{}.slterrainlayer", index)));
			found = found && guid.IsValid();
			layers += std::format("{}{}", layers.empty() ? "" : ", ", Handle("TerrainLayer", guid));
		}
		const TerrainImpl::TerrainGrid grid = ModelGrid(TILE_PAGES);
		FileSystem::WriteTextFile(
			Path("project://Assets/World/Ground.slterrain"),
			std::format(R"({{"_type": "TerrainAsset", "spacing": {}, "heightBase": {}, "heightStep": {}, "tilePages": {}, "layers": [{}], "details": [{{"_type": "TerrainDetail", "texture": {}}}, {{"_type": "TerrainDetail", "mode": "Mesh", "mesh": {}, "material": {}, "density": 0.1}}], "trees": [{{"_type": "TerrainTreeKind", "prefab": {}}}], "tiles": [{}]}})",
						grid.spacing, grid.heightBase, grid.heightStep, grid.tilePages, layers, Handle("TextureAsset", grass), Handle("MeshAsset", cube), Handle("MaterialAsset", rock), Handle("PrefabAsset", outTree), tiles));
		AssetDatabase::ScanProjectDirectory();
		const Guid ground = AssetDatabase::LookupGuid(Path("project://Assets/World/Ground.slterrain"));
		found = found && ground.IsValid();
		outTerrain = ground;
		fs::create_directories(project / "Assets" / "Scenes");
		std::ofstream(project / "Assets" / "Scenes" / "Main.scene", std::ios::binary) << SceneText(ground);
		AssetDatabase::ScanProjectDirectory();
		found = found && AssetDatabase::LookupGuid(Path("project://Assets/Scenes/Main.scene")).IsValid();
		AssetDatabase::Terminate();
		FileSystem::Unmount("engine");
		FileSystem::Unmount("project");
		ModuleSystem::Unload(terrain);
		ModuleSystem::Terminate();
		Settings::Terminate();
		return found;
	}

	f32 ExpectedHeight() {
		return static_cast<f32>(ModelHeight(PROBE_X, PROBE_Z));
	}

	bool ParseProbe(const str& log, f32& outHeight, f32& outRay) {
		const size_t at = log.find(str(PROBE) + " height=");
		if (at == str::npos) {
			return false;
		}
		return std::sscanf(log.c_str() + at, "SHALLTEAR_TERRAIN_PROBE height=%f ray=%f", &outHeight, &outRay) == 2;
	}

	u32 ParseDrawn(const str& log) {
		const size_t at = log.find(str(DRAWN) + " ");
		u32 drawn = 0;
		return at != str::npos && std::sscanf(log.c_str() + at, "SHALLTEAR_TERRAIN_DRAWN %u", &drawn) == 1 ? drawn : 0u;
	}

	bool ParseWalk(const str& log, f32& outGap) {
		const size_t at = log.find("SHALLTEAR_TERRAIN_WALK gap=");
		return at != str::npos && std::sscanf(log.c_str() + at, "SHALLTEAR_TERRAIN_WALK gap=%f", &outGap) == 1;
	}

	bool ParseTrees(const str& log, u32& outCount, f32& outTop) {
		const size_t at = log.find(str(TREES) + " count=");
		return at != str::npos && std::sscanf(log.c_str() + at, "SHALLTEAR_TERRAIN_TREES count=%u top=%f", &outCount, &outTop) == 2;
	}

	u32 ParseDetails(const str& log) {
		const size_t at = log.find(str(DETAILS) + " ");
		u32 details = 0;
		return at != str::npos && std::sscanf(log.c_str() + at, "SHALLTEAR_TERRAIN_DETAILS %u", &details) == 1 ? details : 0u;
	}

	class TerrainPlayerTest : public ::testing::Test {
	protected:
		static void SetUpTestSuite() {
			_suite = new Suite();
			Suite& suite = *_suite;
			suite.config = str(ScriptProjectOps::GetActiveConfigName());
			const str staticTree = FindStaticSibling(suite.config);
			if (staticTree.empty()) {
				suite.skip = "no sibling static " + suite.config + " tree with the terrain package";
				return;
			}
			suite.editor = Path(ScriptProjectOps::GetEditorExecutablePath()).GetDirectory() + "/Shalltear" SLT_TEST_EXE_SUFFIX;
			std::error_code ec;
			if (!fs::is_regular_file(fs::path(suite.editor), ec)) {
				suite.skip = "no editor exe (" + suite.editor + ")";
				return;
			}
			suite.root = fs::temp_directory_path() / ("slt_terrain_player_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
			suite.project = suite.root / "Terrain Probe";
			fs::create_directories(suite.project / "Assets");
			suite.userData = std::make_unique<ScopedUserDataDirectory>(suite.root / "UserData");
			fs::create_directories(suite.root / "UserData" / "Shalltear");
			std::ofstream(suite.root / "UserData" / "Shalltear" / "UserSettings.ini", std::ios::binary) << "[Editor/Build]\nstaticSDKRoot = " << staticTree << "\n";

			Config projectFile;
			projectFile.SetString("Project", "name", "TerrainProbe");
			ASSERT_TRUE(projectFile.Save(Path(suite.project.generic_string() + "/Project.ini")));
			Config settings;
			settings.SetString("Packages", "enabled", "dev.shalltear.physics3d;dev.shalltear.terrain;dev.shalltear.terrain.physics3d");
			settings.SetI64("Packages", "format", 2);
			settings.SetI64("Terrain", "layerTextureSize", 64);
			settings.SetI64("Terrain", "mobileLayerTextureSize", 64);
			ASSERT_TRUE(settings.Save(Path(suite.project.generic_string() + "/ProjectSettings.ini")));
			ScriptProjectOps::ScaffoldOptions scaffold;
			scaffold.moduleName = "TerrainProbe";
			scaffold.sdkRoot = ScriptProjectOps::GetSDKRoot();
			scaffold.editorExecutable = suite.editor;
			scaffold.includeStarterComponent = false;
			ScriptProjectOps::ScaffoldResult scaffolded;
			FileSystem::Mount("engine", Path(DeviceLossTest::RepoDir("EngineAssets").generic_string()));
			const bool written = ScriptProjectOps::ScaffoldScriptProject(suite.project.generic_string(), scaffold, scaffolded);
			FileSystem::Unmount("engine");
			ASSERT_TRUE(written);
			std::ofstream(suite.project / "Source" / "QueryProbe.cpp", std::ios::binary) << PROBE_SOURCE;
			{
				CompileService service;
				service.RefreshToolchain();
				CompileRequest request;
				request.projectPath = suite.project.generic_string();
				for (const char* package : {"dev.shalltear.physics3d", "dev.shalltear.terrain", "dev.shalltear.terrain.physics3d"}) {
					request.enabledPackages.push_back(package);
				}
				ASSERT_TRUE(service.RequestCompile(request));
				const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(300);
				while (service.IsBusy() && std::chrono::steady_clock::now() < deadline) {
					service.PumpMainThread();
					std::this_thread::sleep_for(std::chrono::milliseconds(20));
				}
				service.PumpMainThread();
				str diagnostics;
				for (const CompilerDiagnostic& diagnostic : service.GetDiagnostics()) {
					diagnostics += diagnostic.raw + "\n";
				}
				ASSERT_EQ(service.GetState(), CompileState::Succeeded) << diagnostics;
			}
			ASSERT_TRUE(StageAssets(suite.project, suite.terrain, suite.tiles, suite.tree));
			for (const char* name : {"Game", "Server"}) {
				BuildProfile profile;
				profile.name = name;
				profile.target = str(SLT_TEST_HOST_TARGET) + (std::string_view(name) == "Server" ? "Server" : "");
				profile.SetList("scenes", Vector<str>{"Assets/Scenes/Main.scene"});
				profile.SetString("configuration", suite.config);
				ASSERT_TRUE(BuildProfileOps::SaveProfile(BuildProfileOps::GetProfilePath(suite.project.generic_string(), name), profile));
			}
			suite.buildLog = Build("Game", suite.buildExit);
			if (suite.buildExit == 0) {
				suite.playerLog = TestPlatform::RunCommand("\"" + Player("Game").generic_string() + "\" --frames 300 --screen-fullscreen 0 --screen-width 160 --screen-height 120", suite.playerExit);
			}
		}

		static void TearDownTestSuite() {
			if (_suite) {
				_suite->userData.reset();
				std::error_code ec;
				fs::remove_all(_suite->root, ec);
				delete _suite;
				_suite = nullptr;
			}
		}

		void SetUp() override {
			ASSERT_NE(_suite, nullptr);
			if (!_suite->skip.empty()) {
				GTEST_SKIP() << _suite->skip;
			}
			ASSERT_EQ(_suite->buildExit, 0) << _suite->buildLog;
		}

		static str Build(const char* profile, int& outExitCode) {
			return TestPlatform::RunCommand("\"" + _suite->editor + "\" --project \"" + _suite->project.generic_string() + "\" --build " + profile, outExitCode);
		}

		static fs::path Player(const char* profile) {
			return _suite->project / "Builds" / profile / ("TerrainProbe" SLT_TEST_PLAYER_SUFFIX);
		}

		static str BuildAndroid(int& outExitCode, std::string_view run) {
			BuildProfile profile;
			profile.name = "Phone";
			profile.target = str(AndroidTarget::Id);
			profile.SetList("scenes", Vector<str>{"Assets/Scenes/Main.scene"});
			profile.SetString("configuration", _suite->config);
			profile.SetString("architecture", "x86_64");
			profile.SetString("packageName", "dev.shalltear.terrainprobe");
			EXPECT_TRUE(BuildProfileOps::SaveProfile(BuildProfileOps::GetProfilePath(_suite->project.generic_string(), "Phone"), profile));
			str command = "\"" + _suite->editor + "\" --project \"" + _suite->project.generic_string() + "\" --build Phone";
			if (!run.empty()) {
				command += std::format(" --run {} --frames 600", run);
			}
			return TestPlatform::RunCommand(command, outExitCode);
		}

		static void ExpectTrees(const str& log) {
			u32 count = 0;
			f32 top = 0.0f;
			ASSERT_TRUE(ParseTrees(log, count, top)) << log;
			EXPECT_EQ(count, 3u) << log;
			EXPECT_NEAR(top, 4.0f, 0.05f) << log;
			f32 gap = 0.0f;
			ASSERT_TRUE(ParseWalk(log, gap)) << log;
			EXPECT_GT(gap, 0.8f) << log;
			EXPECT_LT(gap, 1.1f) << log;
		}

		static void ExpectDetails(const str& log) {
			EXPECT_GT(ParseDetails(log), 0u) << log;
			EXPECT_EQ(log.find("can't be loaded"), str::npos) << log;
		}

		static void ExpectAnswers(const str& log) {
			f32 height = 0.0f;
			f32 ray = 0.0f;
			ASSERT_TRUE(ParseProbe(log, height, ray)) << log;
			EXPECT_NEAR(height, ExpectedHeight(), 0.05f) << log;
			EXPECT_NEAR(ray, height, 0.02f) << log;
		}
	};

} // anonymous namespace

TEST_F(TerrainPlayerTest, DrawsAndAnswers) {
	ASSERT_EQ(_suite->playerExit, 0) << _suite->playerLog;
	ExpectAnswers(_suite->playerLog);
	EXPECT_GT(ParseDrawn(_suite->playerLog), 0u) << _suite->playerLog;
	ExpectDetails(_suite->playerLog);
	ExpectTrees(_suite->playerLog);
}

TEST_F(TerrainPlayerTest, ServerAnswersQueries) {
	int exitCode = -1;
	const str log = Build("Server", exitCode);
	ASSERT_EQ(exitCode, 0) << log;
	const fs::path server = _suite->project / "Builds" / "Server" / ("TerrainProbeServer" SLT_TEST_PLAYER_SUFFIX);
	const str serverLog = TestPlatform::RunCommand("\"" + server.generic_string() + "\" --frames 120", exitCode);
	ASSERT_EQ(exitCode, 0) << serverLog;
	ExpectAnswers(serverLog);
	EXPECT_EQ(ParseDrawn(serverLog), 0u) << serverLog;
	EXPECT_EQ(ParseDetails(serverLog), 0u) << serverLog;
	ExpectTrees(serverLog);
}

TEST_F(TerrainPlayerTest, WebPlayerRunsInABrowser) {
	const std::string_view host = SLT_TEST_HOST_TARGET;
	if (host != "Windows") {
		GTEST_SKIP() << "Linux Chrome for Testing presents no WebGPU canvas from SwiftShader";
	}
	if (!WebToolchain::DiscoverInCheckout().IsComplete()) {
		GTEST_SKIP() << "Web tools are missing";
	}
	BuildProfileOps::StaticSDKProbe probe;
	BuildProfileOps::FindStaticSDKRoot(probe, WebTarget::Triple);
	if (probe.root.empty()) {
		GTEST_SKIP() << "no static SDK built for Web";
	}
	const str checkout = WebToolchain::FindCheckout();
	bool browser = false;
	std::error_code ec;
	for (fs::directory_iterator it(fs::path(checkout) / "External" / "Prebuilt" / "web" / "chrome", ec), end; !ec && it != end; it.increment(ec)) {
		browser = browser || fs::is_regular_file(it->path() / ".fetched", ec);
	}
	if (!browser) {
		GTEST_SKIP() << "no Chrome for Testing (python Scripts/fetch_prebuilt.py --web-test)";
	}
	BuildProfile profile;
	profile.name = "Page";
	profile.target = str(WebTarget::Id);
	profile.SetList("scenes", Vector<str>{"Assets/Scenes/Main.scene"});
	profile.SetString("configuration", _suite->config);
	profile.SetString("textureFamilies", "Desktop");
	ASSERT_TRUE(BuildProfileOps::SaveProfile(BuildProfileOps::GetProfilePath(_suite->project.generic_string(), "Page"), profile));
	int exitCode = -1;
	const str log = Build("Page", exitCode);
	ASSERT_EQ(exitCode, 0) << log;
	const str command = std::format("\"{}\" \"{}/Scripts/web_run.py\" \"{}\" --browser cft \"--args=--frames 300\" --timeout 180 --log \"{}/web.log\"",
									WebToolchain::FindPython(WebToolchain::DiscoverInCheckout()), checkout, (_suite->project / "Builds" / "Page").generic_string(),
									_suite->root.generic_string());
	const str output = TestPlatform::RunCommand(command, exitCode);
	EXPECT_EQ(exitCode, 0) << output;
	ExpectAnswers(output);
	EXPECT_GT(ParseDrawn(output), 0u) << output;
	ExpectDetails(output);
	ExpectTrees(output);
}

TEST_F(TerrainPlayerTest, AndroidPackageHasTheCookedTerrain) {
	const std::string_view host = SLT_TEST_HOST_TARGET;
	if (host != "Windows" && host != "Linux") {
		GTEST_SKIP() << "Android builds need a Windows or Linux host";
	}
	if (!AndroidTools::Locate().missing.empty()) {
		GTEST_SKIP() << "Android tools are missing";
	}
	int exitCode = -1;
	const str log = BuildAndroid(exitCode, {});
	if (log.find("no STATIC SDK built for Android") != str::npos) {
		GTEST_SKIP() << "no static SDK built for Android (x86_64)";
	}
	ASSERT_EQ(exitCode, 0) << log;
	Vector<u8> bytes{GetMemoryResource(MemTag::Debug)};
	str error;
	ASSERT_TRUE(AndroidBundle::ReadEntry((_suite->project / "Builds" / "Phone" / "TerrainProbe.apk").generic_string(), AndroidSteps::PackageEntry, bytes, error))
		<< error;
	PakReader reader;
	ASSERT_TRUE(reader.MountFromMemory(bytes.data(), bytes.size(), "Content.slpak", error)) << error;
	EXPECT_NE(reader.FindAsset(_suite->terrain), PAK_INVALID_INDEX);
	EXPECT_NE(reader.FindAsset(_suite->tree), PAK_INVALID_INDEX);
	for (const Guid& tile : _suite->tiles) {
		EXPECT_NE(reader.FindAsset(tile), PAK_INVALID_INDEX) << tile.ToString();
	}
}

TEST_F(TerrainPlayerTest, AndroidPlayerRunsOnADevice) {
	const str serial = TestPlatform::GetEnvironment("SLT_TEST_ANDROID_SERIAL");
	if (serial.empty()) {
		GTEST_SKIP() << "no Android device (set SLT_TEST_ANDROID_SERIAL to an emulator's or a phone's serial)";
	}
	if (!AndroidTools::Locate().missing.empty()) {
		GTEST_SKIP() << "Android tools are missing";
	}
	int exitCode = -1;
	const str log = BuildAndroid(exitCode, serial);
	ASSERT_EQ(exitCode, 0) << log;
	EXPECT_NE(log.find("exited with code 0"), str::npos) << log;
	ExpectAnswers(log);
	ExpectTrees(log);
}

#endif
