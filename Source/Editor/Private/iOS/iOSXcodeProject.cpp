#include "iOS/iOSXcodeProject.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/StringUtil.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <system_error>

namespace Shalltear::iOSXcodeProject {

	namespace {

		namespace fs = std::filesystem;

		u64 HashFNV1a64(std::string_view input, u64 seed) {
			u64 hash = seed;
			for (unsigned char ch : input) {
				hash ^= static_cast<u64>(ch);
				hash *= 1099511628211ull;
			}
			return hash;
		}

		str QuotePbx(std::string_view value) {
			str out = "\"";
			out.reserve(value.size() + 2);
			for (char ch : value) {
				if (ch == '\\' || ch == '"') {
					out.push_back('\\');
				}
				out.push_back(ch);
			}
			out.push_back('"');
			return out;
		}

		str EscapeXML(std::string_view text) {
			str out;
			out.reserve(text.size());
			for (char ch : text) {
				switch (ch) {
				case '&':
					out += "&amp;";
					break;
				case '<':
					out += "&lt;";
					break;
				case '>':
					out += "&gt;";
					break;
				case '"':
					out += "&quot;";
					break;
				case '\'':
					out += "&apos;";
					break;
				default:
					out.push_back(ch);
					break;
				}
			}
			return out;
		}

		void AddUnique(Vector<str>& list, const str& item) {
			if (!item.empty() && std::find(list.begin(), list.end(), item) == list.end()) {
				list.push_back(item);
			}
		}

		Vector<str> SplitNinjaTokens(std::string_view text) {
			Vector<str> tokens{GetMemoryResource(MemTag::Editor)};
			size_t i = 0;
			while (i < text.size()) {
				while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) {
					++i;
				}
				if (i >= text.size()) {
					break;
				}
				str token;
				bool inQuotes = false;
				char quoteChar = 0;
				while (i < text.size()) {
					const char ch = text[i];
					if (!inQuotes && (ch == ' ' || ch == '\t')) {
						break;
					}
					if (!inQuotes && ch == '$' && i + 1 < text.size()) {
						const char next = text[i + 1];
						if (next == ' ' || next == ':' || next == '$') {
							token.push_back(next);
							i += 2;
							continue;
						}
					}
					if (!inQuotes && (ch == '"' || ch == '\'')) {
						inQuotes = true;
						quoteChar = ch;
						++i;
						continue;
					}
					if (inQuotes && ch == quoteChar) {
						inQuotes = false;
						++i;
						continue;
					}
					token.push_back(ch);
					++i;
				}
				if (!token.empty()) {
					tokens.push_back(std::move(token));
				}
			}
			return tokens;
		}

		str ResolvePath(const str& baseDir, const str& raw) {
			if (raw.empty()) {
				return {};
			}
			const fs::path candidate(raw);
			if (candidate.is_absolute() || raw.front() == '/') {
				return candidate.lexically_normal().generic_string();
			}
			return (fs::path(baseDir) / candidate).lexically_normal().generic_string();
		}

		str FileTypeForPath(const fs::path& path) {
			std::error_code ec;
			if (path.extension() == ".xcassets") {
				return "folder.assetcatalog";
			}
			if (fs::is_directory(path, ec)) {
				return "folder";
			}
			const str ext = StringUtil::ToLower(path.extension().generic_string());
			if (ext == ".mm") {
				return "sourcecode.cpp.objcpp";
			}
			if (ext == ".m") {
				return "sourcecode.c.objc";
			}
			if (ext == ".cpp" || ext == ".cc" || ext == ".cxx") {
				return "sourcecode.cpp.cpp";
			}
			if (ext == ".c") {
				return "sourcecode.c.c";
			}
			if (ext == ".plist") {
				return "text.plist.xml";
			}
			if (ext == ".txt") {
				return "text";
			}
			return "file";
		}

		str RelativeOrAbsolute(const fs::path& projectDir, const str& filePath) {
			std::error_code ec;
			const fs::path abs = fs::weakly_canonical(fs::path(filePath), ec);
			const fs::path base = fs::weakly_canonical(projectDir, ec);
			if (!ec) {
				const fs::path rel = abs.lexically_relative(base);
				const str relStr = rel.generic_string();
				if (!relStr.empty() && !relStr.starts_with("..")) {
					return relStr;
				}
			}
			return fs::path(filePath).generic_string();
		}

		struct FileEntry {
			str fileRefId;
			str buildFileId;
			str name;
			str path;
			str sourceTree;
			str fileType;
		};

		str RenderBuildConfiguration(const str& configId, const str& name, const ExportOptions& options,
									 const str& infoPlistRefPath, const Vector<str>& ldFlags, bool isTarget) {
			const str shortVersion = options.version.empty() ? str("1.0") : options.version;
			const str buildVersion = options.buildNumber > 0 ? std::to_string(options.buildNumber) : str("1");
			const bool isDebug = name == "Debug";

			str out;
			out += std::format("\t\t{} /* {} */ = {{\n", configId, name);
			out += "\t\t\tisa = XCBuildConfiguration;\n";
			out += "\t\t\tbuildSettings = {\n";
			if (!isTarget) {
				out += "\t\t\t\tALWAYS_SEARCH_USER_PATHS = NO;\n";
				out += "\t\t\t\tARCHS = arm64;\n";
				out += "\t\t\t\tCLANG_CXX_LANGUAGE_STANDARD = \"c++20\";\n";
				out += "\t\t\t\tCLANG_CXX_LIBRARY = \"libc++\";\n";
				out += "\t\t\t\tCLANG_ENABLE_MODULES = YES;\n";
				out += "\t\t\t\tCLANG_ENABLE_OBJC_ARC = YES;\n";
				out += std::format("\t\t\t\tDEBUG_INFORMATION_FORMAT = {};\n", isDebug ? "dwarf" : "\"dwarf-with-dsym\"");
				out += std::format("\t\t\t\tENABLE_TESTABILITY = {};\n", isDebug ? "YES" : "NO");
				out += std::format("\t\t\t\tGCC_OPTIMIZATION_LEVEL = {};\n", isDebug ? "0" : "s");
				out += std::format("\t\t\t\tIPHONEOS_DEPLOYMENT_TARGET = {};\n", options.minimumVersion);
				out += std::format("\t\t\t\tONLY_ACTIVE_ARCH = {};\n", isDebug ? "YES" : "NO");
				out += std::format("\t\t\t\tSDKROOT = {};\n", options.isSimulator ? "iphonesimulator" : "iphoneos");
			} else {
				out += "\t\t\t\tARCHS = arm64;\n";
				if (!options.appIconCatalogPath.empty()) {
					out += "\t\t\t\tASSETCATALOG_COMPILER_APPICON_NAME = AppIcon;\n";
				}
				if (!options.signingIdentity.empty() && options.signingIdentity != "-") {
					out += std::format("\t\t\t\tCODE_SIGN_IDENTITY = {};\n", QuotePbx(options.signingIdentity));
					out += "\t\t\t\tCODE_SIGN_STYLE = Manual;\n";
				} else {
					out += "\t\t\t\tCODE_SIGN_STYLE = Automatic;\n";
				}
				if (!options.teamId.empty()) {
					out += std::format("\t\t\t\tDEVELOPMENT_TEAM = {};\n", QuotePbx(options.teamId));
				}
				out += std::format("\t\t\t\tCURRENT_PROJECT_VERSION = {};\n", QuotePbx(buildVersion));
				out += "\t\t\t\tGENERATE_INFOPLIST_FILE = NO;\n";
				out += std::format("\t\t\t\tINFOPLIST_FILE = {};\n", QuotePbx(infoPlistRefPath));
				out += std::format("\t\t\t\tIPHONEOS_DEPLOYMENT_TARGET = {};\n", options.minimumVersion);
				out += "\t\t\t\tLD_RUNPATH_SEARCH_PATHS = (\n\t\t\t\t\t\"$(inherited)\",\n\t\t\t\t\t\"@executable_path/Frameworks\",\n\t\t\t\t);\n";
				out += std::format("\t\t\t\tMARKETING_VERSION = {};\n", QuotePbx(shortVersion));
				if (!ldFlags.empty()) {
					out += "\t\t\t\tOTHER_LDFLAGS = (\n\t\t\t\t\t\"$(inherited)\",\n";
					for (const str& flag : ldFlags) {
						out += std::format("\t\t\t\t\t{},\n", QuotePbx(flag));
					}
					out += "\t\t\t\t);\n";
				}
				out += std::format("\t\t\t\tPRODUCT_BUNDLE_IDENTIFIER = {};\n", QuotePbx(options.bundleId));
				out += std::format("\t\t\t\tPRODUCT_NAME = {};\n", QuotePbx(options.executableName));
				out += std::format("\t\t\t\tSDKROOT = {};\n", options.isSimulator ? "iphonesimulator" : "iphoneos");
				out += std::format("\t\t\t\tSUPPORTED_PLATFORMS = {};\n",
								   options.isSimulator ? "\"iphonesimulator\"" : "\"iphoneos\"");
				out += "\t\t\t\tTARGETED_DEVICE_FAMILY = \"1,2\";\n";
			}
			out += "\t\t\t};\n";
			out += std::format("\t\t\tname = {};\n", name);
			out += "\t\t};\n";
			return out;
		}

		str RenderScheme(const ExportOptions& options, const str& targetId) {
			const str appName = options.executableName + ".app";
			const str container = "container:" + options.projectName + ".xcodeproj";
			str xml;
			xml += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
			xml += "<Scheme LastUpgradeVersion = \"1600\" version = \"1.7\">\n";
			xml += "\t<BuildAction parallelizeBuildables = \"YES\" buildImplicitDependencies = \"YES\">\n";
			xml += "\t\t<BuildActionEntries>\n";
			xml += "\t\t\t<BuildActionEntry buildForTesting = \"YES\" buildForRunning = \"YES\" buildForProfiling = \"YES\" buildForArchiving = \"YES\" buildForAnalyzing = \"YES\">\n";
			xml += std::format("\t\t\t\t<BuildableReference BuildableIdentifier = \"primary\" BlueprintIdentifier = \"{}\" BuildableName = \"{}\" BlueprintName = \"{}\" ReferencedContainer = \"{}\">\n",
							   targetId, EscapeXML(appName), EscapeXML(options.projectName), EscapeXML(container));
			xml += "\t\t\t\t</BuildableReference>\n";
			xml += "\t\t\t</BuildActionEntry>\n";
			xml += "\t\t</BuildActionEntries>\n";
			xml += "\t</BuildAction>\n";
			xml += "\t<LaunchAction buildConfiguration = \"Debug\" selectedDebuggerIdentifier = \"Xcode.DebuggerFoundation.Debugger.LLDB\" selectedLauncherIdentifier = \"Xcode.DebuggerFoundation.Launcher.LLDB\" launchStyle = \"0\" useCustomWorkingDirectory = \"NO\" ignoresPersistentStateOnLaunch = \"NO\" debugDocumentVersioning = \"YES\" debugServiceExtension = \"internal\" allowLocationSimulation = \"YES\">\n";
			xml += "\t\t<BuildableProductRunnable runnableDebuggingMode = \"0\">\n";
			xml += std::format("\t\t\t<BuildableReference BuildableIdentifier = \"primary\" BlueprintIdentifier = \"{}\" BuildableName = \"{}\" BlueprintName = \"{}\" ReferencedContainer = \"{}\">\n",
							   targetId, EscapeXML(appName), EscapeXML(options.projectName), EscapeXML(container));
			xml += "\t\t\t</BuildableReference>\n";
			xml += "\t\t</BuildableProductRunnable>\n";
			xml += "\t</LaunchAction>\n";
			xml += "\t<ArchiveAction buildConfiguration = \"Release\" revealArchiveInOrganizer = \"YES\">\n";
			xml += "\t</ArchiveAction>\n";
			xml += "</Scheme>\n";
			return xml;
		}

	} // anonymous namespace

	str MakeObjectId(std::string_view key) {
		const u64 hi = HashFNV1a64(key, 14695981039346656037ull);
		const u64 lo = HashFNV1a64(key, 1099511628211ull ^ hi);
		return std::format("{:016X}{:08X}", hi, static_cast<u32>(lo >> 32));
	}

	bool ParseNinjaLinkManifest(const str& ninjaFile, const str& intermediateDir,
								std::string_view targetOutputName, LinkManifest& out) {
		out = LinkManifest{};
		const str text = FileSystem::ReadTextFile(Path(ninjaFile), MemTag::Editor);
		if (text.empty()) {
			return false;
		}

		// collect blocks starting with `build ...: CXX_EXECUTABLE_LINKER__...`
		struct LinkBlock {
			str headerLine;
			str linkFlags;
			str linkLibraries;
			str targetFile;
		};
		Vector<LinkBlock> blocks{GetMemoryResource(MemTag::Editor)};

		size_t pos = 0;
		while (pos < text.size()) {
			const size_t lineEnd = std::min(text.find('\n', pos), text.size());
			std::string_view line(text.data() + pos, lineEnd - pos);
			pos = lineEnd + 1;
			if (!line.empty() && line.back() == '\r') {
				line.remove_suffix(1);
			}
			if (!line.starts_with("build ") || line.find(": CXX_EXECUTABLE_LINKER__") == std::string_view::npos) {
				continue;
			}

			LinkBlock block;
			block.headerLine = str(line);
			while (pos < text.size()) {
				const size_t nextEnd = std::min(text.find('\n', pos), text.size());
				std::string_view sub(text.data() + pos, nextEnd - pos);
				if (!sub.empty() && sub.back() == '\r') {
					sub.remove_suffix(1);
				}
				if (sub.empty() || (sub[0] != ' ' && sub[0] != '\t')) {
					break;
				}
				pos = nextEnd + 1;
				const str trimmed = StringUtil::Trim(str(sub));
				if (trimmed.starts_with("LINK_FLAGS = ")) {
					block.linkFlags = trimmed.substr(13);
				} else if (trimmed.starts_with("LINK_LIBRARIES = ")) {
					block.linkLibraries = trimmed.substr(17);
				} else if (trimmed.starts_with("TARGET_FILE = ")) {
					block.targetFile = trimmed.substr(14);
				}
			}
			blocks.push_back(std::move(block));
		}

		if (blocks.empty()) {
			return false;
		}

		const LinkBlock* chosen = &blocks.back();
		if (!targetOutputName.empty()) {
			for (const LinkBlock& block : blocks) {
				if (fs::path(block.targetFile).filename().generic_string() == targetOutputName) {
					chosen = &block;
					break;
				}
			}
		}

		// parse object inputs after `: CXX_EXECUTABLE_LINKER__<rule>` and before `|`
		const size_t ruleStart = chosen->headerLine.find(": CXX_EXECUTABLE_LINKER__");
		const size_t inputsStart = chosen->headerLine.find(' ', ruleStart + 2);
		if (inputsStart != str::npos) {
			const size_t pipePos = chosen->headerLine.find(" |", inputsStart);
			const std::string_view inputsSlice(chosen->headerLine.data() + inputsStart,
											   (pipePos == str::npos ? chosen->headerLine.size() : pipePos) - inputsStart);
			for (const str& token : SplitNinjaTokens(inputsSlice)) {
				if (!token.empty()) {
					AddUnique(out.objects, ResolvePath(intermediateDir, token));
				}
			}
		}

		// parse LINK_FLAGS for -Wl,-force_load,<path>
		const Vector<str> flagTokens = SplitNinjaTokens(chosen->linkFlags);
		for (size_t i = 0; i < flagTokens.size(); ++i) {
			const str& token = flagTokens[i];
			constexpr std::string_view FORCE_LOAD_PREFIX = "-Wl,-force_load,";
			if (token.starts_with(FORCE_LOAD_PREFIX)) {
				AddUnique(out.forceLoadLibraries, ResolvePath(intermediateDir, token.substr(FORCE_LOAD_PREFIX.size())));
			} else if (token == "-force_load" && i + 1 < flagTokens.size()) {
				AddUnique(out.forceLoadLibraries, ResolvePath(intermediateDir, flagTokens[++i]));
			}
		}

		// parse LINK_LIBRARIES for .a/.o libs, -framework <Name>, and -l<lib>
		const Vector<str> libTokens = SplitNinjaTokens(chosen->linkLibraries);
		for (size_t i = 0; i < libTokens.size(); ++i) {
			const str& token = libTokens[i];
			if (token == "-framework" && i + 1 < libTokens.size()) {
				AddUnique(out.frameworks, libTokens[++i]);
			} else if (token.starts_with("-l")) {
				AddUnique(out.extraLinkerFlags, token);
			} else if (token.ends_with(".a") || token.ends_with(".o")) {
				const str resolved = ResolvePath(intermediateDir, token);
				if (std::find(out.forceLoadLibraries.begin(), out.forceLoadLibraries.end(), resolved) == out.forceLoadLibraries.end()) {
					AddUnique(out.libraries, resolved);
				}
			}
		}

		return true;
	}

	bool ExportXcodeProject(const ExportOptions& options, str& outProjectPath, str& outError) {
		outProjectPath.clear();
		outError.clear();

		if (options.projectName.empty() || options.executableName.empty() || options.bundleId.empty() || options.outputDirectory.empty()) {
			outError = "Xcode export requires projectName, executableName, bundleId, and outputDirectory";
			return false;
		}

		std::error_code ec;
		const fs::path outDir(options.outputDirectory);
		const fs::path xcodeprojDir = outDir / (options.projectName + ".xcodeproj");
		const fs::path schemesDir = xcodeprojDir / "xcshareddata" / "xcschemes";
		fs::create_directories(schemesDir, ec);
		if (ec) {
			outError = std::format("couldn't create '{}' ({})", xcodeprojDir.generic_string(), ec.message());
			return false;
		}

		Vector<str> sourcePaths = options.sourceFiles;
		if (sourcePaths.empty()) {
			const fs::path supportDir = outDir / "XcodeSupport";
			fs::create_directories(supportDir, ec);
			const fs::path shimPath = supportDir / "ShalltearXcodeShim.mm";
			const str shimSource = "// GENERATED by Shalltear iOS Xcode exporter.\n"
								   "namespace { [[maybe_unused]] int ShalltearXcodeBuildAnchor() { return 0; } }\n";
			if (!FileSystem::WriteTextFile(Path(shimPath.generic_string()), shimSource)) {
				outError = std::format("couldn't write '{}'", shimPath.generic_string());
				return false;
			}
			sourcePaths.push_back(shimPath.generic_string());
		}

		const str rootProjectId = MakeObjectId("project:" + options.projectName);
		const str mainGroupId = MakeObjectId("group:main");
		const str sourcesGroupId = MakeObjectId("group:sources");
		const str resourcesGroupId = MakeObjectId("group:resources");
		const str productsGroupId = MakeObjectId("group:products");
		const str productRefId = MakeObjectId("product:" + options.executableName + ".app");
		const str nativeTargetId = MakeObjectId("target:" + options.projectName);
		const str sourcesPhaseId = MakeObjectId("phase:sources");
		const str frameworksPhaseId = MakeObjectId("phase:frameworks");
		const str resourcesPhaseId = MakeObjectId("phase:resources");
		const str projectConfigListId = MakeObjectId("configs:project");
		const str targetConfigListId = MakeObjectId("configs:target");
		const str projectDebugId = MakeObjectId("config:project:Debug");
		const str projectReleaseId = MakeObjectId("config:project:Release");
		const str targetDebugId = MakeObjectId("config:target:Debug");
		const str targetReleaseId = MakeObjectId("config:target:Release");
		const str infoPlistRefId = MakeObjectId("file:Info.plist");

		auto makeFileEntry = [&](const str& kind, const str& rawPath) {
			FileEntry entry;
			const fs::path p(rawPath);
			entry.name = p.filename().generic_string();
			const str rel = RelativeOrAbsolute(outDir, rawPath);
			const bool isAbs = fs::path(rel).is_absolute();
			entry.path = rel;
			entry.sourceTree = isAbs ? "<absolute>" : "\"<group>\"";
			entry.fileType = FileTypeForPath(p);
			entry.fileRefId = MakeObjectId(kind + ":ref:" + rel);
			entry.buildFileId = MakeObjectId(kind + ":build:" + rel);
			return entry;
		};

		Vector<FileEntry> sourceEntries{GetMemoryResource(MemTag::Editor)};
		for (const str& src : sourcePaths) {
			sourceEntries.push_back(makeFileEntry("src", src));
		}

		Vector<FileEntry> resourceEntries{GetMemoryResource(MemTag::Editor)};
		for (const str& res : options.resourcePaths) {
			resourceEntries.push_back(makeFileEntry("res", res));
		}
		if (!options.appIconCatalogPath.empty()) {
			resourceEntries.push_back(makeFileEntry("res", options.appIconCatalogPath));
		}

		const str infoPlistRefPath = options.infoPlistPath.empty() ? str("Info.plist") : RelativeOrAbsolute(outDir, options.infoPlistPath);
		const str infoPlistTree = fs::path(infoPlistRefPath).is_absolute() ? "<absolute>" : "\"<group>\"";

		Vector<str> ldFlags{GetMemoryResource(MemTag::Editor)};
		for (const str& obj : options.link.objects) {
			ldFlags.push_back(obj);
		}
		for (const str& lib : options.link.forceLoadLibraries) {
			ldFlags.push_back("-Wl,-force_load," + lib);
		}
		for (const str& lib : options.link.libraries) {
			ldFlags.push_back(lib);
		}
		for (const str& framework : options.link.frameworks) {
			ldFlags.push_back("-framework");
			ldFlags.push_back(framework);
		}
		for (const str& flag : options.link.extraLinkerFlags) {
			ldFlags.push_back(flag);
		}

		str pbx;
		pbx += "// !$*UTF8*$!\n";
		pbx += "{\n";
		pbx += "\tarchiveVersion = 1;\n";
		pbx += "\tclasses = {\n\t};\n";
		pbx += "\tobjectVersion = 56;\n";
		pbx += "\tobjects = {\n";

		pbx += "\n/* Begin PBXBuildFile section */\n";
		for (const FileEntry& entry : sourceEntries) {
			pbx += std::format("\t\t{} /* {} in Sources */ = {{isa = PBXBuildFile; fileRef = {} /* {} */; }};\n",
							   entry.buildFileId, entry.name, entry.fileRefId, entry.name);
		}
		for (const FileEntry& entry : resourceEntries) {
			pbx += std::format("\t\t{} /* {} in Resources */ = {{isa = PBXBuildFile; fileRef = {} /* {} */; }};\n",
							   entry.buildFileId, entry.name, entry.fileRefId, entry.name);
		}
		pbx += "/* End PBXBuildFile section */\n";

		pbx += "\n/* Begin PBXFileReference section */\n";
		pbx += std::format("\t\t{} /* {}.app */ = {{isa = PBXFileReference; explicitFileType = wrapper.application; includeInIndex = 0; path = {}; sourceTree = BUILT_PRODUCTS_DIR; }};\n",
						   productRefId, options.executableName, QuotePbx(options.executableName + ".app"));
		pbx += std::format("\t\t{} /* Info.plist */ = {{isa = PBXFileReference; lastKnownFileType = text.plist.xml; name = Info.plist; path = {}; sourceTree = {}; }};\n",
						   infoPlistRefId, QuotePbx(infoPlistRefPath), infoPlistTree);
		for (const FileEntry& entry : sourceEntries) {
			pbx += std::format("\t\t{} /* {} */ = {{isa = PBXFileReference; lastKnownFileType = {}; name = {}; path = {}; sourceTree = {}; }};\n",
							   entry.fileRefId, entry.name, entry.fileType, QuotePbx(entry.name), QuotePbx(entry.path), entry.sourceTree);
		}
		for (const FileEntry& entry : resourceEntries) {
			pbx += std::format("\t\t{} /* {} */ = {{isa = PBXFileReference; lastKnownFileType = {}; name = {}; path = {}; sourceTree = {}; }};\n",
							   entry.fileRefId, entry.name, entry.fileType, QuotePbx(entry.name), QuotePbx(entry.path), entry.sourceTree);
		}
		pbx += "/* End PBXFileReference section */\n";

		pbx += "\n/* Begin PBXFrameworksBuildPhase section */\n";
		pbx += std::format("\t\t{} /* Frameworks */ = {{\n\t\t\tisa = PBXFrameworksBuildPhase;\n\t\t\tbuildActionMask = 2147483647;\n\t\t\tfiles = (\n\t\t\t);\n\t\t\trunOnlyForDeploymentPostprocessing = 0;\n\t\t}};\n",
						   frameworksPhaseId);
		pbx += "/* End PBXFrameworksBuildPhase section */\n";

		pbx += "\n/* Begin PBXGroup section */\n";
		pbx += std::format("\t\t{} = {{\n\t\t\tisa = PBXGroup;\n\t\t\tchildren = (\n", mainGroupId);
		pbx += std::format("\t\t\t\t{} /* Sources */,\n", sourcesGroupId);
		pbx += std::format("\t\t\t\t{} /* Resources */,\n", resourcesGroupId);
		pbx += std::format("\t\t\t\t{} /* Products */,\n", productsGroupId);
		pbx += "\t\t\t);\n\t\t\tsourceTree = \"<group>\";\n\t\t};\n";

		pbx += std::format("\t\t{} /* Sources */ = {{\n\t\t\tisa = PBXGroup;\n\t\t\tchildren = (\n", sourcesGroupId);
		for (const FileEntry& entry : sourceEntries) {
			pbx += std::format("\t\t\t\t{} /* {} */,\n", entry.fileRefId, entry.name);
		}
		pbx += "\t\t\t);\n\t\t\tname = Sources;\n\t\t\tsourceTree = \"<group>\";\n\t\t};\n";

		pbx += std::format("\t\t{} /* Resources */ = {{\n\t\t\tisa = PBXGroup;\n\t\t\tchildren = (\n", resourcesGroupId);
		pbx += std::format("\t\t\t\t{} /* Info.plist */,\n", infoPlistRefId);
		for (const FileEntry& entry : resourceEntries) {
			pbx += std::format("\t\t\t\t{} /* {} */,\n", entry.fileRefId, entry.name);
		}
		pbx += "\t\t\t);\n\t\t\tname = Resources;\n\t\t\tsourceTree = \"<group>\";\n\t\t};\n";

		pbx += std::format("\t\t{} /* Products */ = {{\n\t\t\tisa = PBXGroup;\n\t\t\tchildren = (\n\t\t\t\t{} /* {}.app */,\n\t\t\t);\n\t\t\tname = Products;\n\t\t\tsourceTree = \"<group>\";\n\t\t}};\n",
						   productsGroupId, productRefId, options.executableName);
		pbx += "/* End PBXGroup section */\n";

		pbx += "\n/* Begin PBXNativeTarget section */\n";
		pbx += std::format("\t\t{} /* {} */ = {{\n", nativeTargetId, options.projectName);
		pbx += "\t\t\tisa = PBXNativeTarget;\n";
		pbx += std::format("\t\t\tbuildConfigurationList = {} /* Build configuration list for PBXNativeTarget \"{}\" */;\n",
						   targetConfigListId, options.projectName);
		pbx += "\t\t\tbuildPhases = (\n";
		pbx += std::format("\t\t\t\t{} /* Sources */,\n", sourcesPhaseId);
		pbx += std::format("\t\t\t\t{} /* Frameworks */,\n", frameworksPhaseId);
		pbx += std::format("\t\t\t\t{} /* Resources */,\n", resourcesPhaseId);
		pbx += "\t\t\t);\n";
		pbx += "\t\t\tbuildRules = (\n\t\t\t);\n";
		pbx += "\t\t\tdependencies = (\n\t\t\t);\n";
		pbx += std::format("\t\t\tname = {};\n", QuotePbx(options.projectName));
		pbx += std::format("\t\t\tproductName = {};\n", QuotePbx(options.executableName));
		pbx += std::format("\t\t\tproductReference = {} /* {}.app */;\n", productRefId, options.executableName);
		pbx += "\t\t\tproductType = \"com.apple.product-type.application\";\n";
		pbx += "\t\t};\n";
		pbx += "/* End PBXNativeTarget section */\n";

		pbx += "\n/* Begin PBXProject section */\n";
		pbx += std::format("\t\t{} /* Project object */ = {{\n", rootProjectId);
		pbx += "\t\t\tisa = PBXProject;\n";
		pbx += "\t\t\tattributes = {\n\t\t\t\tBuildIndependentTargetsInParallel = 1;\n\t\t\t\tLastUpgradeCheck = 1600;\n\t\t\t};\n";
		pbx += std::format("\t\t\tbuildConfigurationList = {} /* Build configuration list for PBXProject \"{}\" */;\n",
						   projectConfigListId, options.projectName);
		pbx += "\t\t\tcompatibilityVersion = \"Xcode 14.0\";\n";
		pbx += "\t\t\tdevelopmentRegion = en;\n";
		pbx += "\t\t\thasScannedForEncodings = 0;\n";
		pbx += "\t\t\tknownRegions = (\n\t\t\t\ten,\n\t\t\t);\n";
		pbx += std::format("\t\t\tmainGroup = {};\n", mainGroupId);
		pbx += std::format("\t\t\tproductRefGroup = {} /* Products */;\n", productsGroupId);
		pbx += "\t\t\tprojectDirPath = \"\";\n";
		pbx += "\t\t\tprojectRoot = \"\";\n";
		pbx += "\t\t\ttargets = (\n";
		pbx += std::format("\t\t\t\t{} /* {} */,\n", nativeTargetId, options.projectName);
		pbx += "\t\t\t);\n";
		pbx += "\t\t};\n";
		pbx += "/* End PBXProject section */\n";

		pbx += "\n/* Begin PBXResourcesBuildPhase section */\n";
		pbx += std::format("\t\t{} /* Resources */ = {{\n\t\t\tisa = PBXResourcesBuildPhase;\n\t\t\tbuildActionMask = 2147483647;\n\t\t\tfiles = (\n",
						   resourcesPhaseId);
		for (const FileEntry& entry : resourceEntries) {
			pbx += std::format("\t\t\t\t{} /* {} in Resources */,\n", entry.buildFileId, entry.name);
		}
		pbx += "\t\t\t);\n\t\t\trunOnlyForDeploymentPostprocessing = 0;\n\t\t};\n";
		pbx += "/* End PBXResourcesBuildPhase section */\n";

		pbx += "\n/* Begin PBXSourcesBuildPhase section */\n";
		pbx += std::format("\t\t{} /* Sources */ = {{\n\t\t\tisa = PBXSourcesBuildPhase;\n\t\t\tbuildActionMask = 2147483647;\n\t\t\tfiles = (\n",
						   sourcesPhaseId);
		for (const FileEntry& entry : sourceEntries) {
			pbx += std::format("\t\t\t\t{} /* {} in Sources */,\n", entry.buildFileId, entry.name);
		}
		pbx += "\t\t\t);\n\t\t\trunOnlyForDeploymentPostprocessing = 0;\n\t\t};\n";
		pbx += "/* End PBXSourcesBuildPhase section */\n";

		pbx += "\n/* Begin XCBuildConfiguration section */\n";
		pbx += RenderBuildConfiguration(projectDebugId, "Debug", options, infoPlistRefPath, ldFlags, false);
		pbx += RenderBuildConfiguration(projectReleaseId, "Release", options, infoPlistRefPath, ldFlags, false);
		pbx += RenderBuildConfiguration(targetDebugId, "Debug", options, infoPlistRefPath, ldFlags, true);
		pbx += RenderBuildConfiguration(targetReleaseId, "Release", options, infoPlistRefPath, ldFlags, true);
		pbx += "/* End XCBuildConfiguration section */\n";

		pbx += "\n/* Begin XCConfigurationList section */\n";
		pbx += std::format("\t\t{} /* Build configuration list for PBXProject \"{}\" */ = {{\n", projectConfigListId, options.projectName);
		pbx += "\t\t\tisa = XCConfigurationList;\n\t\t\tbuildConfigurations = (\n";
		pbx += std::format("\t\t\t\t{} /* Debug */,\n\t\t\t\t{} /* Release */,\n", projectDebugId, projectReleaseId);
		pbx += "\t\t\t);\n\t\t\tdefaultConfigurationIsVisible = 0;\n\t\t\tdefaultConfigurationName = Release;\n\t\t};\n";
		pbx += std::format("\t\t{} /* Build configuration list for PBXNativeTarget \"{}\" */ = {{\n", targetConfigListId, options.projectName);
		pbx += "\t\t\tisa = XCConfigurationList;\n\t\t\tbuildConfigurations = (\n";
		pbx += std::format("\t\t\t\t{} /* Debug */,\n\t\t\t\t{} /* Release */,\n", targetDebugId, targetReleaseId);
		pbx += "\t\t\t);\n\t\t\tdefaultConfigurationIsVisible = 0;\n\t\t\tdefaultConfigurationName = Release;\n\t\t};\n";
		pbx += "/* End XCConfigurationList section */\n";

		pbx += "\t};\n";
		pbx += std::format("\trootObject = {} /* Project object */;\n", rootProjectId);
		pbx += "}\n";

		const fs::path pbxprojPath = xcodeprojDir / "project.pbxproj";
		if (!FileSystem::WriteTextFile(Path(pbxprojPath.generic_string()), pbx)) {
			outError = std::format("couldn't write '{}'", pbxprojPath.generic_string());
			return false;
		}

		const fs::path schemePath = schemesDir / (options.projectName + ".xcscheme");
		if (!FileSystem::WriteTextFile(Path(schemePath.generic_string()), RenderScheme(options, nativeTargetId))) {
			outError = std::format("couldn't write '{}'", schemePath.generic_string());
			return false;
		}

		outProjectPath = xcodeprojDir.generic_string();
		return true;
	}

} // namespace Shalltear::iOSXcodeProject
