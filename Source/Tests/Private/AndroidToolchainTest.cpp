#include "TestsPCH.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/BuildTarget.h"

#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"

#include "AndroidFakeTools.h"
#include "BuildIssueActions.h"
#include "Checksums.h"
#include "Inflate.h"
#include "ScopedSettingsStore.h"
#include "Targets/AndroidTarget.h"
#include "Android/AndroidToolchain.h"
#include "Android/AndroidToolsFlow.h"
#include "TestPlatform.h"
#include "ZipWriter.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;
	namespace Tools = Shalltear::AndroidToolchain;

	fs::path MakeRoot(const char* label) {
		static std::atomic<u64> counter{0};
		const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
		const fs::path root = fs::temp_directory_path() / (std::string("shalltear_") + label + "_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
		fs::create_directories(root);
		return root;
	}

	Vector<u8> FromHex(std::string_view hex) {
		Vector<u8> out;
		for (size_t at = 0; at + 1 < hex.size(); at += 2) {
			out.push_back(static_cast<u8>(std::stoi(std::string(hex.substr(at, 2)), nullptr, 16)));
		}
		return out;
	}

	std::string Words() {
		std::string out;
		for (int index = 0; index < 400; ++index) {
			out += (index > 0 ? " word" : "word") + std::to_string(index * 7 % 23);
		}
		return out;
	}

	std::string HexOf(std::string_view text) {
		Checksums::SHA256 hash;
		hash.Update({reinterpret_cast<const u8*>(text.data()), text.size()});
		return hash.Finish();
	}

	Tools::Versions FakeVersions(std::string_view version) {
		Tools::Versions versions;
		str error;
		EXPECT_TRUE(Tools::ParseVersions(AndroidFakeTools::VersionsJSON(version), Tools::GetHostName(), versions, error)) << error;
		return versions;
	}

	std::string FileURL(const fs::path& path) {
		const std::string generic = path.generic_string();
		return generic.starts_with('/') ? "file://" + generic : "file:///" + generic;
	}

	bool HasCurl() {
		int exitCode = -1;
		TestPlatform::RunCommand("curl --version", exitCode);
		return exitCode == 0;
	}

	std::string Listed(const fs::path& root) {
		Vector<std::string> files;
		std::error_code ec;
		for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
			if (it->is_regular_file(ec) || it->is_symlink(ec)) {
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

	str WriteZip(const fs::path& path, std::initializer_list<std::pair<const char*, const char*>> entries, u32 unixMode = 0) {
		ZipWriter writer;
		for (const auto& [name, text] : entries) {
			writer.AddBytes(name, {reinterpret_cast<const u8*>(text), std::string_view(text).size()}, 1, unixMode);
		}
		str error;
		EXPECT_TRUE(writer.Finish(path.generic_string(), error)) << error;
		return Checksums::HashFileSHA256(path.generic_string());
	}

	constexpr std::string_view LicenseText = "Terms and Conditions\n\nThis is the license.\n";

	void WriteOptionalTools(const fs::path& root, std::string_view version) {
		const std::string required(version);
		AndroidFakeTools::Touch(root / "platform-tools" / ("adb" SLT_TEST_EXE_SUFFIX));
		AndroidFakeTools::Touch(root / "platform-tools" / ".fetched", required);
		AndroidFakeTools::Touch(root / "bundletool" / ("bundletool-all-" + required + ".jar"));
		AndroidFakeTools::Touch(root / "bundletool" / ".fetched", required);
		for (const char* abi : {"arm64-v8a", "x86_64"}) {
			AndroidFakeTools::Touch(root / "validation-layer" / required / abi / "libVkLayer_khronos_validation.so");
		}
		AndroidFakeTools::Touch(root / "validation-layer" / required / ".fetched", required);
	}

	bool PumpUntil(AndroidToolsFlow::Flow& flow, AndroidToolsFlow::State state) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
		while (flow.GetState() != state && !flow.IsFinished() && std::chrono::steady_clock::now() < deadline) {
			flow.Pump();
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		return flow.GetState() == state;
	}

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

	class AndroidToolchainTest : public ::testing::Test {
	protected:
		fs::path _root;
		std::unique_ptr<ScopedUserDataDirectory> _userData;
		std::unique_ptr<AndroidFakeTools::ScopedToolEnvironment> _environment;

		void SetUp() override {
			_root = MakeRoot("androidtoolchain");
			_userData = std::make_unique<ScopedUserDataDirectory>(_root / "UserData");
			_environment = std::make_unique<AndroidFakeTools::ScopedToolEnvironment>();
		}

		void TearDown() override {
			_environment.reset();
			_userData.reset();
			Tools::SetBatchMode(false, false);
			AndroidTools::SetCheckout({});
			BuildTargetRegistry::Shutdown();
			BuildStepRegistry::Shutdown();
			std::error_code ec;
			fs::remove_all(_root, ec);
		}

		Tools::AcquireOptions Options(const Tools::Versions& versions, std::initializer_list<Tools::Component> components) const {
			Tools::AcquireOptions options;
			options.versions = versions;
			options.cacheRoot = (_root / "Cache").generic_string();
			options.components.assign(components.begin(), components.end());
			options.licenseHash = versions.licenseHash;
			return options;
		}

		AndroidToolsFlow::Options FlowOptions(const Tools::Versions& versions) const {
			const fs::path manifest = _root / "repository.xml";
			AndroidFakeTools::Touch(manifest, std::string("<sdk:sdk-repository>\n<license id=\"") + versions.licenseId + "\" type=\"text\">" +
												  std::string(LicenseText) + "</license>\n</sdk:sdk-repository>\n");
			AndroidToolsFlow::Options options;
			options.versions = versions;
			options.discovery.cacheRoot = (_root / "Cache").generic_string();
			options.discovery.checkoutRoot = (_root / "Checkout").generic_string();
			options.manifestURL = FileURL(manifest);
			options.workFolder = (_root / "Work").generic_string();
			return options;
		}
	};

} // anonymous namespace

TEST(ChecksumsTest, KnownDigests) {
	auto sha256 = [](std::string_view text) { return HexOf(text); };
	EXPECT_EQ(sha256("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
	EXPECT_EQ(sha256(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
	EXPECT_EQ(sha256(std::string(1000, 'a')), "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3");
	Checksums::SHA256 split;
	const std::string text(1000, 'a');
	split.Update({reinterpret_cast<const u8*>(text.data()), 333});
	split.Update({reinterpret_cast<const u8*>(text.data()) + 333, 667});
	EXPECT_EQ(split.Finish(), "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3");
	Checksums::SHA1 sha1;
	sha1.Update({reinterpret_cast<const u8*>("abc"), 3});
	EXPECT_EQ(sha1.Finish(), "a9993e364706816aba3e25717850c26c9cd0d89d");
}

TEST(InflateTest, FixedHuffmanBlock) {
	const Vector<u8> packed = FromHex("cb48cdc9c957c84027751432f3d272124b521501");
	const std::string expected = "hello hello hello hello, inflate!";
	Vector<u8> out(expected.size());
	str error;
	ASSERT_TRUE(Inflate::Raw(packed, out, error)) << error;
	EXPECT_EQ(std::string(out.begin(), out.end()), expected);
}

TEST(InflateTest, DynamicHuffmanBlock) {
	const Vector<u8> packed =
		FromHex("ed8ec90d803010035ba104bc9ce9873f129fb44fe4a1081efed8d955463bfd7eae79ea230fa75657c9b5b12baab91606207d94f3e40d54403b3ba002e2848004c56f2e08285ad18a"
				"56b4a215ad68452b5a7fd47a01");
	const std::string expected = Words();
	Vector<u8> out(expected.size());
	str error;
	ASSERT_TRUE(Inflate::Raw(packed, out, error)) << error;
	EXPECT_EQ(std::string(out.begin(), out.end()), expected);
}

TEST(InflateTest, StoredBlock) {
	Vector<u8> packed = {0x01, 0x00, 0x03, 0xFF, 0xFC};
	for (u32 index = 0; index < 768; ++index) {
		packed.push_back(static_cast<u8>(index));
	}
	Vector<u8> out(768);
	str error;
	ASSERT_TRUE(Inflate::Raw(packed, out, error)) << error;
	for (u32 index = 0; index < 768; ++index) {
		ASSERT_EQ(out[index], static_cast<u8>(index));
	}
}

TEST(InflateTest, BrokenStreamsAreRefused) {
	const Vector<u8> packed = FromHex("cb48cdc9c957c84027751432f3d272124b521501");
	str error;
	Vector<u8> shorter(32);
	EXPECT_FALSE(Inflate::Raw(packed, shorter, error));
	EXPECT_NE(error.find("longer"), str::npos) << error;
	Vector<u8> longer(40);
	EXPECT_FALSE(Inflate::Raw(packed, longer, error));
	EXPECT_NE(error.find("shorter"), str::npos) << error;
	const Vector<u8> truncated(packed.begin(), packed.begin() + 8);
	Vector<u8> out(33);
	EXPECT_FALSE(Inflate::Raw(truncated, out, error));
	const Vector<u8> reserved = {0x07, 0x00};
	EXPECT_FALSE(Inflate::Raw(reserved, out, error));
	EXPECT_NE(error.find("reserved"), str::npos) << error;
	const Vector<u8> stored = {0x01, 0x05, 0x00, 0x00, 0x00, 'a', 'b', 'c', 'd', 'e'};
	Vector<u8> five(5);
	EXPECT_FALSE(Inflate::Raw(stored, five, error));
	EXPECT_NE(error.find("stored"), str::npos) << error;
}

TEST(ZipReaderTest, ReadsEntriesBackWithModes) {
	const fs::path root = MakeRoot("zipreader");
	const fs::path archive = root / "tools.zip";
	WriteZip(archive, {{"top/bin/aapt2", "tool"}, {"top/NOTICE", "text"}}, 0100755);
	ZipReader reader;
	str error;
	ASSERT_TRUE(reader.Open(archive.generic_string(), error)) << error;
	ASSERT_EQ(reader.GetEntries().size(), 2u);
	const ZipEntryInfo& tool = reader.GetEntries()[0];
	EXPECT_EQ(tool.name, "top/bin/aapt2");
	EXPECT_EQ(ZipReader::GetUnixMode(tool) & 0777u, 0755u);
	Vector<u8> bytes;
	ASSERT_TRUE(reader.Read(tool, bytes, error)) << error;
	EXPECT_EQ(std::string(bytes.begin(), bytes.end()), "tool");

	std::fstream stream(archive, std::ios::binary | std::ios::in | std::ios::out);
	stream.seekp(static_cast<std::streamoff>(tool.dataOffset));
	stream.put('T');
	stream.close();
	ZipReader corrupted;
	ASSERT_TRUE(corrupted.Open(archive.generic_string(), error)) << error;
	EXPECT_FALSE(corrupted.Read(corrupted.GetEntries()[0], bytes, error));
	EXPECT_NE(error.find("CRC"), str::npos) << error;
	std::error_code ec;
	fs::remove_all(root, ec);
}

TEST_F(AndroidToolchainTest, VersionsParse) {
	std::error_code ec;
	fs::path probe = fs::current_path(ec);
	fs::path versionsPath;
	for (int depth = 0; depth < 6 && !probe.empty() && versionsPath.empty(); ++depth) {
		if (fs::exists(probe / "CMake" / "Toolchains" / "AndroidVersions.json", ec)) {
			versionsPath = probe / "CMake" / "Toolchains" / "AndroidVersions.json";
		}
		probe = probe.parent_path();
	}
	ASSERT_FALSE(versionsPath.empty());
	std::ifstream stream(versionsPath, std::ios::binary);
	const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	for (const char* host : {"windows", "linux"}) {
		Tools::Versions versions;
		str error;
		ASSERT_TRUE(Tools::ParseVersions(text, host, versions, error)) << error;
		EXPECT_GE(versions.targetAPI, versions.minAPI);
		EXPECT_EQ(versions.licenseId, "android-sdk-license");
		for (const Tools::Archive* archive : {&versions.ndk, &versions.buildTools, &versions.platform, &versions.platformTools, &versions.jdk, &versions.bundletool, &versions.validationLayer}) {
			EXPECT_TRUE(archive->url.starts_with("https://")) << archive->url;
			EXPECT_EQ(archive->sha256.size(), 64u) << archive->url;
		}
		EXPECT_NE(versions.ndk.url.find(host), str::npos) << versions.ndk.url;
	}
}

TEST_F(AndroidToolchainTest, CandidatesInOrder) {
	const Tools::Versions versions = FakeVersions("1.0");
	Tools::DiscoveryOptions options;
	options.sdkOverride = (_root / "Override").generic_string();
	options.cacheRoot = (_root / "Cache").generic_string();
	options.checkoutRoot = (_root / "Checkout").generic_string();
	options.androidHome = (_root / "Home").generic_string();
	AndroidFakeTools::WriteLayout(_root / "Cache", "1.0");
	AndroidFakeTools::WriteLayout(_root / "Checkout", "1.0");
	AndroidFakeTools::Touch(_root / "Override" / "build-tools" / "1.0" / ("aapt2" SLT_TEST_EXE_SUFFIX));
	AndroidFakeTools::Touch(_root / "Override" / "build-tools" / "1.0" / "lib" / "apksigner.jar");
	AndroidFakeTools::Touch(_root / "Override" / "build-tools" / "1.0" / "source.properties", "Pkg.Revision=1.0\n");
	AndroidFakeTools::Touch(_root / "Home" / "platforms" / "android-36" / "android.jar");
	AndroidFakeTools::Touch(_root / "Home" / "platforms" / "android-36" / "source.properties", "Pkg.Revision=1\n");

	Tools::Discovery discovery = Tools::Discover(versions, options);
	EXPECT_TRUE(discovery.IsComplete()) << Tools::Describe(discovery);
	EXPECT_EQ(discovery.Get(Tools::Component::BuildTools).source, "the SDK Folder setting");
	EXPECT_EQ(discovery.Get(Tools::Component::Platform).source, "this computer's download");
	EXPECT_EQ(discovery.Get(Tools::Component::JDK).source, "this computer's download");

	options.sdkOverride.clear();
	fs::remove_all(_root / "Cache");
	discovery = Tools::Discover(versions, options);
	EXPECT_EQ(discovery.Get(Tools::Component::BuildTools).source, "the checkout");
	EXPECT_EQ(discovery.Get(Tools::Component::NDK).source, "the checkout");

	fs::remove_all(_root / "Checkout");
	discovery = Tools::Discover(versions, options);
	EXPECT_EQ(discovery.Get(Tools::Component::Platform).status, Tools::Status::Found);
	EXPECT_EQ(discovery.Get(Tools::Component::Platform).source, "ANDROID_HOME");
	EXPECT_EQ(discovery.Get(Tools::Component::BuildTools).status, Tools::Status::Missing);
	EXPECT_FALSE(discovery.IsComplete());
}

TEST_F(AndroidToolchainTest, WrongVersionIsReportedAndNotUsed) {
	const Tools::Versions versions = FakeVersions("1.0");
	Tools::DiscoveryOptions options;
	options.androidHome = (_root / "Home").generic_string();
	options.cacheRoot = (_root / "Cache").generic_string();
	AndroidFakeTools::Touch(_root / "Home" / "build-tools" / "0.9" / ("aapt2" SLT_TEST_EXE_SUFFIX));
	AndroidFakeTools::Touch(_root / "Home" / "build-tools" / "0.9" / "lib" / "apksigner.jar");
	AndroidFakeTools::Touch(_root / "Home" / "build-tools" / "0.9" / "source.properties", "Pkg.Revision=0.9\n");
	AndroidFakeTools::WriteLayout(_root / "Cache", "1.0");
	AndroidFakeTools::Touch(_root / "Cache" / "build-tools" / "1.0" / ".fetched", "0.8");

	const Tools::Discovery discovery = Tools::Discover(versions, options);
	const Tools::Found& buildTools = discovery.Get(Tools::Component::BuildTools);
	EXPECT_EQ(buildTools.status, Tools::Status::WrongVersion);
	EXPECT_EQ(buildTools.version, "0.8");
	EXPECT_EQ(buildTools.required, "1.0");
	EXPECT_FALSE(discovery.IsComplete());
	EXPECT_NE(Tools::DescribeMissing(discovery).find("build-tools 1.0 (found 0.8)"), str::npos) << Tools::DescribeMissing(discovery);
	EXPECT_NE(Tools::Describe(discovery).find("FOUND 0.8 (required 1.0)"), str::npos) << Tools::Describe(discovery);
	AndroidTools tools;
	Tools::FillTools(versions, discovery, tools);
	ASSERT_EQ(tools.missing.size(), 1u);
	EXPECT_EQ(tools.missing[0], "build-tools 1.0 (found 0.8)");

	fs::remove_all(_root / "Cache" / "build-tools");
	const Tools::Discovery home = Tools::Discover(versions, options);
	EXPECT_EQ(home.Get(Tools::Component::BuildTools).status, Tools::Status::WrongVersion);
	EXPECT_EQ(home.Get(Tools::Component::BuildTools).version, "0.9");
}

TEST_F(AndroidToolchainTest, InstalledSDKAtRequiredVersionsIsUsed) {
	const Tools::Versions versions = FakeVersions("1.0");
	Tools::DiscoveryOptions options;
	options.androidHome = (_root / "Home").generic_string();
	const fs::path home = _root / "Home";
	AndroidFakeTools::Touch(home / "build-tools" / "1.0" / ("aapt2" SLT_TEST_EXE_SUFFIX));
	AndroidFakeTools::Touch(home / "build-tools" / "1.0" / "lib" / "apksigner.jar");
	AndroidFakeTools::Touch(home / "build-tools" / "1.0" / "source.properties", "Pkg.Revision=1.0\n");
	AndroidFakeTools::Touch(home / "platform-tools" / ("adb" SLT_TEST_EXE_SUFFIX));
	AndroidFakeTools::Touch(home / "platform-tools" / "source.properties", "Pkg.Revision=1.0\n");
	AndroidFakeTools::Touch(home / "ndk" / "1.0" / "toolchains" / "llvm" / "prebuilt" / AndroidFakeTools::HostTag() / "sysroot" / "usr" / "include" / "android" /
							"api-level.h");
	AndroidFakeTools::Touch(home / "ndk" / "1.0" / "source.properties", "Pkg.Desc = Android NDK\nPkg.Revision = 1.0\n");
	const Tools::Discovery discovery = Tools::Discover(versions, options);
	for (Tools::Component component : {Tools::Component::BuildTools, Tools::Component::PlatformTools, Tools::Component::NDK}) {
		EXPECT_EQ(discovery.Get(component).status, Tools::Status::Found) << Tools::GetComponentName(component);
		EXPECT_EQ(discovery.Get(component).source, "ANDROID_HOME") << Tools::GetComponentName(component);
	}
	AndroidTools tools;
	Tools::FillTools(versions, discovery, tools);
	EXPECT_EQ(tools.aapt2, (home / "build-tools" / "1.0" / ("aapt2" SLT_TEST_EXE_SUFFIX)).generic_string());
	EXPECT_EQ(tools.ndk, (home / "ndk" / "1.0").generic_string());
}

TEST_F(AndroidToolchainTest, HashMismatchExtractsNothing) {
	if (!HasCurl()) {
		GTEST_SKIP() << "curl isn't on this machine";
	}
	Tools::Versions versions = FakeVersions("1.0");
	const fs::path archive = _root / "build-tools.zip";
	WriteZip(archive, {{"android-1.0/aapt2" SLT_TEST_EXE_SUFFIX, "tool"}, {"android-1.0/lib/apksigner.jar", "jar"}});
	versions.buildTools.url = FileURL(archive);
	versions.buildTools.sha256 = std::string(64, 'a');
	Tools::Acquire acquire(Options(versions, {Tools::Component::BuildTools}));
	EXPECT_FALSE(acquire.Run());
	EXPECT_EQ(acquire.GetStatus().step, Tools::Step::Failed);
	EXPECT_EQ(acquire.GetStatus().retries, 1u);
	EXPECT_NE(acquire.GetStatus().error.find("SHA-256"), str::npos) << acquire.GetStatus().error;
	EXPECT_EQ(Listed(_root / "Cache"), "") << Listed(_root / "Cache");
}

TEST_F(AndroidToolchainTest, CancelLeavesNoPartialInstall) {
	if (!HasCurl()) {
		GTEST_SKIP() << "curl isn't on this machine";
	}
	Tools::Versions versions = FakeVersions("1.0");
	const fs::path archive = _root / "build-tools.zip";
	versions.buildTools.sha256 = WriteZip(archive, {{"android-1.0/aapt2" SLT_TEST_EXE_SUFFIX, "tool"}, {"android-1.0/lib/apksigner.jar", "jar"}});
	versions.buildTools.url = FileURL(archive);
	Tools::Acquire acquire(Options(versions, {Tools::Component::BuildTools}));
	acquire.Start();
	acquire.Cancel();
	EXPECT_EQ(acquire.GetStatus().step, Tools::Step::Cancelled);
	EXPECT_EQ(acquire.DescribeStep(), "Download cancelled");
	EXPECT_EQ(Listed(_root / "Cache"), "") << Listed(_root / "Cache");
	EXPECT_FALSE(fs::exists(_root / "Cache" / "build-tools"));
}

TEST_F(AndroidToolchainTest, AcceptWritesTheLicenseFile) {
	if (!HasCurl()) {
		GTEST_SKIP() << "curl isn't on this machine";
	}
	Tools::Versions versions = FakeVersions("1.0");
	const fs::path buildTools = _root / "build-tools.zip";
	versions.buildTools.sha256 = WriteZip(buildTools, {{"android-1.0/aapt2" SLT_TEST_EXE_SUFFIX, "tool"}, {"android-1.0/lib/apksigner.jar", "jar"}});
	versions.buildTools.url = FileURL(buildTools);
	const fs::path platform = _root / "platform.zip";
	versions.platform.sha256 = WriteZip(platform, {{"android-36/android.jar", "jar"}, {"android-36/source.properties", "Pkg.Revision=1\n"}});
	versions.platform.url = FileURL(platform);
	AndroidFakeTools::WriteLayout(_root / "Checkout", "1.0");
	WriteOptionalTools(_root / "Checkout", "1.0");
	fs::remove_all(_root / "Checkout" / "build-tools");
	fs::remove_all(_root / "Checkout" / "platforms");

	AndroidToolsFlow::Flow flow(FlowOptions(versions));
	flow.Start();
	ASSERT_TRUE(PumpUntil(flow, AndroidToolsFlow::State::AwaitingAnswer)) << flow.DescribeStep();
	EXPECT_TRUE(flow.DescribeFetch().starts_with("Download build-tools 1.0, platform 36r1 (")) << flow.DescribeFetch();
	EXPECT_EQ(flow.GetLicenseText(), LicenseText);
	EXPECT_FALSE(fs::exists(_root / "Work"));
	flow.Accept();
	ASSERT_TRUE(PumpUntil(flow, AndroidToolsFlow::State::Done)) << flow.DescribeStep();
	const fs::path cache = _root / "Cache";
	EXPECT_TRUE(fs::is_regular_file(cache / "build-tools" / "1.0" / ("aapt2" SLT_TEST_EXE_SUFFIX)));
	EXPECT_TRUE(fs::is_regular_file(cache / "platforms" / "android-36" / "android.jar"));
	std::ifstream fetched(cache / "build-tools" / "1.0" / ".fetched");
	std::string marker;
	fetched >> marker;
	EXPECT_EQ(marker, "1.0");
	std::ifstream license(cache / "licenses" / "android-sdk-license");
	const std::string text((std::istreambuf_iterator<char>(license)), std::istreambuf_iterator<char>());
	EXPECT_EQ(text, "\n" + Tools::GetAcceptanceHash(LicenseText) + "\n");
	EXPECT_FALSE(fs::exists(cache / "build-tools.partial"));

	Tools::DiscoveryOptions options;
	options.cacheRoot = cache.generic_string();
	const Tools::Discovery discovery = Tools::Discover(versions, options);
	EXPECT_EQ(discovery.Get(Tools::Component::BuildTools).status, Tools::Status::Found);
	EXPECT_EQ(discovery.Get(Tools::Component::Platform).status, Tools::Status::Found);
}

TEST_F(AndroidToolchainTest, DeclineFetchesNothing) {
	if (!HasCurl()) {
		GTEST_SKIP() << "curl isn't on this machine";
	}
	AndroidToolsFlow::Flow flow(FlowOptions(FakeVersions("1.0")));
	flow.Start();
	ASSERT_TRUE(PumpUntil(flow, AndroidToolsFlow::State::AwaitingAnswer)) << flow.DescribeStep();
	flow.Decline();
	EXPECT_EQ(flow.GetState(), AndroidToolsFlow::State::Declined);
	EXPECT_EQ(flow.DescribeStep(), "Android tools weren't downloaded (license declined)");
	flow.Accept();
	EXPECT_EQ(flow.GetState(), AndroidToolsFlow::State::Declined);
	EXPECT_FALSE(fs::exists(_root / "Cache"));
	EXPECT_FALSE(fs::exists(_root / "Work"));
}

TEST_F(AndroidToolchainTest, FetchLineNamesToolsSizeAndHosts) {
	if (!HasCurl()) {
		GTEST_SKIP() << "curl isn't on this machine";
	}
	str checkout;
	const str versionsPath = AndroidTools::FindVersions(checkout);
	ASSERT_FALSE(versionsPath.empty());
	Tools::Versions versions;
	str error;
	ASSERT_TRUE(Tools::ParseVersions(FileSystem::ReadTextFile(Path(versionsPath), MemTag::Editor), Tools::GetHostName(), versions, error)) << error;
	AndroidToolsFlow::Flow flow(FlowOptions(versions));
	flow.Start();
	ASSERT_EQ(flow.GetState(), AndroidToolsFlow::State::ReadingLicense);
	u64 bytes = 0;
	for (u32 index = 0; index < static_cast<u32>(Tools::Component::Count); ++index) {
		if (static_cast<Tools::Component>(index) != Tools::Component::Gradle) {
			bytes += Tools::GetArchive(versions, static_cast<Tools::Component>(index)).size;
		}
	}
	const str line = flow.DescribeFetch();
	EXPECT_TRUE(line.starts_with(std::format("Download JDK {}, NDK {}, build-tools {}, platform {}r{}, ", versions.jdkVersion, versions.ndkVersion, versions.buildToolsVersion,
											 versions.platformAPI, versions.platformRevision)))
		<< line;
	EXPECT_NE(line.find(std::format(" ({} MB from ", (bytes + 500000) / 1000000)), str::npos) << line;
	EXPECT_NE(line.find("dl.google.com"), str::npos) << line;
	EXPECT_NE(line.find("github.com"), str::npos) << line;
	flow.Cancel();
	EXPECT_EQ(flow.GetState(), AndroidToolsFlow::State::Cancelled);
	EXPECT_FALSE(fs::exists(_root / "Work"));
}

TEST_F(AndroidToolchainTest, GradleIsFetchedByItsBuild) {
	const Tools::Versions versions = FakeVersions("1.0");
	EXPECT_EQ(versions.gradleVersion, "1.0");
	EXPECT_EQ(versions.gradlePluginVersion, "9.5.1");
	Tools::DiscoveryOptions options;
	options.cacheRoot = (_root / "Cache").generic_string();
	AndroidFakeTools::WriteLayout(_root / "Cache", "1.0");
	Tools::Discovery discovery = Tools::Discover(versions, options);
	EXPECT_TRUE(discovery.IsComplete()) << Tools::Describe(discovery);
	EXPECT_EQ(discovery.Get(Tools::Component::Gradle).status, Tools::Status::Missing);
	const Vector<Tools::Component> missing = Tools::GetMissingComponents(discovery);
	EXPECT_EQ(std::find(missing.begin(), missing.end(), Tools::Component::Gradle), missing.end());
	EXPECT_NE(Tools::Describe(discovery).find("fetched by the 1st Gradle build"), str::npos) << Tools::Describe(discovery);
	AndroidTools tools;
	Tools::FillTools(versions, discovery, tools);
	EXPECT_TRUE(tools.gradle.empty());

	AndroidFakeTools::Touch(_root / "Cache" / "gradle" / "1.0" / "lib" / "gradle-gradle-cli-main-1.0.jar");
	AndroidFakeTools::Touch(_root / "Cache" / "gradle" / "1.0" / ".fetched", "1.0");
	discovery = Tools::Discover(versions, options);
	EXPECT_EQ(discovery.Get(Tools::Component::Gradle).status, Tools::Status::Found);
	Tools::FillTools(versions, discovery, tools);
	EXPECT_EQ(tools.gradle, (_root / "Cache" / "gradle" / "1.0").generic_string());
	EXPECT_EQ(tools.sdkRoot, (_root / "Cache").generic_string());
	EXPECT_EQ(tools.gradlePluginVersion, "9.5.1");
}

TEST_F(AndroidToolchainTest, NDKSubsetOnly) {
	const Tools::Versions versions = FakeVersions("1.0");
	const std::string sysroot = "android-ndk-r1/toolchains/llvm/prebuilt/" + AndroidFakeTools::HostTag() + "/sysroot/";
	const fs::path archive = _root / "ndk.zip";
	ZipWriter writer;
	for (const std::string& name :
		 {sysroot + "usr/include/stdio.h", sysroot + "usr/include/aarch64-linux-android/asm/types.h", sysroot + "usr/include/arm-linux-androideabi/asm/types.h",
		  sysroot + "usr/lib/aarch64-linux-android/33/libc.so", sysroot + "usr/lib/x86_64-linux-android/33/libc.so", sysroot + "usr/lib/i686-linux-android/33/libc.so",
		  std::string("android-ndk-r1/toolchains/llvm/prebuilt/") + AndroidFakeTools::HostTag() + "/bin/clang", std::string("android-ndk-r1/prebuilt/android-arm64/gdbserver"),
		  std::string("android-ndk-r1/toolchains/llvm/prebuilt/") + AndroidFakeTools::HostTag() + "/lib/clang/23/lib/linux/aarch64/lldb-server",
		  std::string("android-ndk-r1/toolchains/llvm/prebuilt/") + AndroidFakeTools::HostTag() + "/lib/clang/23/lib/linux/arm/lldb-server",
		  std::string("android-ndk-r1/simpleperf/app_profiler.py"), std::string("android-ndk-r1/NOTICE"), std::string("android-ndk-r1/source.properties"),
		  std::string("android-ndk-r1/README.md")}) {
		writer.AddBytes(name, {reinterpret_cast<const u8*>(name.data()), name.size()}, 1);
	}
	str error;
	ASSERT_TRUE(writer.Finish(archive.generic_string(), error)) << error;
	u32 extracted = 0;
	ASSERT_TRUE(Tools::ExtractZip(archive.generic_string(), (_root / "out").generic_string(), Tools::GetWanted(versions, Tools::Component::NDK), nullptr, extracted,
								  error))
		<< error;
	const std::string root = "toolchains/llvm/prebuilt/" + AndroidFakeTools::HostTag() + "/";
	const std::string expected = "NOTICE\nsimpleperf/app_profiler.py\nsource.properties\n" + root + "lib/clang/23/lib/linux/aarch64/lldb-server\n" + root +
								 "sysroot/usr/include/aarch64-linux-android/asm/types.h\n" + root + "sysroot/usr/include/stdio.h\n" + root +
								 "sysroot/usr/lib/aarch64-linux-android/33/libc.so\n" + root + "sysroot/usr/lib/x86_64-linux-android/33/libc.so\n";
	EXPECT_EQ(Listed(_root / "out"), expected);
	EXPECT_EQ(extracted, 8u);
}

TEST_F(AndroidToolchainTest, ToolsAreExecutableOnLinux) {
	const std::string_view host = SLT_TEST_HOST_TARGET;
	if (host != "Linux" && host != "MacOS") {
		GTEST_SKIP() << "file modes apply on a Linux or macOS host";
	}
	const fs::path archive = _root / "platform-tools.zip";
	WriteZip(archive, {{"platform-tools/adb", "tool"}}, 0100755);
	u32 extracted = 0;
	str error;
	ASSERT_TRUE(Tools::ExtractZip(archive.generic_string(), (_root / "out").generic_string(), Tools::GetWanted(FakeVersions("1.0"), Tools::Component::PlatformTools),
								  nullptr, extracted, error))
		<< error;
	const fs::perms perms = fs::status(_root / "out" / "adb").permissions();
	EXPECT_NE(perms & fs::perms::owner_exec, fs::perms::none);
}

TEST_F(AndroidToolchainTest, FolderThatCantBeMadeIsNamed) {
	const fs::path archive = _root / "platform-tools.zip";
	WriteZip(archive, {{"platform-tools/lib/tool", "tool"}}, 0100644);
	AndroidFakeTools::Touch(_root / "out" / "lib");
	u32 extracted = 0;
	str error;
	EXPECT_FALSE(Tools::ExtractZip(archive.generic_string(), (_root / "out").generic_string(), Tools::GetWanted(FakeVersions("1.0"), Tools::Component::PlatformTools),
								   nullptr, extracted, error));
	EXPECT_NE(error.find("couldn't create '" + (_root / "out" / "lib").generic_string() + "' ("), str::npos) << error;
	EXPECT_EQ(extracted, 0u);
}

TEST_F(AndroidToolchainTest, BatchNeverPrompts) {
	const fs::path checkout = _root / "Checkout";
	AndroidFakeTools::Touch(checkout / "CMake" / "Toolchains" / "AndroidVersions.json", AndroidFakeTools::VersionsJSON("1.0"));
	AndroidTools::SetCheckout(checkout.generic_string());
	Tools::SetBatchMode(true, false);
	str error;
	EXPECT_FALSE(AndroidToolsFlow::AcquireMissing(error));
	EXPECT_NE(error.find("Run again with --accept-android-sdk-license after reading https://developer.android.com/studio/terms."), str::npos) << error;
	EXPECT_FALSE(fs::exists(_root / "UserData" / "Shalltear" / "Android"));

	Vector<BuildIssue> issues{GetMemoryResource(MemTag::Editor)};
	ResolvedProfile profile;
	profile.name = "Phone";
	const IBuildTarget* target = BuildTargetRegistry::Find(AndroidTarget::Id);
	ASSERT_NE(target, nullptr);
	target->Validate(_root.generic_string(), profile, issues);
	const auto missing = std::find_if(issues.begin(), issues.end(), [](const BuildIssue& issue) { return issue.message.starts_with("Android tools are missing"); });
	ASSERT_NE(missing, issues.end());
	EXPECT_NE(missing->message.find("--accept-android-sdk-license"), str::npos) << missing->message;
	EXPECT_TRUE(missing->action.empty()) << missing->action;
}

TEST_F(AndroidToolchainTest, ChangedLicenseTextIsLogged) {
	if (!HasCurl()) {
		GTEST_SKIP() << "curl isn't on this machine";
	}
	Tools::Versions versions = FakeVersions("1.0");
	JobSystem::Initialize();
	LogManager::Initialize({false, false});
	auto sink = std::make_shared<LogCapture>();
	LogManager::AddSink(sink);
	for (const std::string_view required : {LicenseText, std::string_view("Terms and Conditions\n\nAn older license.\n")}) {
		versions.licenseTextSHA256 = HexOf(required);
		AndroidToolsFlow::Flow flow(FlowOptions(versions));
		flow.Start();
		EXPECT_TRUE(PumpUntil(flow, AndroidToolsFlow::State::AwaitingAnswer)) << flow.DescribeStep();
		flow.Decline();
	}
	SLT_LOG_INFO("AndroidToolchainTest", "barrier");
	for (int spin = 0; spin < 2000 && sink->Messages().find("barrier") == str::npos; ++spin) {
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	const str logged = sink->Messages();
	LogManager::Terminate();
	JobSystem::Terminate();
	const str older = "license text changed (SHA-256 " + HexOf(LicenseText) + ", expected " + HexOf("Terms and Conditions\n\nAn older license.\n");
	const size_t first = logged.find(older);
	ASSERT_NE(first, str::npos) << logged;
	EXPECT_EQ(logged.find(older, first + 1), str::npos) << logged;
	EXPECT_EQ(logged.find("expected " + HexOf(LicenseText)), str::npos) << logged;
}

TEST_F(AndroidToolchainTest, LicenseHashMatchesGoogles) {
	const std::string manifest =
		"<sdk:sdk-repository xmlns:sdk=\"http://schemas.android.com/sdk/android/repo/repository2/03\">\n"
		"<license id=\"android-sdk-preview-license\" type=\"text\">Preview</license>\n"
		"<license type=\"text\" id=\"android-sdk-license\">Terms and Conditions\n\nThis is a  test\nof the\tlicense &amp; its terms.\n\n  2. Next   paragraph\n"
		"   continues here.\n</license>\n</sdk:sdk-repository>\n";
	str text;
	ASSERT_TRUE(Tools::ExtractLicenseText(manifest, "android-sdk-license", text));
	EXPECT_EQ(HexOf(text), "6e205495309351e242734bb5c744df81823914c52796d8cc4701da35e7f922d6");
	EXPECT_EQ(Tools::NormalizeLicenseText(text), "Terms and Conditions\n\nThis is a test of the\tlicense & its terms.\n\n2. Next paragraph continues here.");
	EXPECT_EQ(Tools::GetAcceptanceHash(text), "ab0272f81c6128478e51faad11792f9181750e55");
	EXPECT_FALSE(Tools::ExtractLicenseText(manifest, "android-sdk-arm-dbt-license", text));

	str error;
	ASSERT_TRUE(Tools::WriteAcceptance(_root.generic_string(), "android-sdk-license", "ab0272f81c6128478e51faad11792f9181750e55", error)) << error;
	ASSERT_TRUE(Tools::WriteAcceptance(_root.generic_string(), "android-sdk-license", "ab0272f81c6128478e51faad11792f9181750e55", error)) << error;
	std::ifstream stream(_root / "licenses" / "android-sdk-license");
	const std::string written((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	EXPECT_EQ(written, "\nab0272f81c6128478e51faad11792f9181750e55\n");
}

TEST_F(AndroidToolchainTest, MissingComponentsLeaveToolPathsEmpty) {
	const Tools::Versions versions = FakeVersions("1.0");
	Tools::DiscoveryOptions options;
	options.cacheRoot = (_root / "Empty").generic_string();
	const Tools::Discovery discovery = Tools::Discover(versions, options);
	AndroidTools tools;
	Tools::FillTools(versions, discovery, tools);
	EXPECT_TRUE(tools.aapt2.empty());
	EXPECT_TRUE(tools.zipalign.empty());
	EXPECT_TRUE(tools.apksigner.empty());
	EXPECT_TRUE(tools.d8.empty());
	EXPECT_TRUE(tools.androidJar.empty());
	EXPECT_TRUE(tools.java.empty());
	EXPECT_TRUE(tools.keytool.empty());
	EXPECT_TRUE(tools.jarsigner.empty());
	EXPECT_TRUE(tools.bundletool.empty());
	EXPECT_TRUE(tools.adb.empty());
	EXPECT_TRUE(tools.ndk.empty());
	EXPECT_TRUE(tools.sdkRoot.empty());
}

TEST_F(AndroidToolchainTest, MacOSHostParsesAndUnpacksJDKBundle) {
	Tools::Versions versions;
	str error;
	ASSERT_TRUE(Tools::ParseVersions(AndroidFakeTools::VersionsJSON("1.0"), "macos", versions, error)) << error;
	EXPECT_EQ(versions.ndkVersion, "1.0");
	EXPECT_EQ(versions.jdkVersion, "1.0");

	if (std::string_view(SLT_TEST_HOST_TARGET) != "MacOS") {
		return;
	}
	if (!HasCurl()) {
		GTEST_SKIP() << "curl isn't on this machine";
	}
	const fs::path payload = _root / "jdk-payload";
	const fs::path home = payload / "jdk-1.0" / "Contents" / "Home";
	AndroidFakeTools::Touch(home / "bin" / "java", "java");
	AndroidFakeTools::Touch(home / "bin" / "keytool", "keytool");
	AndroidFakeTools::Touch(home / "release", "IMPLEMENTOR_VERSION=\"Temurin-21.0.9+10\"\n");
	const fs::path archive = _root / "jdk.tar.gz";
	int exitCode = -1;
	TestPlatform::RunCommand("tar -czf \"" + archive.generic_string() + "\" -C \"" + payload.generic_string() + "\" jdk-1.0", exitCode);
	ASSERT_EQ(exitCode, 0);

	versions.jdkLine = 21;
	versions.jdk.url = FileURL(archive);
	versions.jdk.sha256 = Checksums::HashFileSHA256(archive.generic_string());
	Tools::Acquire acquire(Options(versions, {Tools::Component::JDK}));
	ASSERT_TRUE(acquire.Run()) << acquire.GetStatus().error;
	EXPECT_TRUE(fs::is_regular_file(_root / "Cache" / "jdk" / "1.0" / "bin" / "java"));
	EXPECT_TRUE(fs::is_regular_file(_root / "Cache" / "jdk" / "1.0" / "bin" / "keytool"));

	Tools::DiscoveryOptions discoveryOptions;
	discoveryOptions.jdkOverride = (payload / "jdk-1.0").generic_string();
	const Tools::Discovery discovery = Tools::Discover(versions, discoveryOptions);
	EXPECT_EQ(discovery.Get(Tools::Component::JDK).status, Tools::Status::Found);
	EXPECT_EQ(discovery.Get(Tools::Component::JDK).folder, home.generic_string());
}
