#include "Shalltear/Editor/EntryPoint.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Asset/ImportTier.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics.h"
#include "Shalltear/Core/Graphics/ShaderCompileQueue.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Module.h"
#include "Shalltear/Core/Reflection.h"
#include "Shalltear/Core/Scene.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/UI.h"
#include "Shalltear/Core/Window.h"

#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/BuildTarget.h"
#include "Shalltear/Editor/AuthoringDefaults.h"
#include "Shalltear/Editor/ComponentMenu.h"
#include "Shalltear/Editor/EditorFonts.h"
#include "Shalltear/Editor/EditorIcons.h"
#include "Shalltear/Editor/EditorTheme.h"
#include "Shalltear/Editor/ScriptProjectOps.h"
#include "Shalltear/Editor/SettingsOps.h"

#include "BatchBuild.h"
#include "BuildIssueActions.h"
#include "Shalltear/Editor/ChildProcess.h"
#include "EditorApplication.h"
#include "EditorGrid.h"
#include "Android/AndroidKeyFlow.h"
#include "Android/AndroidRun.h"
#include "Android/AndroidToolsFlow.h"
#include "iOS/iOSDevices.h"
#include "Metal/MetalShaderTranslator.h"
#include "Web/WebShaderTranslator.h"
#include "Web/WebRun.h"
#include "Web/WebToolsFlow.h"

#include <cstring>
#include <exception>
#include <filesystem>
#include <format>

namespace Shalltear {

	namespace {

		void EnsureWritableWorkingDirectory() {
			namespace fs = std::filesystem;
			std::error_code ec;
			const fs::path working = fs::current_path(ec);
			if (ec || working.empty() || working != working.root_path()) {
				return;
			}
			auto useDirectory = [](const fs::path& dir) {
				if (dir.empty()) {
					return false;
				}
				std::error_code dirEc;
				fs::create_directories(dir, dirEc);
				if (dirEc) {
					return false;
				}
				fs::current_path(dir, dirEc);
				return !dirEc;
			};
			// GUI bundle launches start with cwd at filesystem root; place relative logs/caches under user data
			const Path userData = FileSystem::GetUserDataDirectory();
			if (!userData.ToString().empty() && useDirectory(fs::path(userData.ToString()) / "Shalltear")) {
				return;
			}
			const str binaryDirectory = ScriptProjectOps::GetEditorBinaryDirectory();
			if (!binaryDirectory.empty()) {
				useDirectory(fs::path(binaryDirectory));
			}
		}

		void MountEngineAssets() {
			const str folder = FindEngineAssets();
			if (folder.empty()) {
				SLT_LOG_WARN("Editor", "EngineAssets directory not found. Engine:// is unmounted (built-in shaders unavailable)");
				return;
			}
			FileSystem::Mount("engine", Path(folder));
			SLT_LOG_INFO("Editor", "engine:// -> {}", folder);
		}

		bool HasOption(int argc, char* argv[], const char* name) {
			for (int i = 1; i < argc; ++i) {
				if (std::strcmp(argv[i], name) == 0) {
					return true;
				}
			}
			return false;
		}

	} // anonymous namespace

	int Run(int argc, char* argv[]) {
		// before either path's 1st import, never in a player
		Shalltear::ImportTier::Install();
		Shalltear::WebShaderTranslator::Install();
		Shalltear::MetalShaderTranslator::Install();

		BatchBuildOptions batch = ParseBatchBuildOptions(argc, argv);
		if (batch.requested) {
			const int batchExitCode = RunBatchBuild(batch);
			Shalltear::MetalShaderTranslator::Uninstall();
			Shalltear::WebShaderTranslator::Uninstall();
			return batchExitCode;
		}

		Shalltear::EnsureWritableWorkingDirectory();
		Shalltear::JobSystem::Initialize();
		Shalltear::LogInitConfig logConfig;
		logConfig.createConsole = HasOption(argc, argv, "--console");
		Shalltear::LogManager::Initialize(logConfig);
		Shalltear::TypeRegistry::InitializePrimitives();
		Shalltear::MountEngineAssets();
		Shalltear::AssetDatabase::Initialize();
		Shalltear::WindowSystem::Initialize();

		const bool smoke = HasOption(argc, argv, "--smoke");
		int exitCode = 0;
		str failure;
		str relaunchCommandLine;
		try {
			EditorApplication app(argc, argv);
			app.MountRequestedProject();

			Shalltear::SettingsPaths settingsPaths = Shalltear::Settings::GetDefaultPaths();
			Shalltear::EditorApplication::MigrateLegacySettingsFiles(settingsPaths);
			Shalltear::Settings::Initialize(settingsPaths);

			const Shalltear::Path userData = Shalltear::FileSystem::GetUserDataDirectory();
			if (!userData.ToString().empty()) {
				Shalltear::RenderSystem::SetPipelineCacheFile(userData / "Shalltear" / "PipelineCache.bin");
			}
			Shalltear::RenderSystem::SetValidationDefault(false);
			Shalltear::RenderSystem::Initialize();
			Shalltear::UISystem::Initialize();
			Shalltear::UISystem::SetContextInitializer(
				[](Shalltear::UI::Context& context) { Shalltear::EditorTheme::ApplyToContext(context); });
			Shalltear::SceneSystem::Initialize();
			Shalltear::SceneSystem::SetPlaying(false);
			Shalltear::ModuleSystem::Initialize();

			if (!RenderSystem::IsRenderingAvailable() && !smoke) {
				SLT_LOG_FATAL("Editor", "no usable GPU. Exiting");
				failure = std::format("The graphics driver can't run the editor. Update the graphics driver.\n\n{}", RenderSystem::GetUnavailableReason());
				exitCode = 1;
			} else if (app.Initialize()) {
				app.ArmShaderHotReload();
				app.Run();
				app.Terminate();
			}
			relaunchCommandLine = app.GetRelaunchCommandLine();
		} catch (const std::exception& e) {
			SLT_LOG_FATAL("Core", "Exception caught: {}", e.what());
			failure = std::format("The editor stopped with an error.\n\n{}", e.what());
			exitCode = -1;
		} catch (...) {
			SLT_LOG_FATAL("Core", "Unknown exception caught");
			failure = "The editor stopped with an unknown error.";
			exitCode = -1;
		}

		Shalltear::SceneSystem::Terminate();
		Shalltear::ModuleSystem::Terminate();
		// after the modules (registry must outlive their declarations)
		Shalltear::Settings::Terminate();
		Shalltear::EditorIcons::Shutdown();
		Shalltear::AndroidToolsFlow::Shutdown();
		Shalltear::WebToolsFlow::Shutdown();
		Shalltear::WebRun::Shutdown();
		Shalltear::AndroidKeyFlow::Shutdown();
		Shalltear::AndroidRun::Shutdown();
		Shalltear::iOSDevices::Shutdown();
		Shalltear::ComponentMenu::Shutdown();
		Shalltear::AuthoringDefaults::Shutdown();
		Shalltear::EditorFonts::Shutdown();
		Shalltear::EditorGridPass::Shutdown();
		Shalltear::ShaderCompileQueue::Terminate();
		Shalltear::UISystem::Terminate();
		Shalltear::AssetDatabase::Terminate();
		Shalltear::RenderSystem::Terminate();
		Shalltear::WindowSystem::Terminate();
		Shalltear::FileSystem::Unmount("engine");

		Shalltear::EditorTheme::Shutdown();

		Shalltear::BuildStepRegistry::Shutdown();
		Shalltear::BuildTargetRegistry::Shutdown();
		Shalltear::BuildIssueActions::Shutdown();
		Shalltear::MetalShaderTranslator::Uninstall();
		Shalltear::WebShaderTranslator::Uninstall();

		Shalltear::MemoryManager::LogReport();

		if (!relaunchCommandLine.empty()) {
			SLT_LOG_INFO("Editor", "restarting: {}", relaunchCommandLine);
			Shalltear::StartDetachedProcess(relaunchCommandLine, {});
		}

		Shalltear::LogManager::Terminate();
		Shalltear::JobSystem::Terminate();
		if (!smoke) {
			Shalltear::Application::ShowErrorDialog("Shalltear", failure);
		}
		return exitCode;
	}

} //namespace Shalltear
