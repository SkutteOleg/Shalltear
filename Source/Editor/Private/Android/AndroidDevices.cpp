#include "Android/AndroidDevices.h"

#include "Shalltear/Core/Memory.h"

#include "Shalltear/Editor/ChildProcess.h"

#include "Platform/EditorPlatform.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <thread>

namespace Shalltear::AndroidDevices {

	namespace {

		namespace fs = std::filesystem;

		constexpr u32 PROBE_TIMEOUT_MS = 1000;
		constexpr u32 SERVER_START_SECONDS = 30;
		constexpr u32 LIST_SECONDS = 15;

		std::string_view NextWord(std::string_view& rest) {
			const size_t begin = rest.find_first_not_of(" \t");
			if (begin == std::string_view::npos) {
				rest = {};
				return {};
			}
			rest.remove_prefix(begin);
			const size_t end = rest.find_first_of(" \t");
			const std::string_view word = rest.substr(0, end);
			rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end);
			return word;
		}

		template <typename T>
		bool ParseNumber(std::string_view text, T& out, int base = 10) {
			const auto result = std::from_chars(text.data(), text.data() + text.size(), out, base);
			return result.ec == std::errc{} && result.ptr == text.data() + text.size();
		}

		LogLevel LevelOf(char priority) {
			switch (priority) {
			case 'V':
				return LogLevel::Trace;
			case 'D':
				return LogLevel::Debug;
			case 'W':
				return LogLevel::Warn;
			case 'E':
				return LogLevel::Error;
			case 'F':
			case 'A':
				return LogLevel::Fatal;
			default:
				return LogLevel::Info;
			}
		}

		str DeviceQuote(std::string_view text) {
			str out = "'";
			for (char c : text) {
				if (c == '\'') {
					out += "'\\''";
				} else {
					out.push_back(c);
				}
			}
			out += "'";
			return out;
		}

		bool Contains(std::string_view text, std::string_view part) {
			return text.find(part) != std::string_view::npos;
		}

	} // anonymous namespace

	void ParseDeviceList(std::string_view output, Vector<Device>& out) {
		out.clear();
		size_t at = 0;
		while (at < output.size()) {
			const size_t end = std::min(output.find('\n', at), output.size());
			std::string_view line = output.substr(at, end - at);
			at = end + 1;
			if (!line.empty() && line.back() == '\r') {
				line.remove_suffix(1);
			}
			if (line.empty() || line.starts_with("List of devices") || line.starts_with("*") || line.starts_with("adb ")) {
				continue;
			}
			std::string_view rest = line;
			const std::string_view serial = NextWord(rest);
			const std::string_view state = NextWord(rest);
			if (serial.empty() || state.empty()) {
				continue;
			}
			Device device;
			device.serial = str(serial);
			device.emulator = serial.starts_with("emulator-");
			if (state == "device") {
				device.state = DeviceState::Ready;
			} else if (state == "offline") {
				device.state = DeviceState::Offline;
			} else if (state == "unauthorized") {
				device.state = DeviceState::Unauthorized;
			} else if (state == "no") {
				device.state = DeviceState::NoPermissions;
			}
			for (std::string_view word = NextWord(rest); !word.empty(); word = NextWord(rest)) {
				if (word.starts_with("model:")) {
					device.model = str(word.substr(6));
				}
			}
			out.push_back(std::move(device));
		}
	}

	str DescribeDevice(const Device& device) {
		const str name = device.model.empty() ? device.serial : std::format("{} ({})", device.model, device.serial);
		switch (device.state) {
		case DeviceState::Ready:
			return name;
		case DeviceState::Offline:
			return name + ", offline";
		case DeviceState::Unauthorized:
			return name + ", not authorized";
		case DeviceState::NoPermissions:
			return name + ", no permissions";
		default:
			return name + ", unavailable";
		}
	}

	bool ChooseDevice(std::span<const Device> devices, std::string_view serial, Device& out, str& error) {
		auto refuse = [&error](const Device& device) {
			switch (device.state) {
			case DeviceState::Unauthorized:
				error = std::format("device '{}' hasn't authorized this computer. Accept the prompt on the device.", device.serial);
				break;
			case DeviceState::Offline:
				error = std::format("device '{}' is offline. Reconnect it (or start the emulator again).", device.serial);
				break;
			case DeviceState::NoPermissions:
				error = std::format("this user has no permission for device '{}'. Add a udev rule for it (or run adb as its owner).", device.serial);
				break;
			default:
				error = std::format("device '{}' isn't ready.", device.serial);
				break;
			}
			return false;
		};
		if (!serial.empty()) {
			for (const Device& device : devices) {
				if (device.serial == serial) {
					if (device.state != DeviceState::Ready) {
						return refuse(device);
					}
					out = device;
					return true;
				}
			}
			error = std::format("device '{}' isn't connected. Refresh the device list.", serial);
			return false;
		}
		Vector<const Device*> ready{GetMemoryResource(MemTag::Editor)};
		for (const Device& device : devices) {
			if (device.state == DeviceState::Ready) {
				ready.push_back(&device);
			}
		}
		if (ready.size() == 1) {
			out = *ready[0];
			return true;
		}
		if (ready.empty()) {
			if (!devices.empty()) {
				return refuse(devices.front());
			}
			error = str(NoDeviceMessage);
			return false;
		}
		str names;
		for (const Device* device : ready) {
			names += (names.empty() ? "" : ", ") + device->serial;
		}
		error = std::format("{} Android devices are connected ({}). Choose one in the Build Profiles panel (or pass --run <serial>).", ready.size(), names);
		return false;
	}

	bool ParseLogLine(std::string_view text, LogLine& out) {
		out = LogLine{};
		if (!text.empty() && text.back() == '\r') {
			text.remove_suffix(1);
		}
		std::string_view rest = text;
		const std::string_view date = NextWord(rest);
		const std::string_view time = NextWord(rest);
		const std::string_view pid = NextWord(rest);
		const std::string_view tid = NextWord(rest);
		const std::string_view priority = NextWord(rest);
		u32 thread = 0;
		if (date.size() != 5 || time.empty() || priority.size() != 1 || !ParseNumber(pid, out.pid) || !ParseNumber(tid, thread)) {
			return false;
		}
		const size_t colon = rest.find(": ");
		if (colon == std::string_view::npos) {
			return false;
		}
		const std::string_view tag = rest.substr(0, colon);
		const size_t tagBegin = tag.find_first_not_of(" \t");
		const size_t tagEnd = tag.find_last_not_of(" \t");
		if (tagBegin == std::string_view::npos) {
			return false;
		}
		out.tag = str(tag.substr(tagBegin, tagEnd - tagBegin + 1));
		out.level = LevelOf(priority[0]);
		std::string_view message = rest.substr(colon + 2);
		if (out.tag == "Shalltear" && message.starts_with('[')) {
			const size_t close = message.find("] ");
			if (close != std::string_view::npos) {
				out.category = str(message.substr(1, close - 1));
				message.remove_prefix(close + 2);
			}
			const size_t origin = message.rfind(" @");
			const size_t lineColon = origin == std::string_view::npos ? std::string_view::npos : message.rfind(':');
			u32 line = 0;
			if (origin != std::string_view::npos && lineColon != std::string_view::npos && lineColon > origin + 2 &&
				ParseNumber(message.substr(lineColon + 1), line)) {
				out.file = str(message.substr(origin + 2, lineColon - origin - 2));
				out.line = line;
				message = message.substr(0, origin);
			}
		}
		out.message = str(message);
		return true;
	}

	bool ParseExitLine(const LogLine& line, i32& outCode) {
		if (line.tag != "Shalltear") {
			return false;
		}
		const size_t mark = line.message.find(ExitMark);
		if (mark == str::npos) {
			return false;
		}
		i32 code = 0;
		if (!ParseNumber(std::string_view(line.message).substr(mark + ExitMark.size()), code)) {
			return false;
		}
		outCode = code;
		return true;
	}

	str ResolveOrigin(const str& projectPath, std::string_view file) {
		if (file.empty() || projectPath.empty()) {
			return {};
		}
		std::error_code ec;
		const fs::path project = fs::weakly_canonical(fs::path{projectPath}, ec);
		fs::path candidate{file};
		if (candidate.is_relative()) {
			candidate = fs::path{projectPath} / candidate;
		}
		candidate = fs::weakly_canonical(candidate, ec);
		if (ec || !fs::is_regular_file(candidate, ec)) {
			return {};
		}
		const str relative = candidate.lexically_relative(project).generic_string();
		return relative.empty() || relative.starts_with("..") ? str() : candidate.generic_string();
	}

	str DescribeFailure(std::string_view output, std::string_view serial) {
		if (Contains(output, "INSTALL_FAILED_UPDATE_INCOMPATIBLE") || Contains(output, "signatures do not match")) {
			return "the installed build has another signing key. Uninstall it on the device -> build again.";
		}
		if (Contains(output, "unauthorized")) {
			return std::format("device '{}' hasn't authorized this computer. Accept the prompt on the device.", serial);
		}
		if (Contains(output, "device offline")) {
			return std::format("device '{}' is offline. Reconnect it (or start the emulator again).", serial);
		}
		if (Contains(output, "no devices/emulators found")) {
			return str(NoDeviceMessage);
		}
		if (Contains(output, "not found")) {
			return std::format("device '{}' went away (unplugged?). Connect it again.", serial);
		}
		if (Contains(output, "INSTALL_FAILED_VERSION_DOWNGRADE")) {
			return std::format("device '{}' has a newer version code of this game. Raise buildNumber (or uninstall it on the device).", serial);
		}
		if (Contains(output, "INSTALL_FAILED_INSUFFICIENT_STORAGE")) {
			return std::format("device '{}' is out of storage. Free some space on it.", serial);
		}
		if (Contains(output, "INSTALL_FAILED_NO_MATCHING_ABIS")) {
			return std::format("device '{}' can't run this architecture. Set architecture to the device's ABI.", serial);
		}
		if (Contains(output, "INSTALL_FAILED_OLDER_SDK")) {
			return std::format("device '{}' has an Android version below the minimum API level.", serial);
		}
		return {};
	}

	str MakeAdb(const AndroidTools& tools, std::string_view serial) {
		str command = QuoteCommandArgument(tools.adb);
		if (!serial.empty()) {
			command += " -s " + QuoteCommandArgument(str(serial));
		}
		return command;
	}

	str MakeStartCommand(const AndroidTools& tools, std::string_view serial, std::string_view package, std::string_view activity, std::string_view arguments) {
		str command = std::format("{} shell am start -W -n {}/{} -a android.intent.action.MAIN -c android.intent.category.LAUNCHER", MakeAdb(tools, serial),
								  QuoteCommandArgument(str(package)), activity.empty() ? Activity : activity);
		if (!arguments.empty()) {
			command += " --es args " + QuoteCommandArgument(DeviceQuote(arguments));
		}
		return command;
	}

	str MakeStopCommand(const AndroidTools& tools, std::string_view serial, std::string_view package) {
		return std::format("{} shell am force-stop {}", MakeAdb(tools, serial), QuoteCommandArgument(str(package)));
	}

	str MakeLogCommand(const AndroidTools& tools, std::string_view serial, std::string_view since) {
		str command = MakeAdb(tools, serial) + " logcat -v threadtime";
		if (!since.empty()) {
			command += " -T " + QuoteCommandArgument(str(since));
		}
		// unlike adb shell, adb logcat quotes for the device itself (ugh)
		return command + " Shalltear:V AndroidRuntime:V DEBUG:V libc:V ActivityManager:E *:S";
	}

	u16 GetServerPort() {
		const char* variable = std::getenv("ANDROID_ADB_SERVER_PORT");
		u16 port = 0;
		return variable && ParseNumber(std::string_view(variable), port) && port != 0 ? port : DEFAULT_SERVER_PORT;
	}

	u32 QueryServerVersion(const ServerOptions& options) {
		str reply;
		const bool answered =
			options.probe ? options.probe(options.port, "000chost:version", reply) : EditorPlatform::ProbeLocalPort(options.port, "000chost:version", reply, PROBE_TIMEOUT_MS);
		if (!answered) {
			return 0;
		}
		u32 length = 0;
		u32 version = 0;
		if (reply.size() >= 8 && reply.starts_with("OKAY") && ParseNumber(std::string_view(reply).substr(4, 4), length, 16) && reply.size() >= 8 + length &&
			ParseNumber(std::string_view(reply).substr(8, length), version, 16)) {
			return version;
		}
		return 1;
	}

	bool EnsureServer(const AndroidTools& tools, const ServerOptions& options, str& error) {
		auto run = [&](const str& arguments, str& output) {
			return options.run ? options.run(arguments, output) : RunAdb(tools, arguments, output, SERVER_START_SECONDS);
		};
		const u32 running = QueryServerVersion(options);
		str output;
		if (running != 0) {
			u32 client = 0;
			if (running > 1 && run("version", output)) {
				const size_t mark = output.find("version 1.0.");
				const size_t begin = mark == str::npos ? str::npos : mark + 12;
				const size_t end = begin == str::npos ? str::npos : output.find_first_not_of("0123456789", begin);
				if (begin != str::npos) {
					ParseNumber(std::string_view(output).substr(begin, end == str::npos ? str::npos : end - begin), client);
				}
			}
			if (client != 0 && client != running) {
				error = std::format("an adb server of another version ({}, this editor's adb is {}) is on port {}. Close the tool using it (or set the SDK Folder "
									"setting to that tool's SDK).",
									running, client, options.port);
				return false;
			}
			return true;
		}
		if (!run("start-server", output)) {
			error = std::format("adb couldn't start its server: {}", output);
			return false;
		}
		return true;
	}

	bool RunAdb(const AndroidTools& tools, const str& arguments, str& output, u32 timeoutSeconds) {
		output.clear();
		ChildProcess child;
		const str directory = fs::path{tools.adb}.parent_path().generic_string();
		if (!child.Start(QuoteCommandArgument(tools.adb) + " " + arguments, directory)) {
			output = "adb couldn't be started";
			return false;
		}
		Vector<str> lines{GetMemoryResource(MemTag::Editor)};
		i32 exitCode = -1;
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeoutSeconds);
		bool finished = false;
		while (!(finished = child.TryFinish(exitCode)) && std::chrono::steady_clock::now() < deadline) {
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		if (!finished) {
			child.Kill();
		}
		child.DrainLines(lines);
		for (const str& line : lines) {
			output += line + "\n";
		}
		if (!finished) {
			output += std::format("(no answer in {} s)", timeoutSeconds);
			return false;
		}
		return exitCode == 0;
	}

	bool List(const AndroidTools& tools, Vector<Device>& out, str& error) {
		out.clear();
		if (tools.adb.empty()) {
			error = "adb wasn't found. Fetch the Android tools.";
			return false;
		}
		ServerOptions options;
		options.port = GetServerPort();
		if (!EnsureServer(tools, options, error)) {
			return false;
		}
		str output;
		if (!RunAdb(tools, "devices -l", output, LIST_SECONDS)) {
			error = std::format("adb couldn't list devices: {}", output);
			return false;
		}
		ParseDeviceList(output, out);
		return true;
	}

} // namespace Shalltear::AndroidDevices
