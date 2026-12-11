#include "TestsPCH.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/BuildTarget.h"
#include "Shalltear/Editor/ChildProcess.h"

#include "AndroidFakeTools.h"
#include "ScopedSettingsStore.h"
#include "Android/AndroidBundle.h"
#include "Android/AndroidLibraryReader.h"
#include "Android/AndroidManifest.h"
#include "Android/AndroidSigning.h"
#include "Android/AndroidSteps.h"
#include "Targets/AndroidTarget.h"
#include "TestPlatform.h"
#include "ZipWriter.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <mutex>
#include <span>
#include <string>
#include <thread>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	fs::path MakeRoot(const char* label) {
		static std::atomic<u64> counter{0};
		const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
		const fs::path root = fs::temp_directory_path() / (std::string("shalltear_") + label + "_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
		fs::create_directories(root);
		return root;
	}

	void WriteFile(const fs::path& path, const str& bytes) {
		std::error_code ec;
		fs::create_directories(path.parent_path(), ec);
		std::ofstream(path, std::ios::binary | std::ios::trunc) << bytes;
	}

	str ReadFile(const fs::path& path) {
		std::ifstream stream(path, std::ios::binary);
		return str((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	}

	str Joined(const Vector<str>& lines) {
		str out;
		for (const str& line : lines) {
			out += line + "\n";
		}
		return out;
	}

	fs::path StandIn() {
		return fs::path(FileSystem::GetExecutablePath().ToString()).parent_path() / ("ShalltearToolStandIn" SLT_TEST_EXE_SUFFIX);
	}

	void Put(str& bytes, size_t at, u64 value, u32 width) {
		for (u32 index = 0; index < width; ++index) {
			bytes[at + index] = static_cast<char>((value >> (8 * index)) & 0xFF);
		}
	}

	struct SyntheticLibrary {
		u64 alignment = 16384;
		Vector<str> needed;
		bool relroInsideData = false;
	};

	Vector<u8> MakeLibrary(const SyntheticLibrary& shape) {
		str bytes(0x400, '\0');
		std::memcpy(bytes.data(), "\x7F"
								  "ELF",
					4);
		bytes[4] = 2;
		bytes[5] = 1;
		bytes[6] = 1;
		Put(bytes, 0x10, 3, 2);
		Put(bytes, 0x12, 0xB7, 2);
		Put(bytes, 0x14, 1, 4);
		Put(bytes, 0x20, 64, 8);
		Put(bytes, 0x34, 64, 2);
		Put(bytes, 0x36, 56, 2);
		Put(bytes, 0x38, 4, 2);

		auto segment = [&bytes](u32 index, u32 type, u32 flags, u64 offset, u64 address, u64 fileSize, u64 memorySize, u64 alignment) {
			const size_t at = 64 + index * 56;
			Put(bytes, at, type, 4);
			Put(bytes, at + 4, flags, 4);
			Put(bytes, at + 8, offset, 8);
			Put(bytes, at + 16, address, 8);
			Put(bytes, at + 24, address, 8);
			Put(bytes, at + 32, fileSize, 8);
			Put(bytes, at + 40, memorySize, 8);
			Put(bytes, at + 48, alignment, 8);
		};
		str strings(1, '\0');
		Vector<u64> offsets;
		for (const str& name : shape.needed) {
			offsets.push_back(strings.size());
			strings += name;
			strings += '\0';
		}
		std::memcpy(bytes.data() + 0x200, strings.data(), strings.size());
		size_t at = 0x300;
		for (u64 offset : offsets) {
			Put(bytes, at, 1, 8);
			Put(bytes, at + 8, offset, 8);
			at += 16;
		}
		Put(bytes, at, 5, 8);
		Put(bytes, at + 8, 0x200, 8);
		Put(bytes, at + 16, 10, 8);
		Put(bytes, at + 24, strings.size(), 8);
		at += 32;
		const u64 dynamicSize = at + 16 - 0x300;

		segment(0, 1, 5, 0, 0, 0x400, 0x400, shape.alignment);
		segment(1, 1, 6, 0x400, 0x4000, 0, 0x3000, shape.alignment);
		segment(2, 2, 6, 0x300, 0x300, dynamicSize, dynamicSize, 8);
		segment(3, 0x6474E552, 4, 0x400, 0x4000, 0, shape.relroInsideData ? 0x1000 : 0x3000, 1);
		return Vector<u8>(bytes.begin(), bytes.end());
	}

	class AndroidSigningTest : public ::testing::Test {
	protected:
		fs::path _root;
		fs::path _receipt;
		AndroidTools _tools;

		void SetUp() override {
			if (!TestPlatform::RunsEditor()) {
				GTEST_SKIP() << "signing runs in the editor on a Windows, Linux, or macOS host";
			}
			_root = MakeRoot("androidsigning");
			_receipt = _root / "receipt.txt";
			std::error_code ec;
			for (const char* tool : {"java", "keytool"}) {
				fs::copy_file(StandIn(), _root / (std::string(tool) + SLT_TEST_EXE_SUFFIX), ec);
				ASSERT_FALSE(ec) << ec.message();
			}
			_tools.java = (_root / ("java" SLT_TEST_EXE_SUFFIX)).generic_string();
			_tools.keytool = (_root / ("keytool" SLT_TEST_EXE_SUFFIX)).generic_string();
			_tools.apksigner = (_root / "apksigner.jar").generic_string();
			WriteFile(_tools.apksigner, "jar");
		}

		void TearDown() override {
			std::error_code ec;
			fs::remove_all(_root, ec);
		}

		str Root() const { return _root.generic_string(); }

		static ResolvedSetting Make(const char* key, const str& value, const str& raw) {
			ResolvedSetting setting;
			setting.key = key;
			setting.value = value;
			setting.rawValue = raw;
			return setting;
		}

		str Run(const AndroidSigning::Command& command) const {
			Vector<ChildVariable> variables{command.variables.begin(), command.variables.end()};
			str names;
			for (const ChildVariable& variable : command.variables) {
				names += (names.empty() ? "" : ",") + variable.name;
			}
			variables.push_back(ChildVariable{"SLT_TEST_STAND_IN_RECEIPT", _receipt.generic_string()});
			variables.push_back(ChildVariable{"SLT_TEST_STAND_IN_VARIABLES", names});
			std::error_code ec;
			fs::remove(_receipt, ec);
			ChildProcess child;
			EXPECT_TRUE(child.Start(command.commandLine, Root(), variables)) << command.commandLine;
			i32 exitCode = -1;
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
			while (!child.TryFinish(exitCode) && std::chrono::steady_clock::now() < deadline) {
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			EXPECT_EQ(exitCode, 0) << command.commandLine;
			return ReadFile(_receipt);
		}
	};

	class LogCapture : public ILogSink {
	public:
		void ReceiveLog(const LogEvent& event) override {
			std::lock_guard lock(_mutex);
			_messages += str(event.message);
			_messages += '\n';
		}
		void Flush() override {}

		str Messages() const {
			std::lock_guard lock(_mutex);
			return _messages;
		}
	private:
		mutable std::mutex _mutex;
		str _messages;
	};

	class AndroidPackageToolTest : public ::testing::Test {
	protected:
		fs::path _root;
		AndroidTools _tools;
		str _layer;

		void SetUp() override {
			_tools = AndroidTools::Locate();
			if (!_tools.missing.empty()) {
				GTEST_SKIP() << "Android tools are missing";
			}
			_layer = _tools.validationLayer + "/x86_64/" + str(AndroidSteps::ValidationLibrary);
			if (!fs::is_regular_file(_layer)) {
				GTEST_SKIP() << "no validation layer to stand for a library";
			}
			_root = MakeRoot("androidpackage");
		}

		void TearDown() override {
			std::error_code ec;
			if (!_root.empty()) {
				fs::remove_all(_root, ec);
			}
		}

		str At(const char* relative) const { return (_root / relative).generic_string(); }

		static str Q(const str& value) { return QuoteCommandArgument(value); }

		str Tool(const str& commandLine, int& exitCode) const { return TestPlatform::RunCommand(commandLine, exitCode); }

		bool WriteTree() const {
			AndroidManifest::Input input;
			input.packageName = "com.acme.pocket";
			input.orientation = "AutoRotation";
			input.allowedOrientations = {str("LandscapeLeft"), str("LandscapeRight")};
			input.permissions = {str("android.permission.VIBRATE")};
			str manifest;
			str error;
			const str fixed = ReadFile(RepoFile("EngineAssets/Android/AndroidManifest.xml"));
			EXPECT_TRUE(AndroidManifest::Render(fixed, input, manifest, error)) << error;
			WriteFile(_root / "tree" / "AndroidManifest.xml", manifest);
			WriteFile(_root / "tree" / "res" / "values" / "strings.xml", AndroidManifest::RenderStrings("Pocket"));
			WriteFile(_root / "tree" / "res" / "values" / "colors.xml", AndroidManifest::RenderIconColors(""));
			return !manifest.empty();
		}

		static fs::path RepoFile(const char* relative) {
			std::error_code ec;
			fs::path probe = fs::current_path(ec);
			for (int depth = 0; depth < 6 && !probe.empty(); ++depth) {
				if (fs::exists(probe / relative, ec)) {
					return probe / relative;
				}
				probe = probe.parent_path();
			}
			return {};
		}

		bool Link(const str& output, bool toFolder) const {
			int exitCode = -1;
			str log = Tool(Q(_tools.aapt2) + " compile --dir " + Q(At("tree/res")) + " -o " + Q(At("compiled.zip")), exitCode);
			EXPECT_EQ(exitCode, 0) << log;
			log = Tool(Q(_tools.aapt2) + " link " + (toFolder ? "--output-to-dir " : "") + "-o " + Q(output) + " -I " + Q(_tools.androidJar) + " --manifest " +
						   Q(At("tree/AndroidManifest.xml")) + std::format(" --min-sdk-version {} --target-sdk-version {} --version-code 7 ", _tools.minAPI, _tools.targetAPI) +
						   Q(At("compiled.zip")),
					   exitCode);
			EXPECT_EQ(exitCode, 0) << log;
			return exitCode == 0;
		}

		static bool RunWith(const AndroidSigning::Command& command, const str& directory) {
			ChildProcess child;
			if (!child.Start(command.commandLine, directory, command.variables)) {
				return false;
			}
			i32 exitCode = -1;
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
			while (!child.TryFinish(exitCode) && std::chrono::steady_clock::now() < deadline) {
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			}
			Vector<str> lines;
			child.DrainLines(lines);
			for (const str& line : lines) {
				std::printf("%s\n", line.c_str());
			}
			return exitCode == 0;
		}

		str Package(std::span<const u8> library) const {
			if (!WriteTree()) {
				return {};
			}
			fs::create_directories(_root / "linked");
			if (!Link(At("linked"), true)) {
				return {};
			}
			WriteFile(_root / "lib.so", str(reinterpret_cast<const char*>(library.data()), library.size()));
			WriteFile(_root / "classes.dex", "dex\n035");
			WriteFile(_root / "Content.slpak", str(5000, 'c'));
			ZipWriter writer;
			writer.AddFile("AndroidManifest.xml", At("linked/AndroidManifest.xml"), 4);
			writer.AddFile("classes.dex", At("classes.dex"), 4);
			writer.AddFile("resources.arsc", At("linked/resources.arsc"), 4);
			writer.AddFile("lib/x86_64/" + str(AndroidSteps::PlayerLibrary), At("lib.so"), AndroidSteps::LIBRARY_ALIGNMENT);
			writer.AddFile(str(AndroidSteps::PackageEntry), At("Content.slpak"), 4);
			str error;
			EXPECT_TRUE(writer.Finish(At("unsigned.apk"), error)) << error;

			const AndroidSigning::Key key = AndroidSigning::MakeDebugKey(At("debug.keystore"));
			EXPECT_TRUE(RunWith(AndroidSigning::MakeDebugKeystoreCommand(_tools, key), _root.generic_string()));
			const str signedPackage = At("signed.apk");
			EXPECT_TRUE(RunWith(AndroidSigning::MakeSignCommand(_tools, key, At("unsigned.apk"), signedPackage), _root.generic_string()));
			return signedPackage;
		}

		Vector<u8> Layer() const {
			const str bytes = ReadFile(_layer);
			return Vector<u8>(bytes.begin(), bytes.end());
		}
	};

	class AndroidBundleToolTest : public AndroidPackageToolTest {
	protected:
		bool Run(const str& commandLine, str& output) const {
			int exitCode = -1;
			output = Tool(commandLine, exitCode);
			return exitCode == 0;
		}

		str Bundle(std::span<const u8> library, bool symbols, bool split = false) {
			if (!WriteTree()) {
				return {};
			}
			int exitCode = -1;
			str log = Tool(Q(_tools.aapt2) + " compile --dir " + Q(At("tree/res")) + " -o " + Q(At("compiled.zip")), exitCode);
			EXPECT_EQ(exitCode, 0) << log;
			fs::create_directories(_root / "linked");
			log = Tool(Q(_tools.aapt2) + " link --proto-format --output-to-dir -o " + Q(At("linked")) + " -I " + Q(_tools.androidJar) + " --manifest " +
						   Q(At("tree/AndroidManifest.xml")) + std::format(" --min-sdk-version {} --target-sdk-version {} --version-code 9 ", _tools.minAPI, _tools.targetAPI) +
						   Q(At("compiled.zip")),
					   exitCode);
			EXPECT_EQ(exitCode, 0) << log;
			if (exitCode != 0) {
				return {};
			}
			const str bytes(reinterpret_cast<const char*>(library.data()), library.size());
			WriteFile(_root / "tree" / "lib" / "x86_64" / str(AndroidSteps::PlayerLibrary), bytes);
			WriteFile(_root / "tree" / "dex" / "classes.dex", "dex\n035");
			WriteFile(_root / "tree" / str(AndroidSteps::PackageEntry), str(5000, 'c'));
			Vector<AndroidSteps::StagedFile> entries{GetMemoryResource(MemTag::Debug)};
			AndroidSteps::CollectModuleEntries(At("linked"), At("tree"), !split, entries);
			ZipWriter writer;
			for (const AndroidSteps::StagedFile& entry : entries) {
				writer.AddFile(entry.entry, entry.source, entry.alignment);
			}
			str error;
			EXPECT_TRUE(writer.Finish(At("base.zip"), error)) << error;
			WriteFile(_root / "BundleConfig.json", AndroidBundle::RenderConfig());
			if (split) {
				WriteFile(_root / "content" / "AndroidManifest.xml", AndroidManifest::RenderAssetPack("com.acme.pocket", AndroidBundle::ContentModule));
				fs::create_directories(_root / "content-linked");
				log = Tool(Q(_tools.aapt2) + " link --proto-format --output-to-dir -o " + Q(At("content-linked")) + " -I " + Q(_tools.androidJar) +
							   " --manifest " + Q(At("content/AndroidManifest.xml")),
						   exitCode);
				EXPECT_EQ(exitCode, 0) << log;
				Vector<AndroidSteps::StagedFile> pack{GetMemoryResource(MemTag::Debug)};
				AndroidSteps::CollectPackEntries(At("content-linked"), At("tree"), pack);
				ZipWriter packWriter;
				for (const AndroidSteps::StagedFile& entry : pack) {
					packWriter.AddFile(entry.entry, entry.source, entry.alignment);
				}
				EXPECT_TRUE(packWriter.Finish(At("content.zip"), error)) << error;
			}

			Vector<AndroidBundle::SymbolFile> files{GetMemoryResource(MemTag::Debug)};
			if (symbols) {
				WriteFile(_root / "symbols" / "x86_64" / str(AndroidSteps::PlayerLibrary), bytes);
				AndroidBundle::CollectSymbols(At("symbols"), "x86_64", files);
			}
			const str modules[] = {At("base.zip"), At("content.zip")};
			if (!Run(AndroidBundle::MakeBuildBundleCommand(_tools, std::span<const str>(modules, split ? 2 : 1), At("BundleConfig.json"), files, At("unsigned.aab")),
					 log)) {
				ADD_FAILURE() << log;
				return {};
			}
			_key = AndroidSigning::MakeDebugKey(At("debug.keystore"));
			EXPECT_TRUE(RunWith(AndroidSigning::MakeDebugKeystoreCommand(_tools, _key), _root.generic_string()));
			EXPECT_TRUE(RunWith(AndroidSigning::MakeBundleSignCommand(_tools, _key, At("unsigned.aab"), At("signed.aab")), _root.generic_string()));
			return At("signed.aab");
		}

		AndroidSigning::Key _key;
	};

	struct PhoneBuild {
		BuildResult result;
		str logged;
	};

	BuildProfile PhoneProfile() {
		BuildProfile profile;
		profile.name = "Phone";
		profile.target = str(AndroidTarget::Id);
		return profile;
	}

	PhoneBuild BuildPhone(const fs::path& root, const fs::path& receipt, const fs::path& project, const BuildProfile& profile,
						  std::initializer_list<std::pair<const char*, str>> environment = {}) {
		PhoneBuild build;
		const AndroidFakeTools::ScopedToolEnvironment tools;
		const ScopedUserDataDirectory userData(root / "UserData");
		const fs::path checkout = root / "checkout";
		WriteFile(checkout / "CMake" / "Toolchains" / "AndroidVersions.json", AndroidFakeTools::VersionsJSON("1.0"));
		AndroidFakeTools::WriteLayout(checkout / "External" / "Prebuilt" / "android", "1.0", StandIn());
		AndroidTools::SetCheckout(checkout.generic_string());
		EXPECT_TRUE(BuildProfileOps::SaveProfile(BuildProfileOps::GetProfilePath(project.generic_string(), profile.name), profile));

		Vector<std::pair<str, str>> previous{GetMemoryResource(MemTag::Debug)};
		for (const auto& [name, value] : environment) {
			previous.push_back({str(name), TestPlatform::GetEnvironment(name)});
			TestPlatform::SetEnvironment(name, value);
		}
		previous.push_back({str("SLT_TEST_STAND_IN_RECEIPT"), TestPlatform::GetEnvironment("SLT_TEST_STAND_IN_RECEIPT")});
		TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_RECEIPT", receipt.generic_string());

		Vector<BuildStepDesc> steps{GetMemoryResource(MemTag::Debug)};
		BuildStepRegistry::GetSteps(steps, AndroidTarget::Id);
		for (const BuildStepDesc& step : steps) {
			if (step.name != "android-package" && step.name != "build-number") {
				BuildStepRegistry::Unregister(step.name);
			}
		}

		JobSystem::Initialize();
		LogManager::Initialize({false, false});
		LogManager::SetGlobalLevel(LogLevel::Trace);
		auto sink = std::make_shared<LogCapture>();
		LogManager::AddSink(sink);
		{
			BuildPipeline pipeline;
			BuildRequest request;
			request.projectPath = project.generic_string();
			request.profiles.push_back(profile.name);
			str refusal;
			EXPECT_TRUE(pipeline.Request(request, refusal)) << refusal;
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
			while (pipeline.IsBusy() && std::chrono::steady_clock::now() < deadline) {
				pipeline.PumpMainThread();
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			build.result = pipeline.GetResult();
		}
		SLT_LOG_INFO("AndroidSigningTest", "barrier");
		for (int spin = 0; spin < 2000 && sink->Messages().find("barrier") == str::npos; ++spin) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		build.logged = sink->Messages();
		LogManager::Terminate();
		JobSystem::Terminate();
		for (auto it = previous.rbegin(); it != previous.rend(); ++it) {
			TestPlatform::SetEnvironment(it->first.c_str(), it->second);
		}
		BuildStepRegistry::Shutdown();
		BuildTargetRegistry::Shutdown();
		AndroidTools::SetCheckout({});
		return build;
	}

	str Issues(const BuildProfileResult& result) {
		str out = result.reason + "\n";
		for (const BuildIssue& issue : result.issues) {
			out += issue.key + ": " + issue.message + "\n";
		}
		return out;
	}

} // anonymous namespace

TEST(AndroidStageTest, EnabledPackagesAddTheirDex) {
	const fs::path root = MakeRoot("androidstage");
	for (const char* name : {"classes.dex", "Network.dex", "Extra.dex"}) {
		WriteFile(root / name, name);
	}
	const str names[] = {"Network", "Audio", "Extra"};
	Vector<AndroidSteps::StagedFile> dex;
	AndroidSteps::CollectDexFiles(root.generic_string(), names, dex);
	ASSERT_EQ(dex.size(), 3u);
	EXPECT_EQ(dex[0].entry, "dex/classes.dex");
	EXPECT_EQ(fs::path(dex[0].source).filename(), "classes.dex");
	EXPECT_EQ(dex[1].entry, "dex/classes2.dex");
	EXPECT_EQ(fs::path(dex[1].source).filename(), "Network.dex");
	EXPECT_EQ(dex[2].entry, "dex/classes3.dex");
	EXPECT_EQ(fs::path(dex[2].source).filename(), "Extra.dex");

	WriteFile(root / "tree" / "dex" / "classes.dex", "a");
	WriteFile(root / "tree" / "dex" / "classes2.dex", "b");
	WriteFile(root / "tree" / "dex" / "classes10.dex", "c");
	WriteFile(root / "tree" / "lib" / "x86_64" / "libShalltearPlayer.so", "d");
	WriteFile(root / "tree" / "assets" / "Data" / "Content.slpak", "e");
	WriteFile(root / "tree" / "AndroidManifest.xml", "text manifest");
	WriteFile(root / "tree" / "res" / "values" / "strings.xml", "text strings");
	WriteFile(root / "linked" / "AndroidManifest.xml", "binary manifest");
	WriteFile(root / "linked" / "resources.arsc", "table");
	WriteFile(root / "linked" / "res" / "mipmap-mdpi-v4" / "ic_launcher_foreground.png", "png");
	Vector<AndroidSteps::StagedFile> entries;
	AndroidSteps::CollectPackageEntries((root / "linked").generic_string(), (root / "tree").generic_string(), entries);
	Vector<str> order;
	for (const AndroidSteps::StagedFile& entry : entries) {
		order.push_back(entry.entry);
		EXPECT_EQ(entry.alignment, entry.entry.ends_with(".so") ? AndroidSteps::LIBRARY_ALIGNMENT : AndroidSteps::ENTRY_ALIGNMENT) << entry.entry;
	}
	const Vector<str> expected = {str("AndroidManifest.xml"), str("classes.dex"), str("classes2.dex"), str("classes10.dex"), str("res/mipmap-mdpi-v4/ic_launcher_foreground.png"),
								  str("resources.arsc"), str("lib/x86_64/libShalltearPlayer.so"), str("assets/Data/Content.slpak")};
	EXPECT_EQ(order, expected);
	EXPECT_EQ(ReadFile(entries[0].source), "binary manifest");

	std::error_code ec;
	fs::remove_all(root, ec);
}

TEST(AndroidStageTest, DisabledPackageAddsNone) {
	const fs::path root = MakeRoot("androidstage");
	WriteFile(root / "classes.dex", "engine");
	WriteFile(root / "Network.dex", "network");
	const str names[] = {"Audio"};
	Vector<AndroidSteps::StagedFile> dex;
	AndroidSteps::CollectDexFiles(root.generic_string(), names, dex);
	ASSERT_EQ(dex.size(), 1u);
	EXPECT_EQ(dex[0].entry, "dex/classes.dex");

	AndroidSteps::CollectDexFiles((root / "missing").generic_string(), names, dex);
	EXPECT_TRUE(dex.empty());
	std::error_code ec;
	fs::remove_all(root, ec);
}

TEST(AndroidLibraryReaderTest, ReadsSegmentsAndNeeded) {
	SyntheticLibrary shape;
	shape.needed = {str("libc.so"), str("libaaudio.so")};
	const Vector<u8> bytes = MakeLibrary(shape);
	AndroidLibraryReader::Library library;
	str error;
	ASSERT_TRUE(AndroidLibraryReader::Read(bytes, library, error)) << error;
	EXPECT_EQ(library.machine, 0xB7);
	ASSERT_EQ(library.segments.size(), 4u);
	EXPECT_EQ(library.segments[0].alignment, 16384u);
	ASSERT_EQ(library.needed.size(), 2u);
	EXPECT_EQ(library.needed[0], "libc.so");
	EXPECT_EQ(library.needed[1], "libaaudio.so");
	Vector<str> problems;
	AndroidLibraryReader::Check("lib/arm64-v8a/libShalltearPlayer.so", library, problems);
	EXPECT_TRUE(problems.empty()) << Joined(problems);

	EXPECT_FALSE(AndroidLibraryReader::Read(Vector<u8>(64, 0), library, error));
	EXPECT_TRUE(AndroidLibraryReader::IsSystemLibrary("libvulkan.so"));
	EXPECT_FALSE(AndroidLibraryReader::IsSystemLibrary("libc++_shared.so"));
}

TEST(AndroidLibraryReaderTest, MisalignedAndForeignAreReported) {
	SyntheticLibrary shape;
	shape.alignment = 4096;
	shape.needed = {str("libc.so"), str("libc++_shared.so")};
	shape.relroInsideData = true;
	const Vector<u8> bytes = MakeLibrary(shape);
	AndroidLibraryReader::Library library;
	str error;
	ASSERT_TRUE(AndroidLibraryReader::Read(bytes, library, error)) << error;
	Vector<str> problems;
	AndroidLibraryReader::Check("lib/arm64-v8a/libGame.so", library, problems);
	ASSERT_EQ(problems.size(), 4u);
	EXPECT_EQ(problems[0], "'lib/arm64-v8a/libGame.so' has a segment aligned to 4096 (16384 needed). Rebuild it with -Wl,-z,max-page-size=16384.");
	EXPECT_NE(problems[2].find("0x5000"), str::npos) << problems[2];
	EXPECT_EQ(problems[3], "'lib/arm64-v8a/libGame.so' needs 'libc++_shared.so' (not an Android system library).");
}

TEST_F(AndroidSigningTest, PasswordsNeverReachACommandLine) {
	const str store = "pw-store-7Hq";
	const str keyPassword = "pw-key-9Zx";
	WriteFile(_root / "release.p12", "store");
	ResolvedProfile profile;
	profile.settings.push_back(Make("keystore", "release.p12", "release.p12"));
	profile.settings.push_back(Make("keyAlias", "upload", "upload"));
	profile.settings.push_back(Make("keystorePassword", store, "${ENV:SLT_TEST_STORE}"));
	profile.settings.push_back(Make("keyPassword", keyPassword, "${ENV:SLT_TEST_KEY}"));
	AndroidSigning::Key key;
	str error;
	ASSERT_TRUE(AndroidSigning::ResolveKey(Root(), profile, key, error)) << error;
	EXPECT_FALSE(key.debug);
	EXPECT_EQ(key.keystore, Root() + "/release.p12");
	EXPECT_EQ(key.alias, "upload");

	const AndroidSigning::Command command = AndroidSigning::MakeSignCommand(_tools, key, Root() + "/in.apk", Root() + "/out.apk");
	EXPECT_EQ(command.commandLine.find(store), str::npos);
	EXPECT_EQ(command.commandLine.find(keyPassword), str::npos);
	ASSERT_EQ(command.variables.size(), 2u);
	EXPECT_NE(command.variables[0].name, command.variables[1].name);
	EXPECT_NE(AndroidSigning::MakeSignCommand(_tools, key, "a", "b").variables[0].name, command.variables[0].name);

	const str receipt = Run(command);
	const str arguments = receipt.substr(0, receipt.find('\n'));
	EXPECT_NE(arguments.find(" sign --v1-signing-enabled false --ks "), str::npos) << receipt;
	EXPECT_NE(arguments.find("--ks-pass env:SLT_SIGN_"), str::npos) << receipt;
	EXPECT_NE(arguments.find("--key-pass env:SLT_SIGN_"), str::npos) << receipt;
	EXPECT_EQ(arguments.find(store), str::npos) << receipt;
	EXPECT_EQ(arguments.find(keyPassword), str::npos) << receipt;
	EXPECT_NE(receipt.find(command.variables[0].name + "=" + store + "\n"), str::npos) << receipt;
	EXPECT_NE(receipt.find(command.variables[1].name + "=" + keyPassword + "\n"), str::npos) << receipt;

	ResolvedProfile unset;
	unset.settings.push_back(Make("keystore", "release.p12", "release.p12"));
	unset.settings.push_back(Make("keyAlias", "upload", "upload"));
	unset.settings.push_back(Make("keystorePassword", "${ENV:SLT_TEST_UNSET}", "${ENV:SLT_TEST_UNSET}"));
	EXPECT_FALSE(AndroidSigning::ResolveKey(Root(), unset, key, error));
	EXPECT_NE(error.find("SLT_TEST_UNSET"), str::npos) << error;
	unset.settings[2] = Make("keystorePassword", "hunter2", "hunter2");
	EXPECT_FALSE(AndroidSigning::ResolveKey(Root(), unset, key, error));
	EXPECT_EQ(error.find("hunter2"), str::npos) << error;
}

TEST_F(AndroidSigningTest, DebugKeyIsMadeOnce) {
	const str keystore = (_root / "UserData" / "debug.keystore").generic_string();
	const AndroidSigning::Key key = AndroidSigning::MakeDebugKey(keystore);
	EXPECT_TRUE(key.debug);
	EXPECT_EQ(key.alias, "androiddebugkey");
	const AndroidSigning::Command first = AndroidSigning::MakeDebugKeystoreCommand(_tools, key);
	ASSERT_FALSE(first.commandLine.empty());
	EXPECT_NE(first.commandLine.find("-genkeypair"), str::npos);
	EXPECT_NE(first.commandLine.find("-storetype PKCS12"), str::npos);
	EXPECT_NE(first.commandLine.find("-storepass:env SLT_SIGN_"), str::npos);
	EXPECT_EQ(first.commandLine.find("-storepass android"), str::npos);
	const str receipt = Run(first);
	EXPECT_NE(receipt.find("=android\n"), str::npos) << receipt;

	WriteFile(keystore, "made");
	EXPECT_TRUE(AndroidSigning::MakeDebugKeystoreCommand(_tools, key).commandLine.empty());
	EXPECT_TRUE(AndroidSigning::GetDebugKeystorePath().ends_with("Shalltear/Android/debug.keystore")) << AndroidSigning::GetDebugKeystorePath();
}

TEST_F(AndroidSigningTest, LogHasNoPassword) {
	str reason;
	if (!AndroidTarget().IsAvailable(reason)) {
		GTEST_SKIP() << reason;
	}
	const str store = "pw-logged-Q4m";
	const fs::path project = _root / "Game";
	WriteFile(project / "Project.ini", "[Project]\nname = Pocket Game\n");
	WriteFile(project / "release.p12", "store");
	BuildProfile profile = PhoneProfile();
	profile.SetString("keystore", "release.p12");
	profile.SetString("keyAlias", "upload");
	profile.SetString("keystorePassword", "${ENV:SLT_TEST_ANDROID_STORE}");
	profile.SetString("buildNumber", "3");
	const PhoneBuild build = BuildPhone(_root, _receipt, project, profile, {{"SLT_TEST_ANDROID_STORE", store}});
	const BuildResult& result = build.result;
	const str& logged = build.logged;

	ASSERT_EQ(result.profiles.size(), 1u);
	EXPECT_EQ(result.profiles[0].outcome, BuildOutcome::Succeeded) << result.profiles[0].reason << "\n"
																   << logged;
	EXPECT_EQ(result.profiles[0].outputPath, (project / "Builds" / "Phone" / "PocketGame.apk").generic_string());
	EXPECT_NE(logged.find("apksigner sign: "), str::npos) << logged;
	EXPECT_NE(logged.find("--ks-pass env:SLT_SIGN_"), str::npos) << logged;
	EXPECT_EQ(logged.find(store), str::npos) << logged;
	const str receipt = ReadFile(_receipt);
	EXPECT_NE(receipt.find("RUN compile --dir"), str::npos) << receipt;
	EXPECT_NE(receipt.find("RUN link --output-to-dir"), str::npos) << receipt;
	EXPECT_NE(receipt.find("--version-code 3"), str::npos) << receipt;
	EXPECT_NE(receipt.find(" sign --v1-signing-enabled false --ks "), str::npos) << receipt;
	EXPECT_EQ(receipt.find(store), str::npos) << receipt;
}

TEST_F(AndroidPackageToolTest, Aapt2AcceptsTheManifest) {
	ASSERT_TRUE(WriteTree());
	ASSERT_TRUE(Link(At("probe.apk"), false));
	int exitCode = -1;
	const str badging = Tool(Q(_tools.aapt2) + " dump badging " + Q(At("probe.apk")), exitCode);
	ASSERT_EQ(exitCode, 0) << badging;
	EXPECT_NE(badging.find("package: name='com.acme.pocket' versionCode='7'"), str::npos) << badging;
	EXPECT_NE(badging.find(std::format("minSdkVersion:'{}'", _tools.minAPI)), str::npos) << badging;
	EXPECT_NE(badging.find(std::format("targetSdkVersion:'{}'", _tools.targetAPI)), str::npos) << badging;
	EXPECT_NE(badging.find("uses-feature: name='android.hardware.vulkan.version' version='4206592'"), str::npos) << badging;
	EXPECT_NE(badging.find("launchable-activity: name='dev.shalltear.player.PlayerActivity'"), str::npos) << badging;
	EXPECT_NE(badging.find("uses-permission: name='android.permission.VIBRATE'"), str::npos) << badging;
}

TEST_F(AndroidPackageToolTest, SignedPackageVerifies) {
	const str package = Package(Layer());
	ASSERT_FALSE(package.empty());
	int exitCode = -1;
	str log = Tool(Q(_tools.zipalign) + " -c -P 16 4 " + Q(package), exitCode);
	EXPECT_EQ(exitCode, 0) << log;
	log = Tool(Q(_tools.java) + " -jar " + Q(_tools.apksigner) + " verify " + Q(package), exitCode);
	EXPECT_EQ(exitCode, 0) << log;
	Vector<str> problems;
	AndroidSteps::VerifyPackage(package, "x86_64", problems);
	EXPECT_TRUE(problems.empty()) << Joined(problems);
	Vector<ZipEntryInfo> entries{GetMemoryResource(MemTag::Debug)};
	str error;
	ASSERT_TRUE(ReadZipDirectory(package, entries, error)) << error;
	for (const ZipEntryInfo& entry : entries) {
		EXPECT_FALSE(entry.name.starts_with("META-INF/")) << entry.name;
	}
}

TEST_F(AndroidPackageToolTest, MisalignedLibraryIsRefused) {
	Vector<u8> library = Layer();
	u64 segments = 0;
	u16 entrySize = 0;
	u16 entryCount = 0;
	std::memcpy(&segments, library.data() + 0x20, sizeof(segments));
	std::memcpy(&entrySize, library.data() + 0x36, sizeof(entrySize));
	std::memcpy(&entryCount, library.data() + 0x38, sizeof(entryCount));
	u64 load = 0;
	for (u16 index = 0; index < entryCount && load == 0; ++index) {
		u32 type = 0;
		std::memcpy(&type, library.data() + segments + index * entrySize, sizeof(type));
		load = type == 1 ? segments + index * entrySize : 0;
	}
	ASSERT_NE(load, 0u);
	const u64 alignment = 4096;
	std::memcpy(library.data() + load + 48, &alignment, sizeof(alignment));
	const str package = Package(library);
	ASSERT_FALSE(package.empty());
	Vector<str> problems;
	AndroidSteps::VerifyPackage(package, "x86_64", problems);
	ASSERT_FALSE(problems.empty());
	EXPECT_EQ(problems[0], "'lib/x86_64/libShalltearPlayer.so' has a segment aligned to 4096 (16384 needed). Rebuild it with -Wl,-z,max-page-size=16384.");
}

TEST_F(AndroidPackageToolTest, ForeignDependencyIsRefused) {
	Vector<u8> library = Layer();
	const str bytes(library.begin(), library.end());
	const size_t at = bytes.find(str("libdl.so") + '\0');
	ASSERT_NE(at, str::npos);
	std::memcpy(library.data() + at, "libxy.so", 8);
	const str package = Package(library);
	ASSERT_FALSE(package.empty());
	Vector<str> problems;
	AndroidSteps::VerifyPackage(package, "x86_64", problems);
	ASSERT_EQ(problems.size(), 1u) << Joined(problems);
	EXPECT_EQ(problems[0], "'lib/x86_64/libShalltearPlayer.so' needs 'libxy.so' (not an Android system library).");
}

TEST(AndroidBundleTest, ModuleHasTheBundleLayout) {
	const fs::path root = MakeRoot("androidmodule");
	WriteFile(root / "linked" / "AndroidManifest.xml", "proto");
	WriteFile(root / "linked" / "resources.pb", "table");
	WriteFile(root / "linked" / "res" / "mipmap-mdpi" / "ic_launcher.png", "png");
	WriteFile(root / "tree" / "AndroidManifest.xml", "text");
	WriteFile(root / "tree" / "dex" / "classes2.dex", "second");
	WriteFile(root / "tree" / "dex" / "classes.dex", "first");
	WriteFile(root / "tree" / "lib" / "x86_64" / str(AndroidSteps::PlayerLibrary), "elf");
	WriteFile(root / "tree" / str(AndroidSteps::PackageEntry), "content");
	Vector<AndroidSteps::StagedFile> entries{GetMemoryResource(MemTag::Debug)};
	AndroidSteps::CollectModuleEntries((root / "linked").generic_string(), (root / "tree").generic_string(), true, entries);
	Vector<str> names;
	for (const AndroidSteps::StagedFile& entry : entries) {
		names.push_back(entry.entry);
	}
	const Vector<str> expected = {"manifest/AndroidManifest.xml", "res/mipmap-mdpi/ic_launcher.png", "resources.pb", "dex/classes.dex", "dex/classes2.dex",
								  "lib/x86_64/libShalltearPlayer.so", "assets/Data/Content.slpak"};
	EXPECT_EQ(names, expected) << Joined(names);
	std::error_code ec;
	fs::remove_all(root, ec);
}

TEST(AndroidBundleTest, CommandsCarryTheConfigSymbolsAndKey) {
	const str config = AndroidBundle::RenderConfig();
	EXPECT_NE(config.find("\"uncompressedGlob\": [\"assets/**\"]"), str::npos) << config;
	EXPECT_NE(config.find("\"alignment\": \"PAGE_ALIGNMENT_16K\""), str::npos) << config;

	AndroidTools tools;
	tools.java = "java";
	tools.bundletool = "bundletool.jar";
	tools.aapt2 = "aapt2";
	tools.adb = "adb";
	const AndroidBundle::SymbolFile symbol{"x86_64", str(AndroidSteps::PlayerLibrary), "symbols/x86_64/libShalltearPlayer.so"};
	const str modules[] = {"base.zip"};
	const str build = AndroidBundle::MakeBuildBundleCommand(tools, modules, "BundleConfig.json", {&symbol, 1}, "unsigned.aab");
	EXPECT_NE(build.find(" build-bundle "), str::npos) << build;
	EXPECT_NE(build.find("--modules=base.zip"), str::npos) << build;
	EXPECT_NE(build.find("--config=BundleConfig.json"), str::npos) << build;
	EXPECT_NE(build.find("--metadata-file=com.android.tools.build.debugsymbols/x86_64/libShalltearPlayer.so.dbg:symbols/x86_64/libShalltearPlayer.so"),
			  str::npos)
		<< build;

	const AndroidSigning::Key key = AndroidSigning::MakeDebugKey("debug.keystore");
	const str universal = AndroidBundle::MakeBuildApksCommand(tools, {"game.aab", "game.apks", "universal", {}}, key);
	EXPECT_NE(universal.find("--mode=universal"), str::npos) << universal;
	EXPECT_NE(universal.find("--ks=debug.keystore"), str::npos) << universal;
	EXPECT_NE(universal.find("--ks-key-alias=androiddebugkey"), str::npos) << universal;
	EXPECT_EQ(universal.find("--connected-device"), str::npos) << universal;
	const str device = AndroidBundle::MakeBuildApksCommand(tools, {"game.aab", "game.apks", {}, "emulator-5554"}, key);
	EXPECT_NE(device.find("--connected-device"), str::npos) << device;
	EXPECT_NE(device.find("--device-id=emulator-5554"), str::npos) << device;
	EXPECT_NE(device.find("--adb=adb"), str::npos) << device;
	const str install = AndroidBundle::MakeInstallApksCommand(tools, "game.apks", "emulator-5554");
	EXPECT_NE(install.find(" install-apks "), str::npos) << install;
	EXPECT_NE(install.find("--apks=game.apks"), str::npos) << install;
	EXPECT_NE(install.find("--adb=adb"), str::npos) << install;
	EXPECT_NE(install.find("--device-id=emulator-5554"), str::npos) << install;
}

TEST(AndroidBundleTest, SymbolsZipHasDbgEntries) {
	const fs::path root = MakeRoot("androidsymbols");
	WriteFile(root / "symbols" / "x86_64" / str(AndroidSteps::PlayerLibrary), "elf for x86_64");
	WriteFile(root / "symbols" / "arm64-v8a" / str(AndroidSteps::PlayerLibrary), "elf for arm64");
	Vector<AndroidBundle::SymbolFile> files{GetMemoryResource(MemTag::Debug)};
	AndroidBundle::CollectSymbols((root / "symbols").generic_string(), "x86_64", files);
	ASSERT_EQ(files.size(), 1u);
	str error;
	const str zip = (root / "Builds" / "Pocket-symbols.zip").generic_string();
	ASSERT_TRUE(AndroidBundle::WriteSymbolsZip(files, zip, error)) << error;
	Vector<ZipEntryInfo> entries{GetMemoryResource(MemTag::Debug)};
	ASSERT_TRUE(ReadZipDirectory(zip, entries, error)) << error;
	ASSERT_EQ(entries.size(), 1u);
	EXPECT_EQ(entries[0].name, "x86_64/libShalltearPlayer.so.dbg");
	EXPECT_EQ(entries[0].size, 14u);
	files.clear();
	EXPECT_FALSE(AndroidBundle::WriteSymbolsZip(files, zip, error));
	std::error_code ec;
	fs::remove_all(root, ec);
}

TEST(AndroidBundleTest, OverLimitIsDescribed) {
	EXPECT_EQ(AndroidSteps::DescribeOverLimit("this APK", 100'000'000, 100), "");
	EXPECT_EQ(AndroidSteps::DescribeOverLimit("this APK", 150'400'000, 100), "this APK is about 150 MB (Google Play's limit is 100 MB).");
	EXPECT_EQ(AndroidSteps::DescribeOverLimit("the base module", 900'000'000, 0), "");
}

TEST_F(AndroidSigningTest, PromptedPasswordsStayInMemory) {
	str reason;
	if (!AndroidTarget().IsAvailable(reason)) {
		GTEST_SKIP() << reason;
	}
	const str store = "pw-typed-W7c";
	const fs::path project = _root / "Game";
	WriteFile(project / "Project.ini", "[Project]\nname = Pocket Game\n");
	WriteFile(project / "release.p12", "store");
	BuildProfile profile = PhoneProfile();
	profile.SetString("keystore", "release.p12");
	profile.SetString("keyAlias", "upload");
	profile.SetString("packageFormat", "AAB");
	profile.SetString("configuration", "Release");
	profile.SetString("buildNumber", "4");
	AndroidSigning::RememberPasswords((project / "release.p12").generic_string(), "upload", store, {});
	const PhoneBuild build = BuildPhone(_root, _receipt, project, profile);
	AndroidSigning::ForgetAllPasswords();

	ASSERT_EQ(build.result.profiles.size(), 1u);
	EXPECT_EQ(build.result.profiles[0].outcome, BuildOutcome::Succeeded) << Issues(build.result.profiles[0]) << build.logged;
	EXPECT_EQ(build.result.profiles[0].outputPath, (project / "Builds" / "Phone" / "PocketGame.aab").generic_string());
	EXPECT_NE(build.logged.find("jarsigner: "), str::npos) << build.logged;
	EXPECT_NE(build.logged.find("-storepass:env SLT_SIGN_"), str::npos) << build.logged;
	EXPECT_EQ(build.logged.find(store), str::npos) << build.logged;
	const str receipt = ReadFile(_receipt);
	EXPECT_NE(receipt.find("RUN link --proto-format --output-to-dir"), str::npos) << receipt;
	EXPECT_NE(receipt.find(" build-bundle "), str::npos) << receipt;
	EXPECT_NE(receipt.find("-signedjar"), str::npos) << receipt;
	EXPECT_EQ(receipt.find(store), str::npos) << receipt;
	std::error_code ec;
	for (const fs::path& folder : {project, _root / "UserData"}) {
		for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
			if (it->is_regular_file()) {
				EXPECT_EQ(ReadFile(it->path()).find(store), str::npos) << it->path().generic_string();
			}
		}
	}
}

TEST_F(AndroidSigningTest, ReleaseBundleRefusesTheDebugKey) {
	str reason;
	if (!AndroidTarget().IsAvailable(reason)) {
		GTEST_SKIP() << reason;
	}
	const fs::path project = _root / "Game";
	WriteFile(project / "Project.ini", "[Project]\nname = Pocket Game\n");
	BuildProfile profile = PhoneProfile();
	profile.SetString("packageFormat", "AAB");
	profile.SetString("configuration", "Release");
	profile.SetString("buildNumber", "5");
	const PhoneBuild release = BuildPhone(_root, _receipt, project, profile);
	ASSERT_EQ(release.result.profiles.size(), 1u);
	EXPECT_EQ(release.result.profiles[0].outcome, BuildOutcome::Failed);
	EXPECT_NE(Issues(release.result.profiles[0]).find("a Release bundle can't use the debug key"), str::npos) << Issues(release.result.profiles[0]);
	EXPECT_EQ(ReadFile(_receipt).find("-signedjar"), str::npos);

	std::error_code ec;
	fs::remove(_receipt, ec);
	profile.SetString("configuration", "Debug");
	const PhoneBuild debug = BuildPhone(_root, _receipt, project, profile);
	ASSERT_EQ(debug.result.profiles.size(), 1u);
	EXPECT_EQ(debug.result.profiles[0].outcome, BuildOutcome::Succeeded) << Issues(debug.result.profiles[0]) << debug.logged;
	EXPECT_NE(debug.logged.find("jarsigner (debug key): "), str::npos) << debug.logged;
}

TEST_F(AndroidBundleToolTest, BundleValidates) {
	const str bundle = Bundle(Layer(), false);
	ASSERT_FALSE(bundle.empty());
	str log;
	EXPECT_TRUE(Run(AndroidBundle::MakeValidateCommand(_tools, bundle), log)) << log;
	Vector<str> problems;
	AndroidSteps::VerifyBundle(bundle, "x86_64", false, problems);
	EXPECT_TRUE(problems.empty()) << Joined(problems);
	problems.clear();
	AndroidSteps::VerifyBundle(At("unsigned.aab"), "x86_64", false, problems);
	ASSERT_EQ(problems.size(), 1u) << Joined(problems);
	EXPECT_NE(problems[0].find("has no JAR signature"), str::npos) << problems[0];
}

TEST_F(AndroidBundleToolTest, ConfigAsksFor16KPageAlignment) {
	const str bundle = Bundle(Layer(), false);
	ASSERT_FALSE(bundle.empty());
	str config;
	ASSERT_TRUE(Run(AndroidBundle::MakeDumpConfigCommand(_tools, bundle), config)) << config;
	EXPECT_NE(config.find("PAGE_ALIGNMENT_16K"), str::npos) << config;
	EXPECT_NE(config.find("assets/**"), str::npos) << config;
}

TEST_F(AndroidBundleToolTest, SymbolsAreInTheMetadata) {
	const str bundle = Bundle(Layer(), true);
	ASSERT_FALSE(bundle.empty());
	Vector<ZipEntryInfo> entries{GetMemoryResource(MemTag::Debug)};
	str error;
	ASSERT_TRUE(ReadZipDirectory(bundle, entries, error)) << error;
	const ZipEntryInfo* found = nullptr;
	for (const ZipEntryInfo& entry : entries) {
		if (entry.name == "BUNDLE-METADATA/com.android.tools.build.debugsymbols/x86_64/libShalltearPlayer.so.dbg") {
			found = &entry;
		}
	}
	ASSERT_NE(found, nullptr);
	EXPECT_EQ(found->size, Layer().size());
}

TEST_F(AndroidBundleToolTest, UniversalApkPassesVerify) {
	const str bundle = Bundle(Layer(), false);
	ASSERT_FALSE(bundle.empty());
	str log;
	ASSERT_TRUE(Run(AndroidBundle::MakeBuildApksCommand(_tools, {bundle, At("game.apks"), "universal", {}}, _key), log)) << log;
	str error;
	ASSERT_TRUE(AndroidBundle::ExtractEntry(At("game.apks"), "universal.apk", At("universal.apk"), error)) << error;
	EXPECT_TRUE(Run(Q(_tools.zipalign) + " -c -P 16 4 " + Q(At("universal.apk")), log)) << log;
	EXPECT_TRUE(Run(Q(_tools.java) + " -jar " + Q(_tools.apksigner) + " verify " + Q(At("universal.apk")), log)) << log;
	Vector<str> problems;
	AndroidSteps::VerifyPackage(At("universal.apk"), "x86_64", problems);
	EXPECT_TRUE(problems.empty()) << Joined(problems);
}

TEST(AndroidBundleTest, PackManifestIsInstallTimeAssetPack) {
	const str manifest = AndroidManifest::RenderAssetPack("com.pocket.game", "content");
	EXPECT_NE(manifest.find("package=\"com.pocket.game\" split=\"content\""), str::npos) << manifest;
	EXPECT_NE(manifest.find("<dist:module dist:type=\"asset-pack\">"), str::npos) << manifest;
	EXPECT_NE(manifest.find("<dist:fusing dist:include=\"true\" />"), str::npos) << manifest;
	EXPECT_NE(manifest.find("<dist:install-time />"), str::npos) << manifest;
	EXPECT_EQ(manifest.find("<application"), str::npos) << manifest;
}

TEST_F(AndroidBundleToolTest, AssetPackModuleValidates) {
	const str bundle = Bundle(Layer(), false, true);
	ASSERT_FALSE(bundle.empty());
	str log;
	EXPECT_TRUE(Run(AndroidBundle::MakeValidateCommand(_tools, bundle), log)) << log;
	Vector<str> problems;
	AndroidSteps::VerifyBundle(bundle, "x86_64", true, problems);
	EXPECT_TRUE(problems.empty()) << Joined(problems);
	problems.clear();
	AndroidSteps::VerifyBundle(bundle, "x86_64", false, problems);
	ASSERT_EQ(problems.size(), 1u) << Joined(problems);
	EXPECT_NE(problems[0].find("base/assets/Data/Content.slpak"), str::npos) << problems[0];
}

TEST_F(AndroidBundleToolTest, ContentIsNotInTheBase) {
	const str bundle = Bundle(Layer(), false, true);
	ASSERT_FALSE(bundle.empty());
	Vector<ZipEntryInfo> entries{GetMemoryResource(MemTag::Debug)};
	str error;
	ASSERT_TRUE(ReadZipDirectory(bundle, entries, error)) << error;
	auto has = [&entries](std::string_view name) {
		return std::any_of(entries.begin(), entries.end(), [name](const ZipEntryInfo& entry) { return entry.name == name; });
	};
	EXPECT_TRUE(has("content/assets/Data/Content.slpak"));
	EXPECT_TRUE(has("content/manifest/AndroidManifest.xml"));
	EXPECT_FALSE(has("base/assets/Data/Content.slpak"));
	EXPECT_TRUE(has("base/lib/x86_64/libShalltearPlayer.so"));
	u64 base = 0;
	u64 pack = 0;
	ASSERT_TRUE(AndroidBundle::MeasureModule(bundle, AndroidBundle::BaseModule, base, error)) << error;
	ASSERT_TRUE(AndroidBundle::MeasureModule(bundle, AndroidBundle::ContentModule, pack, error)) << error;
	EXPECT_GT(base, 0u);
	EXPECT_GT(pack, 0u);
}

TEST_F(AndroidBundleToolTest, PackManifestHasInstallTimeDelivery) {
	const str bundle = Bundle(Layer(), false, true);
	ASSERT_FALSE(bundle.empty());
	str manifest;
	ASSERT_TRUE(Run(Q(_tools.java) + " -jar " + Q(_tools.bundletool) + " dump manifest " + Q("--bundle=" + bundle) + " --module=content", manifest)) << manifest;
	EXPECT_NE(manifest.find("asset-pack"), str::npos) << manifest;
	EXPECT_NE(manifest.find("install-time"), str::npos) << manifest;
	EXPECT_NE(manifest.find("split=\"content\""), str::npos) << manifest;
}
