#include "iOS/iOSDevices.h"

#include "Platform/EditorPlatform.h"
#include "Targets/iOSTarget.h"
#include "ZipWriter.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Reflection.h"
#include "Shalltear/Core/Serialization/JSON.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/StringUtil.h"
#include "Shalltear/Core/Time.h"

#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/EditorConsole.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <compare>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <system_error>
#include <thread>

namespace Shalltear::iOSDevices {

	struct DevicePreferences {
		SLT_REFLECT_VALUE(DevicePreferences)
		SLT_REFLECT_CONSTRUCTIBLE()
		SLT_REFLECT_FIELD(device)
		SLT_END_REFLECT()

		str device;
	};

	namespace {

		namespace fs = std::filesystem;

		constexpr u32 COMMAND_TIMEOUT_SECONDS = 30;
		constexpr u32 BOOT_TIMEOUT_SECONDS = 120;
		constexpr u32 INSTALL_TIMEOUT_SECONDS = 120;
		constexpr u32 DEFAULT_RUN_TIMEOUT_SECONDS = 300;
		constexpr std::string_view SimRuntimePrefix = "com.apple.CoreSimulator.SimRuntime.iOS-";
		constexpr std::string_view NoDeviceMessage =
			"no iOS Simulator or connected iOS device was found. Open Xcode to install an iOS Simulator runtime or connect a paired device.";

		DevicePreferences* PreferencesCategory() {
			return Settings::DeclareCategory<DevicePreferences>("Editor/iOS", SettingScope::User);
		}

		str ReadChosenDevice() {
			const DevicePreferences* live = PreferencesCategory();
			return live ? live->device : str();
		}

		void WriteChosenDevice(std::string_view identifier) {
			DevicePreferences* live = PreferencesCategory();
			if (!live) {
				return;
			}
			live->device = str(identifier);
			Settings::Save();
		}

		bool RunCapture(const str& commandLine, const str& workingDirectory, u32 timeoutSeconds, str& outOutput, i32& outExitCode) {
			outOutput.clear();
			outExitCode = -1;
			ChildProcess process;
			if (!process.Start(commandLine, workingDirectory)) {
				outOutput = "couldn't start process: " + commandLine;
				return false;
			}
			Vector<str> lines{GetMemoryResource(MemTag::Editor)};
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeoutSeconds);
			bool finished = false;
			while (!(finished = process.TryFinish(outExitCode)) && std::chrono::steady_clock::now() < deadline) {
				process.DrainLines(lines);
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			if (!finished) {
				process.Kill();
			}
			process.DrainLines(lines);
			for (const str& line : lines) {
				outOutput += line + "\n";
			}
			if (!finished) {
				outOutput += std::format("(timed out after {} s)", timeoutSeconds);
				return false;
			}
			return outExitCode == 0;
		}

		struct RuntimeVersionKey {
			u32 major = 0;
			u32 minor = 0;
			u32 patch = 0;

			auto operator<=>(const RuntimeVersionKey&) const = default;
		};

		RuntimeVersionKey ParseVersionKey(std::string_view version) {
			RuntimeVersionKey key;
			u32* fields[3] = {&key.major, &key.minor, &key.patch};
			size_t pos = 0;
			for (u32* field : fields) {
				if (pos >= version.size()) {
					break;
				}
				const size_t dot = version.find('.', pos);
				const std::string_view part = dot == std::string_view::npos ? version.substr(pos) : version.substr(pos, dot - pos);
				u32 parsed = 0;
				const auto [end, ec] = std::from_chars(part.data(), part.data() + part.size(), parsed);
				if (ec == std::errc{} && end == part.data() + part.size()) {
					*field = parsed;
				}
				if (dot == std::string_view::npos) {
					break;
				}
				pos = dot + 1;
			}
			return key;
		}

		bool IsBetterSimulator(const Device& candidate, const Device& current) {
			const bool candidateBooted = candidate.state == "Booted";
			const bool currentBooted = current.state == "Booted";
			if (candidateBooted != currentBooted) {
				return candidateBooted;
			}
			const RuntimeVersionKey candidateVersion = ParseVersionKey(candidate.runtimeVersion);
			const RuntimeVersionKey currentVersion = ParseVersionKey(current.runtimeVersion);
			if (candidateVersion != currentVersion) {
				return candidateVersion > currentVersion;
			}
			const bool candidatePhone = candidate.name.find("iPhone") != str::npos;
			const bool currentPhone = current.name.find("iPhone") != str::npos;
			return candidatePhone && !currentPhone;
		}

		str ParseRuntimeVersion(std::string_view key) {
			const size_t at = key.find(SimRuntimePrefix);
			if (at == std::string_view::npos) {
				return {};
			}
			str version(key.substr(at + SimRuntimePrefix.size()));
			for (char& ch : version) {
				if (ch == '-') {
					ch = '.';
				}
			}
			return version;
		}

		str MakeTempJSONPath() {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			const fs::path path = fs::temp_directory_path() /
								  std::format("shalltear_ios_devices_{}_{}.json", stamp, counter.fetch_add(1));
			return path.generic_string();
		}

		bool IsSafeRelativeZipEntry(std::string_view name) {
			if (name.empty() || name.front() == '/' || name.find('\\') != std::string_view::npos) {
				return false;
			}
			size_t pos = 0;
			while (pos < name.size()) {
				const size_t slash = name.find('/', pos);
				const std::string_view part = slash == std::string_view::npos ? name.substr(pos) : name.substr(pos, slash - pos);
				if (part.empty() || part == "." || part == "..") {
					return false;
				}
				if (slash == std::string_view::npos) {
					break;
				}
				pos = slash + 1;
			}
			return true;
		}

		bool ResolveAppBundle(const str& artifactPath, const str& workDir, str& outAppPath, str& outError) {
			std::error_code ec;
			const fs::path artifact(artifactPath);
			if (fs::is_directory(artifact, ec) && artifact.extension() == ".app") {
				outAppPath = artifact.generic_string();
				return true;
			}
			ec.clear();
			if (fs::is_regular_file(artifact, ec) && artifact.extension() == ".ipa") {
				return iOSDevices::ExtractAppFromIpa(artifact.generic_string(), workDir + "/ipa-extract", outAppPath, outError);
			}
			outError = std::format("'{}' is neither an iOS .app bundle nor an .ipa archive", artifactPath);
			return false;
		}

		void AppendQuotedArgs(str& commandLine, std::string_view arguments) {
			size_t pos = 0;
			while (pos < arguments.size()) {
				while (pos < arguments.size() && (arguments[pos] == ' ' || arguments[pos] == '\t')) {
					++pos;
				}
				if (pos >= arguments.size()) {
					break;
				}
				str token;
				bool inQuotes = false;
				char quoteChar = 0;
				while (pos < arguments.size()) {
					const char ch = arguments[pos];
					if (!inQuotes && (ch == ' ' || ch == '\t')) {
						break;
					}
					if (!inQuotes && (ch == '"' || ch == '\'')) {
						inQuotes = true;
						quoteChar = ch;
						++pos;
						continue;
					}
					if (inQuotes && ch == quoteChar) {
						inQuotes = false;
						++pos;
						continue;
					}
					token.push_back(ch);
					++pos;
				}
				if (!token.empty()) {
					commandLine += " " + QuoteCommandArgument(token);
				}
			}
		}

		str XcrunTool() {
			return QuoteCommandArgument(EditorPlatform::FindSystemTool("xcrun"));
		}

		bool PrepareAndInstall(const Device& device, const str& appPath, const str& bundleId, const str& workDir, str& outError) {
			const str xcrun = XcrunTool();
			str output;
			i32 exitCode = 0;
			if (device.kind == DeviceKind::Simulator) {
				if (device.state != "Booted") {
					RunCapture(xcrun + " simctl boot " + QuoteCommandArgument(device.udid), workDir, COMMAND_TIMEOUT_SECONDS, output, exitCode);
					if (!RunCapture(xcrun + " simctl bootstatus " + QuoteCommandArgument(device.udid) + " -b", workDir, BOOT_TIMEOUT_SECONDS, output, exitCode)) {
						outError = std::format("couldn't boot Simulator '{}': {}", device.name, StringUtil::Trim(output));
						return false;
					}
				}
				RunCapture(std::format("{} simctl terminate {} {}", xcrun, QuoteCommandArgument(device.udid), QuoteCommandArgument(bundleId)),
						   workDir, COMMAND_TIMEOUT_SECONDS, output, exitCode);
				if (!RunCapture(std::format("{} simctl install {} {}", xcrun, QuoteCommandArgument(device.udid), QuoteCommandArgument(appPath)),
								workDir, INSTALL_TIMEOUT_SECONDS, output, exitCode)) {
					outError = std::format("simctl install failed on '{}': {}", device.name, StringUtil::Trim(output));
					return false;
				}
				return true;
			}
			if (!RunCapture(std::format("{} devicectl device install app --device {} {}", xcrun, QuoteCommandArgument(device.identifier),
										QuoteCommandArgument(appPath)),
							workDir, INSTALL_TIMEOUT_SECONDS, output, exitCode)) {
				outError = std::format("devicectl install failed on '{}': {}", device.name, StringUtil::Trim(output));
				return false;
			}
			return true;
		}

		str BuildLaunchCommand(const Device& device, const str& bundleId, const str& launchArguments) {
			const str xcrun = XcrunTool();
			str command;
			if (device.kind == DeviceKind::Simulator) {
				command = std::format("{} simctl launch --console-pty {} {}", xcrun, QuoteCommandArgument(device.udid),
									  QuoteCommandArgument(bundleId));
			} else {
				command = std::format("{} devicectl device process launch --console --terminate-existing --device {} -- {}",
									  xcrun, QuoteCommandArgument(device.identifier), QuoteCommandArgument(bundleId));
			}
			if (!launchArguments.empty()) {
				AppendQuotedArgs(command, launchArguments);
			}
			return command;
		}

		struct ActiveRun {
			Device device;
			str bundleId;
			str workDir;
			ChildProcess process;
		};

		std::unique_ptr<ActiveRun> _activeRun;
		bool _stageRegistered = false;
		const char STAGE_OWNER = 0;

		void PumpActiveRun(const FrameStageArgs&, void*) {
			if (!_activeRun) {
				return;
			}
			Vector<str> lines{GetMemoryResource(MemTag::Editor)};
			_activeRun->process.DrainLines(lines);
			for (const str& line : lines) {
				if (!line.empty()) {
					EditorConsole::Push(LogLevel::Info, "iOS", line, {});
				}
			}
			i32 exitCode = 0;
			if (!_activeRun->process.TryFinish(exitCode)) {
				return;
			}
			lines.clear();
			_activeRun->process.DrainLines(lines);
			for (const str& line : lines) {
				if (!line.empty()) {
					EditorConsole::Push(LogLevel::Info, "iOS", line, {});
				}
			}
			if (exitCode == 0) {
				SLT_LOG_INFO("iOS", "the game on '{}' exited with code 0", _activeRun->device.name);
			} else {
				SLT_LOG_ERROR("iOS", "the game on '{}' exited with code {}", _activeRun->device.name, exitCode);
			}
			_activeRun.reset();
		}

		bool ResolveTargetSettings(const str& projectPath, const str& profileName, str& outBundleId, bool& outSimulator, str& outLaunchArguments) {
			Vector<BuildSettingDesc> schema{GetMemoryResource(MemTag::Editor)};
			BuildTargetRegistry::GetSchemaFor(iOSTarget::Id, schema);
			ResolvedProfile resolved;
			BuildProfileOps::ResolveProfile(projectPath, profileName, schema, resolved);
			outBundleId = iOSTarget::ResolveBundleIdentifier(projectPath, resolved);
			const ResolvedSetting* sdk = resolved.Find("targetSDK");
			outSimulator = sdk && sdk->value == "Simulator";
			const ResolvedSetting* args = resolved.Find("launchArguments");
			outLaunchArguments = args ? args->value : str();
			return true;
		}

		class iOSDeviceRunner final : public IBuildDeviceRunner {
		public:
			bool ListDevices(Vector<BuildDevice>& out, str& outMessage) const override {
				out.clear();
				outMessage.clear();
				Vector<Device> devices{GetMemoryResource(MemTag::Editor)};
				if (!iOSDevices::ListDevices(devices, outMessage)) {
					return false;
				}
				for (const Device& device : devices) {
					out.push_back(BuildDevice{device.identifier, DescribeDevice(device), device.ready});
				}
				if (out.empty()) {
					outMessage = str(NoDeviceMessage);
				}
				return true;
			}

			str GetChosenDevice() const override { return ReadChosenDevice(); }

			void ChooseDevice(std::string_view serial) const override { WriteChosenDevice(serial); }

			bool Begin(const str& projectPath, const str& profile, const str& artifact, str& outError) const override {
				if (_activeRun) {
					outError = std::format("a game is already running on '{}'. Stop it first.", _activeRun->device.name);
					return false;
				}
				if (EditorPlatform::GetHostPlatformName() != "MacOS") {
					outError = "running on iOS devices or Simulators requires a macOS host";
					return false;
				}
				str bundleId;
				bool preferSimulator = false;
				str launchArguments;
				ResolveTargetSettings(projectPath, profile, bundleId, preferSimulator, launchArguments);

				Vector<Device> devices{GetMemoryResource(MemTag::Editor)};
				if (!iOSDevices::ListDevices(devices, outError)) {
					return false;
				}
				Device chosen;
				if (!iOSDevices::ChooseDevice(devices, ReadChosenDevice(), preferSimulator, chosen, outError)) {
					return false;
				}

				const str workDir = projectPath + "/Library/Player/" + profile + "/run";
				std::error_code ec;
				fs::create_directories(fs::path(workDir), ec);
				str appPath;
				if (!ResolveAppBundle(artifact, workDir, appPath, outError)) {
					return false;
				}
				if (!PrepareAndInstall(chosen, appPath, bundleId, workDir, outError)) {
					return false;
				}
				if (chosen.kind == DeviceKind::Simulator) {
					// simctl boots simulators headlessly; open Simulator.app so the user sees the running game
					str openOutput;
					i32 openExit = 0;
					RunCapture(BuildOpenSimulatorCommand(chosen.udid), workDir, COMMAND_TIMEOUT_SECONDS, openOutput, openExit);
				}

				auto run = std::make_unique<ActiveRun>();
				run->device = chosen;
				run->bundleId = bundleId;
				run->workDir = workDir;
				const str command = BuildLaunchCommand(chosen, bundleId, launchArguments);
				if (!run->process.Start(command, workDir)) {
					outError = "couldn't launch iOS app via: " + command;
					return false;
				}
				_activeRun = std::move(run);
				if (!_stageRegistered) {
					_stageRegistered = FrameStages::Register(FrameStage::EndFrame, FrameStagePosition::Normal, &PumpActiveRun, nullptr, &STAGE_OWNER);
				}
				return true;
			}

			bool IsRunning() const override { return _activeRun != nullptr; }

			void Stop() const override {
				if (!_activeRun) {
					return;
				}
				_activeRun->process.Kill();
				if (_activeRun->device.kind == DeviceKind::Simulator) {
					str output;
					i32 exitCode = 0;
					RunCapture(std::format("{} simctl terminate {} {}", XcrunTool(), QuoteCommandArgument(_activeRun->device.udid),
										   QuoteCommandArgument(_activeRun->bundleId)),
							   _activeRun->workDir, COMMAND_TIMEOUT_SECONDS, output, exitCode);
				}
				_activeRun.reset();
			}

			bool AttachDebugger(str& outError) const override {
				outError = "Open the exported Xcode project (exportXcodeProject = true) or attach lldb directly to debug on iOS.";
				return false;
			}

			int RunToEnd(const str& projectPath, const str& profile, const str& artifact, const str& serial, u32 frames) const override {
				if (EditorPlatform::GetHostPlatformName() != "MacOS") {
					SLT_LOG_ERROR("iOS", "running on iOS requires a macOS host");
					return 1;
				}
				str bundleId;
				bool preferSimulator = false;
				str launchArguments;
				ResolveTargetSettings(projectPath, profile, bundleId, preferSimulator, launchArguments);
				if (frames > 0) {
					launchArguments += (launchArguments.empty() ? "" : " ") + std::format("--frames {}", frames);
				}

				Vector<Device> devices{GetMemoryResource(MemTag::Editor)};
				str error;
				if (!iOSDevices::ListDevices(devices, error)) {
					SLT_LOG_ERROR("iOS", "{}", error);
					return 1;
				}
				const str targetIdentifier = serial.empty() ? ReadChosenDevice() : serial;
				Device chosen;
				if (!iOSDevices::ChooseDevice(devices, targetIdentifier, preferSimulator, chosen, error)) {
					SLT_LOG_ERROR("iOS", "{}", error);
					return 1;
				}

				const str workDir = projectPath + "/Library/Player/" + profile + "/run";
				std::error_code ec;
				fs::create_directories(fs::path(workDir), ec);
				str appPath;
				if (!ResolveAppBundle(artifact, workDir, appPath, error)) {
					SLT_LOG_ERROR("iOS", "{}", error);
					return 1;
				}
				if (!PrepareAndInstall(chosen, appPath, bundleId, workDir, error)) {
					SLT_LOG_ERROR("iOS", "{}", error);
					return 1;
				}

				const str command = BuildLaunchCommand(chosen, bundleId, launchArguments);
				SLT_LOG_INFO("iOS", "launching '{}' on {}", bundleId, DescribeDevice(chosen));
				ChildProcess process;
				if (!process.Start(command, workDir)) {
					SLT_LOG_ERROR("iOS", "couldn't start '{}'", command);
					return 1;
				}

				Vector<str> lines{GetMemoryResource(MemTag::Editor)};
				i32 exitCode = -1;
				const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(DEFAULT_RUN_TIMEOUT_SECONDS);
				bool finished = false;
				while (!(finished = process.TryFinish(exitCode)) && std::chrono::steady_clock::now() < deadline) {
					lines.clear();
					process.DrainLines(lines);
					for (const str& line : lines) {
						if (!line.empty()) {
							SLT_LOG_INFO("iOS", "{}", line);
						}
					}
					std::this_thread::sleep_for(std::chrono::milliseconds(10));
				}
				if (!finished) {
					process.Kill();
					if (chosen.kind == DeviceKind::Simulator) {
						str ignored;
						i32 ignoredExit = 0;
						RunCapture(std::format("{} simctl terminate {} {}", XcrunTool(), QuoteCommandArgument(chosen.udid), QuoteCommandArgument(bundleId)),
								   workDir, COMMAND_TIMEOUT_SECONDS, ignored, ignoredExit);
					}
					SLT_LOG_ERROR("iOS", "the game ran past {} s and was stopped", DEFAULT_RUN_TIMEOUT_SECONDS);
					return 1;
				}
				lines.clear();
				process.DrainLines(lines);
				for (const str& line : lines) {
					if (!line.empty()) {
						SLT_LOG_INFO("iOS", "{}", line);
					}
				}
				return exitCode;
			}
		};

		const iOSDeviceRunner _DeviceRunner{};

	} // anonymous namespace

	void DeclareSettings() {
		(void)PreferencesCategory();
	}

	void ParseSimctlDevices(std::string_view json, Vector<Device>& out) {
		if (json.empty()) {
			return;
		}
		LinearAllocator arena(json.size() * 2 + 1024, MemTag::Editor);
		const JSONValue root = JSONParse(json, arena);
		if (!root.IsObject()) {
			return;
		}
		const JSONValue& runtimes = root["devices"];
		if (!runtimes.IsObject()) {
			return;
		}
		for (size_t i = 0; i < runtimes.MemberCount(); ++i) {
			const str runtimeVersion = ParseRuntimeVersion(runtimes.KeyAt(i));
			if (runtimeVersion.empty()) {
				continue;
			}
			const JSONValue& list = runtimes.ChildAt(i);
			if (!list.IsArray()) {
				continue;
			}
			for (size_t d = 0; d < list.Size(); ++d) {
				const JSONValue& entry = list[d];
				if (!entry.IsObject() || !entry["isAvailable"].AsBool(false)) {
					continue;
				}
				const str udid(entry["udid"].AsString());
				const str name(entry["name"].AsString());
				if (udid.empty() || name.empty()) {
					continue;
				}
				Device device;
				device.identifier = udid;
				device.udid = udid;
				device.name = name;
				device.runtimeVersion = runtimeVersion;
				device.state = str(entry["state"].AsString());
				device.kind = DeviceKind::Simulator;
				device.ready = true;
				out.push_back(std::move(device));
			}
		}
	}

	void ParseDevicectlDevices(std::string_view json, Vector<Device>& out) {
		if (json.empty()) {
			return;
		}
		LinearAllocator arena(json.size() * 2 + 1024, MemTag::Editor);
		const JSONValue root = JSONParse(json, arena);
		if (!root.IsObject()) {
			return;
		}
		const JSONValue& result = root["result"];
		if (!result.IsObject()) {
			return;
		}
		const JSONValue& devices = result["devices"];
		if (!devices.IsArray()) {
			return;
		}
		for (size_t i = 0; i < devices.Size(); ++i) {
			const JSONValue& entry = devices[i];
			if (!entry.IsObject()) {
				continue;
			}
			const JSONValue& hardware = entry["hardwareProperties"];
			if (!hardware.IsObject() || hardware["platform"].AsString() != "iOS") {
				continue;
			}
			const str identifier(entry["identifier"].AsString());
			const str udid(hardware["udid"].AsString());
			if (identifier.empty() && udid.empty()) {
				continue;
			}
			const JSONValue& properties = entry["deviceProperties"];
			const JSONValue& connection = entry["connectionProperties"];

			Device device;
			device.identifier = identifier.empty() ? udid : identifier;
			device.udid = udid.empty() ? identifier : udid;
			device.name = properties.IsObject() ? str(properties["name"].AsString()) : str();
			if (device.name.empty()) {
				device.name = str(hardware["marketingName"].AsString());
			}
			if (device.name.empty()) {
				device.name = device.identifier;
			}
			device.runtimeVersion = properties.IsObject() ? str(properties["osVersionNumber"].AsString()) : str();
			const str pairing = connection.IsObject() ? str(connection["pairingState"].AsString()) : str();
			const str tunnel = connection.IsObject() ? str(connection["tunnelState"].AsString()) : str();
			const str transport = connection.IsObject() ? str(connection["transportType"].AsString()) : str();
			device.kind = DeviceKind::Physical;
			device.ready = pairing == "paired" && tunnel != "unavailable" && (tunnel == "connected" || !transport.empty());
			device.state = device.ready ? (tunnel.empty() ? str("Connected") : tunnel)
										: (tunnel.empty() ? str("Unavailable") : tunnel);
			out.push_back(std::move(device));
		}
	}

	str DescribeDevice(const Device& device) {
		str label = device.name.empty() ? device.identifier : device.name;
		if (!device.runtimeVersion.empty()) {
			label += " (iOS " + device.runtimeVersion;
			if (device.kind == DeviceKind::Simulator) {
				label += ", Simulator";
				if (device.state == "Booted") {
					label += ", Booted";
				}
			} else if (!device.ready) {
				label += ", " + (device.state.empty() ? str("unavailable") : device.state);
			}
			label += ")";
		} else if (device.kind == DeviceKind::Simulator) {
			label += " (Simulator)";
		}
		return label;
	}

	str BuildOpenSimulatorCommand(std::string_view udid) {
		const str openTool = QuoteCommandArgument(EditorPlatform::FindSystemTool("open"));
		if (udid.empty()) {
			return openTool + " -a Simulator";
		}
		return openTool + " -a Simulator --args -CurrentDeviceUDID " + QuoteCommandArgument(str(udid));
	}

	bool ChooseDevice(std::span<const Device> devices, std::string_view identifier, bool preferSimulator, Device& out, str& outError) {
		outError.clear();
		if (!identifier.empty()) {
			for (const Device& device : devices) {
				if (device.identifier == identifier || device.udid == identifier || device.name == identifier) {
					if (!device.ready) {
						outError = std::format("iOS device '{}' isn't ready ({}). Connect and unlock it.", device.name, device.state);
						return false;
					}
					out = device;
					return true;
				}
			}
			outError = std::format("iOS device '{}' was not found. Refresh the device list.", identifier);
			return false;
		}

		const DeviceKind preferredKind = preferSimulator ? DeviceKind::Simulator : DeviceKind::Physical;
		const Device* best = nullptr;
		for (const Device& device : devices) {
			if (!device.ready || device.kind != preferredKind) {
				continue;
			}
			if (!best || (preferSimulator && IsBetterSimulator(device, *best))) {
				best = &device;
			}
		}
		if (best) {
			out = *best;
			return true;
		}
		if (preferSimulator) {
			outError = "no available iOS Simulator was found. Install an iOS Simulator runtime in Xcode.";
		} else {
			outError = "no connected paired iOS device was found. Connect a device (or switch targetSDK to Simulator).";
		}
		return false;
	}

	bool ExtractAppFromIpa(const str& ipaPath, const str& extractDir, str& outAppPath, str& outError) {
		outAppPath.clear();
		outError.clear();
		ZipReader reader;
		if (!reader.Open(ipaPath, outError)) {
			return false;
		}
		std::error_code ec;
		const fs::path rootDir = fs::path(extractDir).lexically_normal();
		fs::remove_all(rootDir, ec);
		ec.clear();
		fs::create_directories(rootDir, ec);
		if (ec) {
			outError = std::format("couldn't create '{}' ({})", extractDir, ec.message());
			return false;
		}

		fs::path foundApp;
		Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
		for (const ZipEntryInfo& entry : reader.GetEntries()) {
			if (!entry.name.starts_with("Payload/") || entry.name.ends_with('/')) {
				continue;
			}
			if (!IsSafeRelativeZipEntry(entry.name)) {
				outError = std::format("refusing unsafe archive entry '{}'", entry.name);
				return false;
			}
			const size_t slash = entry.name.find('/', 8);
			if (slash != str::npos) {
				const str topName = entry.name.substr(8, slash - 8);
				if (topName.ends_with(".app") && foundApp.empty()) {
					foundApp = rootDir / "Payload" / topName;
				}
			}
			bytes.clear();
			if (!reader.Read(entry, bytes, outError)) {
				return false;
			}
			const fs::path target = (rootDir / entry.name).lexically_normal();
			const fs::path relCheck = target.lexically_relative(rootDir);
			if (relCheck.empty() || relCheck.generic_string().starts_with("..")) {
				outError = std::format("refusing archive entry '{}' outside extraction root", entry.name);
				return false;
			}
			fs::create_directories(target.parent_path(), ec);
			ec.clear();
			std::ofstream out(target, std::ios::binary | std::ios::trunc);
			if (!out) {
				outError = std::format("couldn't extract '{}'", target.generic_string());
				return false;
			}
			if (!bytes.empty()) {
				out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			}
			out.close();
			const u32 unixMode = ZipReader::GetUnixMode(entry);
			if ((unixMode & 0111u) != 0) {
				fs::permissions(target, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
								fs::perm_options::add, ec);
				ec.clear();
			}
		}
		if (foundApp.empty() || !fs::is_directory(foundApp, ec)) {
			outError = std::format("'{}' does not contain Payload/*.app", ipaPath);
			return false;
		}
		outAppPath = foundApp.generic_string();
		return true;
	}

	bool ListDevices(Vector<Device>& out, str& outError) {
		out.clear();
		outError.clear();
		if (EditorPlatform::GetHostPlatformName() != "MacOS") {
			outError = "listing iOS devices requires a macOS host";
			return false;
		}

		str output;
		i32 exitCode = 0;
		const str workDir = fs::temp_directory_path().generic_string();

		const str xcrun = XcrunTool();
		const str devicectlJSON = MakeTempJSONPath();
		if (RunCapture(xcrun + " devicectl list devices --json-output " + QuoteCommandArgument(devicectlJSON),
					   workDir, COMMAND_TIMEOUT_SECONDS, output, exitCode)) {
			const str text = FileSystem::ReadTextFile(Path(devicectlJSON), MemTag::Editor);
			ParseDevicectlDevices(text, out);
		}
		std::error_code ec;
		fs::remove(fs::path(devicectlJSON), ec);

		if (!RunCapture(xcrun + " simctl list devices available --json", workDir, COMMAND_TIMEOUT_SECONDS, output, exitCode)) {
			if (out.empty()) {
				outError = std::format("xcrun simctl failed: {}", StringUtil::Trim(output));
				return false;
			}
		} else {
			ParseSimctlDevices(output, out);
		}

		std::stable_sort(out.begin(), out.end(), [](const Device& a, const Device& b) {
			auto rank = [](const Device& d) -> i32 {
				if (d.kind == DeviceKind::Physical && d.ready) {
					return 0;
				}
				if (d.kind == DeviceKind::Simulator && d.state == "Booted") {
					return 1;
				}
				if (d.kind == DeviceKind::Simulator) {
					return 2;
				}
				return 3;
			};
			return rank(a) < rank(b);
		});
		return true;
	}

	const IBuildDeviceRunner& GetDeviceRunner() {
		return _DeviceRunner;
	}

	void Shutdown() {
		if (_activeRun) {
			_activeRun->process.Kill();
			_activeRun.reset();
		}
		if (_stageRegistered) {
			FrameStages::UnregisterOwnedBy(&STAGE_OWNER);
			_stageRegistered = false;
		}
	}

} // namespace Shalltear::iOSDevices
