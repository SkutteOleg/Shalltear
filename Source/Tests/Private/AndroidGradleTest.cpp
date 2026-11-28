#include "TestsPCH.h"

#include "Checkout.h"

#include "Shalltear/Core/FileSystem.h"

#include "Android/AndroidGradle.h"
#include "Android/AndroidToolchain.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	str ReadFile(const fs::path& path) {
		std::ifstream stream(path, std::ios::binary);
		return stream ? str((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>()) : str();
	}

	void WriteFile(const fs::path& path, std::string_view text) {
		std::ofstream stream(path, std::ios::binary | std::ios::trunc);
		stream.write(text.data(), static_cast<std::streamsize>(text.size()));
	}

	const AndroidGradle::File* FindFile(const Vector<AndroidGradle::File>& files, std::string_view path) {
		for (const AndroidGradle::File& file : files) {
			if (file.path == path) {
				return &file;
			}
		}
		return nullptr;
	}

	str Variable(const AndroidSigning::Command& command, std::string_view name) {
		for (const ChildVariable& variable : command.variables) {
			if (variable.name == name) {
				return variable.value;
			}
		}
		return "<none>";
	}

	class AndroidGradleTest : public ::testing::Test {
	protected:
		void SetUp() override {
			_checkout = Checkout::Root();
			if (_checkout.empty()) {
				GTEST_SKIP() << "checkout not found";
			}
			FileSystem::Mount("engine", Path((_checkout / "EngineAssets").generic_string()));
			str error;
			ASSERT_TRUE(AndroidToolchain::ParseVersions(ReadFile(_checkout / "CMake" / "Toolchains" / "AndroidVersions.json"), AndroidToolchain::GetHostName(), _versions,
														error))
				<< error;
			ASSERT_FALSE(_versions.gradleVersion.empty());
			ASSERT_TRUE(AndroidGradle::ReadTemplates(_templates, error)) << error;
			static std::atomic<u32> counter{0};
			_root = fs::temp_directory_path() / ("shalltear_gradle_" + std::to_string(counter.fetch_add(1)) + "_" +
												 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
			fs::create_directories(_root);
		}

		void TearDown() override {
			std::error_code ec;
			if (!_root.empty()) {
				fs::remove_all(_root, ec);
			}
		}

		AndroidGradle::Input VersionsInput() const {
			AndroidGradle::Input input;
			input.projectName = "Pocket \"Probe\" $1";
			input.packageName = "com.acme.pocket";
			input.abi = "arm64-v8a";
			input.versionCode = 7;
			input.versionName = "1.2";
			input.minAPI = _versions.minAPI;
			input.targetAPI = _versions.targetAPI;
			input.buildToolsVersion = _versions.buildToolsVersion;
			input.pluginVersion = _versions.gradlePluginVersion;
			input.gradleURL = _versions.gradle.url;
			input.gradleSHA256 = _versions.gradle.sha256;
			input.manifest = "C:/Game/Library/Player/Phone/apk/AndroidManifest.xml";
			input.libraries = "C:/Game/Library/Player/Phone/apk/lib";
			input.assets = "C:/Game/Library/Player/Phone/apk/assets";
			input.resources = "C:/Game/Library/Player/Phone/apk/res";
			input.userFolder = "C:/Game/Android";
			input.jars = {str("C:/sdk/bin/Android/shalltear-player.jar"), str("C:/sdk/bin/Android/Network.jar")};
			return input;
		}

		fs::path _checkout;
		fs::path _root;
		AndroidToolchain::Versions _versions;
		Vector<AndroidGradle::File> _templates;
	};

} // namespace

TEST_F(AndroidGradleTest, ProjectHasTheRequiredVersions) {
	Vector<AndroidGradle::File> files;
	str error;
	ASSERT_TRUE(AndroidGradle::Render(VersionsInput(), _templates, files, error)) << error;
	const AndroidGradle::File* app = FindFile(files, "app/build.gradle.kts");
	ASSERT_NE(app, nullptr);
	EXPECT_NE(app->text.find(std::format("compileSdk = {}", _versions.targetAPI)), str::npos) << app->text;
	EXPECT_NE(app->text.find(std::format("targetSdk = {}", _versions.targetAPI)), str::npos);
	EXPECT_NE(app->text.find(std::format("minSdk = {}", _versions.minAPI)), str::npos);
	EXPECT_NE(app->text.find(std::format("buildToolsVersion = \"{}\"", _versions.buildToolsVersion)), str::npos);
	EXPECT_NE(app->text.find("abiFilters += \"arm64-v8a\""), str::npos);
	EXPECT_NE(app->text.find("versionCode = 7"), str::npos);
	EXPECT_NE(app->text.find("versionName = \"1.2\""), str::npos);
	EXPECT_NE(app->text.find("manifest.srcFile(\"C:/Game/Library/Player/Phone/apk/AndroidManifest.xml\")"), str::npos);
	EXPECT_NE(app->text.find("java.directories.add(\"C:/Game/Android/src\")"), str::npos);
	EXPECT_NE(app->text.find("implementation(files(\"C:/sdk/bin/Android/Network.jar\"))"), str::npos);
	EXPECT_NE(app->text.find("file(\"C:/Game/Android/dependencies.gradle.kts\")"), str::npos);

	const AndroidGradle::File* root = FindFile(files, "build.gradle.kts");
	ASSERT_NE(root, nullptr);
	EXPECT_NE(root->text.find(std::format("id(\"com.android.application\") version \"{}\"", _versions.gradlePluginVersion)), str::npos) << root->text;
	const AndroidGradle::File* wrapper = FindFile(files, "gradle/wrapper/gradle-wrapper.properties");
	ASSERT_NE(wrapper, nullptr);
	EXPECT_NE(wrapper->text.find("distributionUrl=https\\://services.gradle.org/distributions/gradle-" + _versions.gradleVersion + "-bin.zip"), str::npos)
		<< wrapper->text;
	EXPECT_NE(wrapper->text.find("distributionSha256Sum=" + _versions.gradle.sha256), str::npos);
	const AndroidGradle::File* settings = FindFile(files, "settings.gradle.kts");
	ASSERT_NE(settings, nullptr);
	EXPECT_NE(settings->text.find("rootProject.name = \"Pocket \\\"Probe\\\" \\$1\""), str::npos) << settings->text;
	for (const AndroidGradle::File& file : files) {
		EXPECT_EQ(file.text.find("{{"), str::npos) << file.path;
	}

	Vector<AndroidGradle::File> broken = _templates;
	broken[0].text += "{{UNKNOWN}}";
	EXPECT_FALSE(AndroidGradle::Render(VersionsInput(), broken, files, error));
	EXPECT_NE(error.find("{{UNKNOWN}}"), str::npos) << error;
}

TEST_F(AndroidGradleTest, UserFolderIsWrittenOnce) {
	const fs::path project = _root / "Project";
	fs::create_directories(project);
	const fs::path starter = project / "Android" / "dependencies.gradle.kts";
	EXPECT_TRUE(AndroidGradle::WriteStarter(project.generic_string()));
	const str written = ReadFile(starter);
	EXPECT_NE(written.find("dependencies {"), str::npos) << written;
	EXPECT_EQ(std::count(written.begin(), written.end(), '\n'), 3) << written;

	WriteFile(starter, "dependencies {\n\t\"implementation\"(\"com.example:ads:1.0\")\n}\n");
	EXPECT_FALSE(AndroidGradle::WriteStarter(project.generic_string()));
	EXPECT_NE(ReadFile(starter).find("com.example:ads"), str::npos);
	fs::remove(starter);
	EXPECT_FALSE(AndroidGradle::WriteStarter(project.generic_string()));
	EXPECT_FALSE(fs::exists(starter));

	const fs::path other = _root / "Other";
	fs::create_directories(other / "Android");
	WriteFile(other / "Android" / "dependencies.gradle.kts", "dependencies {}\n");
	EXPECT_FALSE(AndroidGradle::WriteStarter(other.generic_string()));
	EXPECT_EQ(ReadFile(other / "Android" / "dependencies.gradle.kts"), "dependencies {}\n");
}

TEST_F(AndroidGradleTest, SigningValuesAreNotInAnyFile) {
	AndroidSigning::Key key;
	key.keystore = "C:/Keys/release-91.p12";
	key.alias = "upload";
	key.storePassword = "pw-store-91";
	key.keyPassword = "pw-key-27";
	AndroidTools tools;
	tools.java = "C:/jdk/bin/java.exe";
	tools.jdkHome = "C:/jdk";
	tools.sdkRoot = "C:/sdk";
	tools.gradle = "C:/gradle";
	tools.gradleVersion = _versions.gradleVersion;
	const str folder = (_root / "gradle").generic_string();
	const AndroidSigning::Command command = AndroidGradle::MakeCommand(tools, folder, "bundleRelease", key);
	for (const char* secret : {"pw-store-91", "pw-key-27", "release-91.p12"}) {
		EXPECT_EQ(command.commandLine.find(secret), str::npos) << command.commandLine;
	}
	EXPECT_NE(command.commandLine.find("bundleRelease"), str::npos);
	EXPECT_EQ(Variable(command, "SHALLTEAR_STORE_PASSWORD"), "pw-store-91");
	EXPECT_EQ(Variable(command, "SHALLTEAR_KEY_PASSWORD"), "pw-key-27");
	EXPECT_EQ(Variable(command, "SHALLTEAR_KEYSTORE"), "C:/Keys/release-91.p12");
	EXPECT_EQ(Variable(command, "ANDROID_HOME"), "C:/sdk");
	EXPECT_EQ(Variable(command, "JAVA_HOME"), "C:/jdk");

	Vector<AndroidGradle::File> files;
	str error;
	ASSERT_TRUE(AndroidGradle::Render(VersionsInput(), _templates, files, error)) << error;
	ASSERT_TRUE(AndroidGradle::WriteFiles(folder, files, error)) << error;
	u32 read = 0;
	std::error_code ec;
	for (fs::recursive_directory_iterator it(fs::path{folder}, ec), end; !ec && it != end; it.increment(ec)) {
		if (!it->is_regular_file()) {
			continue;
		}
		const str text = ReadFile(it->path());
		++read;
		for (const char* secret : {"pw-store-91", "pw-key-27", "release-91.p12", "upload"}) {
			EXPECT_EQ(text.find(secret), str::npos) << it->path().generic_string();
		}
	}
	EXPECT_EQ(read, files.size());
	EXPECT_NE(FindFile(files, "app/build.gradle.kts")->text.find("System.getenv(\"SHALLTEAR_STORE_PASSWORD\")"), str::npos);
}

TEST(AndroidGradleOutputTest, OutputBecomesIssues) {
	const Vector<str> kotlin = {str("> Task :app:compileDebugKotlin FAILED"),
								str("e: file:///C:/Game/Android/src/com/acme/Battery.kt:7:12 Unresolved reference 'level'."),
								str("w: file:///C:/Game/Android/src/com/acme/Battery.kt:3:1 Parameter 'context' is never used."),
								str(""),
								str("FAILURE: Build failed with an exception."),
								str(""),
								str("* What went wrong:"),
								str("Execution failed for task ':app:compileDebugKotlin'."),
								str("> Compilation error. See log for more details"),
								str(""),
								str("BUILD FAILED in 4s")};
	Vector<AndroidGradle::Issue> issues;
	AndroidGradle::ParseOutput(kotlin, issues);
	ASSERT_EQ(issues.size(), 2u);
	EXPECT_EQ(issues[0].severity, BuildIssueSeverity::Error);
	EXPECT_EQ(issues[0].file, "C:/Game/Android/src/com/acme/Battery.kt");
	EXPECT_EQ(issues[0].line, 7u);
	EXPECT_EQ(issues[0].message, "Unresolved reference 'level'.");
	EXPECT_EQ(issues[1].severity, BuildIssueSeverity::Warning);
	EXPECT_EQ(issues[1].line, 3u);

	const Vector<str> javac = {str("> Task :app:compileDebugJavaWithJavac FAILED"),
							   str("C:\\Game\\Android\\src\\com\\acme\\Battery.java:5: error: cannot find symbol"),
							   str("\t\treturn BatteryManager.level();"),
							   str("\t\t       ^"),
							   str("  symbol:   variable BatteryManager"),
							   str("1 error"),
							   str(""),
							   str("* What went wrong:"),
							   str("Execution failed for task ':app:compileDebugJavaWithJavac'."),
							   str("> Compilation failed; see the compiler error output for details.")};
	AndroidGradle::ParseOutput(javac, issues);
	ASSERT_EQ(issues.size(), 1u);
	EXPECT_EQ(issues[0].file, "C:\\Game\\Android\\src\\com\\acme\\Battery.java");
	EXPECT_EQ(issues[0].line, 5u);
	EXPECT_EQ(issues[0].message, "cannot find symbol");

	const Vector<str> resolution = {str("FAILURE: Build failed with an exception."),
									str(""),
									str("* What went wrong:"),
									str("Execution failed for task ':app:checkDebugAarMetadata'."),
									str("> Could not resolve all files for configuration ':app:debugRuntimeClasspath'."),
									str("   > Could not find com.example:missing:1.0."),
									str("     Searched in the following locations:"),
									str("       - https://dl.google.com/dl/android/maven2/com/example/missing/1.0/missing-1.0.pom"),
									str("     Required by:"),
									str("         project ':app'"),
									str(""),
									str("* Try:"),
									str("> Run with --stacktrace option to get the stack trace.")};
	AndroidGradle::ParseOutput(resolution, issues);
	ASSERT_EQ(issues.size(), 1u);
	EXPECT_EQ(issues[0].severity, BuildIssueSeverity::Error);
	EXPECT_TRUE(issues[0].file.empty());
	EXPECT_EQ(issues[0].message, "Execution failed for task ':app:checkDebugAarMetadata'. Could not resolve all files for configuration "
								 "':app:debugRuntimeClasspath'. Could not find com.example:missing:1.0.");

	const Vector<str> script = {str("e: file:///C:/Game/Android/dependencies.gradle.kts:2:5: Unresolved reference 'implementation'.")};
	AndroidGradle::ParseOutput(script, issues);
	ASSERT_EQ(issues.size(), 1u);
	EXPECT_EQ(issues[0].file, "C:/Game/Android/dependencies.gradle.kts");
	EXPECT_EQ(issues[0].line, 2u);
	EXPECT_EQ(issues[0].message, "Unresolved reference 'implementation'.");
}
