#include "Web/WebToolsFlow.h"

#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/UI/UISystem.h"

#include "Shalltear/Editor/EditorTasks.h"

#include "BuildIssueActions.h"
#include "Platform/EditorPlatform.h"
#include "SceneFileFlows.h"
#include "Web/WebShaderTranslator.h"

#include <filesystem>
#include <format>

namespace Shalltear::WebToolsFlow {

	namespace {

		namespace fs = std::filesystem;

		constexpr u64 MEGABYTE = 1000ull * 1000ull;

		u64 Megabytes(u64 bytes) {
			return (bytes + MEGABYTE - 1) / MEGABYTE;
		}

		str EmscriptenFolder(const Options& options) {
			return std::format("{}/emscripten/{}/emscripten", options.discovery.cacheRoot, options.versions.emscripten);
		}

	} // anonymous namespace

	bool GetDefaultOptions(Options& out, str& error) {
		out = Options{};
		str checkout;
		if (!WebToolchain::LoadVersions(out.versions, checkout, error)) {
			return false;
		}
		out.discovery = WebToolchain::GetDefaultDiscovery(checkout);
		return true;
	}

	Flow::Flow(Options options)
		: _options(std::move(options)) {}

	Flow::~Flow() {
		if (!IsFinished() && _state != State::Idle) {
			Cancel();
		}
	}

	bool Flow::IsFinished() const {
		return _state == State::Done || _state == State::Declined || _state == State::Failed || _state == State::Cancelled;
	}

	void Flow::Fail(str message) {
		_error = std::move(message);
		_state = State::Failed;
	}

	void Flow::Start() {
		if (_state != State::Idle) {
			return;
		}
		if (WebToolchain::Discover(_options.versions, _options.discovery).IsComplete()) {
			_state = State::Done;
			return;
		}
		if (_options.discovery.cacheRoot.empty()) {
			Fail("no user data folder to download the Web tools into");
			return;
		}
		_missing = WebToolchain::GetMissingTools(WebToolchain::Discover(_options.versions, _options.discovery.cacheRoot));
		_state = _missing.empty() ? State::Done : State::AwaitingAnswer;
	}

	void Flow::Accept() {
		if (_state != State::AwaitingAnswer) {
			return;
		}
		ToolArchives::Options options;
		options.workRoot = _options.discovery.cacheRoot;
		options.curl = _options.curl;
		options.tar = _options.tar;
		options.doneText = "Web tools are ready";
		for (WebToolchain::Tool tool : _missing) {
			options.items.push_back(WebToolchain::MakeItem(_options.versions, tool, _options.discovery.cacheRoot));
		}
		options.done = [versions = _options.versions, root = _options.discovery.cacheRoot](str& error) {
			return WebToolchain::WriteEmscriptenConfig(versions, root, error);
		};
		_acquire = std::make_unique<ToolArchives::Acquire>(std::move(options));
		_state = State::Acquiring;
		_acquire->Start();
	}

	void Flow::BeginCheck() {
		const WebToolchain::Discovery discovery = WebToolchain::Discover(_options.versions, _options.discovery.cacheRoot);
		const str python = EditorPlatform::GetHostPlatformName() == "Windows" ? WebToolchain::FindPython(discovery) : EditorPlatform::FindSystemTool("python3");
		const str folder = EmscriptenFolder(_options);
		if (python.empty()) {
			Fail(std::format("no Python to check Emscripten in '{}'", folder));
			return;
		}
		const ChildVariable variables[] = {{"EM_CONFIG", folder + "/.emscripten"}, {"EMSDK_PYTHON", python}};
		const str command = std::format("{} -E {} --check", QuoteCommandArgument(python), QuoteCommandArgument(folder + "/emcc.py"));
		if (!_check.Start(command, _options.discovery.cacheRoot, variables)) {
			Fail(std::format("couldn't start {}", command));
			return;
		}
		_state = State::Checking;
	}

	void Flow::Pump() {
		switch (_state) {
		case State::Acquiring: {
			_acquire->Pump();
			if (!_acquire->IsFinished()) {
				return;
			}
			const ToolArchives::Status& status = _acquire->GetStatus();
			if (status.step == ToolArchives::Step::Done) {
				if (_options.check) {
					BeginCheck();
				} else {
					_state = State::Done;
				}
			} else if (status.step == ToolArchives::Step::Cancelled) {
				_state = State::Cancelled;
			} else {
				Fail(status.error);
			}
			return;
		}
		case State::Checking: {
			i32 exitCode = 0;
			if (!_check.TryFinish(exitCode)) {
				return;
			}
			Vector<str> lines{GetMemoryResource(MemTag::Editor)};
			_check.DrainLines(lines);
			std::error_code ec;
			if (exitCode != 0 || !fs::is_regular_file(fs::path(EmscriptenFolder(_options)) / "cache" / "sanity.txt", ec)) {
				Fail(std::format("Emscripten in '{}' failed its check (exit {}): {}", EmscriptenFolder(_options), exitCode,
								 lines.empty() ? str("no output") : lines.back()));
				return;
			}
			_state = State::Done;
			return;
		}
		default:
			return;
		}
	}

	void Flow::Decline() {
		if (_state == State::AwaitingAnswer) {
			_state = State::Declined;
		}
	}

	void Flow::Cancel() {
		switch (_state) {
		case State::AwaitingAnswer:
			_state = State::Declined;
			return;
		case State::Acquiring:
			_acquire->Cancel();
			_state = State::Cancelled;
			return;
		case State::Checking:
			_check.Kill();
			_state = State::Cancelled;
			return;
		default:
			return;
		}
	}

	str Flow::DescribeFetch() const {
		u64 download = 0;
		u64 disk = 0;
		for (WebToolchain::Tool tool : _missing) {
			const WebToolchain::HostArchive& archive = WebToolchain::GetArchive(_options.versions, tool);
			download += archive.archive.size;
			disk += archive.kept > 0 ? archive.kept : archive.archive.size;
			if (tool == WebToolchain::Tool::Tint) {
				download += _options.versions.dawnLicense.size;
			}
		}
		return std::format("Web builds need tools missing on this computer ({} MB to download, {} MB on disk).", Megabytes(download), Megabytes(disk));
	}

	str Flow::DescribeTools() const {
		str out;
		for (WebToolchain::Tool tool : _missing) {
			const WebToolchain::HostArchive& archive = WebToolchain::GetArchive(_options.versions, tool);
			out += std::format("{} {} ({} MB)\n", WebToolchain::GetToolName(tool), WebToolchain::GetRequiredVersion(_options.versions, tool),
							   Megabytes(archive.archive.size));
		}
		return out + std::format("\nDownloaded into {}", _options.discovery.cacheRoot);
	}

	str Flow::DescribeStep() const {
		switch (_state) {
		case State::AwaitingAnswer:
			return "Waiting for an answer about the Web tools";
		case State::Acquiring:
			return _acquire->DescribeStep();
		case State::Checking:
			return std::format("Checking Emscripten {}", _options.versions.emscripten);
		case State::Done:
			return "Web tools are ready";
		case State::Declined:
			return "Web tools weren't downloaded";
		case State::Failed:
			return _error;
		case State::Cancelled:
			return "Web tools download cancelled";
		default:
			return {};
		}
	}

	std::optional<f32> Flow::GetFraction() const {
		if (_state != State::Acquiring || !_acquire) {
			return std::nullopt;
		}
		const ToolArchives::Status& status = _acquire->GetStatus();
		if (status.step != ToolArchives::Step::Downloading || status.bytesTotal == 0) {
			return std::nullopt;
		}
		return static_cast<f32>(static_cast<f64>(status.bytesDone) / static_cast<f64>(status.bytesTotal));
	}

	namespace {

		std::unique_ptr<Flow> _flow;
		Handle<Window> _window;
		Handle<Window> _dialogWindow;
		u64 _task = 0;
		bool _asked = false;
		bool _stageRegistered = false;
		const char OWNER = 0;

		UI::Context* DialogContext() {
			if (UI::Context* context = UISystem::GetContext(_window)) {
				return context;
			}
			UI::Context* found = nullptr;
			UISystem::ForEachContext([&found](Handle<Window>, UI::Context& candidate) {
				if (!found) {
					found = &candidate;
				}
			});
			return found;
		}

		Handle<Window> WindowOf(const UI::Context& context) {
			Handle<Window> found;
			UISystem::ForEachContext([&found, &context](Handle<Window> window, UI::Context& candidate) {
				if (!found.IsValid() && &candidate == &context) {
					found = window;
				}
			});
			return found;
		}

		void EndTask() {
			if (_task != 0) {
				EditorTasks::End(_task);
				_task = 0;
			}
		}

		void Finish() {
			EndTask();
			switch (_flow->GetState()) {
			case State::Done:
				WebShaderTranslator::Install();
				SLT_LOG_INFO("Build", "Web tools are ready in '{}'", _flow->GetCacheRoot());
				break;
			case State::Declined:
			case State::Cancelled:
				SLT_LOG_WARN("Build", "{}", _flow->DescribeStep());
				break;
			default:
				SLT_LOG_ERROR("Build", "{}", _flow->DescribeStep());
				break;
			}
			_flow.reset();
			BuildIssueActions::NotifyFinished();
		}

		void PumpStage(const FrameStageArgs&, void*) {
			if (!_flow) {
				return;
			}
			_flow->Pump();
			if (_flow->IsFinished()) {
				Finish();
				return;
			}
			if (_flow->GetState() == State::AwaitingAnswer) {
				EndTask();
				if (_asked && !UISystem::GetContext(_dialogWindow)) {
					_asked = false;
				}
				UI::Context* context = _asked ? nullptr : DialogContext();
				if (context) {
					_asked = true;
					_dialogWindow = WindowOf(*context);
					SceneFileFlows::OpenDocumentPopup(*context, _flow->DescribeFetch(), _flow->DescribeTools(), "Download", []() {
						if (_flow) {
							_flow->Accept();
						} }, "Not Now", []() {
						if (_flow) {
							_flow->Decline();
						} });
				}
				return;
			}
			if (_task == 0) {
				_task = EditorTasks::Begin({_flow->DescribeStep(), []() {
												if (_flow) {
													_flow->Cancel();
												}
											}},
										   &OWNER);
			}
			EditorTasks::Report(_task, _flow->DescribeStep(), _flow->GetFraction());
		}

	} // anonymous namespace

	void Begin(UI::Context& context) {
		if (_flow) {
			SLT_LOG_INFO("Build", "{}", _flow->DescribeStep());
			return;
		}
		Options options;
		str error;
		if (!GetDefaultOptions(options, error)) {
			SLT_LOG_ERROR("Build", "{}", error);
			return;
		}
		_window = WindowOf(context);
		_asked = false;
		_flow = std::make_unique<Flow>(std::move(options));
		_flow->Start();
		if (!_stageRegistered) {
			_stageRegistered = FrameStages::Register(FrameStage::EndFrame, FrameStagePosition::Normal, &PumpStage, nullptr, &OWNER);
		}
	}

	bool IsBusy() {
		return _flow != nullptr;
	}

	void Shutdown() {
		_flow.reset();
		EndTask();
		if (_stageRegistered) {
			FrameStages::UnregisterOwnedBy(&OWNER);
			_stageRegistered = false;
		}
		_window = {};
		_dialogWindow = {};
	}

} // namespace Shalltear::WebToolsFlow
