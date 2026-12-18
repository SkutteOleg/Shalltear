#include "BlendImport.h"

#include "glTFParser.h"

#include "Shalltear/Core/Asset/PakFormat.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Math/MathUtil.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Serialization/JSON.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/StringUtil.h"

#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/SettingsPresentation.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <thread>

namespace Shalltear {

	namespace {

		namespace fs = std::filesystem;

		// bump when command line or key format changes
		constexpr u32 CONVERSION_VERSION = 1;
		constexpr std::string_view ScriptPath = "engine://Blender/export_scene.py";
		constexpr std::string_view ReportPrefix = "SLT_BLEND_REPORT ";
		constexpr std::string_view WarningPrefix = "Warning: ";
		constexpr size_t KEPT_LINES = 64;

		struct Key {
			u64 tool = 0;
			u64 size = 0;
			u64 time = 0;
			u64 content = 0;
			str source;
			str report;
		};

		bool IsFile(const fs::path& path) {
			std::error_code ec;
			return fs::is_regular_file(path, ec) && !ec;
		}

		u64 HashText(std::string_view text, u64 seed) {
			return PakContentHash(text.data(), text.size(), seed);
		}

		u64 HashNumber(u64 value, u64 seed) {
			return PakContentHash(&value, sizeof(value), seed);
		}

		u64 HashFile(const Path& path) {
			const Buffer bytes = FileSystem::ReadFile(path, MemTag::Asset);
			return PakContentHash(bytes.data, bytes.size);
		}

		str ResolveConfigured(const str& configured) {
			const fs::path path(configured);
			if (IsFile(path)) {
				return path.generic_string();
			}
			std::error_code ec;
			if (fs::is_directory(path, ec) && !ec) {
				const fs::path inside = path / fs::path(str(BlendImport::GetExecutableName()));
				if (IsFile(inside)) {
					return inside.generic_string();
				}
			}
			return {};
		}

		bool ParseHex(std::string_view text, u64& out) {
			const auto parsed = std::from_chars(text.data(), text.data() + text.size(), out, 16);
			return parsed.ec == std::errc() && parsed.ptr == text.data() + text.size();
		}

		bool ParseDecimal(std::string_view text, u64& out) {
			const auto parsed = std::from_chars(text.data(), text.data() + text.size(), out);
			return parsed.ec == std::errc() && parsed.ptr == text.data() + text.size();
		}

		bool ReadKey(const Path& path, Key& out) {
			if (!FileSystem::Exists(path)) {
				return false;
			}
			const str text = FileSystem::ReadTextFile(path, MemTag::Asset);
			u32 found = 0;
			size_t start = 0;
			while (start < text.size()) {
				size_t end = text.find('\n', start);
				if (end == str::npos) {
					end = text.size();
				}
				const std::string_view line(text.data() + start, end - start);
				start = end + 1;
				const size_t space = line.find(' ');
				if (space == std::string_view::npos) {
					continue;
				}
				const std::string_view name = line.substr(0, space);
				const std::string_view value = line.substr(space + 1);
				if (name == "tool" && ParseHex(value, out.tool)) {
					found |= 1;
				} else if (name == "size" && ParseDecimal(value, out.size)) {
					found |= 2;
				} else if (name == "time" && ParseDecimal(value, out.time)) {
					found |= 4;
				} else if (name == "content" && ParseHex(value, out.content)) {
					found |= 8;
				} else if (name == "source") {
					out.source = str(value);
					found |= 16;
				} else if (name == "report") {
					out.report = str(value);
					found |= 32;
				}
			}
			return found == 63;
		}

		bool WriteKey(const Path& path, const Key& key) {
			const str text = std::format("tool {:016x}\nsize {}\ntime {}\ncontent {:016x}\nsource {}\nreport {}\n", key.tool, key.size, key.time,
										 key.content, key.source, key.report);
			return FileSystem::WriteTextFile(path, text);
		}

		bool ReadReport(std::string_view json, BlendImport::ConversionReport& out) {
			LinearAllocator arena(json.size() + 256, MemTag::Asset);
			const JSONValue root = JSONParse(json, arena);
			if (!root.IsObject()) {
				return false;
			}
			const f64 scale = root["unitScale"].AsNumber(1.0);
			out.unitScale = static_cast<f32>(scale);
			const JSONValue& warnings = root["warnings"];
			for (size_t i = 0; warnings.IsArray() && i < warnings.Size(); ++i) {
				out.warnings.push_back(str(warnings[i].AsString()));
			}
			return true;
		}

		str WriteReport(const BlendImport::ConversionReport& report) {
			JSONValue root = JSONValue::MakeObject();
			root.AddMember("unitScale", JSONValue::MakeFloat(report.unitScale));
			JSONValue warnings = JSONValue::MakeArray();
			for (const str& warning : report.warnings) {
				warnings.Push(JSONValue::MakeString(warning));
			}
			root.AddMember("warnings", std::move(warnings));
			return JSONSerialize(root, false);
		}

		str ErrorLine(const Vector<str>& lines) {
			for (auto line = lines.rbegin(); line != lines.rend(); ++line) {
				if (line->find("Error") == str::npos && line->find("ERROR") == str::npos) {
					continue;
				}
				const size_t bar = line->find("| ");
				std::string_view text = bar == str::npos ? std::string_view(*line) : std::string_view(*line).substr(bar + 2);
				for (std::string_view label : {std::string_view("ERROR "), std::string_view("Error: ")}) {
					if (text.starts_with(label)) {
						text.remove_prefix(label.size());
					}
				}
				return str(text);
			}
			for (auto line = lines.rbegin(); line != lines.rend(); ++line) {
				if (!StringUtil::Trim(*line).empty()) {
					return *line;
				}
			}
			return str("no output");
		}

		void SweepOrphans(const fs::path& folder) {
			std::error_code ec;
			for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
				if (it->path().extension() != ".key") {
					continue;
				}
				Key key;
				const Path keyPath(it->path().generic_string());
				if (ReadKey(keyPath, key) && FileSystem::Exists(Path(key.source))) {
					continue;
				}
				std::error_code removed;
				fs::remove(it->path(), removed);
				fs::path model = it->path();
				model.replace_extension(".glb");
				fs::remove(model, removed);
			}
		}

		struct FoundBlender {
			str configured;
			str path;
		};

		str FindBlenderCached(str& outError) {
			static FoundBlender found;
			const ImportPreferences* preferences = BlendImport::Preferences();
			const str configured = preferences ? preferences->blenderPath : str();
			if (found.path.empty() || found.configured != configured || !IsFile(fs::path(found.path))) {
				found.configured = configured;
				found.path = BlendImport::FindBlender(BlendImport::GetDefaultSearch(), outError);
			}
			return found.path;
		}

	} // anonymous namespace

	namespace BlendImport {

		ImportPreferences* Preferences() {
			return Settings::DeclareCategory<ImportPreferences>(PreferencesCategory, SettingScope::User);
		}

		void AppendPathEntries(std::string_view value, char separator, Vector<str>& out) {
			size_t start = 0;
			while (start <= value.size()) {
				size_t end = value.find(separator, start);
				if (end == std::string_view::npos) {
					end = value.size();
				}
				const std::string_view directory = value.substr(start, end - start);
				if (!directory.empty()) {
					out.push_back((fs::path(directory) / fs::path(str(GetExecutableName()))).generic_string());
				}
				start = end + 1;
			}
		}

		void AppendSteamLibraries(const fs::path& steamRoot, Vector<str>& out) {
			const fs::path inBlender = fs::path("steamapps") / "common" / "Blender" / fs::path(str(GetExecutableName()));
			out.push_back((steamRoot / inBlender).generic_string());
			// FileSystem reads become import inputs
			std::ifstream file(steamRoot / "steamapps" / "libraryfolders.vdf", std::ios::binary);
			const str libraries((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
			size_t at = 0;
			while ((at = libraries.find("\"path\"", at)) != str::npos) {
				at += 6;
				const size_t open = libraries.find('"', at);
				const size_t close = open == str::npos ? str::npos : libraries.find('"', open + 1);
				if (close == str::npos) {
					break;
				}
				str folder;
				for (size_t i = open + 1; i < close; ++i) {
					if (libraries[i] == '\\' && i + 1 < close && libraries[i + 1] == '\\') {
						++i;
					}
					folder.push_back(libraries[i]);
				}
				out.push_back((fs::path(folder) / inBlender).generic_string());
				at = close + 1;
			}
		}

		Search GetDefaultSearch() {
			Search search;
			if (const ImportPreferences* preferences = Preferences()) {
				search.configured = preferences->blenderPath;
			}
			AppendInstallLocations(search.candidates);
			return search;
		}

		str FindBlender(const Search& search, str& outError) {
			if (!StringUtil::Trim(search.configured).empty()) {
				str resolved = ResolveConfigured(StringUtil::Trim(search.configured));
				if (resolved.empty()) {
					outError = std::format("Blender Path '{}' has no Blender executable. Fix it in Preferences > Import (or clear it)", search.configured);
				}
				return resolved;
			}
			for (const str& candidate : search.candidates) {
				if (IsFile(fs::path(candidate))) {
					return fs::path(candidate).generic_string();
				}
			}
			outError = "Blender wasn't found. Install it (or set Blender Path in Preferences > Import)";
			return {};
		}

		bool Convert(const Conversion& conversion, ConversionReport& outReport, str& outError) {
			outReport = {};
			const fs::path output(conversion.output);
			std::error_code ec;
			fs::create_directories(output.parent_path(), ec);
			fs::remove(output, ec);

			const str command = std::format("{} --background --factory-startup --disable-autoexec -noaudio --python-exit-code 1 {} --python {} -- {}",
											QuoteCommandArgument(conversion.blender), QuoteCommandArgument(conversion.source),
											QuoteCommandArgument(conversion.script), QuoteCommandArgument(output.generic_string()));
			ChildProcess child;
			if (!child.Start(command, output.parent_path().generic_string())) {
				outError = std::format("Blender couldn't be started ('{}')", conversion.blender);
				return false;
			}

			Vector<str> kept{GetMemoryResource(MemTag::Asset)};
			Vector<str> drained{GetMemoryResource(MemTag::Asset)};
			bool reported = false;
			auto take = [&] {
				drained.clear();
				child.DrainLines(drained);
				for (str& line : drained) {
					if (StringUtil::StartsWith(line, ReportPrefix)) {
						reported = ReadReport(std::string_view(line).substr(ReportPrefix.size()), outReport);
						continue;
					}
					if (StringUtil::StartsWith(line, WarningPrefix)) {
						str warning = StringUtil::Trim(std::string_view(line).substr(WarningPrefix.size()));
						if (std::find(outReport.warnings.begin(), outReport.warnings.end(), warning) == outReport.warnings.end()) {
							outReport.warnings.push_back(std::move(warning));
						}
					}
					if (kept.size() == KEPT_LINES) {
						kept.erase(kept.begin());
					}
					kept.push_back(std::move(line));
				}
			};

			i32 exitCode = -1;
			bool finished = false;
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(conversion.timeoutSeconds);
			while (!(finished = child.TryFinish(exitCode)) && std::chrono::steady_clock::now() < deadline) {
				take();
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			if (!finished) {
				child.Kill();
				outError = std::format("Blender didn't finish in {} s", conversion.timeoutSeconds);
				return false;
			}
			take();

			if (exitCode != 0) {
				outError = std::format("Blender exited with {}: {}", exitCode, ErrorLine(kept));
				return false;
			}
			if (!reported) {
				outError = std::format("Blender's export script didn't finish: {}", ErrorLine(kept));
				return false;
			}
			if (!IsFile(output)) {
				outError = std::format("Blender wrote no '{}'", output.generic_string());
				return false;
			}
			return true;
		}

		void ApplyUnitScale(ModelParseResult& parsed, f32 unitScale) {
			if (!(unitScale > 0.0f) || !Math::IsFinite(unitScale) || unitScale == 1.0f) {
				return;
			}
			for (ModelNode& node : parsed.nodes) {
				if (node.parent >= 0) {
					continue;
				}
				node.position *= unitScale;
				node.scale *= unitScale;
				node.localMatrix = Mat4::Scale(Vec3(unitScale, unitScale, unitScale)) * node.localMatrix;
			}
			for (ModelTrack& track : parsed.tracks) {
				if (track.node < 0 || static_cast<size_t>(track.node) >= parsed.nodes.size() ||
					parsed.nodes[static_cast<size_t>(track.node)].parent >= 0) {
					continue;
				}
				if (track.channel != ModelChannel::Translation && track.channel != ModelChannel::Scale) {
					continue;
				}
				for (Vec4& value : track.values) {
					value.x *= unitScale;
					value.y *= unitScale;
					value.z *= unitScale;
				}
			}
		}

		Path GetCacheFolder() {
			const Path project = FileSystem::Resolve(Path("project://Library/Blender"));
			if (project.ToString().find("://") == str::npos) {
				return project;
			}
			std::error_code ec;
			return Path(fs::absolute(fs::path("Library") / "Blender", ec).generic_string());
		}

		void RegisterPreferences(const void* owner) {
			Preferences();

			SettingsCategoryPresentation category;
			category.label = "Import";
			category.tooltip = "Apps this computer imports models with.";
			category.audience = SettingsAudience::EditorOnly;
			category.keywords = "blender blend model import convert";
			category.order = 25;
			SettingsPresentation::RegisterCategory(PreferencesCategory, std::move(category), owner);

			SettingsFieldPresentation blender;
			blender.label = "Blender Path";
			blender.tooltip = "Blender executable (or its folder) for .blend imports. Empty searches this computer.";
			blender.keywords = "blender blend executable";
			SettingsPresentation::RegisterField(PreferencesCategory, "blenderPath", std::move(blender), owner);
		}

	} // namespace BlendImport

	ModelParseResult ParseBlend(const Path& sourcePhysicalPath, const ModelParseOptions& options) {
		ModelParseResult failed;
		const str blender = FindBlenderCached(failed.error);
		if (blender.empty()) {
			return failed;
		}
		const Path script = FileSystem::Resolve(Path(str(ScriptPath)));
		const Buffer scriptBytes = FileSystem::ReadFile(script, MemTag::Asset);
		if (scriptBytes.size == 0) {
			failed.error = std::format("'{}' is missing. Reinstall the editor", ScriptPath);
			return failed;
		}

		const Path blenderPath(blender);
		u64 tool = HashNumber(CONVERSION_VERSION, 0xCBF29CE484222325ull);
		tool = HashText(blender, tool);
		tool = HashNumber(FileSystem::GetFileSize(blenderPath), tool);
		tool = HashNumber(FileSystem::GetLastWriteTime(blenderPath), tool);
		tool = PakContentHash(scriptBytes.data, scriptBytes.size, tool);

		const str identity = FileSystem::Virtualize(sourcePhysicalPath).ToString();
		const str stem = SanitizeName(fs::path(sourcePhysicalPath.ToString()).stem().string(), "model", 0);
		const fs::path folder(BlendImport::GetCacheFolder().ToString());
		const str entry = std::format("{}-{:016x}", stem, HashText(identity, 0xCBF29CE484222325ull));
		const Path modelPath((folder / (entry + ".glb")).generic_string());
		const Path keyPath((folder / (entry + ".key")).generic_string());

		Key key;
		key.tool = tool;
		key.size = FileSystem::GetFileSize(sourcePhysicalPath);
		key.time = FileSystem::GetLastWriteTime(sourcePhysicalPath);
		key.source = identity;

		Key stored;
		bool fresh = ReadKey(keyPath, stored) && stored.tool == key.tool && stored.size == key.size && stored.source == key.source &&
					 IsFile(fs::path(modelPath.ToString()));
		if (fresh && stored.time != key.time) {
			key.content = HashFile(sourcePhysicalPath);
			fresh = key.content == stored.content;
			if (fresh) {
				stored.time = key.time;
				WriteKey(keyPath, stored);
			}
		}

		BlendImport::ConversionReport report;
		if (fresh) {
			ReadReport(stored.report, report);
		} else {
			if (key.content == 0) {
				key.content = HashFile(sourcePhysicalPath);
			}
			std::error_code ec;
			fs::remove(fs::path(keyPath.ToString()), ec);

			BlendImport::Conversion conversion;
			conversion.blender = blender;
			conversion.script = script.ToString();
			conversion.source = fs::path(sourcePhysicalPath.ToString()).generic_string();
			conversion.output = modelPath.ToString();
			const auto began = std::chrono::steady_clock::now();
			if (!BlendImport::Convert(conversion, report, failed.error)) {
				return failed;
			}
			const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
			SLT_LOG_INFO("Graphics", "converted '{}' with Blender in {} ms", identity, took);

			key.report = WriteReport(report);
			if (!WriteKey(keyPath, key)) {
				SLT_LOG_WARN("Graphics", "couldn't write '{}'", keyPath.ToString());
			}
			SweepOrphans(folder);
		}

		ModelParseResult parsed = ParseGLTF(modelPath, options);
		if (!parsed.success) {
			parsed.error = std::format("Blender's glTF output didn't parse: {}", parsed.error);
			return parsed;
		}
		BlendImport::ApplyUnitScale(parsed, report.unitScale);
		for (const str& warning : report.warnings) {
			SLT_LOG_WARN("Graphics", "Blender: '{}': {}", identity, warning);
		}
		return parsed;
	}

} // namespace Shalltear
