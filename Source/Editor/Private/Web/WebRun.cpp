#include "Web/WebRun.h"

#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/StringUtil.h"
#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/EditorConsole.h"

#include "Android/AndroidDevices.h"
#include "EditorConfig.h"
#include "Platform/EditorPlatform.h"
#include "Targets/AndroidTarget.h"
#include "Targets/WebTarget.h"
#include "Web/WebServer.h"
#include "Web/WebSymbols.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <memory>
#include <thread>

namespace Shalltear::WebRun {

	namespace {

		constexpr std::chrono::seconds AdbDeadline{20};
		constexpr u32 PAGE_START_SECONDS = 60;

		std::unique_ptr<WebServer> _server;
		str _projectPath;
		WebSymbols::BuildSymbols _symbols;
		bool _stageRegistered = false;
		const char OWNER = 0;

		void PumpStage(const FrameStageArgs&, void*) {
			PumpEditor();
		}

		bool RunNow(const str& command, str& outError) {
			ChildProcess child;
			if (!child.Start(command, {})) {
				outError = std::format("couldn't start {}", command);
				return false;
			}
			const auto deadline = std::chrono::steady_clock::now() + AdbDeadline;
			i32 exitCode = 0;
			while (!child.TryFinish(exitCode)) {
				if (std::chrono::steady_clock::now() > deadline) {
					child.Kill();
					outError = std::format("{} didn't finish in {} s", command, AdbDeadline.count());
					return false;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
			}
			Vector<str> lines{GetMemoryResource(MemTag::Editor)};
			child.DrainLines(lines);
			if (exitCode != 0) {
				outError = std::format("{} failed (exit {}){}", command, exitCode, lines.empty() ? str() : ": " + lines.back());
				return false;
			}
			return true;
		}

		bool Open(const Options& options, u16 port, const str& address, str& outError) {
			if (options.device.starts_with(ChromePrefix)) {
				const AndroidTools tools = AndroidTools::Locate();
				if (tools.adb.empty()) {
					outError = "Chrome on a phone needs the Android tools (adb)";
					return false;
				}
				for (const str& command : MakeChromeCommands(tools.adb, std::string_view(options.device).substr(ChromePrefix.size()), port, address)) {
					if (!RunNow(command, outError)) {
						return false;
					}
				}
				return true;
			}
			if (!options.browser.empty()) {
				if (!StartDetachedProcess(BuildBrowserLaunchCommand(options.browser, address), options.folder)) {
					outError = std::format("couldn't start the browser '{}'", options.browser);
					return false;
				}
				return true;
			}
			if (!EditorPlatform::OpenWithDefaultApplication(address)) {
				outError = std::format("no browser opened {}", address);
				return false;
			}
			return true;
		}

		Options MakeOptions(const str& projectPath, const str& profile, const str& artifact) {
			Vector<BuildSettingDesc> schema{GetMemoryResource(MemTag::Editor)};
			BuildTargetRegistry::GetSchemaFor(WebTarget::Id, schema);
			ResolvedProfile resolved;
			BuildProfileOps::ResolveProfile(projectPath, profile, schema, resolved);
			const ResolvedSetting* browser = resolved.Find("browser");
			Options options;
			options.folder = artifact;
			options.debugFolder = BuildPipeline::GetIntermediateDirectory(projectPath, profile);
			options.browser = browser ? browser->value : str();
			options.device = GetDeviceRunner().GetChosenDevice();
			return options;
		}

		str Resolved(const str& text) {
			WebSymbols::Location location;
			return WebSymbols::Resolve(text, _symbols.names, _symbols.symbolizer, _symbols.debugFile, location) ? WebSymbols::Describe(text, location) : text;
		}

		void Print(const WebLogLine& line) {
			const str category = line.category.empty() ? str("Web") : line.category;
			const str shown = Resolved(line.text);
			const str text = line.file.empty() ? shown
							 : line.line == 0  ? std::format("{} ({})", shown, line.file)
											   : std::format("{} ({}:{})", shown, line.file, line.line);
			LogManager::Dispatch(line.level, category.c_str(), __FILE__, __LINE__, __func__, "{}", text);
		}

		class DeviceRunner final : public IBuildDeviceRunner {
		public:
			bool ListDevices(Vector<BuildDevice>& out, str& outMessage) const override {
				out.clear();
				outMessage.clear();
				out.push_back(BuildDevice{str(ThisComputer), "This computer's browser", true});
				const AndroidTools tools = AndroidTools::Locate();
				if (tools.adb.empty()) {
					return true;
				}
				Vector<AndroidDevices::Device> devices{GetMemoryResource(MemTag::Editor)};
				str error;
				if (AndroidDevices::List(tools, devices, error)) {
					for (const AndroidDevices::Device& device : devices) {
						out.push_back(BuildDevice{str(ChromePrefix) + device.serial, "Chrome on " + AndroidDevices::DescribeDevice(device),
												  device.state == AndroidDevices::DeviceState::Ready});
					}
				}
				return true;
			}

			str GetChosenDevice() const override {
				const str device = EditorConfig::ReadWebPreferences().device;
				return device.empty() ? str(ThisComputer) : device;
			}

			void ChooseDevice(std::string_view serial) const override {
				EditorConfig::WebPreferences preferences = EditorConfig::ReadWebPreferences();
				preferences.device = str(serial);
				EditorConfig::WriteWebPreferences(preferences);
			}

			bool Begin(const str& projectPath, const str& profile, const str& artifact, str& outError) const override {
				return WebRun::Begin(projectPath, profile, artifact, outError);
			}

			bool IsRunning() const override { return WebRun::IsRunning(); }

			void Stop() const override { WebRun::Stop(); }

			bool AttachDebugger(str& outError) const override {
				outError = IsRunning() ? std::format("open the browser's developer tools on {} (stepping through C++ in a Debug/Development build)",
													 PageAddress(GetPort()))
									   : str("no game is running in a browser. Start one with Build And Run.");
				return false;
			}

			int RunToEnd(const str& projectPath, const str& profile, const str& artifact, const str& serial, u32 frames) const override {
				Options options = MakeOptions(projectPath, profile, artifact);
				if (!serial.empty()) {
					options.device = serial;
				}
				if (frames > 0) {
					options.arguments = std::format("--frames {}", frames);
				}
				return WebRun::RunToEnd(options, PAGE_START_SECONDS);
			}
		};

	} // anonymous namespace

	str PageAddress(u16 port, std::string_view arguments) {
		str address = std::format("http://localhost:{}/index.html?log=1", port);
		if (!arguments.empty()) {
			address += "&args=";
		}
		for (const char c : arguments) {
			const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
			if (plain) {
				address += c;
			} else if (c == ' ') {
				address += '+';
			} else {
				address += std::format("%{:02X}", static_cast<u8>(c));
			}
		}
		return address;
	}

	str BuildBrowserLaunchCommand(const str& browser, const str& address) {
		if (EditorPlatform::GetHostPlatformName() == "MacOS") {
			std::error_code ec;
			const std::filesystem::path browserPath(browser);
			const str extension = StringUtil::ToLower(browserPath.extension().generic_string());
			if (extension == ".app" && std::filesystem::is_directory(browserPath, ec)) {
				return std::format("{} -a {} {}", QuoteCommandArgument(EditorPlatform::FindSystemTool("open")),
								   QuoteCommandArgument(browser), QuoteCommandArgument(address));
			}
		}
		return QuoteCommandArgument(browser) + " " + QuoteCommandArgument(address);
	}

	Vector<str> MakeChromeCommands(const str& adb, std::string_view serial, u16 port, std::string_view address) {
		Vector<str> out{GetMemoryResource(MemTag::Editor)};
		const str device = QuoteCommandArgument(adb) + " -s " + QuoteCommandArgument(str(serial));
		out.push_back(std::format("{} reverse tcp:{} tcp:{}", device, port, port));
		out.push_back(std::format("{} shell am start -a android.intent.action.VIEW -d {} com.android.chrome", device, QuoteCommandArgument(str(address))));
		return out;
	}

	bool Start(const Options& options, str& outError) {
		Stop();
		_server = std::make_unique<WebServer>();
		WebServer::Options server;
		server.folder = options.folder;
		server.debugFolder = options.debugFolder;
		WebSymbols::ReadBuildSymbols(options.debugFolder, options.folder, _symbols);
		if (!_server->Start(std::move(server), outError)) {
			_server.reset();
			return false;
		}
		const str address = PageAddress(_server->GetPort(), options.arguments);
		if (!Open(options, _server->GetPort(), address, outError)) {
			Stop();
			return false;
		}
		SLT_LOG_INFO("Build", "Web player at {} ({})", address, options.folder);
		return true;
	}

	bool Begin(const str& projectPath, const str& profile, const str& artifact, str& outError) {
		if (!Start(MakeOptions(projectPath, profile, artifact), outError)) {
			return false;
		}
		_projectPath = projectPath;
		if (!_stageRegistered) {
			_stageRegistered = FrameStages::Register(FrameStage::EndFrame, FrameStagePosition::Normal, &PumpStage, nullptr, &OWNER);
		}
		return true;
	}

	bool IsRunning() {
		return _server && _server->IsRunning();
	}

	u16 GetPort() {
		return _server ? _server->GetPort() : 0;
	}

	void Stop() {
		if (!_server) {
			return;
		}
		PumpEditor();
		if (_server) {
			_server->Stop();
			SLT_LOG_INFO("Build", "the Web player's server on port {} stopped", _server->GetPort());
			_server.reset();
		}
	}

	void PumpEditor() {
		if (!_server) {
			return;
		}
		Vector<WebLogLine> lines{GetMemoryResource(MemTag::Editor)};
		_server->TakeLines(lines);
		for (const WebLogLine& line : lines) {
			ConsoleOrigin origin;
			origin.file = line.file.empty() || _projectPath.empty() ? str() : AndroidDevices::ResolveOrigin(_projectPath, line.file);
			origin.line = origin.file.empty() ? 0 : line.line;
			const str text = Resolved(line.text);
			EditorConsole::Push(line.level, line.category.empty() ? std::string_view("Web") : std::string_view(line.category), text, origin);
		}
		if (const str reason = _server->TakeAbort(); !reason.empty()) {
			SLT_LOG_ERROR("Build", "the game in the browser stopped: {}", reason);
			_server->Stop();
			_server.reset();
			return;
		}
		if (const std::optional<i32> code = _server->TakeExitCode()) {
			SLT_LOG_INFO("Build", "the game in the browser exited with code {}", *code);
			_server->Stop();
			_server.reset();
		}
	}

	void Shutdown() {
		if (_server) {
			_server->Stop();
			_server.reset();
		}
		if (_stageRegistered) {
			FrameStages::UnregisterOwnedBy(&OWNER);
			_stageRegistered = false;
		}
	}

	int RunToEnd(const Options& options, u32 startSeconds) {
		str error;
		if (!Start(options, error)) {
			SLT_LOG_ERROR("Build", "{}", error);
			return 1;
		}
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(startSeconds);
		Vector<WebLogLine> lines{GetMemoryResource(MemTag::Editor)};
		int result = 1;
		while (true) {
			const str reason = _server->TakeAbort();
			const std::optional<i32> code = _server->TakeExitCode();
			lines.clear();
			_server->TakeLines(lines);
			for (const WebLogLine& line : lines) {
				Print(line);
			}
			if (!reason.empty()) {
				SLT_LOG_ERROR("Build", "the game in the browser stopped: {}", reason);
				break;
			}
			if (code) {
				SLT_LOG_INFO("Build", "the game in the browser exited with code {}", *code);
				result = *code;
				break;
			}
			if (_server->GetRequestCount() == 0 && std::chrono::steady_clock::now() > deadline) {
				SLT_LOG_ERROR("Build", "no browser loaded {} in {} s", PageAddress(_server->GetPort(), options.arguments), startSeconds);
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		_server->Stop();
		_server.reset();
		return result;
	}

	const IBuildDeviceRunner& GetDeviceRunner() {
		static const DeviceRunner runner;
		return runner;
	}

} // namespace Shalltear::WebRun
