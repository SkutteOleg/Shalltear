#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include "Targets/AndroidTarget.h"

#include <functional>
#include <span>
#include <string_view>

namespace Shalltear::AndroidDevices {

	inline constexpr u16 DEFAULT_SERVER_PORT = 5037;
	inline constexpr std::string_view Activity = "dev.shalltear.player.PlayerActivity";
	inline constexpr std::string_view ExitMark = "game exited with code ";
	inline constexpr std::string_view NoDeviceMessage = "no Android device is connected. Plug one in + allow USB debugging (or start an emulator).";

	enum class DeviceState : u8 {
		Ready,
		Offline,
		Unauthorized,
		NoPermissions,
		Other
	};

	struct Device {
		str serial;
		DeviceState state = DeviceState::Other;
		str model;
		bool emulator = false;
	};

	// adb devices -l
	SHALLTEAR_EDITOR_API void ParseDeviceList(std::string_view output, Vector<Device>& out);

	SHALLTEAR_EDITOR_API str DescribeDevice(const Device& device);

	SHALLTEAR_EDITOR_API bool ChooseDevice(std::span<const Device> devices, std::string_view serial, Device& out, str& error);

	struct LogLine {
		LogLevel level = LogLevel::Info;
		u32 pid = 0;
		str tag;
		str category;
		str message;
		str file;
		u32 line = 0;
	};

	// adb logcat -v threadtime
	SHALLTEAR_EDITOR_API bool ParseLogLine(std::string_view text, LogLine& out);

	// the bridge's last line, with the game's exit code
	SHALLTEAR_EDITOR_API bool ParseExitLine(const LogLine& line, i32& outCode);

	SHALLTEAR_EDITOR_API str ResolveOrigin(const str& projectPath, std::string_view file);

	SHALLTEAR_EDITOR_API str DescribeFailure(std::string_view output, std::string_view serial);

	SHALLTEAR_EDITOR_API str MakeAdb(const AndroidTools& tools, std::string_view serial);
	SHALLTEAR_EDITOR_API str MakeStartCommand(const AndroidTools& tools, std::string_view serial, std::string_view package, std::string_view activity,
											  std::string_view arguments);
	SHALLTEAR_EDITOR_API str MakeStopCommand(const AndroidTools& tools, std::string_view serial, std::string_view package);
	SHALLTEAR_EDITOR_API str MakeLogCommand(const AndroidTools& tools, std::string_view serial, std::string_view since);

	struct ServerOptions {
		u16 port = DEFAULT_SERVER_PORT;
		// replaced by tests, else the real 127.0.0.1 probe
		std::function<bool(u16 port, std::string_view request, str& reply)> probe;
		// replaced by tests, else adb run as a child process
		std::function<bool(const str& arguments, str& output)> run;
	};

	SHALLTEAR_EDITOR_API u16 GetServerPort();

	SHALLTEAR_EDITOR_API u32 QueryServerVersion(const ServerOptions& options);

	SHALLTEAR_EDITOR_API bool EnsureServer(const AndroidTools& tools, const ServerOptions& options, str& error);

	SHALLTEAR_EDITOR_API bool RunAdb(const AndroidTools& tools, const str& arguments, str& output, u32 timeoutSeconds);

	SHALLTEAR_EDITOR_API bool List(const AndroidTools& tools, Vector<Device>& out, str& error);

} // namespace Shalltear::AndroidDevices
