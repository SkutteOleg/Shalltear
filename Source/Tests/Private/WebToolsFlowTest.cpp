#include "TestsPCH.h"

#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/BuildTarget.h"

#include "Checksums.h"
#include "Platform/EditorPlatform.h"
#include "ScopedSettingsStore.h"
#include "Targets/WebTarget.h"
#include "TestPlatform.h"
#include "Web/WebToolchain.h"
#include "Web/WebToolsFlow.h"
#include "ZipWriter.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <thread>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	const bool ON_WINDOWS = std::string_view(SLT_TEST_HOST_TARGET) == "Windows";
	const bool ON_MACOS = std::string_view(SLT_TEST_HOST_TARGET) == "MacOS";

	void WriteText(const fs::path& path, std::string_view text) {
		fs::create_directories(path.parent_path());
		std::ofstream(path, std::ios::binary) << text;
	}

	std::string ReadText(const fs::path& path) {
		std::ifstream stream(path, std::ios::binary);
		return std::string((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	}

	std::string FileURL(const fs::path& path) {
		const std::string generic = path.generic_string();
		return generic.starts_with('/') ? "file://" + generic : "file:///" + generic;
	}

	bool HasCommand(const char* command) {
		int exitCode = -1;
		TestPlatform::RunCommand(command, exitCode);
		return exitCode == 0;
	}

	std::string Listed(const fs::path& root) {
		Vector<std::string> files;
		std::error_code ec;
		for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
			if (it->is_regular_file(ec)) {
				files.push_back(it->path().lexically_relative(root).generic_string());
			}
		}
		std::sort(files.begin(), files.end());
		std::string out;
		for (const std::string& file : files) {
			out += file + "\n";
		}
		return out;
	}

	WebToolchain::HostArchive Zip(const fs::path& path, std::initializer_list<std::pair<std::string, std::string>> entries) {
		ZipWriter writer;
		for (const auto& [name, text] : entries) {
			writer.AddBytes(name, {reinterpret_cast<const u8*>(text.data()), text.size()}, 1, 0);
		}
		str error;
		EXPECT_TRUE(writer.Finish(path.generic_string(), error)) << error;
		WebToolchain::HostArchive archive;
		archive.archive.url = FileURL(path);
		archive.archive.size = fs::file_size(path);
		archive.archive.sha256 = Checksums::HashFileSHA256(path.generic_string());
		archive.kept = archive.archive.size * 3;
		return archive;
	}

	class WebToolsFlowTest : public ::testing::Test {
	protected:
		fs::path _root;
		std::unique_ptr<ScopedUserDataDirectory> _userData;
		WebToolsFlow::Options _options;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = fs::temp_directory_path() / ("shalltear_webflow_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			fs::create_directories(_root / "Archives");
			_userData = std::make_unique<ScopedUserDataDirectory>(_root / "UserData");
		}

		void TearDown() override {
			WebToolchain::SetBatchMode(false);
			WebToolchain::SetCheckout({});
			BuildTargetRegistry::Shutdown();
			_userData.reset();
			std::error_code ec;
			fs::remove_all(_root, ec);
		}

		fs::path Cache() const { return _root / "Cache"; }

		bool MakeArchives() {
			const fs::path archives = _root / "Archives";
			const std::string exe = SLT_TEST_EXE_SUFFIX;
			WebToolchain::Versions& versions = _options.versions;
			versions.emscripten = "7.0.1";
			versions.node = "24.19.0";
			versions.python = "3.13.3";
			versions.dawnTag = "v1";
			versions.emscriptenArchive = Zip(archives / "emscripten.zip", {{"install/emscripten/emcc.py", "print()"},
																		   {"install/emscripten/test/big.txt", "test"},
																		   {"install/bin/clang" + exe, "clang"},
																		   {"install/bin/clangd" + exe, "clangd"},
																		   {"install/lib/libc.a", "libc"}});
			const std::string node = ON_WINDOWS ? "node.exe" : "bin/node";
			versions.nodeArchive = Zip(archives / "node-v24.19.0-test.zip", {{"node-v24.19.0-test/" + node, "node"},
																			 {"node-v24.19.0-test/LICENSE", "MIT"},
																			 {"node-v24.19.0-test/README.md", "readme"}});
			if (ON_MACOS) {
				WriteText(_root / "Source" / "python-3.13.3-0" / "bin" / "python3", "python");
				WriteText(_root / "Source" / "python-3.13.3-0" / "lib" / "os.py", "os");
				int pyExit = -1;
				TestPlatform::RunCommand(std::format("\"{}\" -czf \"{}\" -C \"{}\" python-3.13.3-0", EditorPlatform::FindSystemTool("tar"),
													 (archives / "python-3.13.3-0-macos-arm64.tar.gz").generic_string(),
													 (_root / "Source").generic_string()),
										 pyExit);
				if (pyExit != 0) {
					return false;
				}
				versions.pythonArchive.archive.url = FileURL(archives / "python-3.13.3-0-macos-arm64.tar.gz");
				versions.pythonArchive.archive.size = fs::file_size(archives / "python-3.13.3-0-macos-arm64.tar.gz");
				versions.pythonArchive.archive.sha256 = Checksums::HashFileSHA256((archives / "python-3.13.3-0-macos-arm64.tar.gz").generic_string());
			} else {
				versions.pythonArchive = Zip(archives / "python.zip", {{"python.exe", "python"}, {"Lib/os.py", "os"}});
			}
			versions.bindingsArchive =
				Zip(archives / "emdawnwebgpu_pkg-v1.zip", {{"emdawnwebgpu_pkg/emdawnwebgpu.port.py", "port"}, {"emdawnwebgpu_pkg/webgpu/include/webgpu.h", "h"}});
			WriteText(_root / "Source" / "Dawn-test" / "bin" / ("tint" + exe), "tint");
			WriteText(_root / "Source" / "Dawn-test" / "lib" / "dawn.lib", "library");
			int exitCode = -1;
			TestPlatform::RunCommand(std::format("\"{}\" -czf \"{}\" -C \"{}\" Dawn-test", EditorPlatform::FindSystemTool("tar"), (archives / "Dawn-test.tar.gz").generic_string(),
												 (_root / "Source").generic_string()),
									 exitCode);
			if (exitCode != 0) {
				return false;
			}
			versions.tintArchive.archive.url = FileURL(archives / "Dawn-test.tar.gz");
			versions.tintArchive.archive.size = fs::file_size(archives / "Dawn-test.tar.gz");
			versions.tintArchive.archive.sha256 = Checksums::HashFileSHA256((archives / "Dawn-test.tar.gz").generic_string());
			WriteText(archives / "LICENSE", "BSD 3-Clause");
			versions.dawnLicense.url = FileURL(archives / "LICENSE");
			versions.dawnLicense.size = fs::file_size(archives / "LICENSE");
			versions.dawnLicense.sha256 = Checksums::HashFileSHA256((archives / "LICENSE").generic_string());
			_options.discovery.cacheRoot = Cache().generic_string();
			_options.check = false;
			return true;
		}

		static bool PumpUntilFinished(WebToolsFlow::Flow& flow, const std::function<bool()>& stop = {}) {
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
			while (!flow.IsFinished() && std::chrono::steady_clock::now() < deadline) {
				flow.Pump();
				if (stop && stop()) {
					return true;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			return flow.IsFinished();
		}
	};

} // anonymous namespace

TEST_F(WebToolsFlowTest, SecondRunDownloadsNothing) {
	if (!HasCommand("curl --version") || !MakeArchives()) {
		GTEST_SKIP() << "curl or tar isn't on this machine";
	}
	WebToolsFlow::Flow flow(_options);
	flow.Start();
	ASSERT_EQ(flow.GetState(), WebToolsFlow::State::AwaitingAnswer) << flow.DescribeStep();
	EXPECT_TRUE(flow.DescribeFetch().starts_with("Web builds need tools missing on this computer (")) << flow.DescribeFetch();
	EXPECT_NE(flow.DescribeTools().find("Emscripten 7.0.1 (1 MB)"), str::npos) << flow.DescribeTools();
	flow.Accept();
	ASSERT_TRUE(PumpUntilFinished(flow));
	ASSERT_EQ(flow.GetState(), WebToolsFlow::State::Done) << flow.DescribeStep();

	const WebToolchain::Discovery discovery = WebToolchain::Discover(_options.versions, Cache().generic_string());
	EXPECT_TRUE(discovery.IsComplete()) << WebToolchain::Describe(discovery);
	const fs::path emscripten = Cache() / "emscripten" / "7.0.1";
	EXPECT_NE(ReadText(emscripten / "emscripten" / ".emscripten").find("NODE_JS = '$CFGDIR/../../../node/24.19.0/" + WebToolchain::GetProgram(WebToolchain::Tool::Node) + "'"),
			  std::string::npos)
		<< ReadText(emscripten / "emscripten" / ".emscripten");
	EXPECT_FALSE(fs::exists(emscripten / "emscripten" / "test"));
	EXPECT_FALSE(fs::exists(emscripten / "bin" / ("clangd" SLT_TEST_EXE_SUFFIX)));
	EXPECT_TRUE(fs::exists(emscripten / "lib" / "libc.a"));
	EXPECT_EQ(ReadText(Cache() / "tint" / "v1" / "LICENSE"), "BSD 3-Clause");
	EXPECT_FALSE(fs::exists(Cache() / "tint" / "v1" / "lib"));
	EXPECT_FALSE(fs::exists(Cache() / "node" / "24.19.0" / "README.md"));
	EXPECT_EQ(Listed(Cache()).find(".partial"), std::string::npos) << Listed(Cache());
	if (ON_WINDOWS || ON_MACOS) {
		const str python = WebToolchain::FindPython(discovery);
		EXPECT_FALSE(python.empty());
		EXPECT_TRUE(fs::is_regular_file(fs::path(python))) << python;
	}

	fs::remove_all(_root / "Archives");
	WebToolsFlow::Flow second(_options);
	second.Start();
	EXPECT_EQ(second.GetState(), WebToolsFlow::State::Done) << second.DescribeStep();
}

TEST_F(WebToolsFlowTest, WrongHashExtractsNothing) {
	if (!HasCommand("curl --version") || !MakeArchives()) {
		GTEST_SKIP() << "curl or tar isn't on this machine";
	}
	_options.versions.emscriptenArchive.archive.sha256 = std::string(64, 'a');
	WebToolsFlow::Flow flow(_options);
	flow.Start();
	flow.Accept();
	ASSERT_TRUE(PumpUntilFinished(flow));
	EXPECT_EQ(flow.GetState(), WebToolsFlow::State::Failed);
	EXPECT_NE(flow.DescribeStep().find("SHA-256"), str::npos) << flow.DescribeStep();
	EXPECT_EQ(Listed(Cache()), "") << Listed(Cache());
}

TEST_F(WebToolsFlowTest, CancelLeavesNoPartialTool) {
	if (!HasCommand("curl --version") || !MakeArchives()) {
		GTEST_SKIP() << "curl or tar isn't on this machine";
	}
	WebToolsFlow::Flow flow(_options);
	flow.Start();
	flow.Accept();
	const fs::path fetched = Cache() / "emscripten" / "7.0.1" / ".fetched";
	ASSERT_TRUE(PumpUntilFinished(flow, [&fetched]() { return fs::exists(fetched); }));
	flow.Cancel();
	EXPECT_EQ(flow.GetState(), WebToolsFlow::State::Cancelled);
	EXPECT_EQ(flow.DescribeStep(), "Web tools download cancelled");
	std::error_code ec;
	for (fs::directory_iterator tools(Cache(), ec), end; !ec && tools != end; tools.increment(ec)) {
		EXPECT_EQ(tools->path().extension(), "") << tools->path().generic_string();
		for (fs::directory_iterator versions(tools->path(), ec), last; !ec && versions != last; versions.increment(ec)) {
			EXPECT_TRUE(fs::exists(versions->path() / ".fetched")) << versions->path().generic_string();
		}
	}

	WebToolsFlow::Flow again(_options);
	again.Start();
	ASSERT_EQ(again.GetState(), WebToolsFlow::State::AwaitingAnswer);
	EXPECT_EQ(again.DescribeTools().find("Emscripten"), str::npos) << again.DescribeTools();
}

TEST_F(WebToolsFlowTest, BatchModeFailsWithTheCommand) {
	WriteText(_root / WebToolchain::VersionsInCheckout,
			  R"({"emscripten": {"version": "7.0.1"}, "node": {"version": "24.19.0"}, "python": {"version": "3.13.3"}, "dawn": {"tag": "v1"}})");
	WebToolchain::SetCheckout(_root.generic_string());
	const IBuildTarget* target = BuildTargetRegistry::Find(WebTarget::Id);
	ASSERT_NE(target, nullptr);
	ResolvedProfile profile;
	profile.name = "Page";
	Vector<BuildIssue> issues{GetMemoryResource(MemTag::Editor)};
	target->Validate(_root.generic_string(), profile, issues);
	ASSERT_FALSE(issues.empty());
	EXPECT_EQ(issues[0].action, WebToolchain::FetchToolsAction);

	WebToolchain::SetBatchMode(true);
	issues.clear();
	target->Validate(_root.generic_string(), profile, issues);
	ASSERT_FALSE(issues.empty());
	EXPECT_TRUE(issues[0].action.empty());
	EXPECT_TRUE(issues[0].message.starts_with("Web tools were not found (Emscripten 7.0.1, Node.js 24.19.0")) << issues[0].message;
	EXPECT_TRUE(issues[0].message.ends_with(
		"). Fix: open the project in the editor -> build for Web once (or run python Scripts/fetch_prebuilt.py --toolchain --web in a checkout)."))
		<< issues[0].message;
}

TEST_F(WebToolsFlowTest, ExtractZipPreservesUnixPermissionsAndSymlinksOnPosix) {
	if (ON_WINDOWS) {
		GTEST_SKIP() << "POSIX permissions and zip symlinks apply on Linux and macOS";
	}
	const fs::path archive = _root / "posix.zip";
	ZipWriter writer;
	const std::string payload = "#!/bin/sh\necho ok\n";
	const std::string linkTarget = "tool";
	writer.AddBytes("bin/tool", {reinterpret_cast<const u8*>(payload.data()), payload.size()}, 1, 0100755);
	writer.AddBytes("bin/tool-link", {reinterpret_cast<const u8*>(linkTarget.data()), linkTarget.size()}, 1, 0120777);
	str error;
	ASSERT_TRUE(writer.Finish(archive.generic_string(), error)) << error;

	const fs::path target = _root / "extracted";
	u32 extracted = 0;
	ASSERT_TRUE(ToolArchives::ExtractZip(archive.generic_string(), target.generic_string(), {}, nullptr, extracted, error)) << error;
	EXPECT_EQ(extracted, 2u);
	const fs::perms mode = fs::status(target / "bin" / "tool").permissions();
	EXPECT_NE(mode & fs::perms::owner_exec, fs::perms::none);
	EXPECT_TRUE(fs::is_symlink(target / "bin" / "tool-link"));
	EXPECT_EQ(fs::read_symlink(target / "bin" / "tool-link"), fs::path("tool"));
}
