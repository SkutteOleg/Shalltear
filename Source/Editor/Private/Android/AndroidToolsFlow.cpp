#include "Android/AndroidToolsFlow.h"

#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/UI/UISystem.h"

#include "Shalltear/Editor/EditorTasks.h"

#include "BuildIssueActions.h"
#include "SceneFileFlows.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <thread>

namespace Shalltear::AndroidToolsFlow {

	namespace {

		namespace fs = std::filesystem;

		constexpr u64 MEGABYTE = 1000ull * 1000ull;

		void RemoveTree(const str& path) {
			std::error_code ec;
			if (!path.empty()) {
				fs::remove_all(fs::path{path}, ec);
			}
		}

		str HostOf(std::string_view url) {
			const size_t scheme = url.find("://");
			const std::string_view rest = scheme == std::string_view::npos ? url : url.substr(scheme + 3);
			return str(rest.substr(0, rest.find('/')));
		}

	} // anonymous namespace

	bool GetDefaultOptions(Options& out, str& error) {
		out = Options{};
		if (!AndroidToolchain::LoadVersions(out.versions, out.discovery, error)) {
			return false;
		}
		std::error_code ec;
		const fs::path temporary = fs::temp_directory_path(ec);
		if (ec) {
			error = std::format("no temporary folder for Google's repository manifest ({})", ec.message());
			return false;
		}
		const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
		out.workFolder = (temporary / std::format("shalltear_android_license_{}", stamp)).generic_string();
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
		_missing = AndroidToolchain::GetMissingComponents(AndroidToolchain::Discover(_options.versions, _options.discovery));
		if (_missing.empty()) {
			_state = State::Done;
			return;
		}
		if (_options.discovery.cacheRoot.empty()) {
			Fail("no user data folder to download the Android tools into");
			return;
		}
		_state = State::ReadingLicense;
		_license.Start(_options.workFolder, _options.versions.licenseId, _options.curl, _options.manifestURL);
	}

	void Flow::Pump() {
		switch (_state) {
		case State::ReadingLicense: {
			_license.Pump();
			if (!_license.IsFinished()) {
				return;
			}
			RemoveTree(_options.workFolder);
			if (!_license.GetError().empty()) {
				Fail(_license.GetError());
				return;
			}
			if (const str change = AndroidToolchain::DescribeLicenseChange(_options.versions, _license.GetText()); !change.empty()) {
				SLT_LOG_WARN("Build", "{}", change);
			}
			_state = State::AwaitingAnswer;
			return;
		}
		case State::Acquiring: {
			_acquire->Pump();
			if (!_acquire->IsFinished()) {
				return;
			}
			const AndroidToolchain::AcquireStatus& status = _acquire->GetStatus();
			if (status.step == AndroidToolchain::Step::Done) {
				_state = State::Done;
			} else if (status.step == AndroidToolchain::Step::Cancelled) {
				_state = State::Cancelled;
			} else {
				Fail(status.error);
			}
			return;
		}
		default:
			return;
		}
	}

	void Flow::Accept() {
		if (_state != State::AwaitingAnswer) {
			return;
		}
		AndroidToolchain::AcquireOptions options;
		options.versions = _options.versions;
		options.cacheRoot = _options.discovery.cacheRoot;
		options.curl = _options.curl;
		options.tar = _options.tar;
		options.components = _missing;
		options.licenseHash = AndroidToolchain::GetAcceptanceHash(_license.GetText());
		_acquire = std::make_unique<AndroidToolchain::Acquire>(std::move(options));
		_state = State::Acquiring;
		_acquire->Start();
	}

	void Flow::Decline() {
		if (_state == State::AwaitingAnswer) {
			_state = State::Declined;
		}
	}

	void Flow::Cancel() {
		switch (_state) {
		case State::ReadingLicense:
			_license.Cancel();
			RemoveTree(_options.workFolder);
			_state = State::Cancelled;
			return;
		case State::AwaitingAnswer:
			_state = State::Declined;
			return;
		case State::Acquiring:
			_acquire->Cancel();
			_state = State::Cancelled;
			return;
		default:
			return;
		}
	}

	str Flow::DescribeFetch() const {
		str names;
		u64 bytes = 0;
		Vector<str> hosts{GetMemoryResource(MemTag::Editor)};
		for (AndroidToolchain::Component component : _missing) {
			const AndroidToolchain::Archive& archive = AndroidToolchain::GetArchive(_options.versions, component);
			names += std::format("{}{} {}", names.empty() ? "" : ", ", AndroidToolchain::GetComponentName(component),
								 AndroidToolchain::GetRequiredVersion(_options.versions, component));
			bytes += archive.size;
			const str host = HostOf(archive.url);
			if (std::find(hosts.begin(), hosts.end(), host) == hosts.end()) {
				hosts.push_back(host);
			}
		}
		str from;
		for (size_t index = 0; index < hosts.size(); ++index) {
			if (index > 0) {
				from += index + 1 == hosts.size() ? " and " : ", ";
			}
			from += hosts[index];
		}
		return std::format("Download {} ({} MB from {})?", names, (bytes + MEGABYTE / 2) / MEGABYTE, from);
	}

	str Flow::DescribeStep() const {
		switch (_state) {
		case State::ReadingLicense:
			return "Reading Google's Android SDK license";
		case State::AwaitingAnswer:
			return "Waiting for the license answer";
		case State::Acquiring:
			return _acquire->DescribeStep();
		case State::Done:
			return "Android tools are ready";
		case State::Declined:
			return "Android tools weren't downloaded (license declined)";
		case State::Failed:
			return _error;
		case State::Cancelled:
			return "Android tools download cancelled";
		default:
			return {};
		}
	}

	std::optional<f32> Flow::GetFraction() const {
		const AndroidToolchain::AcquireStatus* status = GetAcquireStatus();
		if (!status || status->step != AndroidToolchain::Step::Downloading || status->bytesTotal == 0) {
			return std::nullopt;
		}
		return static_cast<f32>(static_cast<f64>(status->bytesDone) / static_cast<f64>(status->bytesTotal));
	}

	const AndroidToolchain::AcquireStatus* Flow::GetAcquireStatus() const {
		return _state == State::Acquiring && _acquire ? &_acquire->GetStatus() : nullptr;
	}

	bool AcquireMissing(str& error) {
		Options options;
		if (!GetDefaultOptions(options, error)) {
			return false;
		}
		const AndroidToolchain::Discovery discovery = AndroidToolchain::Discover(options.versions, options.discovery);
		if (AndroidToolchain::GetMissingComponents(discovery).empty()) {
			return true;
		}
		if (!AndroidToolchain::IsLicenseAccepted()) {
			error = std::format("Android tools are missing: {}. Run again with --accept-android-sdk-license after reading {}.",
								AndroidToolchain::DescribeMissing(discovery), AndroidToolchain::LicenseURL);
			return false;
		}
		SLT_LOG_INFO("Build", "fetching Android tools into '{}' (license accepted with --accept-android-sdk-license, {})", options.discovery.cacheRoot,
					 AndroidToolchain::LicenseURL);
		Flow flow(std::move(options));
		flow.Start();
		AndroidToolchain::Step step = AndroidToolchain::Step::Idle;
		AndroidToolchain::Component component = AndroidToolchain::Component::Count;
		while (!flow.IsFinished()) {
			flow.Pump();
			if (flow.GetState() == State::AwaitingAnswer) {
				flow.Accept();
			}
			const AndroidToolchain::AcquireStatus* status = flow.GetAcquireStatus();
			if (status && (status->step != step || status->component != component)) {
				step = status->step;
				component = status->component;
				SLT_LOG_INFO("Build", "{}", flow.DescribeStep());
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		if (flow.GetState() != State::Done) {
			error = flow.DescribeStep();
			return false;
		}
		SLT_LOG_INFO("Build", "Android tools are ready in '{}'", flow.GetCacheRoot());
		return true;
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
				SLT_LOG_INFO("Build", "Android tools are ready in '{}'", _flow->GetCacheRoot());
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
					SceneFileFlows::OpenDocumentPopup(*context, _flow->DescribeFetch(), _flow->GetLicenseText(), "Accept", []() {
						if (_flow) {
							_flow->Accept();
						} }, "Decline", []() {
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

} // namespace Shalltear::AndroidToolsFlow
