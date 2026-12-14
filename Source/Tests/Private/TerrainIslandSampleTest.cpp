#include "TestsPCH.h"

#include "Checkout.h"

#include <filesystem>
#include <fstream>
#include <string>

TEST(TerrainIslandSampleTest, EveryFileIncludesOnlyUmbrellaAndHeaders) {
	const std::filesystem::path root = Checkout::Root();
	if (root.empty()) {
		GTEST_SKIP() << "checkout not found";
	}
	const std::filesystem::path source = root / "Samples" / "TerrainIsland" / "Source";
	std::error_code ec;

	size_t files = 0;
	size_t includes = 0;
	for (const auto& entry : std::filesystem::recursive_directory_iterator(source, ec)) {
		const std::filesystem::path& path = entry.path();
		if (path.extension() != ".h" && path.extension() != ".cpp") {
			continue;
		}
		++files;
		std::ifstream file(path, std::ios::binary);
		for (std::string line; std::getline(file, line);) {
			const size_t at = line.find_first_not_of(" \t");
			if (at == std::string::npos || line.compare(at, 8, "#include") != 0) {
				continue;
			}
			++includes;
			const size_t open = line.find_first_of("\"<", at);
			const size_t close = open == std::string::npos ? std::string::npos : line.find_first_of("\">", open + 1);
			const std::string target = close == std::string::npos ? line.substr(at) : line.substr(open + 1, close - open - 1);
			const bool own = close != std::string::npos && line[open] == '"' && std::filesystem::is_regular_file(path.parent_path() / target, ec);
			EXPECT_TRUE(target == "Shalltear.h" || own);
		}
	}
	EXPECT_GT(files, 0u) << source.generic_string();
	EXPECT_GE(includes, files) << source.generic_string();
}

#ifdef SHALLTEAR_SHARED

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Module.h"
#include "Shalltear/Core/Reflection.h"
#include "Shalltear/Core/Scene.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/Time.h"
#include "Shalltear/Core/Window/FrameLoop.h"

#include "Shalltear/Editor/CompileService.h"
#include "Shalltear/Editor/CookOps.h"
#include "Shalltear/Editor/CppToolchain.h"
#include "Shalltear/Editor/ScriptProjectOps.h"

#include <algorithm>
#include <chrono>
#include <thread>

using namespace Shalltear;
namespace fs = std::filesystem;

namespace {

	constexpr f64 FRAME_SECONDS = 1.0 / 60.0;

	class TerrainIslandSampleFixture : public ::testing::Test {
	protected:
		fs::path _root;
		str _sdkRoot;
		bool _jobs = false;

		void SetUp() override {
			_sdkRoot = ScriptProjectOps::GetSDKRoot();
			if (_sdkRoot.empty()) {
				GTEST_SKIP() << "no Shalltear CMake package found";
			}
			CppToolchain::DiscoveryOptions discovery;
			discovery.sdkRoot = _sdkRoot;
			if (CppToolchain::ToolchainInfo toolchain = CppToolchain::Discover(discovery); !toolchain.IsComplete()) {
				GTEST_SKIP() << "toolchain incomplete:\n"
							 << CppToolchain::Describe(toolchain);
			}
			const fs::path sample = Checkout::Find("Samples/TerrainIsland");
			ASSERT_FALSE(sample.empty());

			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = fs::temp_directory_path() / ("shalltear_island_" + std::to_string(stamp));
			fs::create_directories(_root);
			for (const char* part : {"Assets", "BuildProfiles", "Source"}) {
				fs::copy(sample / part, _root / part, fs::copy_options::recursive);
			}
			for (const char* file : {"Project.ini", "ProjectSettings.ini", "CMakeLists.txt", "CMakePresets.json"}) {
				fs::copy_file(sample / file, _root / file);
			}

			if (JobSystem::GetWorkerCount() == 0) {
				JobSystem::Initialize();
				_jobs = true;
			}
			FileSystem::Mount("engine", Path(Checkout::Find("EngineAssets").generic_string()));
			FileSystem::Mount("project", Path(_root.generic_string()));
			SettingsPaths paths;
			paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			paths.user = Path((_root / "UserSettings.ini").generic_string());
			paths.userProject = Path((_root / "UserProjectSettings.ini").generic_string());
			Settings::Initialize(paths);
			TypeRegistry::InitializePrimitives();
			SceneSystem::Initialize();
			ModuleSystem::Initialize();
			for (const char* package : {"Physics3D" SLT_TEST_DLL_SUFFIX, "Terrain" SLT_TEST_DLL_SUFFIX, "TerrainPhysics3D" SLT_TEST_DLL_SUFFIX}) {
				ASSERT_TRUE(ModuleSystem::IsLoaded(ModuleSystem::Load(Path(package), ModuleLoadPolicy::InPlace))) << package;
			}
			AssetDatabase::Initialize();
			AssetDatabase::ScanProjectDirectory();

			ScriptProjectOps::ScaffoldOptions options;
			options.moduleName = "TerrainIsland";
			options.sdkRoot = _sdkRoot;
			options.editorExecutable = ScriptProjectOps::GetEditorExecutablePath();
			ScriptProjectOps::ScaffoldResult regenerated;
			ASSERT_TRUE(ScriptProjectOps::RegenerateProjectFiles(_root.generic_string(), options, regenerated));

			CompileService service;
			service.RefreshToolchain();
			CompileRequest request;
			request.projectPath = _root.generic_string();
			request.enabledPackages = {str("dev.shalltear.physics3d"), str("dev.shalltear.terrain"), str("dev.shalltear.terrain.physics3d")};
			ASSERT_TRUE(service.RequestCompile(request));
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(300);
			while (service.IsBusy() && std::chrono::steady_clock::now() < deadline) {
				service.PumpMainThread();
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
			}
			service.PumpMainThread();
			if (service.GetState() != CompileState::Succeeded) {
				str diagnostics;
				for (const CompilerDiagnostic& diagnostic : service.GetDiagnostics()) {
					diagnostics += diagnostic.raw + "\n";
				}
				FAIL() << "sample code doesn't compile with this SDK:\n"
					   << diagnostics;
			}
			const str module = ScriptProjectOps::GetModuleBinaryPath(_root.generic_string(), str(ScriptProjectOps::GetActiveConfigName()));
			ASSERT_TRUE(ModuleSystem::IsLoaded(ModuleSystem::Load(Path(module))));
		}

		void TearDown() override {
			if (_root.empty()) {
				return;
			}
			SceneSystem::Terminate();
			ModuleSystem::Terminate();
			AssetDatabase::Terminate();
			Settings::Terminate();
			FileSystem::Unmount("project");
			FileSystem::Unmount("engine");
			if (_jobs) {
				JobSystem::Terminate();
			}
			std::error_code ec;
			fs::remove_all(_root, ec);
		}

		void RunFrame(FixedTimestep& fixed) {
			Time::BeginFrame(FRAME_SECONDS);
			SceneSystem::BeginFrame();
			const FrameTime& frame = Time::GetFrame();
			fixed.Configure(frame.fixedDeltaTime, frame.maximumDeltaTime);
			const u32 steps = fixed.Advance(frame.ComputeGameDelta());
			FrameStageArgs args;
			for (FrameStage stage : FRAME_STAGES) {
				if (stage == FrameStage::FixedUpdate) {
					for (u32 i = 0; i < steps; ++i) {
						FrameStages::Run(stage, args);
					}
				} else if (stage != FrameStage::Render) {
					FrameStages::Run(stage, args);
				}
			}
			AssetDatabase::CollectGarbage();
		}

		void RunSeconds(FixedTimestep& fixed, f64 seconds) {
			for (f64 elapsed = 0.0; elapsed < seconds; elapsed += FRAME_SECONDS) {
				RunFrame(fixed);
			}
		}

		bool RestsWithin(FixedTimestep& fixed, SceneObject& player, f32 low, f32 high, f64 limit) {
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<f64>(limit);
			f32 previous = player.GetWorldPosition().y;
			u32 still = 0;
			while (std::chrono::steady_clock::now() < deadline) {
				RunSeconds(fixed, 0.25);
				const f32 now = player.GetWorldPosition().y;
				still = std::abs(now - previous) < 0.01f ? still + 1 : 0;
				previous = now;
				if (still >= 4) {
					return now >= low && now <= high;
				}
			}
			return false;
		}
	};

} // anonymous namespace

TEST_F(TerrainIslandSampleFixture, PlayerWalksIntoTheCave) {
	Time::FrameScope clock{FrameTime{}};
	FixedTimestep fixed(Time::GetFrame().fixedDeltaTime, Time::GetFrame().maximumDeltaTime);
	ASSERT_TRUE(SceneSystem::LoadSceneByGuid(AssetDatabase::LookupGuid(Path("project://Assets/Scenes/Island.scene"))).IsValid());
	Scene* island = SceneSystem::GetPrimaryScene().Get();
	ASSERT_NE(island, nullptr);
	Handle<SceneObject> player = island->FindObjectByName("Player");
	Handle<SceneObject> cave = island->FindObjectByName("Cave");
	ASSERT_TRUE(player.IsValid() && cave.IsValid());
	const TypeInfo* walker = TypeRegistry::FindType(StringHash("IslandPlayer"));
	ASSERT_NE(walker, nullptr);
	bool found = false;
	for (u32 i = 0; i < player->GetComponentCount(); ++i) {
		Component* candidate = player->GetComponentAt(i).Get();
		found = found || (candidate && TypeRegistry::IsDerivedFrom(candidate->GetType(), walker));
	}
	ASSERT_TRUE(found);

	const f32 start = player->GetWorldPosition().y;
	EXPECT_TRUE(RestsWithin(fixed, *player, start - 0.6f, start + 0.1f, 30.0)) << player->GetWorldPosition().y << " from " << start;

	const Vec3 hole = cave->GetWorldPosition();
	player->SetWorldPosition(hole + Vec3(0.0f, 0.5f, 0.0f));
	EXPECT_TRUE(RestsWithin(fixed, *player, hole.y - 12.5f, hole.y - 11.0f, 30.0)) << player->GetWorldPosition().y << " under " << hole.y;
}

TEST_F(TerrainIslandSampleFixture, BuildShipsTheIsland) {
	Vector<Guid> roots{GetMemoryResource(MemTag::Editor)};
	roots.push_back(AssetDatabase::LookupGuid(Path("project://Assets/Scenes/Island.scene")));
	CookOps::CookClosure closure;
	str error;
	ASSERT_TRUE(CookOps::ComputeClosure(roots, closure, error)) << error;
	for (const char* path : {"Assets/Terrain/Island.slterrain", "Assets/Terrain/Island/x0_z0.slterraintile", "Assets/Terrain/Island/x1_z1.slterraintile",
							 "Assets/Terrain/Sand.slterrainlayer", "Assets/Terrain/Snow.slterrainlayer", "Assets/Textures/GrassBlade.tga",
							 "Assets/Prefabs/Tree.prefab", "Assets/Materials/Leaves.mat", "Assets/Materials/CaveRock.mat"}) {
		const Guid guid = AssetDatabase::LookupGuid(Path(str("project://") + path));
		ASSERT_TRUE(guid.IsValid()) << path;
		EXPECT_NE(std::find(closure.assets.begin(), closure.assets.end(), guid), closure.assets.end()) << path;
	}
	const Guid rock = AssetDatabase::LookupGuid(Path("project://Assets/Textures/Rock.tga"));
	ASSERT_TRUE(rock.IsValid());
	EXPECT_EQ(std::find(closure.assets.begin(), closure.assets.end(), rock), closure.assets.end());
}

#endif
