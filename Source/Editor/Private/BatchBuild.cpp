#include "BatchBuild.h"

#include "BuildFlows.h"
#include "BuildIssueActions.h"
#include "PackageHost.h"
#include "Targets/AndroidTarget.h"
#include "Android/AndroidToolchain.h"
#include "Android/AndroidToolsFlow.h"
#include "Web/WebToolchain.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Module/ModuleSystem.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/Settings.h"

#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/BuildTarget.h"
#include "Shalltear/Editor/CompileService.h"
#include "Shalltear/Editor/ProjectOps.h"
#include "Shalltear/Editor/ScriptProjectOps.h"

#include <charconv>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <thread>

namespace Shalltear {

	namespace {

		namespace fs = std::filesystem;

		ModuleHandle _gameModule;

		fs::path FindAbove(fs::path probe) {
			std::error_code ec;
			for (int depth = 0; depth < 6 && !probe.empty(); ++depth) {
				fs::path candidate = probe / "EngineAssets";
				if (fs::is_directory(candidate, ec)) {
					return candidate;
				}
				fs::path parent = probe.parent_path();
				if (parent == probe) {
					break;
				}
				probe = parent;
			}
			return {};
		}

		bool MountEngineAssets() {
			const str folder = FindEngineAssets();
			if (folder.empty()) {
				return false;
			}
			FileSystem::Mount("engine", Path(folder));
			return true;
		}

		const char* OutcomeWord(BuildOutcome outcome) {
			switch (outcome) {
			case BuildOutcome::Succeeded:
				return "SUCCEEDED";
			case BuildOutcome::Skipped:
				return "SKIPPED";
			case BuildOutcome::Cancelled:
				return "CANCELED";
			default:
				return "FAILED";
			}
		}

		bool LoadGameModule(const str& projectPath) {
			if (!ScriptProjectOps::HasScriptProject(projectPath)) {
				return true;
			}

			std::string_view configName = ScriptProjectOps::GetActiveConfigName();
			str modulePath = ScriptProjectOps::GetModuleBinaryPath(projectPath, configName);

			str reason;
			if (ScriptProjectOps::IsModuleBinaryOutOfDate(projectPath, configName, &reason)) {
				std::error_code ec;
				bool exists = fs::is_regular_file(fs::path{modulePath}, ec);
				SLT_LOG_FATAL("Build",
							  "this project's C++ {} for {} ({}). "
							  "Compile it (open the project in the editor, or add --compile) -> build again",
							  exists ? "is out of date" : "hasn't been compiled", configName, reason);
				return false;
			}

			ModuleHandle module = ModuleSystem::Load(Path(modulePath));
			if (!ModuleSystem::IsLoaded(module)) {
				SLT_LOG_FATAL("Build", "this project's C++ couldn't be loaded from '{}'",
							  modulePath);
				return false;
			}

			_gameModule = module;
			SLT_LOG_INFO("Build", "loaded this project's C++ from '{}'", modulePath);
			return true;
		}

		bool CompileGameModule(const str& projectPath, const PackageHost& packages) {
			if (!ScriptProjectOps::HasScriptProject(projectPath)) {
				SLT_LOG_INFO("Build", "--compile: this project has no C++ to compile");
				return true;
			}
			SLT_LOG_INFO("Build", "--compile: compiling this project's C++ for {}", ScriptProjectOps::GetActiveConfigName());
			CompileService service;
			service.RefreshToolchain();
			CompileRequest request;
			request.projectPath = projectPath;
			request.enabledPackages.assign(packages.GetGamePackageNames().begin(), packages.GetGamePackageNames().end());
			if (!service.RequestCompile(request)) {
				SLT_LOG_FATAL("Build", "this project's C++ compile couldn't start (see the lines above)");
				return false;
			}
			while (service.IsBusy()) {
				service.PumpMainThread();
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			}
			service.PumpMainThread();
			if (service.GetState() != CompileState::Succeeded) {
				SLT_LOG_FATAL("Build", "this project's C++ didn't compile ({} error(s))", service.GetErrorCount());
				return false;
			}
			return true;
		}

		bool TargetsAndroid(const str& projectPath, const Vector<str>& profiles) {
			Vector<BuildSettingDesc> schema{GetMemoryResource(MemTag::Editor)};
			BuildProfileOps::GetCoreSettings(schema);
			for (const str& name : profiles) {
				ResolvedProfile resolved;
				BuildProfileOps::ResolveProfile(projectPath, name, schema, resolved);
				if (resolved.target == AndroidTarget::Id) {
					return true;
				}
			}
			return false;
		}

	} // anonymous namespace

	str FindEngineAssets(const str& workingFolder, const str& executableFolder) {
		for (const str& start : {workingFolder, executableFolder}) {
			const fs::path found = start.empty() ? fs::path() : FindAbove(fs::path(start));
			if (!found.empty()) {
				return found.generic_string();
			}
		}
		return {};
	}

	str FindEngineAssets() {
		std::error_code ec;
		const fs::path working = fs::current_path(ec);
		return FindEngineAssets(working.generic_string(), fs::path(FileSystem::GetExecutablePath().ToString()).parent_path().generic_string());
	}

	const void* GetBatchModuleBase() {
		return ModuleSystem::IsLoaded(_gameModule) ? ModuleSystem::GetNativeHandle(_gameModule) : nullptr;
	}

	BatchBuildOptions ParseBatchBuildOptions(int argc, char* argv[]) {
		BatchBuildOptions options;
		for (int i = 1; i < argc; ++i) {
			if (std::strcmp(argv[i], "--build") == 0 && i + 1 < argc) {
				options.profiles.push_back(argv[++i]);
				options.requested = true;
			} else if (std::strcmp(argv[i], "--build-all") == 0) {
				options.buildAll = true;
				options.requested = true;
			} else if (std::strcmp(argv[i], "--compile") == 0) {
				options.compile = true;
				options.requested = true;
			} else if (std::strcmp(argv[i], "--index") == 0) {
				options.index = true;
				options.requested = true;
			} else if (std::strcmp(argv[i], "--list-profiles") == 0) {
				options.listProfiles = true;
				options.requested = true;
			} else if (std::strcmp(argv[i], "--output") == 0 && i + 1 < argc) {
				options.outputOverride = argv[++i];
			} else if (std::strcmp(argv[i], "--project") == 0 && i + 1 < argc) {
				options.projectPath = argv[++i];
			} else if (std::strcmp(argv[i], "--accept-android-sdk-license") == 0) {
				options.acceptAndroidLicense = true;
			} else if (std::strcmp(argv[i], "--run") == 0) {
				options.run = true;
				if (i + 1 < argc && argv[i + 1][0] != '-') {
					options.runSerial = argv[++i];
				}
			} else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
				const std::string_view count = argv[++i];
				std::from_chars(count.data(), count.data() + count.size(), options.frames);
			}
		}
		return options;
	}

	static int RunBatchBuildInner(const BatchBuildOptions& options);

	static int RunBuilt(const str& projectPath, const BuildResult& result, const BatchBuildOptions& options) {
		for (auto it = result.profiles.rbegin(); it != result.profiles.rend(); ++it) {
			const IBuildTarget* target =
				it->outcome == BuildOutcome::Succeeded ? BuildTargetRegistry::Find(BuildFlows::TargetOf(projectPath, it->profile)) : nullptr;
			if (const IBuildDeviceRunner* runner = target ? target->GetDeviceRunner() : nullptr) {
				return runner->RunToEnd(projectPath, it->profile, it->outputPath, options.runSerial, options.frames);
			}
		}
		SLT_LOG_FATAL("Build", "--run is for device targets (Android/Web). Start a desktop build's player from its output folder.");
		return 2;
	}

	int RunBatchBuild(const BatchBuildOptions& options) {
		JobSystem::Initialize();
		LogInitConfig logConfig;
		logConfig.createConsole = true;
		LogManager::Initialize(logConfig);

		int exitCode = RunBatchBuildInner(options);

		BuildStepRegistry::Shutdown();
		BuildTargetRegistry::Shutdown();
		BuildIssueActions::Shutdown();

		SceneSystem::Terminate();
		ModuleSystem::Terminate();
		Settings::Terminate();
		AssetDatabase::Terminate();
		FileSystem::Unmount("project");
		FileSystem::Unmount("engine");

		MemoryManager::LogReport();
		LogManager::Terminate();
		JobSystem::Terminate();
		return exitCode;
	}

	static int RunBatchBuildInner(const BatchBuildOptions& options) {
		int exitCode = 0;
		str projectPath = ProjectOps::NormalizePath(options.projectPath);
		if (projectPath.empty() || !fs::is_regular_file(fs::path{projectPath} / "Project.ini")) {
			SLT_LOG_FATAL("Build", "--project must point at a Shalltear project (a directory holding Project.ini). '{}' doesn't",
						  options.projectPath);
			return 2;
		}
		if (!MountEngineAssets()) {
			SLT_LOG_WARN("Build", "EngineAssets wasn't found (Engine:// is unmounted)");
		}

		FileSystem::Mount("project", Path(projectPath));

		Settings::Initialize(Settings::GetDefaultPaths());

		AssetDatabase::Initialize();
		SceneSystem::Initialize();
		SceneSystem::SetPlaying(false);

		ModuleSystem::Initialize();
		PackageHost packages;
		packages.Initialize();

		if (options.index) {
			SLT_LOG_INFO("Build", "--index: indexing this project's assets (.meta made for files without one)");
			AssetDatabase::ScanProjectDirectory();
		}
		if (options.compile && !CompileGameModule(projectPath, packages)) {
			return 1;
		}

		Vector<str> roster{GetMemoryResource(MemTag::Editor)};
		BuildProfileOps::ListProfiles(projectPath, roster);

		if (options.listProfiles) {
			SLT_LOG_INFO("Build", "{} profile(s) in {}", roster.size(), projectPath);
			Vector<BuildSettingDesc> coreSchema{GetMemoryResource(MemTag::Editor)};
			BuildProfileOps::GetCoreSettings(coreSchema);
			for (const str& name : roster) {
				ResolvedProfile resolved;
				BuildProfileOps::ResolveProfile(projectPath, name, coreSchema, resolved);
				str targetId = resolved.target.empty() ? BuildTargetRegistry::GetDefaultTargetId() : resolved.target;
				const IBuildTarget* target = BuildTargetRegistry::Find(targetId);
				SLT_LOG_INFO("Build", "  {} [{}]{}", name, targetId,
							 target ? "" : " (not registered on this machine)");
			}
		}

		BuildRequest request;
		request.projectPath = projectPath;
		request.outputOverride = options.outputOverride.empty() ? str{}
																: ProjectOps::NormalizePath(options.outputOverride);
		if (options.buildAll) {
			Vector<str> included{GetMemoryResource(MemTag::Editor)};
			BuildProfileOps::ListBuildAllProfiles(projectPath, included);
			for (const str& name : included) {
				request.profiles.push_back(name);
			}
			if (included.size() < roster.size()) {
				SLT_LOG_INFO("Build", "--build-all: {} of {} profile(s) (rest set includeInBuildAll = false)",
							 included.size(), roster.size());
			}
		}
		for (const str& name : options.profiles) {
			bool alreadyQueued = false;
			for (const str& queued : request.profiles) {
				alreadyQueued = alreadyQueued || queued == name;
			}
			if (!alreadyQueued) {
				request.profiles.push_back(name);
			}
		}

		if (!request.profiles.empty()) {
			SLT_LOG_INFO("Build", "batch mode: building what is on disk (unsaved editor work isn't included)");

			if (!LoadGameModule(projectPath)) {
				return 2;
			}

			AndroidToolchain::SetBatchMode(true, options.acceptAndroidLicense);
			WebToolchain::SetBatchMode(true);
			if (options.acceptAndroidLicense && TargetsAndroid(projectPath, request.profiles)) {
				str error;
				if (!AndroidToolsFlow::AcquireMissing(error)) {
					SLT_LOG_FATAL("Build", "{}", error);
					return 1;
				}
			}

			BuildPipeline pipeline;
			str refusal;
			if (!pipeline.Request(request, refusal)) {
				SLT_LOG_FATAL("Build", "{}", refusal);
				exitCode = 2;
			} else {
				while (pipeline.IsBusy()) {
					pipeline.PumpMainThread();
					std::this_thread::sleep_for(std::chrono::milliseconds(10));
				}

				const BuildResult& result = pipeline.GetResult();
				SLT_LOG_INFO("Build", "======== {} profile(s) ========", result.profiles.size());
				for (const BuildProfileResult& entry : result.profiles) {
					str suffix = entry.reason.empty() ? str{} : " (" + entry.reason + ")";
					SLT_LOG_INFO("Build", "  {:<24} {:<10} {:>8.1f}s  {}{}", entry.profile,
								 OutcomeWord(entry.outcome), entry.durationSeconds, entry.outputPath, suffix);
				}
				exitCode = result.FailureCount() == 0 ? 0 : 1;
				if (exitCode == 0 && options.run) {
					exitCode = RunBuilt(projectPath, result, options);
				}
			}
		} else if (!options.listProfiles && !options.compile && !options.index) {
			SLT_LOG_FATAL("Build", "nothing to build: no --build profile and --build-all found none in {}",
						  projectPath);
			exitCode = 2;
		}

		return exitCode;
	}

} // namespace Shalltear
