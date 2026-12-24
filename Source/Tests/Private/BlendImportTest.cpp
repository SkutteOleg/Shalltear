#include "TestsPCH.h"

#if defined(SHALLTEAR_SHARED)

#include "BlendImport.h"
#include "Checkout.h"
#include "ModelImport.h"
#include "ScopedSettingsStore.h"
#include "TestPlatform.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Scene/Prefab.h"
#include "Shalltear/Editor/ChildProcess.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	constexpr std::string_view PlainReport = "SLT_BLEND_REPORT {\"unitScale\": 1.0}";

	fs::path MakeRoot(const char* label) {
		static std::atomic<u64> counter{0};
		const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
		const fs::path root = fs::temp_directory_path() / (std::string("shalltear_") + label + "_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
		fs::create_directories(root);
		return root;
	}

	str ReadText(const fs::path& path) {
		std::ifstream stream(path, std::ios::binary);
		return str((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	}

	void WriteText(const fs::path& path, std::string_view text) {
		fs::create_directories(path.parent_path());
		std::ofstream stream(path, std::ios::binary | std::ios::trunc);
		stream.write(text.data(), static_cast<std::streamsize>(text.size()));
	}

	size_t Count(std::string_view text, std::string_view needle) {
		size_t count = 0;
		for (size_t at = text.find(needle); at != std::string_view::npos; at = text.find(needle, at + needle.size())) {
			++count;
		}
		return count;
	}

	fs::path StandIn() {
		return fs::path(FileSystem::GetExecutablePath().ToString()).parent_path() / ("ShalltearToolStandIn" SLT_TEST_EXE_SUFFIX);
	}

	class ScopedVariables {
	public:
		ScopedVariables(std::initializer_list<std::pair<const char*, str>> variables) {
			for (const auto& [name, value] : variables) {
				_previous.emplace_back(name, TestPlatform::GetEnvironment(name));
				TestPlatform::SetEnvironment(name, value);
			}
		}

		~ScopedVariables() {
			for (auto it = _previous.rbegin(); it != _previous.rend(); ++it) {
				TestPlatform::SetEnvironment(it->first.c_str(), it->second);
			}
		}

		ScopedVariables(const ScopedVariables&) = delete;
		ScopedVariables& operator=(const ScopedVariables&) = delete;
	private:
		std::vector<std::pair<std::string, str>> _previous;
	};

	class MessageSink : public ILogSink {
	public:
		void ReceiveLog(const LogEvent& event) override {
			std::lock_guard lock(_mutex);
			_joined += event.message;
			_joined += '\n';
		}
		void Flush() override {}

		str Joined() const {
			std::lock_guard lock(_mutex);
			return _joined;
		}
	private:
		mutable std::mutex _mutex;
		str _joined;
	};

	class ScopedLog {
	public:
		ScopedLog() : _sink(std::make_shared<MessageSink>()) {
			JobSystem::Initialize();
			LogManager::Initialize({false, false});
			LogManager::SetGlobalLevel(LogLevel::Trace);
			LogManager::AddSink(_sink);
		}
		~ScopedLog() { Finish(); }

		str Finish() {
			if (!_finished) {
				_finished = true;
				LogManager::Terminate();
				_captured = _sink->Joined();
				_sink.reset();
				JobSystem::Terminate();
			}
			return _captured;
		}

		ScopedLog(const ScopedLog&) = delete;
		ScopedLog& operator=(const ScopedLog&) = delete;
	private:
		std::shared_ptr<MessageSink> _sink;
		str _captured;
		bool _finished = false;
	};

	i32 FindNode(const ModelParseResult& parsed, std::string_view name) {
		for (size_t i = 0; i < parsed.nodes.size(); ++i) {
			if (parsed.nodes[i].name == name) {
				return static_cast<i32>(i);
			}
		}
		return -1;
	}

	Vec3 WorldPosition(const ModelParseResult& parsed, i32 node) {
		Mat4 world = parsed.nodes[static_cast<size_t>(node)].localMatrix;
		for (i32 parent = parsed.nodes[static_cast<size_t>(node)].parent; parent >= 0; parent = parsed.nodes[static_cast<size_t>(parent)].parent) {
			world = parsed.nodes[static_cast<size_t>(parent)].localMatrix * world;
		}
		const Vec4 origin = world * Vec4(0.0f, 0.0f, 0.0f, 1.0f);
		return Vec3(origin.x, origin.y, origin.z);
	}

	void ExpectNear(const Vec3& actual, const Vec3& expected) {
		EXPECT_NEAR(actual.x, expected.x, 1e-4f);
		EXPECT_NEAR(actual.y, expected.y, 1e-4f);
		EXPECT_NEAR(actual.z, expected.z, 1e-4f);
	}

	class BlendImportFixture : public ::testing::Test {
	protected:
		fs::path _root;
		fs::path _blender;
		fs::path _receipt;
		fs::path _script;
		std::optional<ScopedSettingsStore> _settings;
		bool _database = false;

		void SetUp() override {
			if (!TestPlatform::RunsEditor()) {
				GTEST_SKIP() << "no child processes on this platform";
			}
			const fs::path script = Checkout::Find("EngineAssets/Blender/export_scene.py");
			ASSERT_FALSE(script.empty());
			_root = MakeRoot("blend");
			_blender = _root / "tools" / ("blender" SLT_TEST_EXE_SUFFIX);
			fs::create_directories(_blender.parent_path());
			std::error_code ec;
			fs::copy_file(StandIn(), _blender, ec);
			ASSERT_FALSE(ec) << ec.message();
			_script = _root / "engine" / "Blender" / "export_scene.py";
			fs::create_directories(_script.parent_path());
			fs::copy_file(script, _script, ec);
			ASSERT_FALSE(ec) << ec.message();
			_receipt = _root / "receipt.txt";
			FileSystem::Mount("project", Path(_root.generic_string()));
			FileSystem::Mount("engine", Path((_root / "engine").generic_string()));
			_settings.emplace(_root / "settings");
			ImportPreferences* preferences = BlendImport::Preferences();
			ASSERT_NE(preferences, nullptr);
			preferences->blenderPath = _blender.generic_string();
		}

		void TearDown() override {
			if (_database) {
				AssetDatabase::Terminate();
			}
			_settings.reset();
			FileSystem::Unmount("engine");
			FileSystem::Unmount("project");
			std::error_code ec;
			if (!_root.empty()) {
				fs::remove_all(_root, ec);
			}
		}

		fs::path Source(const char* name, std::string_view bytes = "BLENDER-v405") {
			const fs::path path = _root / "Assets" / name;
			WriteText(path, bytes);
			return path;
		}

		static str Output() {
			const fs::path cube = Checkout::Find("Source/Tests/Fixtures/Graphics/cube.glb");
			return cube.generic_string();
		}

		size_t Runs() const { return Count(ReadText(_receipt), "RUN "); }

		ScopedVariables Tool(std::string_view say, std::string_view exitCode = "0", bool copy = true) const {
			return ScopedVariables{{"SLT_TEST_STAND_IN_RECEIPT", _receipt.generic_string()},
								   {"SLT_TEST_STAND_IN_COPY", copy ? Output() : str()},
								   {"SLT_TEST_STAND_IN_SAY", str(say)},
								   {"SLT_TEST_STAND_IN_EXIT", str(exitCode)}};
		}

		BlendImport::Conversion Conversion(const fs::path& source) const {
			BlendImport::Conversion conversion;
			conversion.blender = _blender.generic_string();
			conversion.script = _script.generic_string();
			conversion.source = source.generic_string();
			conversion.output = (_root / "out" / "model.glb").generic_string();
			return conversion;
		}

		ModelParseResult Parse(const fs::path& source) const { return ParseBlend(Path(source.generic_string())); }

		fs::path CacheFolder() const { return _root / "Library" / "Blender"; }
	};

	class BlendRealTest : public ::testing::Test {
	protected:
		static inline fs::path _root;
		static inline str _blender;
		static inline str _skip;
		static inline str _failure;
		static inline str _log;
		static inline std::optional<ModelParseResult> _parsed;

		static void SetUpTestSuite() {
			if (!TestPlatform::RunsEditor()) {
				_skip = "no child processes on this platform";
				return;
			}
			_root = MakeRoot("blendreal");
			FileSystem::Mount("project", Path(_root.generic_string()));
			FileSystem::Mount("engine", Path(Checkout::Find("EngineAssets").generic_string()));
			ScopedSettingsStore settings(_root / "settings");
			str error;
			_blender = BlendImport::FindBlender(BlendImport::GetDefaultSearch(), error);
			if (_blender.empty()) {
				_skip = "Blender isn't installed";
			} else {
				const fs::path scene = _root / "Assets" / "Scene.blend";
				fs::create_directories(scene.parent_path());
				const str command = std::format("{} --background --factory-startup --python-exit-code 1 --python {} -- {}", QuoteCommandArgument(_blender),
												QuoteCommandArgument(Checkout::Find("Source/Tests/Fixtures/Blender/make_scene.py").generic_string()),
												QuoteCommandArgument(scene.generic_string()));
				ChildProcess child;
				i32 code = -1;
				Vector<str> said;
				if (child.Start(command, _root.generic_string())) {
					const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(120);
					while (!child.TryFinish(code) && std::chrono::steady_clock::now() < until) {
						child.DrainLines(said);
						std::this_thread::sleep_for(std::chrono::milliseconds(5));
					}
					child.DrainLines(said);
				}
				if (code == 0 && fs::exists(scene)) {
					ScopedLog log;
					ModelParseOptions options;
					options.tracks = true;
					_parsed = ParseBlend(Path(scene.generic_string()), options);
					_log = log.Finish();
				} else {
					_failure = std::format("Blender couldn't author the scene (exit code {})", code);
					for (size_t i = said.size() > 8 ? said.size() - 8 : 0; i < said.size(); ++i) {
						_failure += "\n" + said[i];
					}
				}
			}
			FileSystem::Unmount("engine");
			FileSystem::Unmount("project");
		}

		static void TearDownTestSuite() {
			_parsed.reset();
			std::error_code ec;
			if (!_root.empty()) {
				fs::remove_all(_root, ec);
			}
		}

		void SetUp() override {
			if (!_skip.empty()) {
				GTEST_SKIP() << _skip;
			}
			ASSERT_TRUE(_failure.empty()) << _failure;
			ASSERT_TRUE(_parsed.has_value());
			ASSERT_TRUE(_parsed->success) << _parsed->error;
		}

		static const ModelMesh& MeshOf(const char* node) {
			const i32 index = FindNode(*_parsed, node);
			static const ModelMesh none;
			if (index < 0 || _parsed->nodes[static_cast<size_t>(index)].mesh < 0) {
				return none;
			}
			return _parsed->meshes[static_cast<size_t>(_parsed->nodes[static_cast<size_t>(index)].mesh)];
		}
	};

} // anonymous namespace

TEST(BlendDiscoveryTest, ConfiguredPathUsedFirst) {
	const fs::path root = MakeRoot("blendfind");
	const fs::path configured = root / "a" / BlendImport::GetExecutableName();
	const fs::path found = root / "b" / BlendImport::GetExecutableName();
	WriteText(configured, "x");
	WriteText(found, "x");
	BlendImport::Search search;
	search.configured = configured.generic_string();
	search.candidates.push_back(found.generic_string());
	str error;
	EXPECT_EQ(BlendImport::FindBlender(search, error), configured.generic_string());
	EXPECT_TRUE(error.empty()) << error;
	std::error_code ec;
	fs::remove_all(root, ec);
}

TEST(BlendDiscoveryTest, ConfiguredFolderFindsExecutable) {
	const fs::path root = MakeRoot("blendfind");
	const fs::path executable = root / "Blender 5.3" / BlendImport::GetExecutableName();
	WriteText(executable, "x");
	BlendImport::Search search;
	search.configured = (root / "Blender 5.3").generic_string();
	str error;
	EXPECT_EQ(BlendImport::FindBlender(search, error), executable.generic_string());
	std::error_code ec;
	fs::remove_all(root, ec);
}

TEST(BlendDiscoveryTest, BadConfiguredPathSkipsSearch) {
	const fs::path root = MakeRoot("blendfind");
	const fs::path found = root / "b" / BlendImport::GetExecutableName();
	WriteText(found, "x");
	BlendImport::Search search;
	search.configured = (root / "missing").generic_string();
	search.candidates.push_back(found.generic_string());
	str error;
	EXPECT_TRUE(BlendImport::FindBlender(search, error).empty());
	EXPECT_NE(error.find("Blender Path"), str::npos) << error;
	std::error_code ec;
	fs::remove_all(root, ec);
}

TEST(BlendDiscoveryTest, FirstExistingCandidateUsed) {
	const fs::path root = MakeRoot("blendfind");
	const fs::path first = root / "first" / BlendImport::GetExecutableName();
	const fs::path second = root / "second" / BlendImport::GetExecutableName();
	WriteText(first, "x");
	WriteText(second, "x");
	BlendImport::Search search;
	search.candidates.push_back((root / "missing" / BlendImport::GetExecutableName()).generic_string());
	search.candidates.push_back(first.generic_string());
	search.candidates.push_back(second.generic_string());
	str error;
	EXPECT_EQ(BlendImport::FindBlender(search, error), first.generic_string());
	std::error_code ec;
	fs::remove_all(root, ec);
}

TEST(BlendDiscoveryTest, MissingBlenderErrorMentionsPreference) {
	BlendImport::Search search;
	search.candidates.push_back((MakeRoot("blendfind") / "missing" / BlendImport::GetExecutableName()).generic_string());
	str error;
	EXPECT_TRUE(BlendImport::FindBlender(search, error).empty());
	EXPECT_NE(error.find("Blender wasn't found"), str::npos) << error;
	EXPECT_NE(error.find("Preferences > Import"), str::npos) << error;
}

TEST(BlendDiscoveryTest, PathEntriesInOrder) {
	Vector<str> out;
	BlendImport::AppendPathEntries("first;;second", ';', out);
	ASSERT_EQ(out.size(), 2u);
	EXPECT_EQ(out[0], (fs::path("first") / BlendImport::GetExecutableName()).generic_string());
	EXPECT_EQ(out[1], (fs::path("second") / BlendImport::GetExecutableName()).generic_string());
}

TEST(BlendDiscoveryTest, SteamLibraryFoldersFollowed) {
	const fs::path root = MakeRoot("blendsteam");
	WriteText(root / "steamapps" / "libraryfolders.vdf",
			  "\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"D:\\\\Games\\\\Steam Library\"\n\t\t\"label\"\t\t\"\"\n\t}\n}\n");
	Vector<str> out;
	BlendImport::AppendSteamLibraries(root, out);
	const fs::path inBlender = fs::path("steamapps") / "common" / "Blender" / BlendImport::GetExecutableName();
	ASSERT_EQ(out.size(), 2u);
	EXPECT_EQ(out[0], (root / inBlender).generic_string());
	EXPECT_EQ(out[1], (fs::path("D:\\Games\\Steam Library") / inBlender).generic_string());
	std::error_code ec;
	fs::remove_all(root, ec);
}

TEST(BlendUnitScaleTest, ScalesRootNodesAndRootTracks) {
	ModelParseResult parsed;
	parsed.nodes.resize(3);
	parsed.nodes[0].position = Vec3(1.0f, 2.0f, 3.0f);
	parsed.nodes[0].localMatrix = Mat4::Translation(parsed.nodes[0].position);
	parsed.nodes[1].parent = 0;
	parsed.nodes[1].position = Vec3(4.0f, 0.0f, 0.0f);
	parsed.nodes[1].localMatrix = Mat4::Translation(parsed.nodes[1].position);
	parsed.nodes[2].position = Vec3(0.0f, 0.0f, -2.0f);
	parsed.nodes[2].scale = Vec3(2.0f, 2.0f, 2.0f);
	parsed.nodes[2].localMatrix = Mat4::TRS(parsed.nodes[2].position, Quat::Identity(), parsed.nodes[2].scale);
	const Quat turn = Quat::AngleAxis(30.0f, Vec3(0.0f, 1.0f, 0.0f));
	auto track = [&](i32 node, ModelChannel channel, Vec4 value) {
		ModelTrack added;
		added.node = node;
		added.channel = channel;
		added.times.push_back(0.0f);
		added.values.push_back(value);
		parsed.tracks.push_back(std::move(added));
	};
	track(0, ModelChannel::Translation, Vec4(2.0f, 4.0f, 6.0f, 0.0f));
	track(0, ModelChannel::Rotation, Vec4(turn.x, turn.y, turn.z, turn.w));
	track(0, ModelChannel::Scale, Vec4(1.0f, 1.0f, 1.0f, 0.0f));
	track(1, ModelChannel::Translation, Vec4(8.0f, 0.0f, 0.0f, 0.0f));

	BlendImport::ApplyUnitScale(parsed, 1.0f);
	BlendImport::ApplyUnitScale(parsed, 0.0f);
	BlendImport::ApplyUnitScale(parsed, std::nanf(""));
	ExpectNear(parsed.nodes[0].position, Vec3(1.0f, 2.0f, 3.0f));

	BlendImport::ApplyUnitScale(parsed, 0.5f);
	ExpectNear(parsed.nodes[0].position, Vec3(0.5f, 1.0f, 1.5f));
	ExpectNear(parsed.nodes[0].scale, Vec3(0.5f, 0.5f, 0.5f));
	ExpectNear(parsed.nodes[2].position, Vec3(0.0f, 0.0f, -1.0f));
	ExpectNear(parsed.nodes[2].scale, Vec3(1.0f, 1.0f, 1.0f));
	ExpectNear(parsed.nodes[1].position, Vec3(4.0f, 0.0f, 0.0f));
	ExpectNear(WorldPosition(parsed, 1), Vec3(2.5f, 1.0f, 1.5f));
	EXPECT_FLOAT_EQ(parsed.tracks[0].values[0].y, 2.0f);
	EXPECT_FLOAT_EQ(parsed.tracks[1].values[0].y, turn.y);
	EXPECT_FLOAT_EQ(parsed.tracks[2].values[0].x, 0.5f);
	EXPECT_FLOAT_EQ(parsed.tracks[3].values[0].x, 8.0f);
}

TEST_F(BlendImportFixture, ConversionRunsBlenderHeadless) {
	const fs::path source = Source("Crate.blend");
	const ScopedVariables tool = Tool(PlainReport);
	BlendImport::ConversionReport report;
	str error;
	ASSERT_TRUE(BlendImport::Convert(Conversion(source), report, error)) << error;
	const str receipt = ReadText(_receipt);
	const str expected = std::format("RUN --background --factory-startup --disable-autoexec -noaudio --python-exit-code 1 {} --python {} -- {}",
									 source.generic_string(), _script.generic_string(), (_root / "out" / "model.glb").generic_string());
	EXPECT_NE(receipt.find(expected), str::npos) << receipt;
	EXPECT_TRUE(fs::exists(_root / "out" / "model.glb"));
	EXPECT_FLOAT_EQ(report.unitScale, 1.0f);
}

TEST_F(BlendImportFixture, ExitCodeReportsBlendersError) {
	const ScopedVariables tool = Tool("00:00.532  reports          | ERROR Failed to read blend file 'x.blend': Missing DNA block", "1", false);
	BlendImport::ConversionReport report;
	str error;
	EXPECT_FALSE(BlendImport::Convert(Conversion(Source("Broken.blend")), report, error));
	EXPECT_NE(error.find("Blender exited with 1: Failed to read blend file 'x.blend': Missing DNA block"), str::npos) << error;
	EXPECT_EQ(error.find("reports"), str::npos) << error;
}

TEST_F(BlendImportFixture, MissingReportFailsConversion) {
	const ScopedVariables tool = Tool("Blender quit");
	BlendImport::ConversionReport report;
	str error;
	EXPECT_FALSE(BlendImport::Convert(Conversion(Source("Crate.blend")), report, error));
	EXPECT_NE(error.find("export script didn't finish"), str::npos) << error;
}

TEST_F(BlendImportFixture, MissingOutputFailsConversion) {
	const ScopedVariables tool = Tool(PlainReport, "0", false);
	BlendImport::ConversionReport report;
	str error;
	EXPECT_FALSE(BlendImport::Convert(Conversion(Source("Crate.blend")), report, error));
	EXPECT_NE(error.find("Blender wrote no"), str::npos) << error;
}

TEST_F(BlendImportFixture, WarningsCollectedOnce) {
	const ScopedVariables tool = Tool(std::format("Warning: Arm: no tangents\nWarning: Arm: no tangents\nWarning: Face: shape keys dropped\n{}", PlainReport));
	BlendImport::ConversionReport report;
	str error;
	ASSERT_TRUE(BlendImport::Convert(Conversion(Source("Crate.blend")), report, error)) << error;
	ASSERT_EQ(report.warnings.size(), 2u);
	EXPECT_EQ(report.warnings[0], "Arm: no tangents");
	EXPECT_EQ(report.warnings[1], "Face: shape keys dropped");
}

TEST_F(BlendImportFixture, SecondParseServedFromCache) {
	const fs::path source = Source("Crate.blend");
	const ScopedVariables tool = Tool(PlainReport);
	const ModelParseResult first = Parse(source);
	ASSERT_TRUE(first.success) << first.error;
	ASSERT_EQ(first.meshes.size(), 1u);
	EXPECT_EQ(first.meshes[0].name, "Cube");
	ASSERT_EQ(first.materials.size(), 1u);
	EXPECT_EQ(first.materials[0].name, "CheckerMat");
	ASSERT_EQ(first.images.size(), 1u);
	EXPECT_FALSE(first.images[0].embeddedBytes.empty());
	EXPECT_EQ(Runs(), 1u);

	const ModelParseResult second = Parse(source);
	ASSERT_TRUE(second.success) << second.error;
	EXPECT_EQ(second.meshes.size(), 1u);
	EXPECT_EQ(Runs(), 1u);
}

TEST_F(BlendImportFixture, TouchedSourceNotConvertedAgain) {
	const fs::path source = Source("Crate.blend");
	const ScopedVariables tool = Tool(PlainReport);
	ASSERT_TRUE(Parse(source).success);
	WriteText(source, "BLENDER-v405");
	fs::last_write_time(source, fs::last_write_time(source) + std::chrono::seconds(5));
	ASSERT_TRUE(Parse(source).success);
	EXPECT_EQ(Runs(), 1u);
}

TEST_F(BlendImportFixture, EditedSourceConvertsAgain) {
	const fs::path source = Source("Crate.blend");
	const ScopedVariables tool = Tool(PlainReport);
	ASSERT_TRUE(Parse(source).success);
	WriteText(source, "BLENDER-v406");
	fs::last_write_time(source, fs::last_write_time(source) + std::chrono::seconds(5));
	ASSERT_TRUE(Parse(source).success);
	EXPECT_EQ(Runs(), 2u);
}

TEST_F(BlendImportFixture, MovedProjectNotConvertedAgain) {
	const fs::path source = Source("Crate.blend");
	const ScopedVariables tool = Tool(PlainReport);
	ASSERT_TRUE(Parse(source).success);
	const fs::path moved = _root / "moved";
	fs::create_directories(moved);
	fs::copy(_root / "Assets", moved / "Assets", fs::copy_options::recursive);
	fs::copy(_root / "Library", moved / "Library", fs::copy_options::recursive);
	FileSystem::Unmount("project");
	FileSystem::Mount("project", Path(moved.generic_string()));
	ASSERT_TRUE(Parse(moved / "Assets" / "Crate.blend").success);
	EXPECT_EQ(Runs(), 1u);
}

TEST_F(BlendImportFixture, ScriptChangeConvertsAgain) {
	const fs::path source = Source("Crate.blend");
	const ScopedVariables tool = Tool(PlainReport);
	ASSERT_TRUE(Parse(source).success);
	WriteText(_script, ReadText(_script) + "\n");
	ASSERT_TRUE(Parse(source).success);
	EXPECT_EQ(Runs(), 2u);
}

TEST_F(BlendImportFixture, OtherBlenderConvertsAgain) {
	const fs::path source = Source("Crate.blend");
	const ScopedVariables tool = Tool(PlainReport);
	ASSERT_TRUE(Parse(source).success);
	const fs::path other = _root / "other" / ("blender" SLT_TEST_EXE_SUFFIX);
	fs::create_directories(other.parent_path());
	fs::copy_file(StandIn(), other);
	fs::last_write_time(other, fs::last_write_time(_blender));
	BlendImport::Preferences()->blenderPath = other.generic_string();
	ASSERT_TRUE(Parse(source).success);
	EXPECT_EQ(Runs(), 2u);
	ASSERT_TRUE(Parse(source).success);
	EXPECT_EQ(Runs(), 2u);
}

TEST_F(BlendImportFixture, UnitScaleReachesRoots) {
	const ScopedVariables tool = Tool("SLT_BLEND_REPORT {\"unitScale\": 0.25}");
	const ModelParseResult parsed = Parse(Source("Crate.blend"));
	ASSERT_TRUE(parsed.success) << parsed.error;
	const i32 cube = FindNode(parsed, "Cube");
	ASSERT_GE(cube, 0);
	ExpectNear(parsed.nodes[static_cast<size_t>(cube)].scale, Vec3(0.25f, 0.25f, 0.25f));
}

TEST_F(BlendImportFixture, CachedWarningsLoggedAgain) {
	const fs::path source = Source("Crate.blend");
	const ScopedVariables tool = Tool(std::format("Warning: Face: shape keys dropped\n{}", PlainReport));
	ScopedLog log;
	ASSERT_TRUE(Parse(source).success);
	ASSERT_TRUE(Parse(source).success);
	const str said = log.Finish();
	EXPECT_EQ(Runs(), 1u);
	EXPECT_EQ(Count(said, "Face: shape keys dropped"), 2u) << said;
}

TEST_F(BlendImportFixture, RemovedSourceEntrySwept) {
	const fs::path first = Source("First.blend");
	const fs::path second = Source("Second.blend");
	const ScopedVariables tool = Tool(PlainReport);
	ASSERT_TRUE(Parse(first).success);
	ASSERT_TRUE(Parse(second).success);
	auto entries = [&] {
		size_t count = 0;
		std::error_code ec;
		for (const fs::directory_entry& entry : fs::directory_iterator(CacheFolder(), ec)) {
			count += entry.path().extension() == ".key" ? 1u : 0u;
		}
		return count;
	};
	EXPECT_EQ(entries(), 2u);
	fs::remove(first);
	WriteText(second, "BLENDER-v405 edited");
	ASSERT_TRUE(Parse(second).success);
	EXPECT_EQ(entries(), 1u);
	EXPECT_EQ(Runs(), 3u);
}

TEST_F(BlendImportFixture, RemovedBlenderFailsNextParse) {
	const fs::path source = Source("Crate.blend");
	const ScopedVariables tool = Tool(PlainReport);
	ASSERT_TRUE(Parse(source).success);
	fs::remove(_blender);
	const ModelParseResult parsed = Parse(source);
	EXPECT_FALSE(parsed.success);
	EXPECT_NE(parsed.error.find("Blender Path"), str::npos) << parsed.error;
	EXPECT_EQ(Runs(), 1u);
}

TEST_F(BlendImportFixture, BadBlenderPathFailsParse) {
	BlendImport::Preferences()->blenderPath = (_root / "nothing").generic_string();
	const ScopedVariables tool = Tool(PlainReport);
	const ModelParseResult parsed = Parse(Source("Crate.blend"));
	EXPECT_FALSE(parsed.success);
	EXPECT_NE(parsed.error.find("Blender Path"), str::npos) << parsed.error;
	EXPECT_EQ(Runs(), 0u);
}

TEST_F(BlendImportFixture, ImportsAsModelPrefab) {
	Source("Crate.blend");
	const ScopedVariables tool = Tool(PlainReport);
	AssetDatabase::Initialize();
	_database = true;
	Asset* loaded = AssetDatabase::LoadAsset(Path("project://Assets/Crate.blend"));
	ASSERT_NE(loaded, nullptr);
	ASSERT_EQ(loaded->GetAssetTypeId(), StringHash("PrefabAsset"));
	EXPECT_EQ(static_cast<PrefabAsset*>(loaded)->GetKind(), PrefabKind::Model);
	EXPECT_TRUE(fs::exists(_root / "Assets" / "Crate.blend.images" / "0_checker.png"));
	const str meta = ReadText(_root / "Assets" / "Crate.blend.meta");
	EXPECT_NE(meta.find("Meshes/Cube"), str::npos) << meta;
	EXPECT_NE(meta.find("Materials/CheckerMat"), str::npos) << meta;
	AssetDatabase::UnloadAsset(loaded);
}

TEST_F(BlendRealTest, ExportsEvaluatedRenderedObjectsOnly) {
	for (const char* kept : {"Crate", "Socket", "Rig", "Root", "Tip", "Arm", "Face", "MirroredFace", "EyeHidden", "ChildOfRenderDisabled"}) {
		EXPECT_GE(FindNode(*_parsed, kept), 0) << kept;
	}
	for (const char* dropped : {"Camera", "Light", "ViewportDisabled", "RenderDisabled", "InExcluded", "OtherSceneEmpty"}) {
		EXPECT_LT(FindNode(*_parsed, dropped), 0) << dropped;
	}
}

TEST_F(BlendRealTest, ModifiersAndUnitScaleApplied) {
	EXPECT_GT(MeshOf("Crate").vertices.size(), 24u);
	ExpectNear(WorldPosition(*_parsed, FindNode(*_parsed, "Crate")), Vec3(0.0f, 0.5f, 0.0f));
	ExpectNear(WorldPosition(*_parsed, FindNode(*_parsed, "Socket")), Vec3(0.0f, 1.25f, 0.0f));
	ExpectNear(WorldPosition(*_parsed, FindNode(*_parsed, "ChildOfRenderDisabled")), Vec3(-1.5f, 2.0f, 0.0f));
}

TEST_F(BlendRealTest, MaterialHasPackedTexture) {
	ASSERT_EQ(_parsed->materials.size(), 1u);
	const ModelMaterial& material = _parsed->materials[0];
	EXPECT_EQ(material.name, "Painted");
	EXPECT_NEAR(material.metallicFactor, 0.5f, 1e-4f);
	EXPECT_NEAR(material.roughnessFactor, 0.25f, 1e-4f);
	ASSERT_GE(material.baseColorImage, 0);
	EXPECT_FALSE(_parsed->images[static_cast<size_t>(material.baseColorImage)].embeddedBytes.empty());
}

TEST_F(BlendRealTest, SkinActionAndShapeKeyExported) {
	EXPECT_FALSE(MeshOf("Arm").influences.empty());
	EXPECT_EQ(_parsed->skins.size(), 1u);
	ASSERT_EQ(MeshOf("Face").blendChannels.size(), 1u);
	EXPECT_EQ(MeshOf("Face").blendChannels[0].name, "Smile");
	ASSERT_EQ(MeshOf("Face").blendChannels[0].shapes.size(), 1u);
	EXPECT_FALSE(MeshOf("Face").blendChannels[0].shapes[0].positionOffsets.empty());
	const bool wave = std::any_of(_parsed->takes.begin(), _parsed->takes.end(), [](const ModelTakeRange& take) { return take.name == "Wave"; });
	EXPECT_TRUE(wave);
}

TEST_F(BlendRealTest, NgonMeshGetsTangents) {
	const ModelMesh& arm = MeshOf("Arm");
	ASSERT_FALSE(arm.vertices.empty());
	for (const MeshVertex& vertex : arm.vertices) {
		ASSERT_GT(vertex.tangent.Length(), 0.5f);
	}
}

TEST_F(BlendRealTest, ShapeKeysUnderModifiersDropped) {
	EXPECT_TRUE(MeshOf("MirroredFace").blendChannels.empty());
	EXPECT_EQ(MeshOf("MirroredFace").vertices.size(), 8u);
	EXPECT_NE(_log.find("MirroredFace: shape keys dropped"), str::npos) << _log;
}

#endif
