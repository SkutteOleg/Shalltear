#include "Android/AndroidSteps.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/ImageEncoding.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Time.h"
#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/CppToolchain.h"
#include "Shalltear/Editor/PackageOps.h"
#include "Shalltear/Editor/ProjectOps.h"
#include "Shalltear/Editor/ScriptProjectOps.h"

#include "BuildIcon.h"
#include "Platform/EditorPlatform.h"
#include "Android/AndroidBundle.h"
#include "Android/AndroidGradle.h"
#include "Android/AndroidLibraryReader.h"
#include "Android/AndroidManifest.h"
#include "Android/AndroidSigning.h"
#include "Targets/AndroidTarget.h"
#include "Android/AndroidToolchain.h"
#include "ZipWriter.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <system_error>

namespace Shalltear::AndroidSteps {

	namespace {

		namespace fs = std::filesystem;

		constexpr std::string_view FetchFix = "Fetch them from this panel.";
		constexpr u32 ICON_CANVAS_DP = 108;
		constexpr u32 ICON_SAFE_DP = 66;

		struct Density {
			std::string_view folder;
			u32 quarterScale = 4;
		};

		constexpr Density Densities[] = {{"mdpi", 4}, {"hdpi", 6}, {"xhdpi", 8}, {"xxhdpi", 12}, {"xxxhdpi", 16}};

		constexpr u64 BYTES_PER_MB = 1000 * 1000;
		constexpr std::string_view AndroidNoticesFile = "THIRD-PARTY-NOTICES-Android.txt";

		struct Run {
			const BuildContext* context = nullptr;
			i64 started = 0;
			u32 phase = 0;
			str what;
			u64 startTicks = 0;
			str rememberedKeystore;
			str task;
			bool building = false;
		};

		enum class PackagePhase : u32 {
			Compile,
			Link,
			LinkPack,
			Zip,
			Bundle,
			Keystore,
			Sign,
			Symbols,
			Done
		};

		enum class GradlePhase : u32 {
			Fetch,
			Write,
			Keystore,
			Build,
			Copy
		};

		struct Runs {
			Run stage;
			Run scripts;
			Run package;
			Run verify;
			AndroidGradle::Build gradle;
			std::unique_ptr<AndroidToolchain::Acquire> fetch;
		};

		Runs& GetRuns() {
			static Runs runs;
			return runs;
		}

		str Setting(const ResolvedProfile& profile, std::string_view key, std::string_view fallback = {}) {
			const ResolvedSetting* setting = profile.Find(key);
			return setting && !setting->value.empty() ? setting->value : str(fallback);
		}

		str RawSetting(const ResolvedProfile& profile, std::string_view key) {
			const ResolvedSetting* setting = profile.Find(key);
			return setting ? setting->rawValue : str();
		}

		bool BoolSetting(const ResolvedProfile& profile, std::string_view key, bool fallback) {
			const str value = Setting(profile, key, fallback ? "true" : "false");
			return value == "true" || value == "1" || value == "yes" || value == "on";
		}

		Vector<str> Items(const ResolvedProfile& profile, std::string_view key) {
			Vector<str> out{GetMemoryResource(MemTag::Editor)};
			if (const ResolvedSetting* setting = profile.Find(key)) {
				for (const str& item : setting->items) {
					if (!item.empty()) {
						out.push_back(item);
					}
				}
			}
			return out;
		}

		str ProjectRelative(const str& projectPath, const str& path) {
			if (path.empty() || fs::path(path).is_absolute()) {
				return path;
			}
			return (fs::path(projectPath) / path).generic_string();
		}

		str Quote(const str& value) {
			return QuoteCommandArgument(value);
		}

		str TreeFolder(const BuildContext& context) {
			return context.intermediateDir + "/apk";
		}

		str WorkFolder(const BuildContext& context) {
			return context.intermediateDir + "/android";
		}

		str Architecture(const BuildContext& context) {
			return Setting(*context.profile, "architecture", "arm64-v8a");
		}

		u32 VersionCode(const BuildContext& context) {
			return std::max<u32>(context.buildNumber, 1);
		}

		bool IsBundle(const ResolvedProfile& profile) {
			return Setting(profile, "packageFormat", "APK") == "AAB";
		}

		bool IsGradle(const ResolvedProfile& profile) {
			return Setting(profile, "buildSystem", "Direct") == "Gradle";
		}

		bool Exports(const ResolvedProfile& profile) {
			return IsGradle(profile) && BoolSetting(profile, "exportProject", false);
		}

		bool SplitsContent(const ResolvedProfile& profile) {
			return IsBundle(profile) && BoolSetting(profile, "splitContent", false);
		}

		str SymbolsZipPath(const BuildContext& context) {
			return (fs::path{context.artifactPath}.parent_path() / (context.executableName + "-symbols.zip")).generic_string();
		}

		str SymbolsFolder(const BuildContext& context) {
			return context.intermediateDir + "/symbols";
		}

		PackagePhase PhaseOf(const Run& run) {
			return static_cast<PackagePhase>(run.phase);
		}

		void Goto(Run& run, PackagePhase phase) {
			run.phase = static_cast<u32>(phase);
		}

		bool IsSignature(std::string_view name) {
			return name.starts_with("META-INF/") && (name.ends_with(".RSA") || name.ends_with(".EC") || name.ends_with(".DSA"));
		}

		bool WriteBytes(BuildContext& context, const str& path, std::span<const u8> bytes) {
			std::error_code ec;
			fs::create_directories(fs::path{path}.parent_path(), ec);
			std::ofstream stream(fs::path{path}, std::ios::binary | std::ios::trunc);
			stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			if (!stream) {
				context.AddIssue(BuildIssueSeverity::Error, "", std::format("couldn't write '{}'", path));
				return false;
			}
			return true;
		}

		bool WriteText(BuildContext& context, const str& path, std::string_view text) {
			return WriteBytes(context, path, {reinterpret_cast<const u8*>(text.data()), text.size()});
		}

		bool CopyInto(BuildContext& context, const str& source, const str& destination) {
			std::error_code ec;
			fs::create_directories(fs::path{destination}.parent_path(), ec);
			ec.clear();
			fs::copy_file(fs::path{source}, fs::path{destination}, fs::copy_options::overwrite_existing, ec);
			if (ec) {
				context.AddIssue(BuildIssueSeverity::Error, "", std::format("couldn't stage '{}' ({})", source, ec.message()));
				return false;
			}
			return true;
		}

		str FindAndroidNotices(const BuildContext& context) {
			Vector<str> folders{GetMemoryResource(MemTag::Editor)};
			if (!context.sdkRoot.empty()) {
				folders.push_back(context.sdkRoot);
				folders.push_back(context.sdkRoot + "/bin");
			}
			if (const str editor = ScriptProjectOps::GetEditorExecutablePath(); !editor.empty()) {
				folders.push_back(fs::path{editor}.parent_path().generic_string());
			}
			std::error_code ec;
			for (const str& folder : folders) {
				const str candidate = folder + "/" + str(AndroidNoticesFile);
				if (fs::is_regular_file(fs::path{candidate}, ec)) {
					return candidate;
				}
			}
			return {};
		}

		bool LinkOrCopy(BuildContext& context, const str& source, const str& destination) {
			std::error_code ec;
			fs::create_directories(fs::path{destination}.parent_path(), ec);
			fs::remove(fs::path{destination}, ec);
			ec.clear();
			fs::create_hard_link(fs::path{source}, fs::path{destination}, ec);
			return !ec || CopyInto(context, source, destination);
		}

		u64 FileSize(const str& path) {
			std::error_code ec;
			const std::uintmax_t size = fs::file_size(fs::path{path}, ec);
			return ec ? 0 : static_cast<u64>(size);
		}

		f64 SecondsSince(u64 ticks) {
			return static_cast<f64>(Time::GetTicks() - ticks) / static_cast<f64>(Time::GetTicksPerSecond());
		}

		bool Begin(BuildContext& context, Run& run) {
			if (context.IsCancelRequested()) {
				run = Run{};
				return false;
			}
			if (run.context != &context || run.started != context.buildTimeUnix) {
				run = Run{};
				run.context = &context;
				run.started = context.buildTimeUnix;
				run.startTicks = Time::GetTicks();
			}
			return true;
		}

		BuildStepStatus Fail(BuildContext& context, Run& run, std::string_view key, std::string_view message) {
			context.AddIssue(BuildIssueSeverity::Error, key, message);
			run = Run{};
			return BuildStepStatus::Failed;
		}

		BuildStepStatus Poll(BuildContext& context, Run& run) {
			if (!context.HasCommand()) {
				return BuildStepStatus::Succeeded;
			}
			i32 exitCode = 0;
			if (!context.TryFinishCommand(exitCode)) {
				return BuildStepStatus::Running;
			}
			if (exitCode != 0) {
				return Fail(context, run, "", std::format("{} failed with exit code {}", run.what, exitCode));
			}
			++run.phase;
			return BuildStepStatus::Succeeded;
		}

		BuildStepStatus Launch(BuildContext& context, Run& run, std::string_view what, const str& commandLine,
							   std::span<const ChildVariable> variables = {}) {
			run.what = str(what);
			context.Log(run.what + ": " + commandLine);
			if (!context.StartCommand(commandLine, context.projectRoot, variables)) {
				return Fail(context, run, "", run.what + " couldn't be started");
			}
			return BuildStepStatus::Running;
		}

		void ResolvePackages(Vector<PackageOps::PackageManifest>& catalogue, Vector<PackageOps::ResolvedPackage>& resolution) {
			Vector<str> diagnostics;
			PackageOps::LoadBuiltInCatalogue(catalogue, diagnostics);
			Vector<str> stored;
			PackageOps::ReadEnabledSet(stored);
			PackageOps::ResolveEnabledSet(catalogue, stored, resolution);
		}

		str FindStripTool(const BuildContext& context) {
			CppToolchain::DiscoveryOptions options;
			options.sdkRoot = context.sdkRoot;
			options.probeVersions = false;
			const CppToolchain::ToolchainInfo toolchain = CppToolchain::Discover(options);
			if (toolchain.compiler.path.empty()) {
				return {};
			}
			const str candidate = Path(toolchain.compiler.path).GetDirectory() + "/llvm-strip" + str(EditorPlatform::GetExecutableSuffix());
			std::error_code ec;
			return fs::is_regular_file(fs::path{candidate}, ec) ? candidate : str();
		}

		void ListFiles(const str& root, std::string_view folder, Vector<str>& out) {
			std::error_code ec;
			const fs::path base{root};
			for (fs::recursive_directory_iterator it(base / fs::path(folder), ec), end; !ec && it != end; it.increment(ec)) {
				std::error_code fileEc;
				if (it->is_regular_file(fileEc) && !fileEc) {
					out.push_back(it->path().lexically_relative(base).generic_string());
				}
			}
			std::sort(out.begin(), out.end());
		}

		u32 DexNumber(std::string_view name) {
			constexpr std::string_view PREFIX = "classes";
			const std::string_view digits = name.substr(PREFIX.size(), name.size() - PREFIX.size() - 4);
			u32 number = digits.empty() ? 1 : 0;
			for (char c : digits) {
				number = number * 10 + static_cast<u32>(c - '0');
			}
			return number;
		}

		bool IsDexName(std::string_view name) {
			if (!name.starts_with("classes") || !name.ends_with(".dex")) {
				return false;
			}
			const std::string_view digits = name.substr(7, name.size() - 11);
			return std::all_of(digits.begin(), digits.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; });
		}

		bool WriteIcon(BuildContext& context, const str& tree) {
			const u32 largest = ICON_SAFE_DP * Densities[std::size(Densities) - 1].quarterScale / 4;
			TextureAsset source;
			if (!BuildIcon::LoadSource(context, largest, source)) {
				return false;
			}
			Vector<u8> foreground{GetMemoryResource(MemTag::Editor)};
			Vector<u8> monochrome{GetMemoryResource(MemTag::Editor)};
			Vector<u8> png{GetMemoryResource(MemTag::Editor)};
			for (const Density& density : Densities) {
				const u32 canvas = ICON_CANVAS_DP * density.quarterScale / 4;
				const u32 content = ICON_SAFE_DP * density.quarterScale / 4;
				BuildIcon::Fit(source, canvas, content, foreground);
				monochrome.assign(foreground.size(), 255);
				for (size_t at = 3; at < foreground.size(); at += 4) {
					monochrome[at] = foreground[at];
				}
				const str folder = std::format("{}/res/mipmap-{}", tree, density.folder);
				const std::pair<const char*, const Vector<u8>*> layers[] = {{"ic_launcher_foreground.png", &foreground}, {"ic_launcher_monochrome.png", &monochrome}};
				for (const auto& [name, pixels] : layers) {
					png.clear();
					if (!ImageEncoding::EncodePNG(*pixels, Vec2I(static_cast<i32>(canvas), static_cast<i32>(canvas)), png)) {
						context.AddIssue(BuildIssueSeverity::Error, "icon", std::format("couldn't encode {}/{}", folder, name));
						return false;
					}
					if (!WriteBytes(context, folder + "/" + name, png)) {
						return false;
					}
				}
			}
			const str background = Setting(*context.profile, "iconBackground");
			return WriteText(context, tree + "/res/values/colors.xml", AndroidManifest::RenderIconColors(background)) &&
				   WriteText(context, tree + "/res/mipmap-anydpi-v26/ic_launcher.xml", AndroidManifest::RenderAdaptiveIcon());
		}

		BuildStepStatus ValidateStep(BuildContext& context) {
			const ResolvedProfile& profile = *context.profile;
			const str raw = RawSetting(profile, "buildNumber");
			const str expanded = AndroidTarget::ExpandEnvironment(raw);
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
			if (IsBundle(profile)) {
				std::error_code ec;
				const AndroidTools tools = AndroidTools::Locate();
				for (const auto& [name, path] : {std::pair<const char*, const str*>{"bundletool", &tools.bundletool}, {"jarsigner", &tools.jarsigner}}) {
					if (!fs::is_regular_file(fs::path(*path), ec)) {
						context.AddIssue(BuildIssueSeverity::Error, "packageFormat", std::format("Android tools are missing: {}. {}", name, FetchFix));
						return BuildStepStatus::Failed;
					}
				}
			}
			return BuildStepStatus::Succeeded;
		}

		BuildStepStatus ManifestStep(BuildContext& context) {
			const ResolvedProfile& profile = *context.profile;
			const str tree = TreeFolder(context);
			std::error_code ec;
			fs::remove_all(fs::path{tree}, ec);

			const str fixed = FileSystem::ReadTextFile(FileSystem::Resolve(Path(str(AndroidManifest::FixedPartsPath))), MemTag::Editor);
			if (fixed.empty()) {
				context.AddIssue(BuildIssueSeverity::Error, "", std::format("'{}' was not found (is engine:// mounted?)", AndroidManifest::FixedPartsPath));
				return BuildStepStatus::Failed;
			}

			AndroidManifest::Input input;
			input.packageName = AndroidTarget::ResolvePackageName(context.projectRoot, profile);
			input.orientation = Setting(profile, "orientation", "AutoRotation");
			input.allowedOrientations = Items(profile, "allowedOrientations");
			input.resizable = BoolSetting(profile, "resizableActivity", true);
			input.debuggable = context.configuration == "Debug";
			input.logFile = BoolSetting(profile, "logFile", false);
			input.icon = BuildIcon::HasIcon(context);
			input.gradle = IsGradle(profile);

			Vector<PackageOps::PackageManifest> catalogue;
			Vector<PackageOps::ResolvedPackage> resolution;
			ResolvePackages(catalogue, resolution);
			AndroidManifest::CollectPackageDeclarations(catalogue, resolution, input.permissions, input.features);
			for (const str& permission : Items(profile, "permissions")) {
				if (std::find(input.permissions.begin(), input.permissions.end(), permission) == input.permissions.end()) {
					input.permissions.push_back(permission);
				}
			}

			const str additions = Setting(profile, "manifestAdditions");
			if (!additions.empty()) {
				input.additions = FileSystem::ReadTextFile(Path(ProjectRelative(context.projectRoot, additions)), MemTag::Editor);
				input.additionsName = additions;
				if (input.additions.empty()) {
					context.AddIssue(BuildIssueSeverity::Error, "manifestAdditions", std::format("couldn't read manifest additions '{}'.", additions));
					return BuildStepStatus::Failed;
				}
			}

			str manifest;
			str error;
			if (!AndroidManifest::Render(fixed, input, manifest, error)) {
				context.AddIssue(BuildIssueSeverity::Error, additions.empty() ? "" : "manifestAdditions", error);
				return BuildStepStatus::Failed;
			}
			if (!WriteText(context, tree + "/AndroidManifest.xml", manifest)) {
				return BuildStepStatus::Failed;
			}

			str label;
			u64 created = 0;
			ProjectOps::ReadProjectFile(context.projectRoot, label, created);
			if (label.empty()) {
				label = context.executableName;
			}
			if (!WriteText(context, tree + "/res/values/strings.xml", AndroidManifest::RenderStrings(label))) {
				return BuildStepStatus::Failed;
			}
			if (input.icon && !WriteIcon(context, tree)) {
				return BuildStepStatus::Failed;
			}
			context.Log(std::format("manifest for {} ('{}', {} permission(s){})", input.packageName, label, input.permissions.size(),
									input.debuggable ? ", debuggable" : ""));
			return BuildStepStatus::Succeeded;
		}

		BuildStepStatus StageStep(BuildContext& context) {
			Run& run = GetRuns().stage;
			if (!Begin(context, run)) {
				return BuildStepStatus::Failed;
			}
			const BuildStepStatus polled = Poll(context, run);
			if (polled != BuildStepStatus::Succeeded) {
				return polled;
			}
			const ResolvedProfile& profile = *context.profile;
			const str tree = TreeFolder(context);
			const str abi = Architecture(context);
			const str library = context.stagingDir + "/" + str(PlayerLibrary);
			const str staged = std::format("{}/lib/{}/{}", tree, abi, PlayerLibrary);
			std::error_code ec;

			if (run.phase == 0) {
				if (!fs::is_regular_file(fs::path{library}, ec)) {
					return Fail(context, run, "", std::format("the compile wrote no '{}' into '{}'", PlayerLibrary, context.stagingDir));
				}
				if (!CopyInto(context, library, std::format("{}/symbols/{}/{}", context.intermediateDir, abi, PlayerLibrary))) {
					run = Run{};
					return BuildStepStatus::Failed;
				}
				const str strip = FindStripTool(context);
				if (strip.empty()) {
					return Fail(context, run, "", "llvm-strip was not found with the C++ compiler");
				}
				fs::create_directories(fs::path{staged}.parent_path(), ec);
				return Launch(context, run, "strip", std::format("{} --strip-all -o {} {}", Quote(strip), Quote(staged), Quote(library)));
			}

			Vector<PackageOps::PackageManifest> catalogue;
			Vector<PackageOps::ResolvedPackage> resolution;
			ResolvePackages(catalogue, resolution);
			Vector<str> games;
			PackageOps::SelectGamePackages(catalogue, resolution, games);
			Vector<str> binaries{GetMemoryResource(MemTag::Editor)};
			for (const str& name : games) {
				if (const PackageOps::PackageManifest* manifest = PackageOps::FindPackage(catalogue, name)) {
					binaries.push_back(PackageOps::GetPackageBinaryName(*manifest));
				}
			}
			const str dexFolder = context.sdkRoot + "/bin/Android";
			Vector<StagedFile> dex{GetMemoryResource(MemTag::Editor)};
			CollectDexFiles(dexFolder, binaries, dex);
			if (dex.empty()) {
				return Fail(context, run, "", std::format("the engine's classes.dex was not found in '{}'. Build the Android SDK tree again.", dexFolder));
			}
			for (const StagedFile& file : dex) {
				if (!CopyInto(context, file.source, tree + "/" + file.entry)) {
					run = Run{};
					return BuildStepStatus::Failed;
				}
			}

			const str cooked = context.stagingDir + "/Data/Content.slpak";
			if (!fs::is_regular_file(fs::path{cooked}, ec)) {
				return Fail(context, run, "", std::format("the cook wrote no '{}'", cooked));
			}
			if (!LinkOrCopy(context, cooked, tree + "/" + str(PackageEntry))) {
				run = Run{};
				return BuildStepStatus::Failed;
			}
			const str notices = FindAndroidNotices(context);
			if (notices.empty()) {
				return Fail(context, run, "",
							std::format("'{}' was not found in the Android SDK ({}) or by the editor. Build the Android SDK tree again.",
										AndroidNoticesFile, context.sdkRoot));
			}
			if (!CopyInto(context, notices, tree + "/assets/THIRD-PARTY-NOTICES.txt")) {
				run = Run{};
				return BuildStepStatus::Failed;
			}

			if (BoolSetting(profile, "validationLayer", false)) {
				if (context.configuration != "Debug") {
					context.Log("validation layer left out of a Release package");
				} else {
					const str layer = std::format("{}/{}/{}", AndroidTools::Locate().validationLayer, abi, ValidationLibrary);
					if (!fs::is_regular_file(fs::path{layer}, ec)) {
						return Fail(context, run, "validationLayer", std::format("Android tools are missing: the validation layer ({}). {}", layer, FetchFix));
					}
					if (!CopyInto(context, layer, std::format("{}/lib/{}/{}", tree, abi, ValidationLibrary))) {
						run = Run{};
						return BuildStepStatus::Failed;
					}
				}
			}
			context.Log(std::format("staged {} ({} B stripped from {} B), {} dex file(s), {} B of content in {:.1f} s", PlayerLibrary, FileSize(staged),
									FileSize(library), dex.size(), FileSize(cooked), SecondsSince(run.startTicks)));
			run = Run{};
			return BuildStepStatus::Succeeded;
		}

		// package phase (scripts staged by csharp-stage after android-stage)
		BuildStepStatus ScriptsStep(BuildContext& context) {
			Run& run = GetRuns().scripts;
			if (!Begin(context, run)) {
				return BuildStepStatus::Failed;
			}
			const BuildStepStatus polled = Poll(context, run);
			if (polled != BuildStepStatus::Succeeded) {
				return polled;
			}
			const str tree = TreeFolder(context);
			const str scripts = context.stagingDir + "/" + str(ScriptLibrary);
			std::error_code ec;
			if (run.phase == 0 && fs::is_regular_file(fs::path{scripts}, ec)) {
				const str abi = Architecture(context);
				if (!CopyInto(context, scripts, std::format("{}/symbols/{}/{}", context.intermediateDir, abi, ScriptLibrary))) {
					run = Run{};
					return BuildStepStatus::Failed;
				}
				const str strip = FindStripTool(context);
				if (strip.empty()) {
					return Fail(context, run, "", "llvm-strip was not found with the C++ compiler");
				}
				return Launch(context, run, "strip",
							  std::format("{} --strip-all -o {} {}", Quote(strip), Quote(std::format("{}/lib/{}/{}", tree, abi, ScriptLibrary)), Quote(scripts)));
			}
			const str notices = context.stagingDir + "/" + str(ScriptNotices);
			if (fs::is_regular_file(fs::path{notices}, ec) && !CopyInto(context, notices, tree + "/assets/" + str(ScriptNotices))) {
				run = Run{};
				return BuildStepStatus::Failed;
			}
			run = Run{};
			return BuildStepStatus::Succeeded;
		}

		void GradleJars(const BuildContext& context, Vector<str>& out) {
			out.clear();
			Vector<PackageOps::PackageManifest> catalogue;
			Vector<PackageOps::ResolvedPackage> resolution;
			ResolvePackages(catalogue, resolution);
			Vector<str> games;
			PackageOps::SelectGamePackages(catalogue, resolution, games);
			const str folder = context.sdkRoot + "/bin/Android";
			out.push_back(folder + "/shalltear-player.jar");
			std::error_code ec;
			for (const str& name : games) {
				const PackageOps::PackageManifest* manifest = PackageOps::FindPackage(catalogue, name);
				const str jar = manifest ? folder + "/" + PackageOps::GetPackageBinaryName(*manifest) + ".jar" : str();
				if (!jar.empty() && fs::is_regular_file(fs::path{jar}, ec)) {
					out.push_back(jar);
				}
			}
		}

		AndroidGradle::Input MakeGradleInput(const BuildContext& context, const AndroidTools& tools) {
			const ResolvedProfile& profile = *context.profile;
			const str tree = TreeFolder(context);
			AndroidGradle::Input input;
			input.projectName = context.executableName;
			input.packageName = AndroidTarget::ResolvePackageName(context.projectRoot, profile);
			input.abi = Architecture(context);
			input.versionCode = VersionCode(context);
			input.versionName = context.version;
			input.minAPI = std::atoi(Setting(profile, "minimumAPILevel", std::format("{}", tools.minAPI)).c_str());
			input.targetAPI = tools.targetAPI;
			input.buildToolsVersion = tools.buildToolsVersion;
			input.pluginVersion = tools.gradlePluginVersion;
			input.gradleURL = tools.gradleURL;
			input.gradleSHA256 = tools.gradleSHA256;
			input.manifest = tree + "/AndroidManifest.xml";
			input.libraries = tree + "/lib";
			input.assets = tree + "/assets";
			input.resources = tree + "/res";
			input.userFolder = context.projectRoot + "/" + str(AndroidGradle::UserFolder);
			GradleJars(context, input.jars);
			return input;
		}

		BuildStepStatus ExportGradle(BuildContext& context, Run& run, AndroidGradle::Input input, std::span<const AndroidGradle::File> templates) {
			const fs::path root = fs::path{context.artifactPath}.parent_path() / "GradleProject";
			const fs::path app = root / "app";
			std::error_code ec;
			for (const auto& [source, target] : {std::pair{input.libraries, str("shalltear/jniLibs")}, std::pair{input.assets, str("shalltear/assets")},
												 std::pair{input.resources, str("shalltear/res")}}) {
				fs::remove_all(app / fs::path(target), ec);
				fs::create_directories(app / fs::path(target), ec);
				fs::copy(fs::path{source}, app / fs::path(target), fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
				if (ec) {
					return Fail(context, run, "exportProject", std::format("couldn't copy '{}' into the export ({})", source, ec.message()));
				}
			}
			if (!CopyInto(context, input.manifest, (app / "shalltear" / "AndroidManifest.xml").generic_string())) {
				run = Run{};
				return BuildStepStatus::Failed;
			}
			Vector<str> jars{GetMemoryResource(MemTag::Editor)};
			for (const str& jar : input.jars) {
				const str name = fs::path(jar).filename().generic_string();
				if (!CopyInto(context, jar, (app / "libs" / name).generic_string())) {
					run = Run{};
					return BuildStepStatus::Failed;
				}
				jars.push_back("libs/" + name);
			}
			input.manifest = "shalltear/AndroidManifest.xml";
			input.libraries = "shalltear/jniLibs";
			input.assets = "shalltear/assets";
			input.resources = "shalltear/res";
			input.jars = std::move(jars);
			const fs::path relative = fs::path{input.userFolder}.lexically_relative(app);
			if (!relative.empty() && fs::path{input.userFolder}.root_name() == app.root_name()) {
				input.userFolder = relative.generic_string();
			}
			Vector<AndroidGradle::File> files{GetMemoryResource(MemTag::Editor)};
			str error;
			if (!AndroidGradle::Render(input, templates, files, error) || !AndroidGradle::WriteFiles(root.generic_string(), files, error)) {
				return Fail(context, run, "exportProject", error);
			}
			context.Log(std::format("exported the Gradle project to {} (no build). Open it in Android Studio (set SHALLTEAR_KEYSTORE, "
									"SHALLTEAR_KEY_ALIAS, SHALLTEAR_STORE_PASSWORD + SHALLTEAR_KEY_PASSWORD for signing).",
									root.generic_string()));
			run = Run{};
			return BuildStepStatus::Succeeded;
		}

		BuildStepStatus GradleStep(BuildContext& context) {
			Runs& runs = GetRuns();
			Run& run = runs.package;
			if (!Begin(context, run)) {
				runs.gradle.Kill();
				runs.fetch.reset();
				return BuildStepStatus::Failed;
			}
			const BuildStepStatus polled = Poll(context, run);
			if (polled != BuildStepStatus::Succeeded) {
				return polled;
			}
			const ResolvedProfile& profile = *context.profile;
			const bool bundle = IsBundle(profile);
			const str folder = context.intermediateDir + "/gradle";
			std::error_code ec;
			while (true) {
				switch (static_cast<GradlePhase>(run.phase)) {
				case GradlePhase::Fetch: {
					const AndroidTools tools = AndroidTools::Locate();
					if (!tools.missing.empty()) {
						str names;
						for (const str& name : tools.missing) {
							names += names.empty() ? name : ", " + name;
						}
						return Fail(context, run, "", std::format("Android tools are missing: {}. {}", names, FetchFix));
					}
					if (!tools.gradle.empty() || Exports(profile)) {
						run.phase = static_cast<u32>(GradlePhase::Write);
						continue;
					}
					if (!runs.fetch) {
						AndroidToolchain::Versions versions;
						AndroidToolchain::DiscoveryOptions discovery;
						str error;
						if (!AndroidToolchain::LoadVersions(versions, discovery, error)) {
							return Fail(context, run, "buildSystem", error);
						}
						if (versions.gradleVersion.empty()) {
							return Fail(context, run, "buildSystem", "this engine's AndroidVersions.json has no Gradle. Use Direct.");
						}
						AndroidToolchain::AcquireOptions options;
						options.versions = versions;
						options.cacheRoot = discovery.cacheRoot;
						options.components.push_back(AndroidToolchain::Component::Gradle);
						context.Log(std::format("fetching Gradle {} ({} MB) into {} (this machine's 1st Gradle build)", versions.gradleVersion,
												versions.gradle.size / BYTES_PER_MB, discovery.cacheRoot));
						runs.fetch = std::make_unique<AndroidToolchain::Acquire>(std::move(options));
						runs.fetch->Start();
						return BuildStepStatus::Running;
					}
					runs.fetch->Pump();
					if (!runs.fetch->IsFinished()) {
						return BuildStepStatus::Running;
					}
					const AndroidToolchain::AcquireStatus status = runs.fetch->GetStatus();
					runs.fetch.reset();
					if (status.step != AndroidToolchain::Step::Done) {
						return Fail(context, run, "buildSystem", std::format("Gradle couldn't be fetched: {}", status.error));
					}
					run.phase = static_cast<u32>(GradlePhase::Write);
					continue;
				}
				case GradlePhase::Write: {
					if (AndroidGradle::WriteStarter(context.projectRoot)) {
						context.Log(std::format("wrote {} for the project's libraries (yours from now on)", AndroidGradle::StarterFile));
					}
					Vector<AndroidGradle::File> templates{GetMemoryResource(MemTag::Editor)};
					str error;
					if (!AndroidGradle::ReadTemplates(templates, error)) {
						return Fail(context, run, "buildSystem", error);
					}
					const AndroidGradle::Input input = MakeGradleInput(context, AndroidTools::Locate());
					if (Exports(profile)) {
						return ExportGradle(context, run, input, templates);
					}
					Vector<AndroidGradle::File> files{GetMemoryResource(MemTag::Editor)};
					if (!AndroidGradle::Render(input, templates, files, error) || !AndroidGradle::WriteFiles(folder, files, error)) {
						return Fail(context, run, "buildSystem", error);
					}
					run.phase = static_cast<u32>(GradlePhase::Keystore);
					continue;
				}
				case GradlePhase::Keystore: {
					AndroidSigning::Key key;
					str error;
					if (!AndroidSigning::ResolveKey(context.projectRoot, profile, key, error)) {
						return Fail(context, run, "keystore", error);
					}
					if (bundle && key.debug && context.configuration == "Release") {
						return Fail(context, run, "keystore", "a Release bundle can't use the debug key. Set keystore + keyAlias.");
					}
					const AndroidSigning::Command command = key.debug ? AndroidSigning::MakeDebugKeystoreCommand(AndroidTools::Locate(), key) : AndroidSigning::Command{};
					if (command.commandLine.empty()) {
						run.phase = static_cast<u32>(GradlePhase::Build);
						continue;
					}
					fs::create_directories(fs::path{key.keystore}.parent_path(), ec);
					context.Log("making this machine's debug key at " + key.keystore);
					return Launch(context, run, "keytool", command.commandLine, command.variables);
				}
				case GradlePhase::Build: {
					if (!run.building) {
						AndroidSigning::Key key;
						str error;
						if (!AndroidSigning::ResolveKey(context.projectRoot, profile, key, error)) {
							return Fail(context, run, "keystore", error);
						}
						run.task = AndroidGradle::GetTask(bundle, context.configuration);
						const AndroidSigning::Command command = AndroidGradle::MakeCommand(AndroidTools::Locate(), folder, run.task, key);
						context.Log(std::format("Gradle {}: {} (Android Gradle plugin + libraries downloaded at a machine's 1st Gradle build)", run.task,
												command.commandLine));
						fs::remove(fs::path{context.artifactPath}, ec);
						if (!runs.gradle.Start(command, folder)) {
							return Fail(context, run, "buildSystem", "Gradle couldn't be started");
						}
						run.building = true;
						return BuildStepStatus::Running;
					}
					i32 exitCode = 0;
					if (!runs.gradle.Pump(exitCode)) {
						return BuildStepStatus::Running;
					}
					run.building = false;
					Vector<AndroidGradle::Issue> issues{GetMemoryResource(MemTag::Editor)};
					AndroidGradle::ParseOutput(runs.gradle.GetLines(), issues);
					for (const AndroidGradle::Issue& issue : issues) {
						context.AddIssue(issue.severity, "", issue.file.empty() ? issue.message : std::format("{}:{}: {}", issue.file, issue.line, issue.message));
					}
					if (exitCode != 0) {
						return Fail(context, run, "buildSystem", std::format("Gradle {} failed with exit code {}", run.task, exitCode));
					}
					run.phase = static_cast<u32>(GradlePhase::Copy);
					continue;
				}
				case GradlePhase::Copy: {
					const str output = AndroidGradle::GetOutputPath(folder, bundle, context.configuration);
					if (!fs::is_regular_file(fs::path{output}, ec)) {
						return Fail(context, run, "buildSystem", std::format("Gradle {} wrote no '{}'", run.task, output));
					}
					if (!CopyInto(context, output, context.artifactPath)) {
						run = Run{};
						return BuildStepStatus::Failed;
					}
					if (BoolSetting(profile, "copyDebugSymbols", false)) {
						Vector<AndroidBundle::SymbolFile> files{GetMemoryResource(MemTag::Editor)};
						AndroidBundle::CollectSymbols(SymbolsFolder(context), Architecture(context), files);
						str error;
						if (!AndroidBundle::WriteSymbolsZip(files, SymbolsZipPath(context), error)) {
							return Fail(context, run, "copyDebugSymbols", std::format("couldn't write the symbols zip ({})", error));
						}
						context.Log(std::format("symbols in {} (none in a Gradle bundle). Upload this zip to Google Play", SymbolsZipPath(context)));
					}
					context.Log(std::format("Gradle built {} ({} B) in {:.1f} s", context.artifactPath, FileSize(context.artifactPath), SecondsSince(run.startTicks)));
					run = Run{};
					return BuildStepStatus::Succeeded;
				}
				}
			}
		}

		BuildStepStatus PackageStep(BuildContext& context) {
			if (IsGradle(*context.profile)) {
				return GradleStep(context);
			}
			Run& run = GetRuns().package;
			if (!Begin(context, run)) {
				return BuildStepStatus::Failed;
			}
			const PackagePhase polledPhase = PhaseOf(run);
			const str rememberedKeystore = run.rememberedKeystore;
			const BuildStepStatus polled = Poll(context, run);
			if (polled == BuildStepStatus::Failed && polledPhase == PackagePhase::Sign && !rememberedKeystore.empty() &&
				AndroidSigning::ForgetPasswords(rememberedKeystore)) {
				context.AddIssue(BuildIssueSeverity::Error, "keystorePassword", "the password typed for this keystore didn't open it (now forgotten). Enter it again.");
			}
			if (polled != BuildStepStatus::Succeeded) {
				return polled;
			}
			const ResolvedProfile& profile = *context.profile;
			const AndroidTools tools = AndroidTools::Locate();
			const bool bundle = IsBundle(profile);
			const str tree = TreeFolder(context);
			const str work = WorkFolder(context);
			const str unsignedPackage = work + (bundle ? "/unsigned.aab" : "/unsigned.apk");
			const bool symbols = BoolSetting(profile, "copyDebugSymbols", false);
			const bool split = SplitsContent(profile);
			std::error_code ec;

			while (true) {
				switch (PhaseOf(run)) {
				case PackagePhase::Compile: {
					if (!tools.missing.empty()) {
						str names;
						for (const str& name : tools.missing) {
							names += names.empty() ? name : ", " + name;
						}
						return Fail(context, run, "", std::format("Android tools are missing: {}. {}", names, FetchFix));
					}
					fs::remove_all(fs::path{work}, ec);
					fs::create_directories(fs::path{work} / "linked", ec);
					fs::remove(fs::path{context.artifactPath}, ec);
					return Launch(context, run, "aapt2 compile",
								  std::format("{} compile --dir {} -o {}", Quote(tools.aapt2), Quote(tree + "/res"), Quote(work + "/compiled.zip")));
				}
				case PackagePhase::Link: {
					const str minimum = Setting(profile, "minimumAPILevel", std::format("{}", tools.minAPI));
					str command = std::format("{} link {}--output-to-dir -o {} -I {} --manifest {} --min-sdk-version {} --target-sdk-version {} --version-code {}",
											  Quote(tools.aapt2), bundle ? "--proto-format " : "", Quote(work + "/linked"), Quote(tools.androidJar),
											  Quote(tree + "/AndroidManifest.xml"), minimum, tools.targetAPI, VersionCode(context));
					if (!context.version.empty()) {
						command += " --version-name " + Quote(context.version);
					}
					command += " " + Quote(work + "/compiled.zip");
					return Launch(context, run, bundle ? "aapt2 link (bundle)" : "aapt2 link", command);
				}
				case PackagePhase::LinkPack: {
					if (!split) {
						Goto(run, PackagePhase::Zip);
						continue;
					}
					const str manifest = work + "/content/AndroidManifest.xml";
					const str packageName = AndroidTarget::ResolvePackageName(context.projectRoot, profile);
					if (!WriteText(context, manifest, AndroidManifest::RenderAssetPack(packageName, AndroidBundle::ContentModule))) {
						run = Run{};
						return BuildStepStatus::Failed;
					}
					fs::create_directories(fs::path{work} / "content-linked", ec);
					return Launch(context, run, "aapt2 link (content pack)",
								  std::format("{} link --proto-format --output-to-dir -o {} -I {} --manifest {}", Quote(tools.aapt2), Quote(work + "/content-linked"),
											  Quote(tools.androidJar), Quote(manifest)));
				}
				case PackagePhase::Zip: {
					Vector<StagedFile> entries{GetMemoryResource(MemTag::Editor)};
					if (bundle) {
						CollectModuleEntries(work + "/linked", tree, !split, entries);
					} else {
						CollectPackageEntries(work + "/linked", tree, entries);
					}
					Vector<ZipSizedEntry> sized{GetMemoryResource(MemTag::Editor)};
					for (const StagedFile& entry : entries) {
						sized.push_back(ZipSizedEntry{entry.entry, FileSize(entry.source), entry.alignment});
					}
					str error;
					if (!CheckPackageSize(ZipWriter::MeasureArchive(sized), error)) {
						return Fail(context, run, "packageFormat", error);
					}
					const str output = bundle ? work + "/base.zip" : unsignedPackage;
					ZipWriter writer;
					for (const StagedFile& entry : entries) {
						writer.AddFile(entry.entry, entry.source, entry.alignment);
					}
					if (!writer.Finish(output, error)) {
						return Fail(context, run, "", error);
					}
					if (bundle && !WriteText(context, work + "/BundleConfig.json", AndroidBundle::RenderConfig())) {
						run = Run{};
						return BuildStepStatus::Failed;
					}
					context.Log(std::format("zipped {} file(s) into {} ({} B)", writer.GetEntryCount(), output, FileSize(output)));
					if (split) {
						Vector<StagedFile> pack{GetMemoryResource(MemTag::Editor)};
						CollectPackEntries(work + "/content-linked", tree, pack);
						ZipWriter packWriter;
						for (const StagedFile& entry : pack) {
							packWriter.AddFile(entry.entry, entry.source, entry.alignment);
						}
						if (!packWriter.Finish(work + "/content.zip", error)) {
							return Fail(context, run, "splitContent", error);
						}
						context.Log(std::format("zipped the content pack into {} ({} B)", work + "/content.zip", FileSize(work + "/content.zip")));
					}
					Goto(run, PackagePhase::Bundle);
					continue;
				}
				case PackagePhase::Bundle: {
					if (!bundle) {
						Goto(run, PackagePhase::Keystore);
						continue;
					}
					Vector<AndroidBundle::SymbolFile> files{GetMemoryResource(MemTag::Editor)};
					if (symbols) {
						AndroidBundle::CollectSymbols(SymbolsFolder(context), Architecture(context), files);
					}
					const str modules[] = {work + "/base.zip", work + "/content.zip"};
					return Launch(context, run, "bundletool build-bundle",
								  AndroidBundle::MakeBuildBundleCommand(tools, std::span<const str>(modules, split ? 2 : 1), work + "/BundleConfig.json", files,
																		unsignedPackage));
				}
				case PackagePhase::Keystore: {
					AndroidSigning::Key key;
					str error;
					if (!AndroidSigning::ResolveKey(context.projectRoot, profile, key, error)) {
						return Fail(context, run, "keystore", error);
					}
					if (bundle && key.debug && context.configuration == "Release") {
						return Fail(context, run, "keystore", "a Release bundle can't use the debug key. Set keystore + keyAlias.");
					}
					const AndroidSigning::Command command = key.debug ? AndroidSigning::MakeDebugKeystoreCommand(tools, key) : AndroidSigning::Command{};
					if (command.commandLine.empty()) {
						Goto(run, PackagePhase::Sign);
						continue;
					}
					fs::create_directories(fs::path{key.keystore}.parent_path(), ec);
					context.Log("making this machine's debug key at " + key.keystore);
					return Launch(context, run, "keytool", command.commandLine, command.variables);
				}
				case PackagePhase::Sign: {
					AndroidSigning::Key key;
					str error;
					if (!AndroidSigning::ResolveKey(context.projectRoot, profile, key, error)) {
						return Fail(context, run, "keystore", error);
					}
					run.rememberedKeystore =
						AndroidSigning::GetPasswordSource(context.projectRoot, profile) == AndroidSigning::PasswordSource::Remembered ? key.keystore : str();
					fs::create_directories(fs::path{context.artifactPath}.parent_path(), ec);
					const AndroidSigning::Command command = bundle ? AndroidSigning::MakeBundleSignCommand(tools, key, unsignedPackage, context.artifactPath)
																   : AndroidSigning::MakeSignCommand(tools, key, unsignedPackage, context.artifactPath);
					const str tool = bundle ? "jarsigner" : "apksigner sign";
					return Launch(context, run, key.debug ? tool + " (debug key)" : tool, command.commandLine, command.variables);
				}
				case PackagePhase::Symbols: {
					if (symbols) {
						Vector<AndroidBundle::SymbolFile> files{GetMemoryResource(MemTag::Editor)};
						AndroidBundle::CollectSymbols(SymbolsFolder(context), Architecture(context), files);
						str error;
						if (!AndroidBundle::WriteSymbolsZip(files, SymbolsZipPath(context), error)) {
							return Fail(context, run, "copyDebugSymbols", std::format("couldn't write the symbols zip ({})", error));
						}
						context.Log(std::format("symbols of {} librar{} in {}", files.size(), files.size() == 1 ? "y" : "ies", SymbolsZipPath(context)));
					}
					Goto(run, PackagePhase::Done);
					continue;
				}
				default:
					context.Log(std::format("signed {} ({} B) in {:.1f} s", context.artifactPath, FileSize(context.artifactPath), SecondsSince(run.startTicks)));
					run = Run{};
					return BuildStepStatus::Succeeded;
				}
			}
		}

		BuildStepStatus VerifyStep(BuildContext& context) {
			Run& run = GetRuns().verify;
			if (!Begin(context, run)) {
				return BuildStepStatus::Failed;
			}
			if (Exports(*context.profile)) {
				context.Log("exported, not built: nothing to verify");
				run = Run{};
				return BuildStepStatus::Succeeded;
			}
			const BuildStepStatus polled = Poll(context, run);
			if (polled != BuildStepStatus::Succeeded) {
				return polled;
			}
			const AndroidTools tools = AndroidTools::Locate();
			const str& package = context.artifactPath;
			const bool bundle = IsBundle(*context.profile);
			if (run.phase == 0) {
				if (bundle) {
					return Launch(context, run, "bundletool validate", AndroidBundle::MakeValidateCommand(tools, package));
				}
				return Launch(context, run, "zipalign -c", std::format("{} -c -P 16 4 {}", Quote(tools.zipalign), Quote(package)));
			}
			if (run.phase == 1 && !bundle) {
				return Launch(context, run, "apksigner verify", std::format("{} -jar {} verify {}", Quote(tools.java), Quote(tools.apksigner), Quote(package)));
			}
			const bool split = SplitsContent(*context.profile);
			Vector<str> problems{GetMemoryResource(MemTag::Editor)};
			if (bundle) {
				VerifyBundle(package, Architecture(context), split, problems);
			} else {
				VerifyPackage(package, Architecture(context), problems);
			}
			for (const str& problem : problems) {
				context.AddIssue(BuildIssueSeverity::Error, "", problem);
			}
			if (!problems.empty()) {
				run = Run{};
				return BuildStepStatus::Failed;
			}
			if (bundle) {
				u64 base = 0;
				str error;
				if (AndroidBundle::MeasureModule(package, AndroidBundle::BaseModule, base, error)) {
					if (const str over = DescribeOverLimit("the base module", base, tools.baseModuleMegabytes); !over.empty()) {
						context.AddIssue(BuildIssueSeverity::Warning, "splitContent", split ? over : over + " Turn on Split Content.");
					}
				}
				u64 pack = 0;
				if (split && AndroidBundle::MeasureModule(package, AndroidBundle::ContentModule, pack, error)) {
					if (const str over = DescribeOverLimit("the content pack", pack, tools.assetPackMegabytes); !over.empty()) {
						context.AddIssue(BuildIssueSeverity::Warning, "splitContent", over);
					}
				}
			} else if (context.configuration == "Release") {
				if (const str over = DescribeOverLimit("this APK", FileSize(package), tools.apkMegabytes); !over.empty()) {
					context.AddIssue(BuildIssueSeverity::Warning, "packageFormat", over + " Set packageFormat to AAB (Google Play's bundle limit is higher).");
				}
			}
			const str packageName = AndroidTarget::ResolvePackageName(context.projectRoot, *context.profile);
			BuildProfileOps::RecordVersionCode(context.projectRoot, packageName, VersionCode(context));
			context.Log(std::format("{} verified (version code {} of {})", package, VersionCode(context), packageName));
			run = Run{};
			return BuildStepStatus::Succeeded;
		}

	} // anonymous namespace

	void CollectDexFiles(const str& dexFolder, std::span<const str> packageBinaryNames, Vector<StagedFile>& out) {
		out.clear();
		std::error_code ec;
		const str engine = dexFolder + "/classes.dex";
		if (!fs::is_regular_file(fs::path{engine}, ec)) {
			return;
		}
		out.push_back(StagedFile{engine, "dex/classes.dex"});
		u32 next = 2;
		for (const str& name : packageBinaryNames) {
			const str candidate = dexFolder + "/" + name + ".dex";
			if (!name.empty() && fs::is_regular_file(fs::path{candidate}, ec)) {
				out.push_back(StagedFile{candidate, std::format("dex/classes{}.dex", next++)});
			}
		}
	}

	void CollectPackageEntries(const str& linkedFolder, const str& stagedTree, Vector<StagedFile>& out) {
		out.clear();
		Vector<str> linked{GetMemoryResource(MemTag::Editor)};
		ListFiles(linkedFolder, "", linked);
		auto manifest = std::find(linked.begin(), linked.end(), "AndroidManifest.xml");
		if (manifest != linked.end()) {
			out.push_back(StagedFile{linkedFolder + "/AndroidManifest.xml", "AndroidManifest.xml"});
			linked.erase(manifest);
		}

		Vector<str> dex{GetMemoryResource(MemTag::Editor)};
		ListFiles(stagedTree, "dex", dex);
		std::erase_if(dex, [](const str& path) { return !IsDexName(fs::path(path).filename().generic_string()); });
		std::sort(dex.begin(), dex.end(), [](const str& a, const str& b) {
			return DexNumber(fs::path(a).filename().generic_string()) < DexNumber(fs::path(b).filename().generic_string());
		});
		for (const str& path : dex) {
			out.push_back(StagedFile{stagedTree + "/" + path, fs::path(path).filename().generic_string()});
		}

		for (const str& path : linked) {
			out.push_back(StagedFile{linkedFolder + "/" + path, path});
		}
		for (std::string_view folder : {"lib", "assets"}) {
			Vector<str> files{GetMemoryResource(MemTag::Editor)};
			ListFiles(stagedTree, folder, files);
			for (const str& path : files) {
				out.push_back(StagedFile{stagedTree + "/" + path, path, path.ends_with(".so") ? LIBRARY_ALIGNMENT : ENTRY_ALIGNMENT});
			}
		}
	}

	void CollectModuleEntries(const str& linkedFolder, const str& stagedTree, bool withContent, Vector<StagedFile>& out) {
		out.clear();
		Vector<str> linked{GetMemoryResource(MemTag::Editor)};
		ListFiles(linkedFolder, "", linked);
		auto manifest = std::find(linked.begin(), linked.end(), "AndroidManifest.xml");
		if (manifest != linked.end()) {
			out.push_back(StagedFile{linkedFolder + "/AndroidManifest.xml", "manifest/AndroidManifest.xml"});
			linked.erase(manifest);
		}
		for (const str& path : linked) {
			out.push_back(StagedFile{linkedFolder + "/" + path, path});
		}

		Vector<str> dex{GetMemoryResource(MemTag::Editor)};
		ListFiles(stagedTree, "dex", dex);
		std::erase_if(dex, [](const str& path) { return !IsDexName(fs::path(path).filename().generic_string()); });
		std::sort(dex.begin(), dex.end(), [](const str& a, const str& b) {
			return DexNumber(fs::path(a).filename().generic_string()) < DexNumber(fs::path(b).filename().generic_string());
		});
		for (const str& path : dex) {
			out.push_back(StagedFile{stagedTree + "/" + path, "dex/" + fs::path(path).filename().generic_string()});
		}
		for (std::string_view folder : {"lib", "assets"}) {
			Vector<str> files{GetMemoryResource(MemTag::Editor)};
			ListFiles(stagedTree, folder, files);
			for (const str& path : files) {
				if (withContent || path != PackageEntry) {
					out.push_back(StagedFile{stagedTree + "/" + path, path});
				}
			}
		}
	}

	void CollectPackEntries(const str& linkedFolder, const str& stagedTree, Vector<StagedFile>& out) {
		out.clear();
		out.push_back(StagedFile{linkedFolder + "/AndroidManifest.xml", "manifest/AndroidManifest.xml"});
		out.push_back(StagedFile{stagedTree + "/" + str(PackageEntry), str(PackageEntry)});
	}

	bool CheckPackageSize(u64 bytes, str& error) {
		if (bytes <= ZipWriter::SIZE_LIMIT) {
			return true;
		}
		error = "this APK would be over 4 GB (Android can't install one). Set packageFormat to AAB + turn on Split Content.";
		return false;
	}

	void VerifyPackage(const str& packagePath, std::string_view abi, Vector<str>& problems) {
		Vector<ZipEntryInfo> entries{GetMemoryResource(MemTag::Editor)};
		str error;
		if (!ReadZipDirectory(packagePath, entries, error)) {
			problems.push_back(error);
			return;
		}
		auto find = [&entries](std::string_view name) -> const ZipEntryInfo* {
			for (const ZipEntryInfo& entry : entries) {
				if (entry.name == name) {
					return &entry;
				}
			}
			return nullptr;
		};
		const str library = std::format("lib/{}/{}", abi, PlayerLibrary);
		for (std::string_view required : {std::string_view("AndroidManifest.xml"), std::string_view("classes.dex"), std::string_view("resources.arsc"),
										  std::string_view(library), PackageEntry}) {
			if (!find(required)) {
				problems.push_back(std::format("'{}' has no '{}'.", packagePath, required));
			}
		}

		std::ifstream stream(fs::path{packagePath}, std::ios::binary);
		Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
		for (const ZipEntryInfo& entry : entries) {
			const bool isLibrary = entry.name.starts_with("lib/") && entry.name.ends_with(".so");
			if (!isLibrary && entry.name != PackageEntry) {
				continue;
			}
			if (entry.method != 0) {
				problems.push_back(std::format("'{}' is compressed inside the package (must be stored).", entry.name));
				continue;
			}
			if (!isLibrary) {
				continue;
			}
			bytes.resize(static_cast<size_t>(entry.size));
			stream.seekg(static_cast<std::streamoff>(entry.dataOffset));
			stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			if (!stream) {
				problems.push_back(std::format("couldn't read '{}' from '{}'", entry.name, packagePath));
				stream.clear();
				continue;
			}
			AndroidLibraryReader::Library read;
			if (!AndroidLibraryReader::Read(bytes, read, error)) {
				problems.push_back(std::format("'{}' isn't a library Android can load ({}).", entry.name, error));
				continue;
			}
			AndroidLibraryReader::Check(entry.name, read, problems);
		}
	}

	void VerifyBundle(const str& bundlePath, std::string_view abi, bool splitContent, Vector<str>& problems) {
		ZipReader reader;
		str error;
		if (!reader.Open(bundlePath, error)) {
			problems.push_back(error);
			return;
		}
		const Vector<ZipEntryInfo>& entries = reader.GetEntries();
		auto has = [&entries](std::string_view name) {
			return std::any_of(entries.begin(), entries.end(), [name](const ZipEntryInfo& entry) { return entry.name == name; });
		};
		const str library = std::format("base/lib/{}/{}", abi, PlayerLibrary);
		const str base = "base/" + str(PackageEntry);
		const str pack = std::format("{}/{}", AndroidBundle::ContentModule, PackageEntry);
		const str packManifest = std::format("{}/manifest/AndroidManifest.xml", AndroidBundle::ContentModule);
		for (std::string_view required : {std::string_view("BundleConfig.pb"), std::string_view("base/manifest/AndroidManifest.xml"),
										  std::string_view("base/dex/classes.dex"), std::string_view("base/resources.pb"), std::string_view(library)}) {
			if (!has(required)) {
				problems.push_back(std::format("'{}' has no '{}'.", bundlePath, required));
			}
		}
		const str splitRequired[] = {packManifest, pack};
		const str plainRequired[] = {base};
		for (const str& required : splitContent ? std::span<const str>(splitRequired) : std::span<const str>(plainRequired)) {
			if (!has(required)) {
				problems.push_back(std::format("'{}' has no '{}'.", bundlePath, required));
			}
		}
		if (splitContent && has(base)) {
			problems.push_back(std::format("'{}' has the cooked package in its base module (Split Content is on).", bundlePath));
		}
		if (!std::any_of(entries.begin(), entries.end(), [](const ZipEntryInfo& entry) { return IsSignature(entry.name); })) {
			problems.push_back(std::format("'{}' has no JAR signature in META-INF.", bundlePath));
		}
		Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
		for (const ZipEntryInfo& entry : entries) {
			if (!entry.name.starts_with("base/lib/") || !entry.name.ends_with(".so")) {
				continue;
			}
			if (!reader.Read(entry, bytes, error)) {
				problems.push_back(std::format("couldn't read '{}' from '{}' ({})", entry.name, bundlePath, error));
				continue;
			}
			AndroidLibraryReader::Library read;
			if (!AndroidLibraryReader::Read(bytes, read, error)) {
				problems.push_back(std::format("'{}' isn't a library Android can load ({}).", entry.name, error));
				continue;
			}
			AndroidLibraryReader::Check(entry.name, read, problems);
		}
	}

	str DescribeOverLimit(std::string_view what, u64 bytes, u32 limitMegabytes) {
		if (limitMegabytes == 0 || bytes <= static_cast<u64>(limitMegabytes) * BYTES_PER_MB) {
			return {};
		}
		return std::format("{} is about {} MB (Google Play's limit is {} MB).", what, (bytes + BYTES_PER_MB / 2) / BYTES_PER_MB, limitMegabytes);
	}

	void Register() {
		BuildStepRegistry::Register("android-validate", BuildPhase::Validate, &ValidateStep, nullptr, AndroidTarget::Id);
		BuildStepRegistry::Register("android-manifest", BuildPhase::PreBuild, &ManifestStep, nullptr, AndroidTarget::Id);
		BuildStepRegistry::Register("android-stage", BuildPhase::Stage, &StageStep, nullptr, AndroidTarget::Id);
		BuildStepRegistry::Register("android-scripts", BuildPhase::Package, &ScriptsStep, nullptr, AndroidTarget::Id);
		BuildStepRegistry::Register("android-package", BuildPhase::Package, &PackageStep, nullptr, AndroidTarget::Id);
		BuildStepRegistry::Register("android-verify", BuildPhase::Package, &VerifyStep, nullptr, AndroidTarget::Id);
	}

} // namespace Shalltear::AndroidSteps
