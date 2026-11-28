#include "Android/AndroidGradle.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/StringUtil.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <format>
#include <fstream>

namespace Shalltear::AndroidGradle {

	namespace {

		namespace fs = std::filesystem;

		constexpr std::string_view TemplateNames[] = {"settings.gradle.kts", "build.gradle.kts", "gradle.properties", "app/build.gradle.kts",
													  "gradle/wrapper/gradle-wrapper.properties"};
		constexpr std::string_view StarterText = "// libraries by Maven coordinates: \"implementation\"(\"com.example:library:1.0\")\ndependencies {\n}\n";
		constexpr std::string_view Placeholders[] = {"{{PROJECT_NAME}}", "{{PACKAGE}}", "{{ABI}}", "{{VERSION_CODE}}", "{{VERSION_NAME}}",
													 "{{MIN_API}}", "{{TARGET_API}}", "{{BUILD_TOOLS}}", "{{PLUGIN_VERSION}}", "{{GRADLE_URL}}",
													 "{{GRADLE_SHA256}}", "{{MANIFEST}}", "{{LIBRARIES}}", "{{ASSETS}}", "{{RESOURCES}}",
													 "{{USER_FOLDER}}", "{{JARS}}"};

		str EscapeProperty(std::string_view value) {
			str out;
			for (char c : value) {
				if (c == ':' || c == '=' || c == '\\') {
					out.push_back('\\');
				}
				out.push_back(c);
			}
			return out;
		}

		std::string_view Trim(std::string_view text) {
			const size_t begin = text.find_first_not_of(" \t\r");
			if (begin == std::string_view::npos) {
				return {};
			}
			return text.substr(begin, text.find_last_not_of(" \t\r") - begin + 1);
		}

		bool WriteText(const fs::path& path, std::string_view text) {
			std::error_code ec;
			fs::create_directories(path.parent_path(), ec);
			std::ofstream stream(path, std::ios::binary | std::ios::trunc);
			stream.write(text.data(), static_cast<std::streamsize>(text.size()));
			return static_cast<bool>(stream);
		}

		bool ParseNumber(std::string_view text, u32& out) {
			if (text.empty() || text.size() > 9 || text.find_first_not_of("0123456789") != std::string_view::npos) {
				return false;
			}
			out = static_cast<u32>(std::stoul(str(text)));
			return true;
		}

		// "path:line" or "path:line:column"
		bool SplitPosition(std::string_view located, str& file, u32& line) {
			size_t colon = located.rfind(':');
			u32 number = 0;
			if (colon == std::string_view::npos) {
				return false;
			}
			if (ParseNumber(located.substr(colon + 1), number) && colon > 0) {
				const size_t before = located.rfind(':', colon - 1);
				u32 first = 0;
				if (before != std::string_view::npos && before > 1 && ParseNumber(located.substr(before + 1, colon - before - 1), first)) {
					file = str(located.substr(0, before));
					line = first;
					return true;
				}
				file = str(located.substr(0, colon));
				line = number;
				return true;
			}
			return false;
		}

		bool ParseKotlinLine(std::string_view text, Issue& out) {
			const bool error = text.starts_with("e: ");
			if (!error && !text.starts_with("w: ")) {
				return false;
			}
			out = Issue{};
			out.severity = error ? BuildIssueSeverity::Error : BuildIssueSeverity::Warning;
			std::string_view rest = text.substr(3);
			if (rest.starts_with("file://")) {
				rest.remove_prefix(7);
				if (rest.size() > 3 && rest[0] == '/' && rest[2] == ':') {
					rest.remove_prefix(1);
				}
				const size_t space = rest.find(' ');
				std::string_view located = space == std::string_view::npos ? rest : rest.substr(0, space);
				if (located.ends_with(':')) {
					located.remove_suffix(1);
				}
				if (space != std::string_view::npos && SplitPosition(located, out.file, out.line)) {
					out.message = str(Trim(rest.substr(space + 1)));
					return true;
				}
			}
			out.message = str(Trim(rest));
			return true;
		}

		bool ParseJavacLine(std::string_view text, Issue& out) {
			for (const auto& [marker, severity] : {std::pair{std::string_view(": error: "), BuildIssueSeverity::Error},
												   std::pair{std::string_view(": warning: "), BuildIssueSeverity::Warning}}) {
				const size_t at = text.find(marker);
				if (at == std::string_view::npos) {
					continue;
				}
				out = Issue{};
				if (!SplitPosition(text.substr(0, at), out.file, out.line)) {
					return false;
				}
				out.severity = severity;
				out.message = str(Trim(text.substr(at + marker.size())));
				return true;
			}
			return false;
		}

	} // anonymous namespace

	str QuoteKotlin(std::string_view text) {
		str out;
		for (char c : text) {
			if (c == '\\' || c == '"' || c == '$') {
				out.push_back('\\');
			}
			out.push_back(c);
		}
		return out;
	}

	bool Render(const Input& input, std::span<const File> templates, Vector<File>& out, str& error) {
		out.clear();
		str jars;
		for (const str& jar : input.jars) {
			jars += std::format("{}\timplementation(files(\"{}\"))", jars.empty() ? "" : "\n", QuoteKotlin(jar));
		}
		const str values[] = {QuoteKotlin(input.projectName),
							  QuoteKotlin(input.packageName),
							  QuoteKotlin(input.abi),
							  std::format("{}", input.versionCode),
							  QuoteKotlin(input.versionName.empty() ? std::format("{}", input.versionCode) : input.versionName),
							  std::format("{}", input.minAPI),
							  std::format("{}", input.targetAPI),
							  QuoteKotlin(input.buildToolsVersion),
							  QuoteKotlin(input.pluginVersion),
							  EscapeProperty(input.gradleURL),
							  input.gradleSHA256,
							  QuoteKotlin(input.manifest),
							  QuoteKotlin(input.libraries),
							  QuoteKotlin(input.assets),
							  QuoteKotlin(input.resources),
							  QuoteKotlin(input.userFolder),
							  jars};
		static_assert(std::size(values) == std::size(Placeholders));
		for (const File& file : templates) {
			for (size_t open = file.text.find("{{"); open != str::npos; open = file.text.find("{{", open + 2)) {
				const size_t close = file.text.find("}}", open);
				const std::string_view key = close == str::npos ? std::string_view(file.text).substr(open) : std::string_view(file.text).substr(open, close + 2 - open);
				if (std::find(std::begin(Placeholders), std::end(Placeholders), key) == std::end(Placeholders)) {
					error = std::format("'{}' has an unknown {}", file.path, key);
					return false;
				}
			}
			str text = file.text;
			for (size_t index = 0; index < std::size(Placeholders); ++index) {
				text = StringUtil::Replace(text, Placeholders[index], values[index]);
			}
			out.push_back(File{file.path, std::move(text)});
		}
		return true;
	}

	bool ReadTemplates(Vector<File>& out, str& error) {
		out.clear();
		for (std::string_view name : TemplateNames) {
			const str path = std::format("{}/{}", TemplateFolder, name);
			str text = FileSystem::ReadTextFile(FileSystem::Resolve(Path(path)), MemTag::Editor);
			if (text.empty()) {
				error = std::format("'{}' was not found (is engine:// mounted?)", path);
				return false;
			}
			out.push_back(File{str(name), std::move(text)});
		}
		return true;
	}

	bool WriteFiles(const str& folder, std::span<const File> files, str& error) {
		for (const File& file : files) {
			const fs::path path = fs::path{folder} / fs::path(file.path);
			if (!WriteText(path, file.text)) {
				error = std::format("couldn't write '{}'", path.generic_string());
				return false;
			}
		}
		return true;
	}

	bool WriteStarter(const str& projectRoot) {
		const fs::path root{projectRoot};
		std::error_code ec;
		if (fs::exists(root / fs::path(StarterMarker), ec)) {
			return false;
		}
		const bool written = !fs::exists(root / fs::path(StarterFile), ec) && WriteText(root / fs::path(StarterFile), StarterText);
		WriteText(root / fs::path(StarterMarker), "");
		return written;
	}

	str GetTask(bool bundle, std::string_view configuration) {
		return std::format("{}{}", bundle ? "bundle" : "assemble", configuration == "Debug" ? "Debug" : "Release");
	}

	str GetOutputPath(const str& folder, bool bundle, std::string_view configuration) {
		const std::string_view type = configuration == "Debug" ? "debug" : "release";
		return bundle ? std::format("{}/app/build/outputs/bundle/{}/app-{}.aab", folder, type, type)
					  : std::format("{}/app/build/outputs/apk/{}/app-{}.apk", folder, type, type);
	}

	AndroidSigning::Command MakeCommand(const AndroidTools& tools, const str& folder, std::string_view task, const AndroidSigning::Key& key) {
		AndroidSigning::Command command;
		const str agent = std::format("-javaagent:{}/lib/agents/gradle-instrumentation-agent-{}.jar", tools.gradle, tools.gradleVersion);
		const str launcher = std::format("{}/lib/gradle-gradle-cli-main-{}.jar", tools.gradle, tools.gradleVersion);
		command.commandLine = std::format("{} -Xmx64m -Xms64m {} -Dorg.gradle.appname=gradle -jar {} --no-daemon --console=plain -p {} {}",
										  QuoteCommandArgument(tools.java), QuoteCommandArgument(agent), QuoteCommandArgument(launcher),
										  QuoteCommandArgument(folder), task);
		command.variables.push_back(ChildVariable{"JAVA_HOME", tools.jdkHome});
		command.variables.push_back(ChildVariable{"ANDROID_HOME", tools.sdkRoot});
		command.variables.push_back(ChildVariable{"SHALLTEAR_KEYSTORE", key.keystore});
		command.variables.push_back(ChildVariable{"SHALLTEAR_KEY_ALIAS", key.alias});
		command.variables.push_back(ChildVariable{"SHALLTEAR_STORE_PASSWORD", key.storePassword});
		command.variables.push_back(ChildVariable{"SHALLTEAR_KEY_PASSWORD", key.keyPassword});
		return command;
	}

	void ParseOutput(std::span<const str> lines, Vector<Issue>& out) {
		out.clear();
		bool compiled = false;
		str summary;
		for (size_t index = 0; index < lines.size(); ++index) {
			Issue issue;
			if (ParseKotlinLine(lines[index], issue) || ParseJavacLine(lines[index], issue)) {
				compiled = compiled || issue.severity == BuildIssueSeverity::Error;
				out.push_back(std::move(issue));
				continue;
			}
			if (Trim(lines[index]) != "* What went wrong:") {
				continue;
			}
			for (size_t next = index + 1; next < lines.size(); ++next) {
				std::string_view text = Trim(lines[next]);
				if (text.empty() || text.starts_with("* ")) {
					break;
				}
				if (text.starts_with(">")) {
					text = Trim(text.substr(1));
				} else if (!summary.empty()) {
					continue;
				}
				summary += (summary.empty() ? "" : " ") + str(text);
			}
		}
		if (!compiled && !summary.empty()) {
			out.push_back(Issue{BuildIssueSeverity::Error, {}, 0, summary});
		}
	}

	bool Build::Start(const AndroidSigning::Command& command, const str& folder) {
		_lines.clear();
		return _process.Start(command.commandLine, folder, command.variables);
	}

	bool Build::Pump(i32& exitCode) {
		Vector<str> drained{GetMemoryResource(MemTag::Editor)};
		const bool finished = _process.TryFinish(exitCode);
		_process.DrainLines(drained);
		for (str& line : drained) {
			const std::string_view text = Trim(line);
			if (text.starts_with("e: ") || text.find(": error: ") != std::string_view::npos) {
				SLT_LOG_ERROR("Build", "{}", line);
			} else if (text.starts_with("w: ") || text.find(": warning: ") != std::string_view::npos) {
				SLT_LOG_WARN("Build", "{}", line);
			} else if (text.starts_with("> Task ") || text.starts_with("BUILD ") || text.starts_with("FAILURE")) {
				SLT_LOG_INFO("Build", "{}", line);
			} else {
				SLT_LOG_TRACE("Build", "{}", line);
			}
			_lines.push_back(std::move(line));
		}
		return finished;
	}

	void Build::Kill() {
		if (_process.IsRunning()) {
			_process.Kill();
		}
	}

} // namespace Shalltear::AndroidGradle
