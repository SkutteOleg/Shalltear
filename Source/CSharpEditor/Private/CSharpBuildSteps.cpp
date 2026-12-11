#include "CSharpBuildSteps.h"

#include "CSharpAssemblies.h"
#include "CSharpAuthoring.h"
#include "CSharpDiagnostics.h"
#include "CSharpProjectFiles.h"
#include "CSharpReload.h"
#include "CSharpSettings.h"
#include "CSharpSetup.h"
#include "DotNetToolchain.h"
#include "ManagedCodeGate.h"
#include "NativeAOTHost.h"
#include "PackageBindings.h"
#include "ScriptLog.h"
#include "WebAOTPackAcquire.h"

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/StringUtil.h"
#include "Shalltear/Core/Time.h"

#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/BuildTarget.h"
#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/CppToolchain.h"
#include "Shalltear/Editor/EditorTasks.h"
#include "Shalltear/Editor/PackageOps.h"
#include "Shalltear/Editor/ScriptProjectOps.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>

namespace Shalltear::CSharpEditor::CSharpBuildSteps {

	namespace {

		namespace fs = std::filesystem;

		constexpr std::string_view ShellProject = "GameScripts.csproj";
		constexpr std::string_view ScriptsFolder = "scripts";
		constexpr std::string_view PublishFolder = "publish";
		constexpr std::string_view SymbolsFolder = "symbols";
		constexpr std::string_view RenameFolder = "obj/rename";
		constexpr std::string_view NameMap = "GameScripts.map";
		constexpr std::string_view NoticesFolder = "notices";
		constexpr std::string_view RuntimeNotices = "THIRD-PARTY-NOTICES-DotNet.txt";
		constexpr std::string_view ManagedFolder = "Managed";
		constexpr std::string_view CommonArguments =
			" -nologo -v:q -tl:off -clp:NoSummary -nodeReuse:false -p:UseSharedCompilation=false -p:GenerateFullPaths=true";
		constexpr size_t UNPARSED_LINE_CAP = 30;
		constexpr u64 GATE_BYTES_PER_PUMP = u64{32} << 20;

		enum class Stage : u8 {
			Idle = 0,
			Scripts,
			Shell
		};

		enum class Loading : u8 {
			Idle = 0,
			HeaderBindConfigure,
			HeaderBindBuild,
			Setup,
			Compile,
			WebPacks,
			StaticCompile
		};

		struct State {
			ChildProcess child;
			ManagedCodeGate::Scanner gate;
			std::unique_ptr<WebAOTPackAcquire> webPacks;
			u64 webPacksTask = 0;
			u32 webPacksLoggedIndex = std::numeric_limits<u32>::max();
			WebPackStep webPacksLoggedStep = WebPackStep::Idle;
			Stage stage = Stage::Idle;
			Loading loading = Loading::Idle;
			bool gating = false;
			const void* owner = nullptr;
			str sdkRoot;
			str root;
			str cmakeExecutable;
			str userBindingsBefore;
			u32 errorCount = 0;
			u32 warningCount = 0;
			u64 startTicks = 0;
			Vector<str> lines{GetMemoryResource(MemTag::Editor)};
			Vector<str> unparsed{GetMemoryResource(MemTag::Editor)};
			Vector<CSharpDiagnostics::Diagnostic> diagnostics{GetMemoryResource(MemTag::Editor)};
			HashSet<str> seen{GetMemoryResource(MemTag::Editor)};
		};

		State* _state = nullptr;

		State& GetState() {
			if (!_state) {
				_state = New<State>(MemTag::Editor);
			}
			return *_state;
		}

		bool IsAndroid(const BuildContext& context) {
			return context.target->GetId() == "Android";
		}

		std::string_view RuntimeIdentifierOf(const BuildContext& context) {
			const std::string_view targetId = context.target->GetId();
			if (IsAndroid(context)) {
				const ResolvedSetting* architecture = context.profile ? context.profile->Find("architecture") : nullptr;
				return architecture && architecture->value == "x86_64" ? "linux-bionic-x64" : "linux-bionic-arm64";
			}
			if (targetId == "Windows" || targetId == "WindowsServer") {
				return "win-x64";
			}
			if (targetId == "Linux" || targetId == "LinuxServer") {
				return "linux-x64";
			}
			if (targetId == "MacOS" || targetId == "MacOSServer") {
				return "osx-arm64";
			}
			if (targetId == "iOS") {
				const ResolvedSetting* sdk = context.profile ? context.profile->Find("targetSDK") : nullptr;
				return sdk && sdk->value == "Simulator" ? "iossimulator-arm64" : "ios-arm64";
			}
			return targetId == "Web" ? std::string_view("browser-wasm") : std::string_view();
		}

		bool IsLinux(const BuildContext& context) {
			return RuntimeIdentifierOf(context).starts_with("linux") && !IsAndroid(context);
		}

		bool IsMacOS(const BuildContext& context) {
			return RuntimeIdentifierOf(context).starts_with("osx");
		}

		bool IsAppleMobile(const BuildContext& context) {
			return context.target && context.target->GetId() == "iOS";
		}

		str GetPlayerRoot(const BuildContext& context) {
			// stay one level below Library/CSharp/Player/ so GameScripts.csproj relative imports resolve
			str root = context.projectRoot + "/Library/CSharp/Player/" + context.profile->name;
			if (IsAppleMobile(context)) {
				root += "-";
				root += RuntimeIdentifierOf(context);
			}
			return root;
		}

		bool IsWeb(std::string_view targetId) {
			return targetId == "Web";
		}

		bool IsHostTarget(const BuildContext& context) {
			if (!context.target) {
				return false;
			}
			const std::string_view targetId = context.target->GetId();
			const str& hostRid = DotNetToolchain::GetPin().hostRid;
			if (hostRid.starts_with("win")) {
				return targetId == "Windows" || targetId == "WindowsServer";
			}
			if (hostRid.starts_with("osx")) {
				return targetId == "MacOS" || targetId == "MacOSServer";
			}
			return targetId == "Linux" || targetId == "LinuxServer";
		}

		// must match GetPlayerLibraryName in HostLibrary.h
		str LibraryNameOf(const BuildContext& context) {
			if (IsAndroid(context)) {
				return "libGameScripts.so";
			}
			if (IsMacOS(context)) {
				return "GameScripts.dylib";
			}
			return IsLinux(context) ? "GameScripts.so" : "GameScripts.dll";
		}

		str PublishedNameOf(const BuildContext& context) {
			const std::string_view rid = RuntimeIdentifierOf(context);
			if (rid.starts_with("osx")) {
				return "GameScripts.dylib";
			}
			return rid.starts_with("linux") ? "GameScripts.so" : "GameScripts.dll";
		}

		// NDK handed to player build by the Android target
		str FindAndroidSysRoot(const BuildContext& context) {
			constexpr std::string_view Definition = "SHALLTEAR_ANDROID_NDK=";
			for (const str& definition : context.configureDefinitions) {
				if (definition.starts_with(Definition)) {
					const str& hostRid = DotNetToolchain::GetPin().hostRid;
					const std::string_view host = hostRid.starts_with("win") ? "windows-x86_64"
																			 : (hostRid.starts_with("osx") ? "darwin-x86_64" : "linux-x86_64");
					return std::format("{}/toolchains/llvm/prebuilt/{}/sysroot", definition.substr(Definition.size()), host);
				}
			}
			return {};
		}

		str ResolvedString(const BuildContext& context, std::string_view key) {
			const ResolvedSetting* setting = context.profile ? context.profile->Find(key) : nullptr;
			return setting ? setting->value : str{};
		}

		bool ResolvedBool(const BuildContext& context, std::string_view key, bool fallback = false) {
			const ResolvedSetting* setting = context.profile ? context.profile->Find(key) : nullptr;
			if (!setting || setting->value.empty()) {
				return fallback;
			}
			const str lowered = StringUtil::ToLower(setting->value);
			return lowered == "true" || lowered == "1" || lowered == "yes" || lowered == "on";
		}

		bool IsSingleFileBuild(const BuildContext& context) {
			return ResolvedBool(context, "singleFile");
		}

		bool IsStaticCSharpLink(const BuildContext& context) {
			return IsSingleFileBuild(context) || (context.target && (IsWeb(context.target->GetId()) || IsAppleMobile(context)));
		}

		bool FindWebNativeAOTPacks(const BuildContext& context, const str& sdkRoot, str& outPackagesRoot) {
			outPackagesRoot.clear();

			const DotNetToolchain::Pin& pin = DotNetToolchain::GetPin();
			Vector<DotNetToolchain::WebPack> packs{GetMemoryResource(MemTag::Editor)};
			if (!DotNetToolchain::ResolveWebNativeAOTPacks(pin, packs)) {
				return false;
			}

			Vector<fs::path> nugetRoots{GetMemoryResource(MemTag::Editor)};
			auto addRoot = [&](const fs::path& dir) {
				std::error_code ec;
				if (!dir.empty() && fs::is_directory(dir, ec)) {
					nugetRoots.push_back(dir);
				}
			};

			if (!sdkRoot.empty()) {
				const CSharpProjectFiles::Options files = CSharpProjectFiles::GetDefaultOptions(context.projectRoot, sdkRoot);
				addRoot(fs::path(files.packagesRoot));
				addRoot(fs::path(sdkRoot).parent_path() / "NuGet");
				addRoot(fs::path(sdkRoot).parent_path().parent_path() / "nuget");
			}
			if (const str cachePackages = DotNetToolchain::GetPackagesRoot(DotNetToolchain::GetCacheRoot(), DotNetToolchain::GetPin()); !cachePackages.empty()) {
				addRoot(fs::path(cachePackages));
			}
			if (!context.sdkRoot.empty()) {
				fs::path cur(context.sdkRoot);
				for (i32 depth = 0; depth < 4 && !cur.empty(); ++depth) {
					addRoot(cur / "Toolchain" / "NuGet");
					addRoot(cur / "External" / "Prebuilt" / "nuget");
					if (cur == cur.parent_path()) {
						break;
					}
					cur = cur.parent_path();
				}
			}
			if (const str editorDir = ScriptProjectOps::GetEditorBinaryDirectory(); !editorDir.empty()) {
				fs::path cur(editorDir);
				for (i32 depth = 0; depth < 4 && !cur.empty(); ++depth) {
					addRoot(cur / "Toolchain" / "NuGet");
					addRoot(cur / "External" / "Prebuilt" / "nuget");
					if (cur == cur.parent_path()) {
						break;
					}
					cur = cur.parent_path();
				}
			}

			std::error_code ec;
			for (const fs::path& root : nugetRoots) {
				bool allPresent = true;
				for (const DotNetToolchain::WebPack& pack : packs) {
					ec.clear();
					if (!fs::is_regular_file(root / pack.packageId / pack.version / pack.probeFile, ec)) {
						allPresent = false;
						break;
					}
				}
				if (allPresent) {
					outPackagesRoot = root.generic_string();
					return true;
				}
			}
			return false;
		}

		str FindCompilerDirectory(const BuildContext& context, str* outToolchainFile = nullptr) {
			CppToolchain::DiscoveryOptions options;
			options.sdkRoot = context.sdkRoot;
			options.probeVersions = false;
			const CppToolchain::ToolchainInfo toolchain = CppToolchain::Discover(options);
			if (outToolchainFile) {
				*outToolchainFile = toolchain.sdkToolchainFile;
			}
			return fs::path(toolchain.compiler.path).parent_path().generic_string();
		}

		// must match CMake/Toolchains/Linux-x64.cmake
		str FindLinuxSysRoot(const BuildContext& context) {
			if (const char* pack = std::getenv("SHALLTEAR_LINUX_PACK"); pack && *pack) {
				return str(pack) + "/sysroot";
			}
			str toolchainFile;
			FindCompilerDirectory(context, &toolchainFile);
			if (toolchainFile.empty()) {
				return {};
			}
			return (fs::path(toolchainFile).parent_path() / "../../External/Prebuilt/linux-x64/sysroot").lexically_normal().generic_string();
		}

		bool WriteIfDifferent(const fs::path& file, const str& contents) {
			std::error_code ec;
			if (fs::is_regular_file(file, ec) && FileSystem::ReadTextFile(Path(file.generic_string()), MemTag::Editor) == contents) {
				return true;
			}
			fs::create_directories(file.parent_path(), ec);
			return FileSystem::WriteTextFile(Path(file.generic_string()), contents);
		}

		bool RenderShell(const State& state, const Vector<str>& assemblies) {
			Vector<ScriptProjectOps::TemplateToken> tokens{GetMemoryResource(MemTag::Editor)};
			str references;
			str aliases;
			str calls;
			for (size_t index = 0; index < assemblies.size(); ++index) {
				references += std::format("\t\t<Reference Include=\"{0}\" HintPath=\"{1}/bin/{0}.dll\" Aliases=\"Scripts{2}\" />\n"
										  "\t\t<ShalltearRenameAssembly Include=\"{0}\" />\n",
										  assemblies[index], ScriptsFolder, index);
				aliases += std::format("extern alias Scripts{};\n", index);
				calls += std::format("\t\tScripts{}::Shalltear.Generated.TypeTable.Register();\n", index);
			}
			tokens.push_back({"SCRIPT_REFERENCES", references});
			tokens.push_back({"SCRIPT_ALIASES", aliases});
			tokens.push_back({"SCRIPT_CALLS", calls});
			str project;
			str exports;
			str tables;
			if (!ScriptProjectOps::RenderTemplate("CSharpPlayer.csproj", tokens, project) ||
				!ScriptProjectOps::RenderTemplate("CSharpPlayerExports.cs", tokens, exports) ||
				!ScriptProjectOps::RenderTemplate("CSharpPlayerTypeTables.cs", tokens, tables)) {
				return false;
			}
			const fs::path root(state.root);
			return WriteIfDifferent(root / ShellProject, project) && WriteIfDifferent(root / "Exports.g.cs", exports) &&
				   WriteIfDifferent(root / "TypeTables.g.cs", tables);
		}

		bool Start(State& state, const BuildContext& context, const str& arguments) {
			const ChildVariable variables[] = {
				{"DOTNET_ROOT", state.sdkRoot},
				{"DOTNET_CLI_UI_LANGUAGE", "en-us"},
				{"DOTNET_CLI_TELEMETRY_OPTOUT", "1"},
				{"DOTNET_NOLOGO", "1"},
				{"DOTNET_MULTILEVEL_LOOKUP", "0"},
				{"DOTNET_CLI_USE_MSBUILD_SERVER", "0"},
			};
			state.unparsed.clear();
			const str command = QuoteCommandArgument(DotNetToolchain::GetMuxerPath(state.sdkRoot)) + " " + arguments + str(CommonArguments);
			context.Log(command);
			return state.child.Start(command, context.projectRoot, variables);
		}

		void Consume(State& state) {
			state.lines.clear();
			state.child.DrainLines(state.lines);
			for (const str& line : state.lines) {
				CSharpDiagnostics::Diagnostic diagnostic;
				if (!CSharpDiagnostics::ParseLine(line, diagnostic)) {
					if (!line.empty()) {
						if (state.unparsed.size() == UNPARSED_LINE_CAP) {
							state.unparsed.erase(state.unparsed.begin());
						}
						state.unparsed.push_back(line);
					}
					continue;
				}
				if (!CSharpDiagnostics::AddUnique(state.diagnostics, state.seen, diagnostic)) {
					continue;
				}
				const bool failed = diagnostic.severity == CompilerDiagnosticSeverity::Error;
				++(failed ? state.errorCount : state.warningCount);
				LogManager::Dispatch(failed ? LogLevel::Error : LogLevel::Warn, "C#", CSharpImpl::InternLogOrigin(diagnostic.file), diagnostic.line, "", "{}",
									 CSharpDiagnostics::Describe(diagnostic));
			}
		}

		BuildStepStatus Fail(BuildContext& context, State& state, std::string_view what, i32 exitCode) {
			str said = state.errorCount > 0 ? std::format("{} failed ({} error(s) in log above)", what, state.errorCount)
											: std::format("{} failed with exit code {}", what, exitCode);
			if (state.errorCount == 0) {
				for (const str& line : state.unparsed) {
					said += "\n" + line;
				}
			}
			for (const CSharpDiagnostics::Diagnostic& diagnostic : state.diagnostics) {
				if (diagnostic.code == "IL2104" || diagnostic.code == "IL3053") {
					said += ". A NuGet package isn't safe to compile ahead of time. Replace it (or add its warning code to WarningsNotAsErrors in CSharp.props)";
					break;
				}
			}
			context.AddIssue(BuildIssueSeverity::Error, "", said);
			state.stage = Stage::Idle;
			return BuildStepStatus::Failed;
		}

		void GetPlayerPackages(Vector<PackageOps::PackageManifest>& outCatalogue, Vector<str>& outGamePackages) {
			Vector<str> diagnostics{GetMemoryResource(MemTag::Editor)};
			PackageOps::LoadBuiltInCatalogue(outCatalogue, diagnostics);
			Vector<str> stored{GetMemoryResource(MemTag::Editor)};
			PackageOps::ReadEnabledSet(stored);
			Vector<PackageOps::ResolvedPackage> resolution{GetMemoryResource(MemTag::Editor)};
			PackageOps::ResolveEnabledSet(outCatalogue, stored, resolution);
			PackageOps::SelectGamePackages(outCatalogue, resolution, outGamePackages);
		}

		str PlayerPackagesArgument() {
			Vector<PackageOps::PackageManifest> catalogue{GetMemoryResource(MemTag::Editor)};
			Vector<str> game{GetMemoryResource(MemTag::Editor)};
			GetPlayerPackages(catalogue, game);
			str list;
			for (u32 index = 0; index < CSharpImpl::PackageBindings::GetCount(); ++index) {
				const str name(CSharpImpl::PackageBindings::GetName(index));
				for (const PackageOps::PackageManifest& manifest : catalogue) {
					if (manifest.bridge && PackageOps::GetPackageBinaryName(manifest) == name + "CSharp" && std::find(game.begin(), game.end(), manifest.name) != game.end()) {
						list += (list.empty() ? "Shalltear." : "+Shalltear.") + name;
					}
				}
			}
			return " -p:ShalltearPlayerPackages=" + (list.empty() ? str("-") : list);
		}

		bool ShouldRunHeaderBindPrepass(const BuildContext& context) {
			return ScriptProjectOps::HasScriptProject(context.projectRoot) && ResolvedString(context, "buildCommand").empty();
		}

		fs::path EditorUserBindingsPath(const str& projectRoot) {
			return fs::path(projectRoot) / CSharpAssemblies::NativeFolder / "UserBindings.g.cs";
		}

		fs::path PlayerUserBindingsPath(const BuildContext& context) {
			return fs::path(context.intermediateDir) / "ShalltearGenerated" / "UserBindings.g.cs";
		}

		str ReadFileText(const fs::path& file) {
			std::error_code ec;
			if (!fs::is_regular_file(file, ec)) {
				return {};
			}
			return FileSystem::ReadTextFile(Path(file.generic_string()), MemTag::Editor);
		}

		str FindHeaderBinderPath() {
			const fs::path file = fs::path(DotNetToolchain::GetRuntimeAssemblyPath()).parent_path() / "HeaderBinder" / "Shalltear.HeaderBinder.dll";
			std::error_code ec;
			return fs::is_regular_file(file, ec) ? file.generic_string() : str{};
		}

		void AppendExtraConfigureArg(BuildContext& context, std::string_view prefix, const str& arg) {
			for (const str& existing : context.extraConfigureArgs) {
				if (existing.starts_with(prefix)) {
					return;
				}
			}
			context.extraConfigureArgs.push_back(arg);
		}

		void DrainHeaderBindOutput(State& state, const BuildContext& context) {
			state.lines.clear();
			state.child.DrainLines(state.lines);
			for (const str& line : state.lines) {
				if (line.empty()) {
					continue;
				}
				context.Log(line);
				if (state.unparsed.size() == UNPARSED_LINE_CAP) {
					state.unparsed.erase(state.unparsed.begin());
				}
				state.unparsed.push_back(line);
			}
		}

		void EndWebPacks(State& state) {
			if (state.webPacks) {
				state.webPacks->Cancel();
				state.webPacks.reset();
			}
			if (state.webPacksTask != 0) {
				EditorTasks::End(state.webPacksTask);
				state.webPacksTask = 0;
			}
			state.webPacksLoggedIndex = std::numeric_limits<u32>::max();
			state.webPacksLoggedStep = WebPackStep::Idle;
		}

		BuildStepStatus EndLoad(State& state, BuildStepStatus status) {
			EndWebPacks(state);
			state.loading = Loading::Idle;
			CSharpReload::SetBuildStarting(false);
			return status;
		}

		BuildStepStatus FailHeaderBind(BuildContext& context, State& state, std::string_view what, i32 exitCode) {
			str said = std::format("{} failed with exit code {}", what, exitCode);
			for (const str& line : state.unparsed) {
				said += "\n" + line;
			}
			context.AddIssue(BuildIssueSeverity::Error, "", said);
			return EndLoad(state, BuildStepStatus::Failed);
		}

		void BeginSetup(State& state) {
			if (CSharpSetup::GetState() == CSharpSetup::State::Idle && !CSharpAuthoring::IsActive()) {
				CSharpSetup::Options options = CSharpSetup::GetDefaultOptions();
				options.buildServers = false;
				CSharpSetup::Begin(std::move(options), state.owner);
			}
			state.loading = Loading::Setup;
		}

		BuildStepStatus StartHeaderBindConfigure(BuildContext& context, State& state) {
			if (state.sdkRoot.empty()) {
				state.sdkRoot = DotNetToolchain::FindSDKRoot();
			}
			const fs::path editorUserBindings = EditorUserBindingsPath(context.projectRoot);
			const fs::path playerUserBindings = PlayerUserBindingsPath(context);
			state.userBindingsBefore = ReadFileText(editorUserBindings);
			std::error_code ec;
			if (!fs::is_regular_file(playerUserBindings, ec) || (IsHostTarget(context) && state.userBindingsBefore.empty())) {
				// regenerate per-target UserBindings.g.cs if absent while intermediateDir persisted
				fs::remove(fs::path(context.intermediateDir) / "ShalltearGenerated" / "UserThunks.generated.cpp", ec);
			}

			CppToolchain::DiscoveryOptions options;
			options.sdkRoot = context.sdkRoot;
			options.probeVersions = false;
			const CppToolchain::ToolchainInfo toolchain = CppToolchain::Discover(options);
			state.cmakeExecutable = toolchain.cmake.path;

			str staleReason;
			const str compilerPath = context.useEditorCompiler ? toolchain.compiler.path : str();
			if (ScriptProjectOps::IsBuildCacheStale(context.projectRoot, context.intermediateDir, compilerPath,
													&staleReason, toolchain.sdkToolchainFile)) {
				context.Log(std::format("'{}' was configured for another toolchain or folder ({}). Configuring it fresh",
										context.intermediateDir, staleReason));
				ScriptProjectOps::ClearBuildCache(context.intermediateDir);
			}

			str defines;
			for (const str& define : context.defines) {
				if (!defines.empty()) {
					defines += ";";
				}
				defines += define;
			}

			Vector<PackageOps::PackageManifest> catalogue{GetMemoryResource(MemTag::Editor)};
			Vector<str> playerPackages{GetMemoryResource(MemTag::Editor)};
			GetPlayerPackages(catalogue, playerPackages);
			str packageList;
			for (const str& packageId : playerPackages) {
				if (!packageList.empty()) {
					packageList += ";";
				}
				packageList += packageId;
			}

			if (!state.sdkRoot.empty()) {
				AppendExtraConfigureArg(context, "-DSHALLTEAR_DOTNET_ROOT=", "-DSHALLTEAR_DOTNET_ROOT=" + QuoteCommandArgument(state.sdkRoot));
			}
			if (const str headerBinder = FindHeaderBinderPath(); !headerBinder.empty()) {
				AppendExtraConfigureArg(context, "-DSHALLTEAR_HEADER_BINDER_DLL=", "-DSHALLTEAR_HEADER_BINDER_DLL=" + QuoteCommandArgument(headerBinder));
			}

			str commandLine = std::format("{} -S {} -B {} -G Ninja --no-warn-unused-cli -DCMAKE_BUILD_TYPE={}", QuoteCommandArgument(toolchain.cmake.path),
										  QuoteCommandArgument(context.projectRoot), QuoteCommandArgument(context.intermediateDir), context.configuration);
			if (context.useEditorCompiler && !toolchain.compiler.path.empty()) {
				commandLine += " -DCMAKE_CXX_COMPILER=" + QuoteCommandArgument(toolchain.compiler.path);
			}
			commandLine += " -DCMAKE_MAKE_PROGRAM=" + QuoteCommandArgument(toolchain.ninja.path);
			commandLine += " -UShalltear_DIR -DShalltear_ROOT=" + QuoteCommandArgument(context.sdkRoot);
			if (!toolchain.sdkToolchainFile.empty()) {
				commandLine += " -DCMAKE_TOOLCHAIN_FILE=" + QuoteCommandArgument(toolchain.sdkToolchainFile);
			}
			commandLine += " -DSHALLTEAR_PROJECT_ROOT=" + QuoteCommandArgument(context.projectRoot);
			for (const str& definition : context.configureDefinitions) {
				commandLine += " " + QuoteCommandArgument("-D" + definition);
			}
			commandLine += " -DSHALLTEAR_EXPECT_ENGINE_IDENTITY=" + QuoteCommandArgument(CppToolchain::GetEngineIdentity());
			commandLine += " -DSHALLTEAR_PLAYER_TARGET=" + QuoteCommandArgument(str(context.target->GetId()));
			commandLine += " -DSHALLTEAR_PLAYER_ENTRY=" + QuoteCommandArgument(context.entrySource);
			commandLine += str(" -DSHALLTEAR_PLAYER_WINDOWED=") + (context.windowedSubsystem ? "ON" : "OFF");
			commandLine += " -DSHALLTEAR_PLAYER_OUTPUT_DIRECTORY=" + QuoteCommandArgument(context.stagingDir);
			commandLine += " -DSHALLTEAR_PLAYER_OUTPUT_NAME=" + QuoteCommandArgument(context.executableName);
			commandLine += " -DSHALLTEAR_PLAYER_DEFINES=" + QuoteCommandArgument(defines);
			commandLine += str(" -DSHALLTEAR_PLAYER_DEBUG_SYMBOLS=") + (ResolvedBool(context, "copyDebugSymbols") ? "ON" : "OFF");
			commandLine += str(" -DSHALLTEAR_PLAYER_SINGLE_FILE=") + (IsSingleFileBuild(context) ? "ON" : "OFF");
			commandLine += " -DSHALLTEAR_PLAYER_ICON=" + QuoteCommandArgument(context.executableIconFile);
			commandLine += " -DSHALLTEAR_ENABLED_PACKAGES=" + QuoteCommandArgument(packageList);
			commandLine += " -DSHALLTEAR_STAMP_NUMBER=" + std::format("{}", context.buildNumber);
			commandLine += " -DSHALLTEAR_STAMP_TIME_UNIX=" + std::format("{}", context.buildTimeUnix);
			commandLine += " -DSHALLTEAR_STAMP_TIME_ISO=" + QuoteCommandArgument(context.buildTimeIso);
			commandLine += " -DSHALLTEAR_STAMP_VERSION=" + QuoteCommandArgument(context.version);
			commandLine += " -DSHALLTEAR_STAMP_PROFILE=" + QuoteCommandArgument(context.profile->name);
			for (const str& extraArg : context.extraConfigureArgs) {
				if (!extraArg.empty()) {
					commandLine += " " + extraArg;
				}
			}
			// clear any cached static-link path until NativeAOT publish writes a fresh one
			commandLine += " -DSHALLTEAR_CSHARP_STATIC_LINK_CMAKE=";

			const ChildVariable variables[] = {
				{"DOTNET_ROOT", state.sdkRoot},
				{"DOTNET_CLI_TELEMETRY_OPTOUT", "1"},
				{"DOTNET_NOLOGO", "1"},
				{"DOTNET_MULTILEVEL_LOOKUP", "0"},
			};
			state.unparsed.clear();
			context.Log("header-bind configure: " + commandLine);
			if (!state.child.Start(commandLine, context.projectRoot, variables)) {
				context.AddIssue(BuildIssueSeverity::Error, "", "C# header-binding configure couldn't be started");
				return EndLoad(state, BuildStepStatus::Failed);
			}
			state.loading = Loading::HeaderBindConfigure;
			return BuildStepStatus::Running;
		}

		BuildStepStatus StartHeaderBindBuild(BuildContext& context, State& state) {
			const str commandLine = std::format("{} --build {} --target ShalltearHeaderBindings", QuoteCommandArgument(state.cmakeExecutable),
												QuoteCommandArgument(context.intermediateDir));
			const ChildVariable variables[] = {
				{"DOTNET_ROOT", state.sdkRoot},
				{"DOTNET_CLI_TELEMETRY_OPTOUT", "1"},
				{"DOTNET_NOLOGO", "1"},
				{"DOTNET_MULTILEVEL_LOOKUP", "0"},
			};
			state.unparsed.clear();
			context.Log("header-bind build: " + commandLine);
			if (!state.child.Start(commandLine, context.projectRoot, variables)) {
				context.AddIssue(BuildIssueSeverity::Error, "", "C# header-binding build couldn't be started");
				return EndLoad(state, BuildStepStatus::Failed);
			}
			state.loading = Loading::HeaderBindBuild;
			return BuildStepStatus::Running;
		}

		BuildStepStatus StartScripts(BuildContext& context, State& state) {
			state.errorCount = 0;
			state.warningCount = 0;
			state.diagnostics.clear();
			state.seen.clear();
			state.startTicks = Time::GetTicks();
			if (state.sdkRoot.empty()) {
				state.sdkRoot = DotNetToolchain::FindSDKRoot();
			}

			const CSharpProjectFiles::Options files = CSharpProjectFiles::GetDefaultOptions(context.projectRoot, state.sdkRoot);
			const str project = CSharpProjectFiles::GetProjectFile(files);
			const std::string_view targetId = context.target->GetId();
			Vector<str> assemblies{GetMemoryResource(MemTag::Editor)};
			for (const CSharpAssemblies::Definition& definition : files.assemblies.definitions) {
				if (!CSharpAssemblies::BuildsFor(definition, targetId)) {
					continue;
				}
				for (const str& reference : definition.references) {
					const CSharpAssemblies::Definition* used = CSharpAssemblies::Find(files.assemblies, reference);
					if (used && !CSharpAssemblies::BuildsFor(*used, targetId)) {
						context.AddIssue(BuildIssueSeverity::Error, "",
										 std::format("'{}' references '{}' (not built for {}). Add the target to its Platforms (or remove the reference)",
													 definition.file, reference, context.target->GetDisplayName()));
						return BuildStepStatus::Failed;
					}
				}
				assemblies.push_back(definition.name);
			}
			assemblies.push_back(fs::path(project).replace_extension().generic_string());
			state.root = GetPlayerRoot(context);
			if (!RenderShell(state, assemblies)) {
				context.AddIssue(BuildIssueSeverity::Error, "", std::format("couldn't write C# project files under '{}'. Check folder is writable", state.root));
				return BuildStepStatus::Failed;
			}

			str arguments = std::format("msbuild {} -restore -t:Build -p:Configuration={} -p:ShalltearPlayerScripts=true -p:ShalltearTargetPlatform={} {}",
										QuoteCommandArgument(project), context.configuration, targetId,
										QuoteCommandArgument(std::format("-p:ShalltearBuildRoot={}/{}/", state.root, ScriptsFolder))) +
							PlayerPackagesArgument();
			const fs::path playerUserBindings = PlayerUserBindingsPath(context);
			std::error_code ec;
			if (fs::is_regular_file(playerUserBindings, ec)) {
				arguments += " " + QuoteCommandArgument("-p:ShalltearPlayerUserBindings=" + playerUserBindings.generic_string());
			}
			if (!Start(state, context, arguments)) {
				context.AddIssue(BuildIssueSeverity::Error, "", "C# script compile couldn't be started");
				return BuildStepStatus::Failed;
			}
			state.stage = Stage::Scripts;
			return BuildStepStatus::Running;
		}

		BuildStepStatus StartShell(BuildContext& context, State& state, bool staticLink) {
			const std::string_view targetId = context.target->GetId();
			const str native = fs::path(DotNetToolchain::GetRuntimeAssemblyPath()).parent_path().generic_string() + "/native/";
			std::error_code ec;
			fs::remove_all(fs::path(state.root) / RenameFolder, ec);

			str arguments;
			if (IsWeb(targetId)) {
				str webPackagesRoot;
				if (!FindWebNativeAOTPacks(context, state.sdkRoot, webPackagesRoot)) {
					context.AddIssue(BuildIssueSeverity::Error, "",
									 "WebAssembly NativeAOT-LLVM packages were not found. Run `python Scripts/fetch_prebuilt.py --web`");
					state.stage = Stage::Idle;
					return BuildStepStatus::Failed;
				}
				const DotNetToolchain::Pin& pin = DotNetToolchain::GetPin();
				const bool optimizeSpeed = context.configuration == "Release" && ResolvedBool(context, "aotCompile", true);
				arguments = std::format(
					"msbuild {} -restore -t:ShalltearPublishWebNativeAOT -p:Configuration={} -p:RuntimeIdentifier=browser-wasm -p:ShalltearWebPlayer=true",
					QuoteCommandArgument(state.root + "/" + str(ShellProject)), context.configuration);
				arguments += " " + QuoteCommandArgument("-p:ShalltearNativeDir=" + native);
				arguments += " " + QuoteCommandArgument("-p:ShalltearWebPackagesRoot=" + webPackagesRoot);
				arguments += " " + QuoteCommandArgument("-p:ShalltearWebLlvmVersion=" + pin.wasmAOTVersion);
				arguments += " " + QuoteCommandArgument("-p:ShalltearWebHostRid=" + pin.hostRid);
				arguments += optimizeSpeed ? " -p:ShalltearWebAotOpt=-O3" : " -p:ShalltearWebAotOpt=-O1";
				arguments += PlayerPackagesArgument();
				if (context.configuration == "Release" && CSharpSettings::GetProject().renameScriptNames) {
					arguments += " -p:ShalltearRenameScripts=true";
				}
			} else {
				arguments = std::format("msbuild {} -restore -t:Publish -p:Configuration={} -p:RuntimeIdentifier={}",
										QuoteCommandArgument(state.root + "/" + str(ShellProject)), context.configuration,
										RuntimeIdentifierOf(context));
				arguments += " " + QuoteCommandArgument("-p:ShalltearNativeDir=" + native) + PlayerPackagesArgument();
				if (staticLink) {
					arguments += " -p:ShalltearSingleFilePlayer=true";
				}
				if (context.configuration == "Release" && CSharpSettings::GetProject().renameScriptNames) {
					arguments += " -p:ShalltearRenameScripts=true";
				}
				if (IsLinux(context) || IsAndroid(context)) {
					arguments += " " + QuoteCommandArgument(IsAndroid(context) ? "-p:ShalltearAndroidSysRoot=" + FindAndroidSysRoot(context)
																			   : "-p:ShalltearLinuxSysRoot=" + FindLinuxSysRoot(context));
					// ILCompiler finds clang/lld/llvm-objcopy on the search path
					ChildEnvironment::PrependSearchPath(FindCompilerDirectory(context), &state.stage);
				} else if (IsMacOS(context) || IsAppleMobile(context)) {
					// native Apple Clang / Xcode toolchain drives linking directly
				} else if (CSharpSettings::GetProject().windowsLinker == WindowsLinker::VisualStudio) {
					arguments += " -p:ShalltearWindowsLinker=VisualStudio";
				} else {
					arguments += " " + QuoteCommandArgument("-p:ShalltearLinkerDir=" + FindCompilerDirectory(context) + "/");
				}
			}
			const bool started = Start(state, context, arguments);
			ChildEnvironment::UnregisterOwnedBy(&state.stage);
			if (!started) {
				context.AddIssue(BuildIssueSeverity::Error, "", "C# native compile couldn't be started");
				state.stage = Stage::Idle;
				return BuildStepStatus::Failed;
			}
			state.stage = Stage::Shell;
			return BuildStepStatus::Running;
		}

		BuildStepStatus RunCompileStep(BuildContext& context, bool staticLink);

		BuildStepStatus FinishLoadOrStaticCompile(BuildContext& context, State& state) {
			if (!IsStaticCSharpLink(context)) {
				return EndLoad(state, BuildStepStatus::Succeeded);
			}
			CSharpReload::SetBuildStarting(false);
			state.loading = Loading::StaticCompile;
			const BuildStepStatus status = RunCompileStep(context, true);
			if (status != BuildStepStatus::Running) {
				state.loading = Loading::Idle;
			}
			return status;
		}

		BuildStepStatus PumpWebPacks(BuildContext& context, State& state) {
			if (!state.webPacks) {
				return EndLoad(state, BuildStepStatus::Failed);
			}
			state.webPacks->Pump();
			const WebPackAcquireStatus& status = state.webPacks->GetStatus();
			const str step = state.webPacks->DescribeStep();
			if (state.webPacksTask != 0 && !step.empty()) {
				EditorTasks::Report(state.webPacksTask, step);
			}
			if (!step.empty() && (status.index != state.webPacksLoggedIndex || status.step != state.webPacksLoggedStep)) {
				state.webPacksLoggedIndex = status.index;
				state.webPacksLoggedStep = status.step;
				if (!state.webPacks->IsFinished()) {
					context.Log(step);
				}
			}
			if (!state.webPacks->IsFinished()) {
				return BuildStepStatus::Running;
			}
			const WebPackStep finalStep = status.step;
			const str finalError = status.error;
			EndWebPacks(state);
			if (finalStep == WebPackStep::Done) {
				context.Log("WebAssembly NativeAOT-LLVM packages ready");
				return FinishLoadOrStaticCompile(context, state);
			}
			context.AddIssue(BuildIssueSeverity::Error, "",
							 finalStep == WebPackStep::Cancelled ? str("WebAssembly NativeAOT-LLVM package download cancelled") : finalError);
			return EndLoad(state, BuildStepStatus::Failed);
		}

		BuildStepStatus BeginWebPacksOrFinish(BuildContext& context, State& state) {
			if (!context.target || !IsWeb(context.target->GetId())) {
				return FinishLoadOrStaticCompile(context, state);
			}
			if (state.sdkRoot.empty()) {
				state.sdkRoot = DotNetToolchain::FindSDKRoot();
			}
			str webPackagesRoot;
			if (FindWebNativeAOTPacks(context, state.sdkRoot, webPackagesRoot)) {
				return FinishLoadOrStaticCompile(context, state);
			}
			const DotNetToolchain::Pin& pin = DotNetToolchain::GetPin();
			const str cachePackages = DotNetToolchain::GetPackagesRoot(DotNetToolchain::GetCacheRoot(), pin);
			if (cachePackages.empty()) {
				context.AddIssue(BuildIssueSeverity::Error, "target",
								 "C# scripts for Web need the WebAssembly NativeAOT-LLVM packages. Run `python Scripts/fetch_prebuilt.py --web`");
				return EndLoad(state, BuildStepStatus::Failed);
			}
			WebPackAcquireOptions options;
			options.pin = pin;
			options.packagesRoot = cachePackages;
			state.webPacks = std::make_unique<WebAOTPackAcquire>(std::move(options));
			state.webPacks->Start();
			state.loading = Loading::WebPacks;
			if (state.webPacks->IsFinished()) {
				return PumpWebPacks(context, state);
			}
			const WebPackAcquireStatus& status = state.webPacks->GetStatus();
			const str step = state.webPacks->DescribeStep();
			state.webPacksLoggedIndex = status.index;
			state.webPacksLoggedStep = status.step;
			context.Log(std::format("acquiring WebAssembly NativeAOT-LLVM packages ({}) into '{}'", pin.wasmAOTVersion, cachePackages));
			if (!step.empty()) {
				context.Log(step);
			}
			state.webPacksTask = EditorTasks::Begin(
				{step.empty() ? str("Downloading WebAssembly NativeAOT-LLVM packages") : step,
				 []() {
					 if (_state && _state->webPacks) {
						 _state->webPacks->Cancel();
					 }
				 }},
				state.owner);
			return BuildStepStatus::Running;
		}

		BuildStepStatus LoadStep(BuildContext& context) {
			State& state = GetState();
			if (state.loading == Loading::StaticCompile) {
				const BuildStepStatus status = RunCompileStep(context, true);
				if (status != BuildStepStatus::Running) {
					state.loading = Loading::Idle;
				}
				return status;
			}
			if (context.IsCancelRequested()) {
				state.child.Kill();
				return EndLoad(state, BuildStepStatus::Failed);
			}
			if (state.loading == Loading::WebPacks) {
				return PumpWebPacks(context, state);
			}
			if (state.loading == Loading::Idle) {
				CSharpReload::SetBuildStarting(true);
				if (ShouldRunHeaderBindPrepass(context)) {
					return StartHeaderBindConfigure(context, state);
				}
				BeginSetup(state);
			}
			if (state.loading == Loading::HeaderBindConfigure) {
				DrainHeaderBindOutput(state, context);
				i32 exitCode = 0;
				if (!state.child.TryFinish(exitCode)) {
					return BuildStepStatus::Running;
				}
				DrainHeaderBindOutput(state, context);
				if (exitCode != 0) {
					return FailHeaderBind(context, state, "C# header-binding configure", exitCode);
				}
				return StartHeaderBindBuild(context, state);
			}
			if (state.loading == Loading::HeaderBindBuild) {
				DrainHeaderBindOutput(state, context);
				i32 exitCode = 0;
				if (!state.child.TryFinish(exitCode)) {
					return BuildStepStatus::Running;
				}
				DrainHeaderBindOutput(state, context);
				if (exitCode != 0) {
					return FailHeaderBind(context, state, "C# header-binding build", exitCode);
				}
				const fs::path editorUserBindings = EditorUserBindingsPath(context.projectRoot);
				const str playerBindings = ReadFileText(PlayerUserBindingsPath(context));
				bool editorBindingsChanged = false;
				if (IsHostTarget(context)) {
					if (playerBindings != state.userBindingsBefore) {
						if (playerBindings.empty()) {
							std::error_code ec;
							fs::remove(editorUserBindings, ec);
						} else {
							WriteIfDifferent(editorUserBindings, playerBindings);
						}
						editorBindingsChanged = true;
					}
				} else if (state.userBindingsBefore.empty() && !playerBindings.empty()) {
					// bootstrap *.Native.Scripts.csproj for clean batch cross-builds without prior Editor C++ compile
					WriteIfDifferent(editorUserBindings, playerBindings);
					editorBindingsChanged = true;
				}
				if (editorBindingsChanged) {
					const CSharpProjectFiles::Options files = CSharpProjectFiles::GetDefaultOptions(context.projectRoot, state.sdkRoot);
					CSharpProjectFiles::Result written;
					CSharpProjectFiles::Write(files, written);
					if (CSharpAuthoring::IsActive()) {
						CSharpAuthoring::NotifyDefinitionsChanged();
					}
				}
				BeginSetup(state);
				return BuildStepStatus::Running;
			}
			CSharpSetup::Pump();
			CSharpAuthoring::Pump();
			if (state.loading == Loading::Setup) {
				const CSharpSetup::State setup = CSharpSetup::GetState();
				if (setup == CSharpSetup::State::Acquiring) {
					return BuildStepStatus::Running;
				}
				if (!CSharpAuthoring::IsActive()) {
					context.AddIssue(BuildIssueSeverity::Error, "", "C# scripts couldn't start (reason in log above)");
					return EndLoad(state, BuildStepStatus::Failed);
				}
				if (CSharpReload::IsPlaying()) {
					return BeginWebPacksOrFinish(context, state);
				}
				if (ScriptProjectOps::GetModuleStatus(context.projectRoot) == ScriptProjectOps::ModuleStatus::Compiling) {
					return BuildStepStatus::Running;
				}
				if (!CSharpAuthoring::GetCompile().IsBusy()) {
					CSharpAuthoring::RequestCompile();
				}
				state.loading = Loading::Compile;
				return BuildStepStatus::Running;
			}
			const CSharpCompile& compile = CSharpAuthoring::GetCompile();
			if (compile.IsBusy()) {
				return BuildStepStatus::Running;
			}
			if (compile.GetState() == CompileState::Failed) {
				context.AddIssue(BuildIssueSeverity::Error, "", "C# scripts don't compile (errors in log above)");
				return EndLoad(state, BuildStepStatus::Failed);
			}
			if (CSharpReload::IsPending()) {
				return BuildStepStatus::Running;
			}
			if (!CSharpReload::IsLoaded() || CSharpReload::IsBehind()) {
				context.AddIssue(BuildIssueSeverity::Error, "", "C# scripts couldn't be loaded (errors in log above)");
				return EndLoad(state, BuildStepStatus::Failed);
			}
			return BeginWebPacksOrFinish(context, state);
		}

		BuildStepStatus ValidateStep(BuildContext& context) {
			State& state = GetState();
			state.child.Kill();
			state.stage = Stage::Idle;
			state.gating = false;
			EndLoad(state, BuildStepStatus::Succeeded);
			if (RuntimeIdentifierOf(context).empty()) {
				context.AddIssue(BuildIssueSeverity::Error, "target",
								 std::format("C# scripts don't build for {} yet. Build this profile for Windows (or turn off C# in Scripting > Languages...)",
											 context.target->GetDisplayName()));
				return BuildStepStatus::Failed;
			}
			const str& hostRid = DotNetToolchain::GetPin().hostRid;
			const bool windowsHost = hostRid.starts_with("win");
			const bool macHost = hostRid.starts_with("osx");
			if ((IsMacOS(context) || IsAppleMobile(context)) && !macHost) {
				context.AddIssue(BuildIssueSeverity::Error, "target",
								 std::format("C# scripts for {} compile on a macOS editor only. Build this profile there (or turn off C# in Scripting > Languages...)",
											 context.target->GetDisplayName()));
				return BuildStepStatus::Failed;
			}
			if (!IsMacOS(context) && !IsAppleMobile(context) && !IsLinux(context) && !IsAndroid(context) && !IsWeb(context.target->GetId()) && !windowsHost) {
				context.AddIssue(BuildIssueSeverity::Error, "target",
								 std::format("C# scripts for {} compile on a Windows editor only. Build this profile there (or turn off C# in Scripting > Languages...)",
											 context.target->GetDisplayName()));
				return BuildStepStatus::Failed;
			}
			if (IsAndroid(context)) {
				const str sysRoot = FindAndroidSysRoot(context);
				std::error_code found;
				if (sysRoot.empty() || !fs::is_directory(fs::path(sysRoot) / "usr" / "include", found)) {
					context.AddIssue(BuildIssueSeverity::Error, "target",
									 std::format("C# scripts for Android need the NDK's sysroot ('{}' wasn't found). Fetch the Android tools", sysRoot));
					return BuildStepStatus::Failed;
				}
			}
			if (IsLinux(context)) {
				const str sysRoot = FindLinuxSysRoot(context);
				std::error_code found;
				if (sysRoot.empty() || !fs::is_directory(fs::path(sysRoot) / "usr" / "include", found)) {
					context.AddIssue(BuildIssueSeverity::Error, "target",
									 std::format("C# scripts for {} need the Linux target pack ('{}' wasn't found). Run `python Scripts/fetch_prebuilt.py --linux`",
												 context.target->GetDisplayName(), sysRoot));
					return BuildStepStatus::Failed;
				}
			}
			CSharpSettings::Declare();
			state.sdkRoot = DotNetToolchain::FindSDKRoot();
			if (state.sdkRoot.empty()) {
				context.AddIssue(BuildIssueSeverity::Error, "",
								 std::format(".NET SDK {} wasn't found. Open project in editor once (downloads it)",
											 DotNetToolchain::GetPin().sdkVersion));
				return BuildStepStatus::Failed;
			}
			if (IsWeb(context.target->GetId())) {
				str webPackagesRoot;
				if (!FindWebNativeAOTPacks(context, state.sdkRoot, webPackagesRoot) &&
					!WebAOTPackAcquire::CanAcquire(DotNetToolchain::GetPin(), DotNetToolchain::GetCacheRoot())) {
					context.AddIssue(BuildIssueSeverity::Error, "target",
									 "C# scripts for Web need the WebAssembly NativeAOT-LLVM packages. Run `python Scripts/fetch_prebuilt.py --web`");
					return BuildStepStatus::Failed;
				}
			}
			return BuildStepStatus::Succeeded;
		}

		bool ReadDotNetNotices(BuildContext& context, const fs::path& publish, std::string_view targetArtifact, bool isWeb, str& outNotices) {
			std::error_code ec;
			const DotNetToolchain::Pin& pin = DotNetToolchain::GetPin();
			str notices = isWeb ? std::format(".NET {} ({}) runtime/libraries, compiled into {} by NativeAOT-LLVM\n\n", pin.runtimeVersion,
											  pin.wasmAOTVersion, targetArtifact)
								: std::format(".NET {} runtime/libraries, compiled into {} by NativeAOT\n\n", pin.runtimeVersion, targetArtifact);
			const fs::path licensePath = publish / NoticesFolder / "LICENSE.TXT";
			if (fs::is_regular_file(licensePath, ec)) {
				notices += FileSystem::ReadTextFile(Path(licensePath.generic_string()), MemTag::Editor) + "\n";
			} else if (!isWeb) {
				context.AddIssue(BuildIssueSeverity::Error, "", std::format("'{}' is missing. Build player again", licensePath.generic_string()));
				return false;
			}
			ec.clear();
			const fs::path thirdPartyPath = publish / NoticesFolder / "THIRD-PARTY-NOTICES.TXT";
			if (!fs::is_regular_file(thirdPartyPath, ec)) {
				context.AddIssue(BuildIssueSeverity::Error, "", std::format("'{}' is missing. Build player again", thirdPartyPath.generic_string()));
				return false;
			}
			notices += FileSystem::ReadTextFile(Path(thirdPartyPath.generic_string()), MemTag::Editor) + "\n";
			outNotices = std::move(notices);
			return true;
		}

		BuildStepStatus RunCompileStep(BuildContext& context, bool staticLink) {
			State& state = GetState();
			if (context.IsCancelRequested()) {
				state.child.Kill();
				state.stage = Stage::Idle;
				return BuildStepStatus::Failed;
			}
			if (state.stage == Stage::Idle) {
				return StartScripts(context, state);
			}
			Consume(state);
			i32 exitCode = 0;
			if (!state.child.TryFinish(exitCode)) {
				return BuildStepStatus::Running;
			}
			Consume(state);
			const bool scripts = state.stage == Stage::Scripts;
			if (exitCode != 0 || state.errorCount > 0) {
				return Fail(context, state, scripts ? "C# script compile" : "C# native compile", exitCode);
			}
			if (scripts) {
				return StartShell(context, state, staticLink);
			}
			state.stage = Stage::Idle;
			if (state.warningCount > 0) {
				context.AddIssue(BuildIssueSeverity::Warning, "", std::format("C# scripts compiled with {} warning(s) (in log above)", state.warningCount));
			}
			context.Log(std::format("C# scripts compiled in {:.1f} s",
									static_cast<f64>(Time::GetTicks() - state.startTicks) / static_cast<f64>(Time::GetTicksPerSecond())));
			std::error_code ec;
			const fs::path report = fs::path(state.root) / RenameFolder / "report.txt";
			if (fs::is_regular_file(report, ec)) {
				for (const str& line : StringUtil::Split(FileSystem::ReadTextFile(Path(report.generic_string()), MemTag::Editor), "\n")) {
					const str trimmed = StringUtil::Trim(line);
					if (!trimmed.empty()) {
						context.Log(trimmed);
					}
				}
			}
			if (staticLink) {
				const fs::path publish = fs::path(state.root) / PublishFolder;
				const fs::path staticLinkFile = publish / "static-link.cmake";
				if (!fs::is_regular_file(staticLinkFile, ec)) {
					context.AddIssue(BuildIssueSeverity::Error, "",
									 std::format("'{}' was not produced by C# player publish", staticLinkFile.generic_string()));
					return BuildStepStatus::Failed;
				}
				const bool isWeb = context.target && IsWeb(context.target->GetId());
				const str targetArtifact = !context.executableName.empty()
											   ? (context.executableName + (isWeb ? str(".wasm") : context.executableSuffix))
											   : (isWeb ? str("this WebAssembly build") : str("this executable"));
				str dotNetNotices;
				if (!ReadDotNetNotices(context, publish, targetArtifact, isWeb, dotNetNotices)) {
					return BuildStepStatus::Failed;
				}
				context.extraThirdPartyNotices.push_back(std::move(dotNetNotices));
				context.extraConfigureArgs.push_back("-DSHALLTEAR_CSHARP_STATIC_LINK_CMAKE=" + QuoteCommandArgument(staticLinkFile.generic_string()));
			}
			return BuildStepStatus::Succeeded;
		}

		BuildStepStatus CompileStep(BuildContext& context) {
			if (IsStaticCSharpLink(context)) {
				return BuildStepStatus::Succeeded;
			}
			return RunCompileStep(context, false);
		}

		BuildStepStatus StageStep(BuildContext& context) {
			const fs::path publish = fs::path(GetPlayerRoot(context)) / PublishFolder;
			std::error_code ec;
			if (IsWeb(context.target->GetId())) {
				const fs::path managedDir = fs::path(context.stagingDir) / ManagedFolder;
				if (fs::exists(managedDir, ec)) {
					fs::remove_all(managedDir, ec);
				}
				fs::remove(fs::path(context.stagingDir) / RuntimeNotices, ec);
				const fs::path kept = fs::path(context.intermediateDir) / SymbolsFolder;
				const fs::path map = fs::path(GetPlayerRoot(context)) / RenameFolder / NameMap;
				fs::remove(kept / NameMap, ec);
				if (fs::is_regular_file(map, ec)) {
					fs::create_directories(kept, ec);
					ec.clear();
					fs::copy_file(map, kept / map.filename(), fs::copy_options::overwrite_existing, ec);
					if (ec) {
						context.AddIssue(BuildIssueSeverity::Warning, "", std::format("couldn't keep '{}' ({})", map.generic_string(), ec.message()));
					}
				}
				return BuildStepStatus::Succeeded;
			}
			if (IsAppleMobile(context)) {
				str notices;
				const str targetArtifact = !context.executableName.empty() ? context.executableName : str("this executable");
				if (!ReadDotNetNotices(context, publish, targetArtifact, false, notices)) {
					return BuildStepStatus::Failed;
				}
				fs::create_directories(fs::path(context.stagingDir), ec);
				ec.clear();
				const fs::path staged = fs::path(context.stagingDir) / RuntimeNotices;
				if (!FileSystem::WriteTextFile(Path(staged.generic_string()), notices)) {
					context.AddIssue(BuildIssueSeverity::Error, "", std::format("couldn't write '{}'. Check staging folder is writable", staged.generic_string()));
					return BuildStepStatus::Failed;
				}
				const fs::path kept = fs::path(context.intermediateDir) / SymbolsFolder;
				const fs::path map = fs::path(GetPlayerRoot(context)) / RenameFolder / NameMap;
				fs::remove(kept / NameMap, ec);
				if (fs::is_regular_file(map, ec)) {
					fs::create_directories(kept, ec);
					ec.clear();
					fs::copy_file(map, kept / map.filename(), fs::copy_options::overwrite_existing, ec);
					if (ec) {
						context.AddIssue(BuildIssueSeverity::Warning, "", std::format("couldn't keep '{}' ({})", map.generic_string(), ec.message()));
					}
				}
				return BuildStepStatus::Succeeded;
			}
			const str libraryName = LibraryNameOf(context);
			const fs::path library = publish / PublishedNameOf(context);
			if (IsSingleFileBuild(context)) {
				// remove stale sidecar outputs if stagingDir was previously built with singleFile=false
				fs::remove(fs::path(context.stagingDir) / libraryName, ec);
				fs::remove(fs::path(context.stagingDir) / RuntimeNotices, ec);
				const fs::path kept = fs::path(context.intermediateDir) / SymbolsFolder;
				const fs::path map = fs::path(GetPlayerRoot(context)) / RenameFolder / NameMap;
				fs::remove(kept / NameMap, ec);
				if (fs::is_regular_file(map, ec)) {
					fs::create_directories(kept, ec);
					ec.clear();
					fs::copy_file(map, kept / map.filename(), fs::copy_options::overwrite_existing, ec);
					if (ec) {
						context.AddIssue(BuildIssueSeverity::Warning, "", std::format("couldn't keep '{}' ({})", map.generic_string(), ec.message()));
					}
				}
				return BuildStepStatus::Succeeded;
			}
			fs::create_directories(fs::path(context.stagingDir), ec);
			ec.clear();
			fs::copy_file(library, fs::path(context.stagingDir) / libraryName, fs::copy_options::overwrite_existing, ec);
			if (ec) {
				context.AddIssue(BuildIssueSeverity::Error, "", std::format("couldn't stage '{}' ({})", library.generic_string(), ec.message()));
				return BuildStepStatus::Failed;
			}
			const fs::path libraryExtension = library.extension();
			for (fs::directory_iterator it(publish, ec), end; !ec && it != end; it.increment(ec)) {
				std::error_code copied;
				if (!it->is_regular_file(copied) || it->path().extension() != libraryExtension || it->path().filename() == library.filename()) {
					continue;
				}
				fs::copy_file(it->path(), fs::path(context.stagingDir) / it->path().filename(), fs::copy_options::overwrite_existing, copied);
				if (copied) {
					context.AddIssue(BuildIssueSeverity::Error, "", std::format("couldn't stage '{}' ({})", it->path().generic_string(), copied.message()));
					return BuildStepStatus::Failed;
				}
			}
			str notices;
			if (!ReadDotNetNotices(context, publish, libraryName, false, notices)) {
				return BuildStepStatus::Failed;
			}
			const fs::path staged = fs::path(context.stagingDir) / RuntimeNotices;
			if (!FileSystem::WriteTextFile(Path(staged.generic_string()), notices)) {
				context.AddIssue(BuildIssueSeverity::Error, "", std::format("couldn't write '{}'. Check staging folder is writable", staged.generic_string()));
				return BuildStepStatus::Failed;
			}
			const fs::path kept = fs::path(context.intermediateDir) / SymbolsFolder;
			const fs::path map = fs::path(GetPlayerRoot(context)) / RenameFolder / NameMap;
			fs::remove(kept / NameMap, ec);
			for (const fs::path& symbols : {fs::path(library).replace_extension(".pdb"), fs::path(library.generic_string() + ".dbg"), map}) {
				if (!fs::is_regular_file(symbols, ec)) {
					continue;
				}
				fs::create_directories(kept, ec);
				ec.clear();
				fs::copy_file(symbols, kept / symbols.filename(), fs::copy_options::overwrite_existing, ec);
				if (ec) {
					context.AddIssue(BuildIssueSeverity::Warning, "", std::format("couldn't keep '{}' ({})", symbols.generic_string(), ec.message()));
				}
			}
			const fs::path dsym(library.generic_string() + ".dSYM");
			if (fs::is_directory(dsym, ec)) {
				fs::create_directories(kept, ec);
				ec.clear();
				fs::remove_all(kept / dsym.filename(), ec);
				ec.clear();
				fs::copy(dsym, kept / dsym.filename(), fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
				if (ec) {
					context.AddIssue(BuildIssueSeverity::Warning, "", std::format("couldn't keep '{}' ({})", dsym.generic_string(), ec.message()));
				}
			}
			return BuildStepStatus::Succeeded;
		}

		BuildStepStatus GateStep(BuildContext& context) {
			State& state = GetState();
			if (context.IsCancelRequested()) {
				state.gating = false;
				return BuildStepStatus::Failed;
			}
			if (!state.gating) {
				state.gate.Begin(context.stagingDir, context.configuration == "Release");
				state.gating = true;
			}
			state.gate.Advance(GATE_BYTES_PER_PUMP);
			if (!state.gate.IsDone()) {
				return BuildStepStatus::Running;
			}
			state.gating = false;
			for (const ManagedCodeGate::Finding& finding : state.gate.GetFindings()) {
				context.AddIssue(BuildIssueSeverity::Error, "", finding.message);
			}
			if (!state.gate.GetFindings().empty()) {
				return BuildStepStatus::Failed;
			}
			context.Log(std::format("{} staged file(s) have no managed code", state.gate.GetFileCount()));
			return BuildStepStatus::Succeeded;
		}

	} // anonymous namespace

	void Register(const void* owner) {
		GetState().owner = owner;
		BuildStepRegistry::Register("csharp-validate", BuildPhase::Validate, &ValidateStep, owner);
		BuildStepRegistry::Register("csharp-load", BuildPhase::PreBuild, &LoadStep, owner);
		BuildStepRegistry::Register("csharp-compile", BuildPhase::Compile, &CompileStep, owner);
		BuildStepRegistry::Register("csharp-stage", BuildPhase::Stage, &StageStep, owner);
		BuildStepRegistry::Register("csharp-no-il", BuildPhase::PostBuild, &GateStep, owner);
	}

	void Shutdown() {
		if (_state) {
			BuildStepRegistry::UnregisterOwnedBy(_state->owner);
			EndWebPacks(*_state);
			CSharpReload::SetBuildStarting(false);
			_state->child.Kill();
			Delete(_state);
			_state = nullptr;
		}
	}

} // namespace Shalltear::CSharpEditor::CSharpBuildSteps
