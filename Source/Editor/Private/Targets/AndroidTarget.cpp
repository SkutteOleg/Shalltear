#include "Targets/AndroidTarget.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/PackageOps.h"
#include "Shalltear/Editor/ProjectOps.h"
#include "Shalltear/Editor/ScriptProjectOps.h"

#include "BuildIcon.h"
#include "BuildIssueActions.h"
#include "EditorConfig.h"
#include "Platform/EditorPlatform.h"
#include "Android/AndroidDevices.h"
#include "Android/AndroidKeyFlow.h"
#include "Android/AndroidKeystore.h"
#include "Android/AndroidManifest.h"
#include "Android/AndroidRun.h"
#include "Android/AndroidSigning.h"
#include "Android/AndroidSteps.h"
#include "Android/AndroidToolchain.h"
#include "Android/AndroidToolsFlow.h"

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <format>

namespace Shalltear {

	namespace fs = std::filesystem;

	namespace {

		constexpr std::string_view FetchFix = "Fetch them from this panel.";
		constexpr std::string_view AbiARM64 = "arm64-v8a";
		constexpr std::string_view AbiX64 = "x86_64";
		constexpr std::string_view VersionsInCheckout = "CMake/Toolchains/AndroidVersions.json";
		constexpr std::string_view VersionsInSDK = "Lib/cmake/Shalltear/Toolchains/AndroidVersions.json";

		str _checkoutOverride;

		void AddIssue(Vector<BuildIssue>& out, BuildIssueSeverity severity, const str& profile, std::string_view key, str message) {
			out.push_back(BuildIssue{severity, profile, str(key), std::move(message)});
		}

		bool IsHost() {
			const std::string_view host = EditorPlatform::GetHostPlatformName();
			return host == "Windows" || host == "Linux";
		}

		str FindCheckoutWith(std::string_view relative) {
			std::error_code ec;
			Vector<str> starts{GetMemoryResource(MemTag::Editor)};
			starts.push_back(ScriptProjectOps::GetSDKRoot());
			starts.push_back(FileSystem::GetExecutablePath().ToString());
			for (const str& start : starts) {
				if (start.empty()) {
					continue;
				}
				fs::path probe(start);
				for (int depth = 0; depth < 6 && !probe.empty(); ++depth) {
					if (fs::exists(probe / fs::path(relative), ec)) {
						return probe.generic_string();
					}
					const fs::path parent = probe.parent_path();
					if (parent == probe) {
						break;
					}
					probe = parent;
				}
			}
			return {};
		}

		str Setting(const ResolvedProfile& profile, std::string_view key, std::string_view fallback = {}) {
			const ResolvedSetting* setting = profile.Find(key);
			return setting && !setting->value.empty() ? setting->value : str(fallback);
		}

		str RawSetting(const ResolvedProfile& profile, std::string_view key) {
			const ResolvedSetting* setting = profile.Find(key);
			return setting ? setting->rawValue : str();
		}

		str ProjectRelative(const str& projectPath, const str& path) {
			if (path.empty() || fs::path(path).is_absolute()) {
				return path;
			}
			return (fs::path(projectPath) / path).generic_string();
		}

		bool UsesCSharp() {
			Vector<PackageOps::PackageManifest> catalogue;
			Vector<str> diagnostics;
			PackageOps::LoadBuiltInCatalogue(catalogue, diagnostics);
			Vector<str> stored;
			PackageOps::ReadEnabledSet(stored);
			Vector<PackageOps::ResolvedPackage> resolution;
			PackageOps::ResolveEnabledSet(catalogue, stored, resolution);
			return PackageOps::IsEnabled(resolution, "dev.shalltear.csharp");
		}

		BuildSettingDesc Desc(const char* key, BuildSettingType type, const char* label, const char* help, const char* defaultValue = "") {
			BuildSettingDesc desc;
			desc.key = key;
			desc.type = type;
			desc.merge = BuildMergePolicy::Replace;
			desc.label = label;
			desc.help = help;
			desc.defaultValue = defaultValue;
			return desc;
		}

		str MissingSDKFix(std::string_view architecture) {
			const std::string_view preset = architecture == AbiX64 ? "android-x64-static-release" : "android-arm64-static-release";
			return std::format("Run `cmake --preset {0}` -> `cmake --build --preset {0}`.", preset);
		}

	} // anonymous namespace

	void AndroidTools::SetCheckout(const str& checkout) {
		_checkoutOverride = checkout;
	}

	str AndroidTools::FindVersions(str& outCheckout) {
		outCheckout = _checkoutOverride.empty() ? FindCheckoutWith(VersionsInCheckout) : _checkoutOverride;
		if (!outCheckout.empty()) {
			return outCheckout + "/" + str(VersionsInCheckout);
		}
		const str installed = FindCheckoutWith(VersionsInSDK);
		return installed.empty() ? str() : installed + "/" + str(VersionsInSDK);
	}

	AndroidTools AndroidTools::Locate() {
		AndroidTools tools;
		str checkout;
		const str versionsPath = FindVersions(checkout);
		if (versionsPath.empty()) {
			tools.missing.push_back(str(VersionsInCheckout));
			return tools;
		}
		// a packaged editor has the pack in its toolchain folder
		const str bundled = checkout.empty() ? versionsPath.substr(0, versionsPath.size() - VersionsInSDK.size()) + "Toolchain/Android" : str();
		AndroidToolchain::Versions versions;
		AndroidToolchain::DiscoveryOptions options;
		str error;
		if (!AndroidToolchain::LoadVersions(versions, options, error)) {
			tools.missing.push_back("a readable AndroidVersions.json (" + error + ")");
			return tools;
		}
		AndroidToolchain::FillTools(versions, AndroidToolchain::Discover(versions, options), tools);
		std::error_code ec;
		for (const str& root : {options.checkoutRoot, bundled, options.cacheRoot}) {
			if (!root.empty() && fs::is_directory(fs::path(root + "/pack"), ec)) {
				tools.root = root;
				break;
			}
		}
		return tools;
	}

	bool AndroidTarget::IsAvailable(str& outReason) const {
		outReason.clear();
		if (!IsHost()) {
			outReason = "Android builds need a Windows or Linux host";
			return false;
		}
		return true;
	}

	bool AndroidTarget::IsValidPackageName(std::string_view name) {
		u32 parts = 0;
		size_t start = 0;
		while (start <= name.size()) {
			const size_t end = std::min(name.find('.', start), name.size());
			const std::string_view part = name.substr(start, end - start);
			if (part.empty() || !std::isalpha(static_cast<unsigned char>(part[0]))) {
				return false;
			}
			for (char c : part) {
				if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') {
					return false;
				}
			}
			++parts;
			start = end + 1;
		}
		return parts >= 2;
	}

	bool AndroidTarget::IsEnvironmentReference(std::string_view value) {
		constexpr std::string_view PREFIX = "${ENV:";
		if (value.size() <= PREFIX.size() + 1 || !value.starts_with(PREFIX) || value.back() != '}') {
			return false;
		}
		const std::string_view name = value.substr(PREFIX.size(), value.size() - PREFIX.size() - 1);
		if (!std::isalpha(static_cast<unsigned char>(name[0])) && name[0] != '_') {
			return false;
		}
		for (char c : name) {
			if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') {
				return false;
			}
		}
		return true;
	}

	str AndroidTarget::ExpandEnvironment(const str& raw) {
		if (!IsEnvironmentReference(raw)) {
			return raw;
		}
		const str name = raw.substr(6, raw.size() - 7);
		const char* value = std::getenv(name.c_str());
		return value ? str(value) : str();
	}

	str AndroidTarget::TripleFor(std::string_view architecture) {
		const i32 api = AndroidTools::Locate().minAPI;
		return std::format("{}-unknown-linux-android{}", architecture == AbiX64 ? "x86_64" : "aarch64", api > 0 ? std::format("{}", api) : str());
	}

	str AndroidTarget::ResolvePackageName(const str& projectPath, const ResolvedProfile& profile) {
		const str chosen = Setting(profile, "packageName");
		if (!chosen.empty()) {
			return chosen;
		}
		str productName;
		u64 created = 0;
		ProjectOps::ReadProjectFile(projectPath, productName, created);
		if (productName.empty()) {
			productName = ScriptProjectOps::GetModuleName(projectPath);
		}
		str part;
		for (char c : productName) {
			if (std::isalnum(static_cast<unsigned char>(c))) {
				part.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
			}
		}
		if (part.empty() || !std::isalpha(static_cast<unsigned char>(part[0]))) {
			part.insert(part.begin(), 'g');
		}
		return "com.example." + part;
	}

	void AndroidTarget::DescribeSettings(Vector<BuildSettingDesc>& out) const {
		out.push_back(Desc("packageName", BuildSettingType::String, "Package Name", "application id, like com.company.game"));

		BuildSettingDesc architecture = Desc("architecture", BuildSettingType::Enum, "Architecture",
											 "arm64-v8a for devices, x86_64 for emulators", "arm64-v8a");
		architecture.enumValues = {str(AbiARM64), str(AbiX64)};
		out.push_back(std::move(architecture));

		BuildSettingDesc format = Desc("packageFormat", BuildSettingType::Enum, "Package Format", "APK to install directly, AAB for Google Play", "APK");
		format.enumValues = {str("APK"), str("AAB")};
		out.push_back(std::move(format));

		const AndroidTools tools = AndroidTools::Locate();
		out.push_back(Desc("minimumAPILevel", BuildSettingType::Int, "Minimum API Level", "oldest Android version the game installs on",
						   tools.minAPI > 0 ? std::format("{}", tools.minAPI).c_str() : "33"));

		BuildSettingDesc orientation = Desc("orientation", BuildSettingType::Enum, "Default Orientation", "orientation the game starts in",
											"AutoRotation");
		orientation.enumValues = {str("Portrait"), str("PortraitUpsideDown"), str("LandscapeLeft"), str("LandscapeRight"), str("AutoRotation")};
		out.push_back(std::move(orientation));

		BuildSettingDesc allowed = Desc("allowedOrientations", BuildSettingType::StringList, "Allowed Orientations",
										"orientations Auto Rotation may use");
		allowed.defaultItems = {str("LandscapeLeft"), str("LandscapeRight")};
		out.push_back(std::move(allowed));

		out.push_back(Desc("resizableActivity", BuildSettingType::Bool, "Resizable Window", "allow split screen/free-form windows", "true"));
		out.push_back(Desc("keystore", BuildSettingType::Path, "Keystore", "keystore file for release signing (empty = this machine's debug key)"));
		out.push_back(Desc("keyAlias", BuildSettingType::String, "Key Alias", "key inside the keystore"));
		out.push_back(Desc("keystorePassword", BuildSettingType::String, "Keystore Password", "${ENV:NAME} only. Leave empty to be asked at build"));
		out.push_back(Desc("keyPassword", BuildSettingType::String, "Key Password", "${ENV:NAME} only. Empty = keystore password"));

		BuildSettingDesc permissions = Desc("permissions", BuildSettingType::StringList, "Extra Permissions",
											"permissions added to the ones packages declare");
		permissions.merge = BuildMergePolicy::Union;
		out.push_back(std::move(permissions));

		out.push_back(Desc("manifestAdditions", BuildSettingType::Path, "Manifest Additions", "XML file merged into the generated manifest"));
		out.push_back(Desc("splitContent", BuildSettingType::Bool, "Split Content", "put game content in an install-time asset pack (AAB only)", "false"));

		BuildSettingDesc buildSystem = Desc("buildSystem", BuildSettingType::Enum, "Build System",
											"Direct packages in seconds. Gradle adds Java/Kotlin libraries", "Direct");
		buildSystem.enumValues = {str("Direct"), str("Gradle")};
		out.push_back(std::move(buildSystem));

		out.push_back(Desc("exportProject", BuildSettingType::Bool, "Export Project", "write the Gradle project to the output folder (no build)", "false"));
		out.push_back(Desc("validationLayer", BuildSettingType::Bool, "Vulkan Validation", "include the validation layer in Debug packages",
						   "false"));
		out.push_back(Desc("copyDebugSymbols", BuildSettingType::Bool, "Copy Debug Symbols",
						   "write a symbols zip with the package (inside a bundle too)", "false"));
		out.push_back(Desc("logFile", BuildSettingType::Bool, "Log File", "write Engine.log into the game's user data folder", "false"));
		out.push_back(Desc("launchArguments", BuildSettingType::String, "Launch Arguments", "what Build And Run passes to the game (as on a command line)"));
		BuildIcon::DescribeSetting(out);
		out.push_back(Desc("iconBackground", BuildSettingType::String, "Icon Background", "color behind the icon on a launcher (#RRGGBB, white when empty)"));
	}

	void AndroidTarget::Validate(const str& projectPath, const ResolvedProfile& profile, Vector<BuildIssue>& out) const {
		const AndroidTools tools = AndroidTools::Locate();
		if (!tools.missing.empty()) {
			str names;
			for (const str& name : tools.missing) {
				names += names.empty() ? name : ", " + name;
			}
			if (AndroidToolchain::IsBatchMode()) {
				AddIssue(out, BuildIssueSeverity::Error, profile.name, "",
						 std::format("Android tools are missing: {}. Run again with --accept-android-sdk-license after reading {}.", names,
									 AndroidToolchain::LicenseURL));
			} else {
				AddIssue(out, BuildIssueSeverity::Error, profile.name, "", std::format("Android tools are missing: {}. {}", names, FetchFix));
				out.back().action = str(AndroidToolchain::FetchToolsAction);
			}
		}

		const str architecture = Setting(profile, "architecture", AbiARM64);
		BuildProfileOps::StaticSDKProbe probe;
		BuildProfileOps::FindStaticSDKRoot(probe, TripleFor(architecture));
		if (probe.root.empty()) {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "architecture",
					 std::format("a Shalltear player links the game statically + no STATIC SDK built for Android ({}) was found. {}", architecture,
								 probe.fix.empty() ? MissingSDKFix(architecture) : probe.fix));
		}

		const bool release = Setting(profile, "configuration", "Release") == "Release";
		const str packageName = ResolvePackageName(projectPath, profile);
		if (!IsValidPackageName(packageName)) {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "packageName",
					 std::format("'{}' isn't a valid package name. Use 2+ dot separated parts of letters/digits/_, each starting with a letter.",
								 packageName));
		} else if (release && packageName.starts_with("com.example.")) {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "packageName",
					 "package name starts with com.example. Set packageName before a Release build.");
		}

		const str number = Setting(profile, "buildNumber");
		const bool literal = !number.empty() && number.find_first_not_of("0123456789") == str::npos && number.size() <= 9;
		if (literal) {
			const u32 code = static_cast<u32>(std::stoul(number));
			const u32 last = BuildProfileOps::GetLastVersionCode(projectPath, packageName);
			if (last > 0 && code <= last) {
				AddIssue(out, BuildIssueSeverity::Error, profile.name, "buildNumber",
						 std::format("version code {} isn't above {} (last build of {}). Raise buildNumber.", code, last, packageName));
			}
		}

		const str keystore = Setting(profile, "keystore");
		const bool bundle = Setting(profile, "packageFormat", "APK") == "AAB";
		const bool batch = AndroidToolchain::IsBatchMode();
		const str keystorePath = AndroidSigning::GetKeystorePath(projectPath, profile);
		std::error_code ec;
		if (!keystore.empty() && !fs::is_regular_file(fs::path(keystorePath), ec)) {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "keystore", std::format("keystore '{}' was not found.", keystore));
		} else if (!keystore.empty()) {
			const str alias = Setting(profile, "keyAlias");
			AndroidKeystore::Contents contents;
			str error;
			if (alias.empty()) {
				AddIssue(out, BuildIssueSeverity::Error, profile.name, "keyAlias", std::format("keystore '{}' needs keyAlias.", keystore));
			} else if (AndroidKeystore::ReadAliasesFromFile(keystorePath, contents, error) && contents.complete && !AndroidKeystore::HasAlias(contents, alias)) {
				str names;
				for (const str& name : contents.aliases) {
					names += (names.empty() ? "" : ", ") + name;
				}
				AddIssue(out, BuildIssueSeverity::Error, profile.name, "keyAlias",
						 std::format("keystore '{}' has no key '{}' ({}).", keystore, alias, names.empty() ? str("it has no key") : "it has " + names));
			}
			if (RawSetting(profile, "keystorePassword").empty()) {
				if (batch) {
					AddIssue(out, BuildIssueSeverity::Error, profile.name, "keystorePassword",
							 std::format("keystore '{}' needs keystorePassword set to ${{ENV:NAME}} in a batch build.", keystore));
				} else if (AndroidSigning::GetPasswordSource(projectPath, profile) == AndroidSigning::PasswordSource::Missing) {
					AddIssue(out, BuildIssueSeverity::Error, profile.name, "keystorePassword", std::format("keystore '{}' needs its password.", keystore));
					out.back().action = str(AndroidKeyFlow::EnterPasswordAction);
				}
			}
		}
		for (const char* key : {"keystorePassword", "keyPassword"}) {
			const str raw = RawSetting(profile, key);
			if (!raw.empty() && !IsEnvironmentReference(raw)) {
				AddIssue(out, BuildIssueSeverity::Error, profile.name, key,
						 std::format("'{}' must be ${{ENV:NAME}} (or empty to be asked at build).", key));
			}
		}
		if (release && keystore.empty()) {
			if (bundle) {
				AddIssue(out, BuildIssueSeverity::Error, profile.name, "keystore", "a Release bundle can't use the debug key. Set keystore + keyAlias.");
			} else {
				AddIssue(out, BuildIssueSeverity::Warning, profile.name, "keystore",
						 "a Release APK signed with this machine's debug key can't go to a store. Set keystore + keyAlias.");
			}
			if (!batch) {
				out.back().action = str(AndroidKeyFlow::CreateKeystoreAction);
			}
		}
		if (release && !bundle) {
			AddIssue(out, BuildIssueSeverity::Warning, profile.name, "packageFormat",
					 "Google Play needs a bundle for a new game. Set packageFormat to AAB to publish there.");
		}
		if (!bundle && Setting(profile, "splitContent", "false") == "true") {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "splitContent", "Split Content needs a bundle. Set packageFormat to AAB.");
		}

		const str level = Setting(profile, "minimumAPILevel");
		if (!level.empty() && tools.minAPI > 0) {
			const bool numeric = level.find_first_not_of("0123456789") == str::npos && level.size() <= 4;
			const i32 api = numeric ? std::stoi(level) : 0;
			if (!numeric || api < tools.minAPI || api > tools.targetAPI) {
				AddIssue(out, BuildIssueSeverity::Error, profile.name, "minimumAPILevel",
						 std::format("minimum API level '{}' is outside {} to {} (Vulkan 1.3 to the target level).", level, tools.minAPI,
									 tools.targetAPI));
			}
		}

		const bool gradle = Setting(profile, "buildSystem", "Direct") == "Gradle";
		if (gradle && tools.gradleVersion.empty() && tools.minAPI > 0) {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "buildSystem", "this engine's AndroidVersions.json has no Gradle. Use Direct.");
		}
		if (!gradle && Setting(profile, "exportProject", "false") == "true") {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "exportProject", "Export Project is for Gradle builds. Set buildSystem to Gradle.");
		}

		if (UsesCSharp()) {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "", "C# projects can't be built for Android yet.");
		}

		const str additions = Setting(profile, "manifestAdditions");
		if (!additions.empty() && !fs::is_regular_file(fs::path(ProjectRelative(projectPath, additions)), ec)) {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "manifestAdditions", std::format("manifest additions '{}' were not found.", additions));
		}
		const str background = Setting(profile, "iconBackground");
		if (!background.empty() && !AndroidManifest::IsColor(background)) {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "iconBackground", std::format("'{}' isn't a color. Write #RRGGBB.", background));
		}

		BuildIcon::Validate(projectPath, profile, out);
	}

	void AndroidTarget::ConfigurePipeline(BuildContext& context) const {
		const str architecture = context.profile ? Setting(*context.profile, "architecture", AbiARM64) : str(AbiARM64);
		BuildProfileOps::StaticSDKProbe probe;
		BuildProfileOps::FindStaticSDKRoot(probe, TripleFor(architecture));
		context.sdkRoot = probe.root;
		if (!probe.root.empty()) {
			context.Log("static SDK: " + probe.root + " (" + probe.source + ")");
		}
		context.entrySource = "PlayerMain.cpp";
		context.windowedSubsystem = true;
		context.defines.push_back("SLT_PLAYER");
		context.windowIconSizes.clear();
		context.configureDefinitions.push_back("SHALLTEAR_ANDROID_ABI=" + architecture);
		const AndroidTools tools = AndroidTools::Locate();
		if (!tools.root.empty()) {
			context.configureDefinitions.push_back("SHALLTEAR_ANDROID_TOOLS=" + tools.root);
		}
		if (!tools.ndk.empty()) {
			context.configureDefinitions.push_back("SHALLTEAR_ANDROID_NDK=" + tools.ndk);
		}
		const bool bundle = context.profile && Setting(*context.profile, "packageFormat", "APK") == "AAB";
		context.artifactPath = context.stagingDir + "/" + context.executableName + (bundle ? ".aab" : ".apk");
		context.stagingDir = context.intermediateDir + "/stage";
	}

	str AndroidTarget::GetLaunchCommand(const BuildContext& context) const {
		if (!context.profile) {
			return {};
		}
		const str packageName = ResolvePackageName(context.projectRoot, *context.profile);
		const str activity =
			AndroidManifest::FindLauncherActivity(FileSystem::ReadTextFile(Path(context.intermediateDir + "/apk/AndroidManifest.xml"), MemTag::Editor));
		return AndroidDevices::MakeStartCommand(AndroidTools::Locate(), EditorConfig::ReadAndroidPreferences().device, packageName, activity,
												Setting(*context.profile, "launchArguments"));
	}

	const IBuildDeviceRunner* AndroidTarget::GetDeviceRunner() const {
		return &AndroidRun::GetDeviceRunner();
	}

	void AndroidTarget::RegisterSteps() {
		AndroidSteps::Register();
	}

	void AndroidTarget::RegisterIssueActions() {
		BuildIssueActions::Register(
			AndroidToolchain::FetchToolsAction, "Fetch Android Tools",
			[](const BuildIssueActions::Request& request) {
				if (request.context) {
					AndroidToolsFlow::Begin(*request.context);
				}
			},
			nullptr);
		BuildIssueActions::Register(AndroidKeyFlow::EnterPasswordAction, "Enter Password", &AndroidKeyFlow::AskPassword, nullptr);
		BuildIssueActions::Register(AndroidKeyFlow::CreateKeystoreAction, "Create Keystore", &AndroidKeyFlow::AskNewKeystore, nullptr);
	}

} // namespace Shalltear
