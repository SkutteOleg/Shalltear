#include "Platform/PosixDesktop/PosixSpawn.h"

#include "Shalltear/Editor/EditorDialogs.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <string_view>
#include <system_error>
#include <thread>

namespace Shalltear::EditorPlatform {

	namespace {

		enum class ToolRun : u8 {
			Missing,
			Closed,
			Failed,
		};

		void CollectPaths(std::string_view output, bool directories, Vector<str>& out) {
			while (!output.empty()) {
				const size_t end = std::min(output.find('\n'), output.size());
				std::string_view line = output.substr(0, end);
				output.remove_prefix(std::min(end + 1, output.size()));
				if (!line.empty() && line.back() == '\r') {
					line.remove_suffix(1);
				}
				std::error_code ec;
				const std::filesystem::path candidate(line);
				const bool valid = directories ? std::filesystem::is_directory(candidate, ec)
											   : std::filesystem::is_regular_file(candidate, ec);
				if (!line.empty() && line.front() == '/' && valid) {
					out.emplace_back(line);
				}
			}
		}

		// stderr merged into stdout (only existing file/directory paths taken)
		ToolRun RunTool(const Vector<str>& arguments, bool directories, Vector<str>& outPaths, str& outError) {
			SpawnOptions options;
			options.captureOutput = true;
			SpawnedProcess spawned;
			str error;
			if (!SpawnArguments(arguments, options, spawned, error)) {
				return ToolRun::Missing;
			}
			str output;
			char chunk[4096];
			for (size_t read = 0; (read = ReadProcessOutput(spawned.output, chunk, sizeof(chunk))) > 0;) {
				output.append(chunk, read);
			}
			CloseProcessOutput(spawned.output);
			i32 exitCode = 0;
			while (!TryWaitProcess(spawned.process, exitCode)) {
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
			ReleaseProcess(spawned.process);
			if (exitCode == 127) {
				return ToolRun::Missing;
			}
			if (exitCode != 0 && exitCode != 1) {
				outError = std::format("{} exited with code {}", arguments[0], exitCode);
				return ToolRun::Failed;
			}
			if (exitCode == 0) {
				CollectPaths(output, directories, outPaths);
			}
			return ToolRun::Closed;
		}

		str ResolveStartFolder(const str& input, const char* fallback) {
			std::error_code ec;
			if (!input.empty()) {
				std::filesystem::path p(input);
				if (std::filesystem::is_regular_file(p, ec)) {
					p = p.parent_path();
				}
				while (!p.empty() && !std::filesystem::is_directory(p, ec)) {
					std::filesystem::path parent = p.parent_path();
					if (parent == p) {
						p.clear();
						break;
					}
					p = std::move(parent);
				}
				if (std::filesystem::is_directory(p, ec)) {
					return str(p.generic_string());
				}
			}
			return str(fallback ? fallback : "");
		}

	} // anonymous namespace

	bool RunOpenFileDialog(const EditorDialogs::FileDialogDesc& desc, Vector<str>& outPaths, str& outError) {
		const char* home = std::getenv("HOME");
		const str folder = ResolveStartFolder(desc.physicalFolder, home);

		str filterGlobs;
		if (!desc.directories && !desc.extensions.empty()) {
			for (const str& ext : desc.extensions) {
				std::string_view clean = ext;
				if (!clean.empty() && clean.front() == '.') {
					clean.remove_prefix(1);
				}
				if (clean.empty()) {
					continue;
				}
				if (!filterGlobs.empty()) {
					filterGlobs += ' ';
				}
				filterGlobs += "*.";
				filterGlobs += clean;
			}
		}

		Vector<str> zenity{GetMemoryResource(MemTag::Editor)};
		zenity.push_back("zenity");
		zenity.push_back("--file-selection");
		zenity.push_back("--title=" + desc.title);
		if (desc.directories) {
			zenity.push_back("--directory");
		}
		if (desc.multiple) {
			zenity.push_back("--multiple");
			zenity.push_back("--separator=\n");
		}
		if (!filterGlobs.empty()) {
			zenity.push_back("--file-filter=Supported Files | " + filterGlobs);
			zenity.push_back("--file-filter=All Files | *");
		}
		if (!folder.empty()) {
			zenity.push_back("--filename=" + folder + "/");
		}

		Vector<str> kdialog{GetMemoryResource(MemTag::Editor)};
		kdialog.push_back("kdialog");
		kdialog.push_back("--title");
		kdialog.push_back(desc.title);
		if (desc.directories) {
			kdialog.push_back("--getexistingdirectory");
			kdialog.push_back(folder.empty() ? str(".") : folder);
		} else {
			kdialog.push_back("--getopenfilename");
			kdialog.push_back(folder.empty() ? str(".") : folder);
			if (!filterGlobs.empty()) {
				kdialog.push_back("Supported Files (" + filterGlobs + ");;All Files (*)");
			}
			if (desc.multiple) {
				kdialog.push_back("--multiple");
				kdialog.push_back("--separate-output");
			}
		}

		for (const Vector<str>* arguments : {&zenity, &kdialog}) {
			const ToolRun run = RunTool(*arguments, desc.directories, outPaths, outError);
			if (run != ToolRun::Missing) {
				return run == ToolRun::Closed;
			}
		}
		outError = "neither zenity nor kdialog is installed";
		return false;
	}

} // namespace Shalltear::EditorPlatform
