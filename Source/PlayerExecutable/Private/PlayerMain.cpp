#include "BootManifest.h"
#include "LinkedPackages.h"
#include "PlayerEntry.h"

#include "Game/BuildStamp.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Asset/PakFormat.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Module/ModuleThunkRegistry.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/Scene.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/Screen.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/Time.h"
#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Core/Window/FrameLoop.h"
#include "Shalltear/Core/Window/Window.h"
#include "Shalltear/Core/Window/WindowEvents.h"
#include "Shalltear/Core/Window/WindowSystem.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <string>
#include <string_view>

namespace Shalltear {

	namespace {

		struct PlayerOptions {
			i32 frames = -1;
			i32 loseDeviceFrame = -1;
			u32 failedRebuilds = 0;
			bool console = false;
			bool deviceReport = false;
			bool logFile = false;
			bool thirdPartyNotices = false;
			ScreenLaunch screen;

			bool IsTestRun() const { return frames >= 0; }
		};

		struct Failure {
			str title;
			str text;

			void Explain(std::string_view what, std::string_view reason) {
				text = what;
				text.append("\n\n").append(reason);
			}
		};

		constexpr std::string_view BrokenInstall = "The game's files are missing/damaged. Install the game again.";

		PlayerOptions ParseOptions(int argc, char* argv[]) {
			PlayerOptions options;
			auto number = [](const char* text) { return static_cast<i32>(std::strtol(text, nullptr, 10)); };
			for (int i = 1; i < argc; ++i) {
				if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
					long parsed = std::strtol(argv[++i], nullptr, 10);
					options.frames = parsed > 0 ? static_cast<i32>(parsed) : 0;
				} else if (std::strcmp(argv[i], "--console") == 0) {
					options.console = true;
				} else if (std::strcmp(argv[i], "--device-report") == 0) {
					options.deviceReport = true;
				} else if (std::strcmp(argv[i], "--log-file") == 0) {
					options.logFile = true;
				} else if (std::strcmp(argv[i], "--third-party-notices") == 0) {
					options.thirdPartyNotices = true;
				} else if (std::strcmp(argv[i], "--lose-device") == 0 && i + 1 < argc) {
					options.loseDeviceFrame = number(argv[++i]);
				} else if (std::strcmp(argv[i], "--fail-rebuilds") == 0 && i + 1 < argc) {
					const i32 parsed = number(argv[++i]);
					options.failedRebuilds = parsed > 0 ? static_cast<u32>(parsed) : 0;
				} else if (std::strcmp(argv[i], "--screen-width") == 0 && i + 1 < argc) {
					options.screen.width = number(argv[++i]);
				} else if (std::strcmp(argv[i], "--screen-height") == 0 && i + 1 < argc) {
					options.screen.height = number(argv[++i]);
				} else if (std::strcmp(argv[i], "--screen-fullscreen") == 0 && i + 1 < argc) {
					options.screen.fullScreen = number(argv[++i]) != 0;
				} else if (std::strcmp(argv[i], "--monitor") == 0 && i + 1 < argc) {
					options.screen.monitor = number(argv[++i]);
				}
			}
			return options;
		}

		class PlayerWindowPolicy : public Object {
		public:
			void Subscribe() {
				WindowEvents::CloseRequested.Subscribe(EventBus::GetGlobal(), Handle<PlayerWindowPolicy>(this),
													   &PlayerWindowPolicy::OnCloseRequested);
			}
			void Unsubscribe() { EventBus::GetGlobal().UnsubscribeAll(GetInstanceId()); }

			void OnCloseRequested(const WindowCloseRequestedEvent& event) {
				SLT_LOG_INFO("Player", "close requested. Shutting down");
				WindowSystem::RequestDestroy(event.window);
			}
		};

		str GetExecutableDirectory() {
			return FileSystem::GetExecutablePath().GetDirectory();
		}

		void ApplyPackagedIcon(Window& window) {
			str document;
			if (!AssetDatabase::ReadPackageDocument(PakDocumentKind::Icon, document)) {
				return;
			}
			const u8* bytes = reinterpret_cast<const u8*>(document.data());
			Vector<WindowIconImage> images{GetMemoryResource(MemTag::Core)};
			size_t at = 0;
			while (at < document.size()) {
				PakIconImage header{};
				if (document.size() - at < sizeof(header)) {
					break;
				}
				std::memcpy(&header, bytes + at, sizeof(header));
				at += sizeof(header);
				const u64 texels = static_cast<u64>(header.width) * header.height;
				if (header.width == 0 || header.height == 0 || texels > (document.size() - at) / 4) {
					break;
				}
				const size_t texelBytes = static_cast<size_t>(texels) * 4;
				images.push_back(WindowIconImage{Vec2I(static_cast<i32>(header.width), static_cast<i32>(header.height)),
												 std::span<const u8>(bytes + at, texelBytes)});
				at += texelBytes;
			}
			if (at != document.size()) {
				SLT_LOG_WARN("Player", "package's icon is malformed (default icon used)");
				return;
			}
			window.SetIcon(images);
		}

	} // anonymous namespace

	static int RunGame(const PlayerOptions& options, Failure& outFailure) {
		BootManifest manifest;
		str error;
		if (!ReadBootManifest(manifest, error)) {
			SLT_LOG_FATAL("Player", "{}", error);
			outFailure.Explain(BrokenInstall, error);
			return 1;
		}
		if (!manifest.productName.empty()) {
			outFailure.title = manifest.productName;
		}

		SettingsPaths paths = Settings::GetDefaultPaths();
		paths.user = {};
		paths.userProject = {};
		UsePackagedProjectSettings(paths);
		const Path userData = FileSystem::GetUserDataDirectory();
		if (!manifest.productName.empty() && !userData.ToString().empty()) {
			paths.userProject = userData / manifest.productName / "Settings.ini";
			RenderSystem::SetPipelineCacheFile(userData / manifest.productName / "PipelineCache.bin");
			if (options.logFile) {
				LogManager::AddSink(std::make_shared<FileSink>((userData / manifest.productName / "Logs" / "Engine.log").ToString()));
			}
		} else {
			SLT_LOG_WARN("Player", "this build has no product name (player preferences can't be saved)");
		}
		Settings::Initialize(paths);

		WindowSystem::Initialize();
		RenderSystem::Initialize();
		if (!RenderSystem::IsRenderingAvailable() && !options.IsTestRun()) {
			SLT_LOG_FATAL("Player", "no usable GPU. Exiting");
			outFailure.Explain("The graphics driver can't run this game. Update the graphics driver.", RenderSystem::GetUnavailableReason());
			return 1;
		}
		UISystem::Initialize();
		SceneSystem::Initialize();
		if (options.deviceReport) {
			const str report = RenderSystem::BuildDeviceReport();
			for (size_t start = 0; start < report.size();) {
				const size_t end = std::min(report.find('\n', start), report.size());
				SLT_LOG_INFO("Player", "{}", std::string_view(report).substr(start, end - start));
				start = end + 1;
			}
		}

		InitializeLinkedPackages();
		RegisterGameCoreExtensions();

		SLT_LOG_INFO("Player", "{} {} (build {}, {}), {} scene(s)",
					 manifest.productName.empty() ? "Shalltear game" : manifest.productName,
					 BuildStamp::Version, BuildStamp::Number,
					 BuildStamp::TimeIso.empty() ? std::string_view("no build time") : BuildStamp::TimeIso,
					 manifest.scenes.size());

		ScreenLaunch launch = options.screen;
		launch.title = manifest.productName.empty() ? str("Shalltear") : manifest.productName;
		Handle<Window> window = Screen::CreateGameWindow(launch);
		if (!window.IsValid()) {
			SLT_LOG_FATAL("Player", "main window creation failed");
			outFailure.text = "The game's window couldn't be opened.";
			return 1;
		}
		ApplyPackagedIcon(*window.Get());

		PlayerWindowPolicy quitPolicy;
		quitPolicy.Subscribe();

		if (manifest.scenes.empty()) {
			SLT_LOG_WARN("Player", "this build stages no scenes (window will be empty)");
		} else {
			str what;
			if (!LoadBootScene(manifest.scenes[0], what)) {
				SLT_LOG_FATAL("Player", "the boot scene didn't load: {}", what);
				outFailure.Explain(BrokenInstall, what);
				return 1;
			}
		}

		FramePacer pacer(options.frames > 0);
		FixedTimestep fixed(Time::GetFrame().fixedDeltaTime, Time::GetFrame().maximumDeltaTime);
		i32 framesRemaining = options.frames;
		i32 frameIndex = 0;
		while (WindowSystem::GetWindowCount() > 0 && framesRemaining != 0) {
			if (!pacer.BeginFrame()) {
				continue;
			}
			if (frameIndex++ == options.loseDeviceFrame && RenderSystem::IsRenderingAvailable()) {
				RenderSystem::GetDevice()->SimulateLoss(options.failedRebuilds);
			}
			Time::BeginFrame(pacer.GetUnscaledDeltaTime());

			SceneSystem::BeginFrame();

			const FrameTime& frame = Time::GetFrame();
			fixed.Configure(frame.fixedDeltaTime, frame.maximumDeltaTime);

			// not Time::GetDeltaTime (clock advances during the walk)
			const f32 gameDeltaSeconds = frame.ComputeGameDelta();

			u32 steps = fixed.Advance(gameDeltaSeconds);
			FrameStageArgs stageArgs;

			for (FrameStage stage : FRAME_STAGES) {
				switch (stage) {
				case FrameStage::FixedUpdate:
					for (u32 i = 0; i < steps; ++i) {
						FrameStages::Run(stage, stageArgs);
					}
					break;
				case FrameStage::Update:
				case FrameStage::UIUpdate:
				case FrameStage::LateUpdate:
				case FrameStage::EndFrame:
					FrameStages::Run(stage, stageArgs);
					break;
				case FrameStage::Render:
					AssetDatabase::CollectGarbage();
					FrameStages::Run(stage, stageArgs);
					break;
				}
			}

			if (framesRemaining > 0 && --framesRemaining == 0) {
				SLT_LOG_INFO("Player", "--frames run complete after {} frame(s). Closing",
							 Time::GetFrameCount());
				WindowSystem::RequestDestroy(window);
			}
		}
		// bus has a handle to this stack local
		quitPolicy.Unsubscribe();
		SLT_LOG_INFO("Player", "player exited after {} frame(s)", Time::GetFrameCount());
		return 0;
	}

	int RunEntry(int argc, char* argv[]) {
		PlayerOptions options = ParseOptions(argc, argv);

		JobSystem::Initialize();
		LogInitConfig logConfig;
		if (options.thirdPartyNotices) {
			logConfig.enableConsoleSink = false;
			logConfig.enableFileSink = false;
			logConfig.createConsole = false;
		} else {
			logConfig.createConsole = options.console;
#ifndef NDEBUG
			logConfig.systemLogOrigins = true;
#endif
		}
		LogManager::Initialize(logConfig);
		TypeRegistry::InitializePrimitives();
		ModuleThunkRegistry::RegisterPendingThunkTables();

		str root = GetExecutableDirectory();
		if (root.empty()) {
			SLT_LOG_FATAL("Player", "couldn't resolve this exe's directory");
			LogManager::Terminate();
			JobSystem::Terminate();
			return 1;
		}

		if (FileSystem::IsDirectory(Path(root))) {
			FileSystem::Mount("project", Path(root));
			SLT_LOG_INFO("Player", "project:// -> {}", root);
		}

		int exitCode = 0;
		Failure failure;
		failure.title = FileSystem::GetExecutablePath().GetFilename();
		try {
			AssetDatabase::Initialize();

			str mountError;
			if (!MountStagedContent(mountError)) {
				SLT_LOG_FATAL("Player", "{}", mountError);
				failure.Explain(BrokenInstall, mountError);
				exitCode = 1;
			} else if (options.thirdPartyNotices) {
				exitCode = PrintThirdPartyNotices(root);
			} else {
				UnpackThirdPartyNotices(root);
				exitCode = RunGame(options, failure);
			}
		} catch (const std::exception& e) {
			SLT_LOG_FATAL("Core", "Exception caught: {}", e.what());
			failure.Explain("The game stopped with an error.", e.what());
			exitCode = -1;
		} catch (...) {
			SLT_LOG_FATAL("Core", "Unknown exception caught");
			failure.text = "The game stopped with an unknown error.";
			exitCode = -1;
		}

		// not the reverse of init
		SceneSystem::Terminate();
		Settings::Terminate();
		UISystem::Terminate();
		AssetDatabase::Terminate();
		RenderSystem::Terminate();
		WindowSystem::Terminate();
		FileSystem::Unmount("project");
		FileSystem::Unmount("engine");

		// MemTag::Editor must be 0 in a player
		MemoryManager::LogReport();

		LogManager::Terminate();
		JobSystem::Terminate();
		if (!options.IsTestRun()) {
			Application::ShowErrorDialog(failure.title, failure.text);
		}
		return exitCode;
	}

} //namespace Shalltear
