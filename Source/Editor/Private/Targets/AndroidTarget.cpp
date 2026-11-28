#include "Targets/AndroidTarget.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Serialization/JSON.h"
#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/PackageOps.h"
#include "Shalltear/Editor/ProjectOps.h"
#include "Shalltear/Editor/ScriptProjectOps.h"

#include "BuildIcon.h"
#include "Platform/EditorPlatform.h"

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <format>

namespace Shalltear {

	namespace fs = std::filesystem;

	namespace {

		constexpr std::string_view FetchFix = "Fetch them from this panel (or run python Scripts/fetch_prebuilt.py --android).";
		constexpr std::string_view AbiARM64 = "arm64-v8a";
		constexpr std::string_view AbiX64 = "x86_64";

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

		bool IsEnvironmentReference(std::string_view value) {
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

	AndroidTools AndroidTools::Locate() {
		AndroidTools tools;
		const str checkout = _checkoutOverride.empty() ? FindCheckoutWith("CMake/Toolchains/AndroidVersions.json") : _checkoutOverride;
		if (checkout.empty()) {
			tools.missing.push_back("CMake/Toolchains/AndroidVersions.json");
			return tools;
		}
		const str versionsText = FileSystem::ReadTextFile(Path(checkout + "/CMake/Toolchains/AndroidVersions.json"), MemTag::Editor);
		LinearAllocator arena(versionsText.size() + 64, MemTag::Editor);
		const JSONValue versions = JSONParse(versionsText, arena);
		if (!versions.IsObject()) {
			tools.missing.push_back("a readable AndroidVersions.json");
			return tools;
		}
		auto version = [&versions](const char* tool) { return str(versions[tool]["version"].AsString()); };
		tools.minAPI = static_cast<i32>(versions["minAPI"].AsNumber());
		tools.targetAPI = static_cast<i32>(versions["targetAPI"].AsNumber());
		tools.root = checkout + "/External/Prebuilt/android";
		const str exe(EditorPlatform::GetExecutableSuffix());
		const str buildTools = tools.root + "/build-tools/" + version("buildTools");
		tools.aapt2 = buildTools + "/aapt2" + exe;
		tools.zipalign = buildTools + "/zipalign" + exe;
		tools.apksigner = buildTools + "/lib/apksigner.jar";
		tools.d8 = buildTools + "/lib/d8.jar";
		tools.androidJar = std::format("{}/platforms/android-{}/android.jar", tools.root, static_cast<i32>(versions["platform"]["api"].AsNumber()));
		const str jdk = tools.root + "/jdk/" + version("jdk") + "/bin";
		tools.java = jdk + "/java" + exe;
		tools.keytool = jdk + "/keytool" + exe;
		tools.bundletool = tools.root + "/bundletool/bundletool-all-" + version("bundletool") + ".jar";
		tools.adb = tools.root + "/platform-tools/adb" + exe;
		tools.validationLayer = tools.root + "/validation-layer/" + version("validationLayer");

		std::error_code ec;
		const std::pair<const char*, const str*> required[] = {
			{"aapt2", &tools.aapt2},
			{"zipalign", &tools.zipalign},
			{"apksigner", &tools.apksigner},
			{"android.jar", &tools.androidJar},
			{"java", &tools.java},
			{"keytool", &tools.keytool},
		};
		for (const auto& [name, path] : required) {
			if (!fs::is_regular_file(fs::path(*path), ec)) {
				tools.missing.push_back(name);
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
		BuildIcon::DescribeSetting(out);
	}

	void AndroidTarget::Validate(const str& projectPath, const ResolvedProfile& profile, Vector<BuildIssue>& out) const {
		const AndroidTools tools = AndroidTools::Locate();
		if (!tools.missing.empty()) {
			str names;
			for (const str& name : tools.missing) {
				names += names.empty() ? name : ", " + name;
			}
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "", std::format("Android tools are missing: {}. {}", names, FetchFix));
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
		std::error_code ec;
		if (!keystore.empty() && !fs::is_regular_file(fs::path(ProjectRelative(projectPath, keystore)), ec)) {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "keystore", std::format("keystore '{}' was not found.", keystore));
		}
		for (const char* key : {"keystorePassword", "keyPassword"}) {
			const str raw = RawSetting(profile, key);
			if (!raw.empty() && !IsEnvironmentReference(raw)) {
				AddIssue(out, BuildIssueSeverity::Error, profile.name, key,
						 std::format("'{}' must be ${{ENV:NAME}} (or empty to be asked at build).", key));
			}
		}
		if (release && keystore.empty() && Setting(profile, "packageFormat", "APK") == "AAB") {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "keystore", "a Release bundle can't use the debug key. Set keystore + keyAlias.");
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

		if (Setting(profile, "buildSystem", "Direct") == "Gradle") {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "buildSystem", "the Gradle build system isn't in this build yet. Use Direct.");
		}

		if (UsesCSharp()) {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "", "C# projects can't be built for Android yet.");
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
	}

	str AndroidTarget::GetLaunchCommand(const BuildContext&) const {
		return {};
	}

	namespace {

		str ExpandEnvironment(const str& raw) {
			if (!IsEnvironmentReference(raw)) {
				return raw;
			}
			const str name = raw.substr(6, raw.size() - 7);
			const char* value = std::getenv(name.c_str());
			return value ? str(value) : str();
		}

		BuildStepStatus AndroidValidateStep(BuildContext& context) {
			const ResolvedProfile& profile = *context.profile;
			const str raw = RawSetting(profile, "buildNumber");
			const str expanded = ExpandEnvironment(raw);
			if (raw != expanded && !expanded.empty()) {
				const bool numeric = expanded.find_first_not_of("0123456789") == str::npos && expanded.size() <= 9;
				const str packageName = AndroidTarget::ResolvePackageName(context.projectRoot, profile);
				const u32 last = BuildProfileOps::GetLastVersionCode(context.projectRoot, packageName);
				if (!numeric) {
					context.AddIssue(BuildIssueSeverity::Error, "buildNumber", std::format("'{}' isn't a whole number for a version code.", expanded));
					return BuildStepStatus::Failed;
				}
				const u32 code = static_cast<u32>(std::stoul(expanded));
				if (last > 0 && code <= last) {
					context.AddIssue(BuildIssueSeverity::Error, "buildNumber",
									 std::format("version code {} isn't above {} (last build of {}). Raise buildNumber.", code, last, packageName));
					return BuildStepStatus::Failed;
				}
			}
			if (Setting(profile, "packageFormat", "APK") == "AAB") {
				std::error_code ec;
				const AndroidTools tools = AndroidTools::Locate();
				if (!fs::is_regular_file(fs::path(tools.bundletool), ec)) {
					context.AddIssue(BuildIssueSeverity::Error, "packageFormat", std::format("Android tools are missing: bundletool. {}", FetchFix));
					return BuildStepStatus::Failed;
				}
			}
			return BuildStepStatus::Succeeded;
		}

		BuildStepStatus AndroidPackageStep(BuildContext& context) {
			context.AddIssue(BuildIssueSeverity::Error, "", "no Android packager in this build yet");
			return BuildStepStatus::Failed;
		}

	} // anonymous namespace

	void AndroidTarget::RegisterSteps() {
		BuildStepRegistry::Register("android-validate", BuildPhase::Validate, &AndroidValidateStep, nullptr, Id);
		BuildStepRegistry::Register("android-package", BuildPhase::Package, &AndroidPackageStep, nullptr, Id);
	}

} // namespace Shalltear
