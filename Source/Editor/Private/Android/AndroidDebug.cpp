#include "Android/AndroidDebug.h"

#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"

#include "Shalltear/Editor/ScriptProjectOps.h"

#include "PackageHost.h"
#include "Android/AndroidDevices.h"

#include <filesystem>
#include <format>

namespace Shalltear::AndroidDebug {

	namespace {

		namespace fs = std::filesystem;

		constexpr u32 STEP_SECONDS = 60;
		constexpr std::string_view DeviceServer = "/data/local/tmp/lldb-server";
		const char OWNER = 0;

		str EscapeJSON(std::string_view text) {
			str out;
			for (char c : text) {
				if (c == '"' || c == '\\') {
					out.push_back('\\');
				}
				out.push_back(c);
			}
			return out;
		}

		str Trimmed(const str& text) {
			const size_t begin = text.find_first_not_of(" \t\r\n");
			const size_t end = text.find_last_not_of(" \t\r\n");
			return begin == str::npos ? str() : text.substr(begin, end - begin + 1);
		}

	} // anonymous namespace

	str FindServer(const AndroidTools& tools, std::string_view abi) {
		if (tools.ndk.empty()) {
			return {};
		}
		const std::string_view arch = abi == "x86_64" ? "x86_64" : "aarch64";
		std::error_code ec;
		for (fs::directory_iterator host(fs::path{tools.ndk} / "toolchains" / "llvm" / "prebuilt", ec), end; !ec && host != end; host.increment(ec)) {
			std::error_code inner;
			for (fs::directory_iterator version(host->path() / "lib" / "clang", inner), last; !inner && version != last; version.increment(inner)) {
				const fs::path candidate = version->path() / "lib" / "linux" / fs::path(arch) / "lldb-server";
				std::error_code fileEc;
				if (fs::is_regular_file(candidate, fileEc)) {
					return candidate.generic_string();
				}
			}
		}
		return {};
	}

	str GetSocketName(std::string_view package) {
		return str(package) + "/debug.socket";
	}

	void MakeSetupSteps(const str& server, const Options& options, Vector<str>& out) {
		out.clear();
		const str package = QuoteCommandArgument(options.package);
		out.push_back(std::format("push {} {}", QuoteCommandArgument(server), DeviceServer));
		out.push_back(std::format("shell run-as {} cp {} lldb-server", package, DeviceServer));
		out.push_back(std::format("shell run-as {} chmod 700 lldb-server", package));
	}

	str MakeServerCommand(const AndroidTools& tools, const Options& options) {
		return std::format("{} shell run-as {} ./lldb-server platform --server --listen unix-abstract:///{}", AndroidDevices::MakeAdb(tools, options.serial),
						   QuoteCommandArgument(options.package), GetSocketName(options.package));
	}

	void MakeAttachCommands(const Options& options, u32 pid, Vector<str>& out) {
		out.clear();
		out.push_back("platform select remote-android");
		out.push_back(std::format("platform connect unix-abstract-connect:///{}", GetSocketName(options.package)));
		out.push_back(std::format("process attach --pid {}", pid));
	}

	str RenderAttachConfiguration(const Options& options, u32 pid) {
		Vector<str> commands{GetMemoryResource(MemTag::Editor)};
		MakeAttachCommands(options, pid, commands);
		str attach;
		for (const str& command : commands) {
			attach += (attach.empty() ? "" : ", ") + std::format("\"{}\"", EscapeJSON(command));
		}
		str searchPaths;
		std::error_code ec;
		for (fs::directory_iterator profile(fs::path{options.projectPath} / "Library" / "Player", ec), end; !ec && profile != end; profile.increment(ec)) {
			const fs::path symbols = profile->path() / "symbols" / fs::path(options.abi);
			std::error_code dirEc;
			if (fs::is_directory(symbols, dirEc)) {
				searchPaths += std::format(", \"settings append target.exec-search-paths {}\"", EscapeJSON(symbols.generic_string()));
			}
		}
		return std::format("{{\n\t\"name\": \"Attach to the game on {}\",\n\t\"type\": \"lldb-dap\",\n\t\"request\": \"attach\",\n\t\"env\": {{\"ANDROID_SERIAL\": \"{}\"}},\n"
						   "\t\"initCommands\": [\"settings set target.inherit-env true\"{}],\n\t\"attachCommands\": [{}]\n}}",
						   EscapeJSON(options.serial), EscapeJSON(options.serial), searchPaths, attach);
	}

	Session::~Session() {
		Stop();
	}

	bool Session::Start(const AndroidTools& tools, Options options, str& error) {
		Stop();
		_options = std::move(options);
		_tools = tools;
		const str server = FindServer(tools, _options.abi);
		if (server.empty()) {
			error = std::format("the NDK has no lldb-server for {}. Fetch the Android tools again.", _options.abi);
			return false;
		}
		str output;
		const str device = "-s " + QuoteCommandArgument(_options.serial) + " ";
		if (!AndroidDevices::RunAdb(tools, device + "shell pidof " + QuoteCommandArgument(_options.package), output, STEP_SECONDS) || Trimmed(output).empty()) {
			error = std::format("the game isn't running on '{}'. Start it with Build And Run.", _options.serial);
			return false;
		}
		_pid = static_cast<u32>(std::strtoul(Trimmed(output).c_str(), nullptr, 10));
		Vector<str> steps{GetMemoryResource(MemTag::Editor)};
		MakeSetupSteps(server, _options, steps);
		for (const str& step : steps) {
			if (!AndroidDevices::RunAdb(tools, device + step, output, STEP_SECONDS) || output.find("run-as:") != str::npos) {
				error = output.find("not debuggable") != str::npos ? str("this build isn't debuggable. Build And Run the Debug configuration.")
																   : std::format("adb {} failed: {}", step, Trimmed(output));
				return false;
			}
		}
		const str directory = fs::path{tools.adb}.parent_path().generic_string();
		if (!_server.Start(MakeServerCommand(tools, _options), directory)) {
			error = "lldb-server couldn't be started";
			return false;
		}
		ScriptProjectOps::UnregisterDebugConfigurationsOwnedBy(&OWNER);
		ScriptProjectOps::RegisterDebugConfiguration(RenderAttachConfiguration(_options, _pid), &OWNER);
		ScriptProjectOps::ScaffoldOptions scaffold;
		scaffold.sdkRoot = ScriptProjectOps::GetSDKRoot();
		scaffold.editorExecutable = ScriptProjectOps::GetEditorExecutablePath();
		if (const PackageHost* packages = PackageHost::GetActive()) {
			scaffold.enabledPackages = packages->GetGamePackageNames();
		}
		ScriptProjectOps::ScaffoldResult result;
		if (ScriptProjectOps::HasScriptProject(_options.projectPath)) {
			ScriptProjectOps::RegenerateProjectFiles(_options.projectPath, scaffold, result);
		}
		SLT_LOG_INFO("Android", "lldb-server waiting for a debugger on '{}' (game pid {}). Start 'Attach to the game on {}' in the project's launch.json.",
					 _options.serial, _pid, _options.serial);
		return true;
	}

	void Session::Stop() {
		if (_server.IsRunning()) {
			_server.Kill();
		}
		ScriptProjectOps::UnregisterDebugConfigurationsOwnedBy(&OWNER);
		_pid = 0;
	}

} // namespace Shalltear::AndroidDebug
