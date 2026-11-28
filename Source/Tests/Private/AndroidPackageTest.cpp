#include "TestsPCH.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/BuildTarget.h"
#include "Shalltear/Editor/ChildProcess.h"

#include "Android/AndroidLibraryReader.h"
#include "Android/AndroidManifest.h"
#include "Android/AndroidSigning.h"
#include "Android/AndroidSteps.h"
#include "Targets/AndroidTarget.h"
#include "TestPlatform.h"
#include "ZipWriter.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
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
			if (std::string_view(SLT_TEST_HOST_TARGET) == "Android") {
				GTEST_SKIP() << "signing runs in the editor on a Windows or Linux host";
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
	const str store = "pw-logged-Q4m";
	const fs::path checkout = _root / "checkout";
	WriteFile(checkout / "CMake" / "Toolchains" / "AndroidVersions.json",
			  R"({"minAPI": 33, "targetAPI": 36, "buildTools": {"version": "1.0"}, "jdk": {"version": "1.0"}, "bundletool": {"version": "1.0"},
"validationLayer": {"version": "1.0"}, "platform": {"api": 36}})");
	const fs::path android = checkout / "External" / "Prebuilt" / "android";
	std::error_code ec;
	for (const fs::path& tool : {android / "build-tools" / "1.0" / ("aapt2" SLT_TEST_EXE_SUFFIX), android / "build-tools" / "1.0" / ("zipalign" SLT_TEST_EXE_SUFFIX),
								 android / "jdk" / "1.0" / "bin" / ("java" SLT_TEST_EXE_SUFFIX), android / "jdk" / "1.0" / "bin" / ("keytool" SLT_TEST_EXE_SUFFIX)}) {
		fs::create_directories(tool.parent_path(), ec);
		fs::copy_file(StandIn(), tool, ec);
		ASSERT_FALSE(ec) << ec.message();
	}
	WriteFile(android / "build-tools" / "1.0" / "lib" / "apksigner.jar", "jar");
	WriteFile(android / "platforms" / "android-36" / "android.jar", "jar");
	AndroidTools::SetCheckout(checkout.generic_string());

	const fs::path project = _root / "Game";
	WriteFile(project / "Project.ini", "[Project]\nname = Pocket Game\n");
	WriteFile(project / "release.p12", "store");
	BuildProfile profile;
	profile.name = "Phone";
	profile.target = str(AndroidTarget::Id);
	profile.SetString("keystore", "release.p12");
	profile.SetString("keyAlias", "upload");
	profile.SetString("keystorePassword", "${ENV:SLT_TEST_ANDROID_STORE}");
	profile.SetString("buildNumber", "3");
	ASSERT_TRUE(BuildProfileOps::SaveProfile(BuildProfileOps::GetProfilePath(project.generic_string(), "Phone"), profile));

	const str previousStore = TestPlatform::GetEnvironment("SLT_TEST_ANDROID_STORE");
	const str previousReceipt = TestPlatform::GetEnvironment("SLT_TEST_STAND_IN_RECEIPT");
	TestPlatform::SetEnvironment("SLT_TEST_ANDROID_STORE", store);
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_RECEIPT", _receipt.generic_string());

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
	BuildResult result;
	{
		BuildPipeline pipeline;
		BuildRequest request;
		request.projectPath = project.generic_string();
		request.profiles.push_back("Phone");
		str refusal;
		ASSERT_TRUE(pipeline.Request(request, refusal)) << refusal;
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
		while (pipeline.IsBusy() && std::chrono::steady_clock::now() < deadline) {
			pipeline.PumpMainThread();
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		result = pipeline.GetResult();
	}
	SLT_LOG_INFO("AndroidSigningTest", "barrier");
	for (int spin = 0; spin < 2000 && sink->Messages().find("barrier") == str::npos; ++spin) {
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	const str logged = sink->Messages();
	LogManager::Terminate();
	JobSystem::Terminate();
	TestPlatform::SetEnvironment("SLT_TEST_ANDROID_STORE", previousStore);
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_RECEIPT", previousReceipt);
	BuildStepRegistry::Shutdown();
	BuildTargetRegistry::Shutdown();
	AndroidTools::SetCheckout({});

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
