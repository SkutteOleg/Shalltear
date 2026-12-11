#include "TestsPCH.h"

#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/BuildTarget.h"

#include "ScopedSettingsStore.h"
#include "Targets/WebTarget.h"
#include "Web/WebToolchain.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	constexpr std::string_view VersionsJSON =
		R"({"emscripten": {"version": "7.0.1"}, "node": {"version": "24.19.0"}, "python": {"version": "3.13.3"}, "dawn": {"tag": "v20261203.214319"}})";

	void WriteText(const fs::path& path, std::string_view text) {
		fs::create_directories(path.parent_path());
		std::ofstream(path, std::ios::binary) << text;
	}

	class WebToolchainTest : public ::testing::Test {
	protected:
		fs::path _root;
		std::unique_ptr<ScopedUserDataDirectory> _userData;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = fs::temp_directory_path() / ("shalltear_webtools_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			WriteText(_root / WebToolchain::VersionsInCheckout, VersionsJSON);
			WebToolchain::SetCheckout(_root.generic_string());
			_userData = std::make_unique<ScopedUserDataDirectory>(_root / "UserData");
		}

		void TearDown() override {
			_userData.reset();
			WebToolchain::SetCheckout({});
			BuildTargetRegistry::Shutdown();
			std::error_code ec;
			fs::remove_all(_root, ec);
		}

		fs::path Tools() const { return _root / "External" / "Prebuilt" / "web"; }

		void Fetch(std::string_view folder, std::string_view version, const std::string& program, std::string_view stamp = {}, const fs::path& root = {}) const {
			const fs::path at = (root.empty() ? Tools() : root) / folder / version;
			WriteText(at / ".fetched", stamp.empty() ? version : stamp);
			WriteText(at / program, "");
		}

		static std::string NodeProgram() { return std::string_view(SLT_TEST_HOST_TARGET) == "Windows" ? "node.exe" : "bin/node"; }

		static std::string PythonProgram() { return std::string_view(SLT_TEST_HOST_TARGET) == "Windows" ? "python.exe" : "bin/python3"; }

		void FetchAll(bool node = true, const fs::path& root = {}) const {
			const std::string exe = SLT_TEST_EXE_SUFFIX;
			Fetch("emscripten", "7.0.1", "emscripten/.emscripten", {}, root);
			if (node) {
				Fetch("node", "24.19.0", NodeProgram(), {}, root);
			}
			Fetch("python", "3.13.3", PythonProgram(), {}, root);
			Fetch("tint", "v20261203.214319", "bin/tint" + exe, {}, root);
			Fetch("emdawnwebgpu", "v20261203.214319", "emdawnwebgpu.port.py", {}, root);
		}
	};

} // anonymous namespace

TEST_F(WebToolchainTest, VersionsParse) {
	WebToolchain::Versions versions;
	str error;
	ASSERT_TRUE(WebToolchain::ParseVersions(VersionsJSON, versions, error)) << error;
	EXPECT_EQ(versions.emscripten, "7.0.1");
	EXPECT_EQ(versions.node, "24.19.0");
	EXPECT_EQ(versions.python, "3.13.3");
	EXPECT_EQ(versions.dawnTag, "v20261203.214319");

	EXPECT_FALSE(WebToolchain::ParseVersions("[1, 2]", versions, error));
	EXPECT_EQ(error, "WebVersions.json isn't a JSON object");
	EXPECT_FALSE(WebToolchain::ParseVersions(R"({"emscripten": {"version": "7.0.1"}, "node": {"version": "24.19.0"}})", versions, error));
	EXPECT_EQ(error, "WebVersions.json is missing a version or Dawn's tag");

	WebToolchain::SetCheckout({});
	str checkout;
	if (!WebToolchain::FindCheckout().empty()) {
		ASSERT_TRUE(WebToolchain::LoadVersions(versions, checkout, error)) << error;
		EXPECT_FALSE(versions.emscripten.empty());
		EXPECT_FALSE(versions.node.empty());
		EXPECT_TRUE(versions.dawnTag.starts_with("v"));
		if (std::string_view(SLT_TEST_HOST_TARGET) == "MacOS") {
			EXPECT_NE(versions.emscriptenArchive.archive.url.find("/mac/"), str::npos) << versions.emscriptenArchive.archive.url;
			EXPECT_NE(versions.nodeArchive.archive.url.find("darwin-arm64"), str::npos) << versions.nodeArchive.archive.url;
			EXPECT_NE(versions.pythonArchive.archive.url.find("macos-arm64"), str::npos) << versions.pythonArchive.archive.url;
			EXPECT_NE(versions.tintArchive.archive.url.find("macos-arm64"), str::npos) << versions.tintArchive.archive.url;
		}
	}
}

TEST_F(WebToolchainTest, MissingToolIsNamedWithItsCommand) {
	FetchAll(false);
	const WebToolchain::Discovery discovery = WebToolchain::DiscoverInCheckout();
	EXPECT_FALSE(discovery.IsComplete());
	EXPECT_EQ(WebToolchain::DescribeMissing(discovery), "Node.js 24.19.0");
	EXPECT_NE(WebToolchain::Describe(discovery).find("NOT FOUND (required 24.19.0)"), str::npos) << WebToolchain::Describe(discovery);

	const IBuildTarget* target = BuildTargetRegistry::Find(WebTarget::Id);
	ASSERT_NE(target, nullptr);
	ResolvedProfile profile;
	profile.name = "Page";
	Vector<BuildIssue> issues{GetMemoryResource(MemTag::Editor)};
	target->Validate(_root.generic_string(), profile, issues);
	ASSERT_FALSE(issues.empty());
	EXPECT_EQ(issues[0].severity, BuildIssueSeverity::Error);
	EXPECT_EQ(issues[0].message, "Web tools are missing: Node.js 24.19.0.");
	EXPECT_EQ(issues[0].action, WebToolchain::FetchToolsAction);

	Fetch("node", "24.19.0", NodeProgram());
	EXPECT_TRUE(WebToolchain::DiscoverInCheckout().IsComplete());
	EXPECT_EQ(WebToolchain::Describe(WebToolchain::DiscoverInCheckout()).find("NOT FOUND"), str::npos);
}

TEST_F(WebToolchainTest, WrongVersionIsNotUsed) {
	FetchAll();
	std::error_code ec;
	fs::remove_all(Tools() / "emscripten" / "7.0.1", ec);
	Fetch("emscripten", "6.0.0", "emscripten/.emscripten");
	Fetch("tint", "v20261203.214319", "bin/tint" SLT_TEST_EXE_SUFFIX, "v20250101.000000");

	const WebToolchain::Discovery discovery = WebToolchain::DiscoverInCheckout();
	EXPECT_FALSE(discovery.IsComplete());
	const WebToolchain::Found* emscripten = discovery.Get(WebToolchain::Tool::Emscripten);
	ASSERT_NE(emscripten, nullptr);
	EXPECT_EQ(emscripten->status, WebToolchain::Status::WrongVersion);
	EXPECT_EQ(emscripten->version, "6.0.0");
	const WebToolchain::Found* tint = discovery.Get(WebToolchain::Tool::Tint);
	ASSERT_NE(tint, nullptr);
	EXPECT_EQ(tint->status, WebToolchain::Status::Missing);
	EXPECT_EQ(WebToolchain::DescribeMissing(discovery), "Emscripten 7.0.1 (found 6.0.0), Tint v20261203.214319");
	EXPECT_TRUE(WebToolchain::FindTint(WebToolchain::Versions{"7.0.1", "24.19.0", "3.13.3", "v20261203.214319"}, _root.generic_string()).empty());

	const IBuildTarget* target = BuildTargetRegistry::Find(WebTarget::Id);
	ASSERT_NE(target, nullptr);
	ResolvedProfile profile;
	BuildContext context;
	context.profile = &profile;
	target->ConfigurePipeline(context);
	for (const str& definition : context.configureDefinitions) {
		EXPECT_FALSE(definition.starts_with("SHALLTEAR_WEB_TOOLS=")) << definition;
	}
}

TEST_F(WebToolchainTest, TiersAreTriedInOrder) {
	WebToolchain::Versions versions;
	str error;
	ASSERT_TRUE(WebToolchain::ParseVersions(VersionsJSON, versions, error)) << error;
	const fs::path setting = _root / "Setting";
	const fs::path download = _root / "Download";
	FetchAll(true, setting);
	FetchAll(true, download);
	FetchAll();
	WebToolchain::DiscoveryOptions options;
	options.folderSetting = setting.generic_string();
	options.cacheRoot = download.generic_string();
	options.checkoutRoot = Tools().generic_string();

	WebToolchain::Discovery discovery = WebToolchain::Discover(versions, options);
	ASSERT_TRUE(discovery.IsComplete());
	EXPECT_EQ(discovery.root, setting.generic_string());
	EXPECT_EQ(discovery.source, "the Web Tools Folder setting");

	std::error_code ec;
	fs::remove_all(setting / "node", ec);
	discovery = WebToolchain::Discover(versions, options);
	ASSERT_TRUE(discovery.IsComplete());
	EXPECT_EQ(discovery.root, download.generic_string());
	EXPECT_EQ(discovery.source, "this computer's download");

	fs::remove_all(download / "tint", ec);
	discovery = WebToolchain::Discover(versions, options);
	ASSERT_TRUE(discovery.IsComplete());
	EXPECT_EQ(discovery.root, Tools().generic_string());
	EXPECT_EQ(discovery.source, "the checkout");

	fs::remove_all(Tools() / "emdawnwebgpu", ec);
	discovery = WebToolchain::Discover(versions, options);
	EXPECT_FALSE(discovery.IsComplete());
	EXPECT_EQ(discovery.root, setting.generic_string());
	EXPECT_EQ(WebToolchain::DescribeMissing(discovery), "Node.js 24.19.0");
	options.folderSetting.clear();
	EXPECT_EQ(WebToolchain::DescribeMissing(WebToolchain::Discover(versions, options)), "Dawn's bindings v20261203.214319");
}

TEST_F(WebToolchainTest, OtherToolVersionIsReportedNotUsed) {
	WebToolchain::Versions versions;
	str error;
	ASSERT_TRUE(WebToolchain::ParseVersions(VersionsJSON, versions, error)) << error;
	FetchAll();
	const fs::path download = _root / "Download";
	Fetch("emscripten", "7.0.0", "emscripten/.emscripten", {}, download);
	WebToolchain::DiscoveryOptions options;
	options.cacheRoot = download.generic_string();
	options.checkoutRoot = Tools().generic_string();

	WebToolchain::Discovery discovery = WebToolchain::Discover(versions, options);
	ASSERT_TRUE(discovery.IsComplete());
	EXPECT_EQ(discovery.source, "the checkout");
	const str described = WebToolchain::Describe(discovery);
	EXPECT_NE(described.find("not used: Emscripten 7.0.0 in this computer's download at " + (download / "emscripten" / "7.0.0").generic_string() +
							 " (required 7.0.1)"),
			  str::npos)
		<< described;

	WriteText(_root / "emsdk" / "upstream" / "emscripten" / "emscripten-version.txt", "\"4.0.10\"\n");
	options.emsdk = (_root / "emsdk").generic_string();
	EXPECT_NE(WebToolchain::Describe(WebToolchain::Discover(versions, options)).find("not used: Emscripten 4.0.10 through EMSDK at " + options.emsdk),
			  str::npos);

	options.checkoutRoot.clear();
	discovery = WebToolchain::Discover(versions, options);
	EXPECT_FALSE(discovery.IsComplete());
	const WebToolchain::Found* emscripten = discovery.Get(WebToolchain::Tool::Emscripten);
	ASSERT_NE(emscripten, nullptr);
	EXPECT_EQ(emscripten->status, WebToolchain::Status::WrongVersion);
	EXPECT_EQ(WebToolchain::DescribeMissing(discovery).substr(0, 30), "Emscripten 7.0.1 (found 7.0.0)");
}
