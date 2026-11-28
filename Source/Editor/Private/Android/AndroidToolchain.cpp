#include "Android/AndroidToolchain.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Serialization/JSON.h"
#include "Shalltear/Core/StringUtil.h"

#include "Checksums.h"
#include "EditorConfig.h"
#include "Platform/EditorPlatform.h"
#include "ZipWriter.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <system_error>

namespace Shalltear::AndroidToolchain {

	namespace {

		namespace fs = std::filesystem;

		constexpr u64 MEGABYTE = 1000ull * 1000ull;
		constexpr std::string_view NDKFiles[] = {"NOTICE", "NOTICE.toolchain", "source.properties"};
		constexpr std::string_view LayerLibrary = "libVkLayer_khronos_validation.so";

		struct Candidate {
			str folder;
			str source;
			bool line = false;
		};

		bool IsFile(const str& path) {
			std::error_code ec;
			return fs::is_regular_file(fs::path{path}, ec);
		}

		bool IsFolder(const str& path) {
			std::error_code ec;
			return !path.empty() && fs::is_directory(fs::path{path}, ec);
		}

		str ReadSmallFile(const str& path) {
			std::ifstream stream(fs::path{path}, std::ios::binary);
			return stream ? str((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>()) : str();
		}

		str Trimmed(std::string_view text) {
			const size_t begin = text.find_first_not_of(" \t\r\n\"");
			if (begin == std::string_view::npos) {
				return {};
			}
			const size_t end = text.find_last_not_of(" \t\r\n\"");
			return str(text.substr(begin, end - begin + 1));
		}

		str PropertyOf(const str& text, std::string_view key) {
			size_t at = 0;
			while (at < text.size()) {
				const size_t end = std::min(text.find('\n', at), text.size());
				const std::string_view line(text.data() + at, end - at);
				const size_t equals = line.find('=');
				if (equals != std::string_view::npos && Trimmed(line.substr(0, equals)) == key) {
					return Trimmed(line.substr(equals + 1));
				}
				at = end + 1;
			}
			return {};
		}

		str Exe() {
			return str(EditorPlatform::GetExecutableSuffix());
		}

		str HostTag() {
			return GetHostName() == "windows" ? "windows-x86_64" : "linux-x86_64";
		}

		str ArchitectureOf(std::string_view abi) {
			return abi == "x86_64" ? "x86_64" : "aarch64";
		}

		str FetchedVersion(const str& folder) {
			return Trimmed(ReadSmallFile(folder + "/.fetched"));
		}

		str JDKVersion(const str& folder) {
			const str fetched = FetchedVersion(folder);
			if (!fetched.empty()) {
				return fetched;
			}
			const str release = ReadSmallFile(folder + "/release");
			const str implementor = PropertyOf(release, "IMPLEMENTOR_VERSION");
			const size_t dash = implementor.find('-');
			if (dash != str::npos) {
				return implementor.substr(dash + 1);
			}
			return PropertyOf(release, "JAVA_VERSION");
		}

		i32 MajorOf(const str& version) {
			return std::atoi(version.c_str());
		}

		str ProbeVersion(Component component, const str& folder, const Versions& versions) {
			switch (component) {
			case Component::JDK:
				return JDKVersion(folder);
			case Component::Platform: {
				const str fetched = FetchedVersion(folder);
				if (!fetched.empty()) {
					return fetched;
				}
				const str revision = PropertyOf(ReadSmallFile(folder + "/source.properties"), "Pkg.Revision");
				return revision.empty() ? str() : std::format("{}r{}", versions.platformAPI, revision);
			}
			case Component::Bundletool:
			case Component::ValidationLayer:
				return FetchedVersion(folder);
			default: {
				const str fetched = FetchedVersion(folder);
				return fetched.empty() ? PropertyOf(ReadSmallFile(folder + "/source.properties"), "Pkg.Revision") : fetched;
			}
			}
		}

		bool Present(Component component, const str& folder, const Versions& versions) {
			switch (component) {
			case Component::JDK:
				return IsFile(folder + "/bin/java" + Exe()) && IsFile(folder + "/bin/keytool" + Exe());
			case Component::NDK:
				return IsFile(folder + "/toolchains/llvm/prebuilt/" + HostTag() + "/sysroot/usr/include/android/api-level.h");
			case Component::BuildTools:
				return IsFile(folder + "/aapt2" + Exe()) && IsFile(folder + "/lib/apksigner.jar");
			case Component::Platform:
				return IsFile(folder + "/android.jar");
			case Component::PlatformTools:
				return IsFile(folder + "/adb" + Exe());
			case Component::Bundletool:
				return IsFile(folder + "/bundletool-all-" + versions.bundletoolVersion + ".jar");
			case Component::ValidationLayer:
				return !versions.abis.empty() && IsFile(folder + "/" + versions.abis[0] + "/" + str(LayerLibrary));
			case Component::Gradle:
				return IsFile(folder + "/lib/gradle-gradle-cli-main-" + versions.gradleVersion + ".jar");
			default:
				return false;
			}
		}

		str LayoutFolder(Component component, const str& root, const Versions& versions) {
			switch (component) {
			case Component::JDK:
				return root + "/jdk/" + versions.jdkVersion;
			case Component::NDK:
				return root + "/ndk/" + versions.ndkVersion;
			case Component::BuildTools:
				return root + "/build-tools/" + versions.buildToolsVersion;
			case Component::Platform:
				return std::format("{}/platforms/android-{}", root, versions.platformAPI);
			case Component::PlatformTools:
				return root + "/platform-tools";
			case Component::Bundletool:
				return root + "/bundletool";
			case Component::ValidationLayer:
				return root + "/validation-layer/" + versions.validationLayerVersion;
			case Component::Gradle:
				return root + "/gradle/" + versions.gradleVersion;
			default:
				return {};
			}
		}

		str SDKFolder(Component component, const str& sdk, const Versions& versions) {
			switch (component) {
			case Component::NDK:
				return sdk + "/ndk/" + versions.ndkVersion;
			case Component::BuildTools:
				return sdk + "/build-tools/" + versions.buildToolsVersion;
			case Component::Platform:
				return std::format("{}/platforms/android-{}", sdk, versions.platformAPI);
			case Component::PlatformTools:
				return sdk + "/platform-tools";
			default:
				return {};
			}
		}

		void OtherVersions(const str& parent, Vector<str>& out) {
			std::error_code ec;
			for (fs::directory_iterator it(fs::path{parent}, ec), end; !ec && it != end; it.increment(ec)) {
				if (it->is_directory(ec)) {
					out.push_back(it->path().generic_string());
				}
			}
		}

		Vector<Candidate> CandidatesFor(Component component, const Versions& versions, const DiscoveryOptions& options) {
			Vector<Candidate> out{GetMemoryResource(MemTag::Editor)};
			auto add = [&out](const str& folder, std::string_view source, bool line = false) {
				if (!folder.empty()) {
					out.push_back(Candidate{folder, str(source), line});
				}
			};
			if (component == Component::JDK && !options.jdkOverride.empty()) {
				add(options.jdkOverride, "the JDK Folder setting", true);
			} else if (component == Component::NDK && !options.ndkOverride.empty()) {
				add(options.ndkOverride, "the NDK Folder setting");
			} else if (!options.sdkOverride.empty()) {
				add(SDKFolder(component, options.sdkOverride, versions), "the SDK Folder setting");
			}
			for (const auto& [root, source] : {std::pair<const str&, std::string_view>{options.cacheRoot, "this computer's download"},
											   std::pair<const str&, std::string_view>{options.checkoutRoot, "the checkout"}}) {
				if (!root.empty()) {
					add(LayoutFolder(component, root, versions), source);
				}
			}
			if (component == Component::JDK) {
				add(options.javaHome, "JAVA_HOME", true);
			} else if (!options.androidHome.empty()) {
				add(SDKFolder(component, options.androidHome, versions), "ANDROID_HOME");
			}
			return out;
		}

		JSONValue Child(const JSONValue& value, const char* key) {
			return value.IsObject() ? value[key] : JSONValue{};
		}

		bool ReadArchive(const JSONValue& entry, Archive& out) {
			out.url = str(Child(entry, "url").AsString());
			out.size = static_cast<u64>(Child(entry, "size").AsNumber());
			out.sha256 = str(Child(entry, "sha256").AsString());
			return !out.url.empty() && out.sha256.size() == 64;
		}

		str FileNameOf(const str& url) {
			const size_t slash = url.find_last_of('/');
			return StringUtil::Replace(slash == str::npos ? url : url.substr(slash + 1), "%2B", "+");
		}

		str BelowTop(std::string_view name) {
			const size_t slash = name.find('/');
			return slash == std::string_view::npos ? str() : str(name.substr(slash + 1));
		}

		void RemoveTree(const str& path) {
			std::error_code ec;
			fs::remove_all(fs::path{path}, ec);
		}

		bool _batch = false;
		bool _acceptLicense = false;

		bool WriteText(const str& path, std::string_view text) {
			std::error_code ec;
			fs::create_directories(fs::path{path}.parent_path(), ec);
			std::ofstream stream(fs::path{path}, std::ios::binary | std::ios::trunc);
			stream.write(text.data(), static_cast<std::streamsize>(text.size()));
			return static_cast<bool>(stream);
		}

	} // anonymous namespace

	std::string_view GetHostName() {
		return EditorPlatform::GetHostPlatformName() == "Windows" ? "windows" : "linux";
	}

	std::string_view GetComponentName(Component component) {
		switch (component) {
		case Component::JDK:
			return "JDK";
		case Component::NDK:
			return "NDK";
		case Component::BuildTools:
			return "build-tools";
		case Component::Platform:
			return "platform";
		case Component::PlatformTools:
			return "platform-tools";
		case Component::Bundletool:
			return "bundletool";
		case Component::ValidationLayer:
			return "validation layer";
		case Component::Gradle:
			return "Gradle";
		default:
			return "?";
		}
	}

	const Archive& GetArchive(const Versions& versions, Component component) {
		switch (component) {
		case Component::JDK:
			return versions.jdk;
		case Component::NDK:
			return versions.ndk;
		case Component::BuildTools:
			return versions.buildTools;
		case Component::Platform:
			return versions.platform;
		case Component::PlatformTools:
			return versions.platformTools;
		case Component::Bundletool:
			return versions.bundletool;
		case Component::Gradle:
			return versions.gradle;
		default:
			return versions.validationLayer;
		}
	}

	str GetRequiredVersion(const Versions& versions, Component component) {
		switch (component) {
		case Component::JDK:
			return versions.jdkVersion;
		case Component::NDK:
			return versions.ndkVersion;
		case Component::BuildTools:
			return versions.buildToolsVersion;
		case Component::Platform:
			return std::format("{}r{}", versions.platformAPI, versions.platformRevision);
		case Component::PlatformTools:
			return versions.platformToolsVersion;
		case Component::Bundletool:
			return versions.bundletoolVersion;
		case Component::ValidationLayer:
			return versions.validationLayerVersion;
		case Component::Gradle:
			return versions.gradleVersion;
		default:
			return {};
		}
	}

	bool ParseVersions(std::string_view json, std::string_view host, Versions& out, str& error) {
		out = Versions{};
		LinearAllocator arena(json.size() + 64, MemTag::Editor);
		const JSONValue versions = JSONParse(json, arena);
		if (!versions.IsObject()) {
			error = "AndroidVersions.json isn't a JSON object";
			return false;
		}
		out.minAPI = static_cast<i32>(versions["minAPI"].AsNumber());
		out.targetAPI = static_cast<i32>(versions["targetAPI"].AsNumber());
		const JSONValue abis = versions["abis"];
		for (u32 index = 0; abis.IsArray() && index < abis.Size(); ++index) {
			out.abis.emplace_back(abis[index].AsString());
		}
		const JSONValue license = versions["license"];
		out.licenseId = str(Child(license, "id").AsString());
		out.licenseHash = str(Child(license, "acceptedHash").AsString());
		out.licenseTextSHA256 = str(Child(license, "textSHA256").AsString());
		const char* hostKey = host == "windows" ? "windows" : "linux";
		auto hosted = [&](const char* key, str& version, Archive& archive) {
			const JSONValue entry = versions[key];
			version = str(Child(entry, "version").AsString());
			return ReadArchive(Child(Child(entry, "hosts"), hostKey), archive);
		};
		auto plain = [&](const char* key, str& version, Archive& archive) {
			const JSONValue entry = versions[key];
			version = str(Child(entry, "version").AsString());
			return ReadArchive(entry, archive);
		};
		const JSONValue platform = versions["platform"];
		out.platformAPI = static_cast<i32>(Child(platform, "api").AsNumber());
		out.platformRevision = static_cast<i32>(Child(platform, "revision").AsNumber());
		out.jdkLine = static_cast<i32>(Child(versions["jdk"], "line").AsNumber());
		const JSONValue limits = versions["limits"];
		out.apkMegabytes = static_cast<u32>(Child(limits, "apkMegabytes").AsNumber());
		out.baseModuleMegabytes = static_cast<u32>(Child(limits, "baseModuleMegabytes").AsNumber());
		out.assetPackMegabytes = static_cast<u32>(Child(limits, "assetPackMegabytes").AsNumber());
		// no Gradle entry -> direct builds only
		if (!plain("gradle", out.gradleVersion, out.gradle)) {
			out.gradleVersion.clear();
		}
		out.gradlePluginVersion = str(Child(versions["androidGradlePlugin"], "version").AsString());
		str platformVersion;
		const bool complete = hosted("ndk", out.ndkVersion, out.ndk) && hosted("buildTools", out.buildToolsVersion, out.buildTools) &&
							  hosted("platformTools", out.platformToolsVersion, out.platformTools) && ReadArchive(platform, out.platform) &&
							  hosted("jdk", out.jdkVersion, out.jdk) && plain("bundletool", out.bundletoolVersion, out.bundletool) &&
							  plain("validationLayer", out.validationLayerVersion, out.validationLayer);
		if (!complete || out.minAPI <= 0 || out.targetAPI < out.minAPI || out.platformAPI <= 0 || out.abis.empty() || out.licenseId.empty()) {
			error = "AndroidVersions.json is missing a version, an archive or the license";
			return false;
		}
		return true;
	}

	str GetCacheRoot() {
		const Path userData = FileSystem::GetUserDataDirectory();
		return userData.ToString().empty() ? str() : (userData / "Shalltear" / "Android").ToString();
	}

	DiscoveryOptions GetDefaultDiscovery() {
		DiscoveryOptions options;
		const EditorConfig::AndroidPreferences preferences = EditorConfig::ReadAndroidPreferences();
		options.sdkOverride = preferences.sdkFolder;
		options.ndkOverride = preferences.ndkFolder;
		options.jdkOverride = preferences.jdkFolder;
		options.cacheRoot = GetCacheRoot();
		const char* home = std::getenv("ANDROID_HOME");
		if (!home || !*home) {
			home = std::getenv("ANDROID_SDK_ROOT");
		}
		options.androidHome = home ? str(home) : str();
		const char* java = std::getenv("JAVA_HOME");
		options.javaHome = java ? str(java) : str();
		return options;
	}

	bool LoadVersions(Versions& out, DiscoveryOptions& discovery, str& error) {
		str checkout;
		const str versionsPath = AndroidTools::FindVersions(checkout);
		if (versionsPath.empty()) {
			error = "CMake/Toolchains/AndroidVersions.json was not found";
			return false;
		}
		if (!ParseVersions(ReadSmallFile(versionsPath), GetHostName(), out, error)) {
			return false;
		}
		discovery = GetDefaultDiscovery();
		if (!checkout.empty()) {
			discovery.checkoutRoot = checkout + "/External/Prebuilt/android";
		}
		return true;
	}

	bool Discovery::IsComplete() const {
		for (Component component : {Component::JDK, Component::NDK, Component::BuildTools, Component::Platform}) {
			if (Get(component).status != Status::Found) {
				return false;
			}
		}
		return true;
	}

	const Found& Discovery::Get(Component component) const {
		static const Found missing;
		for (const Found& found : components) {
			if (found.component == component) {
				return found;
			}
		}
		return missing;
	}

	Discovery Discover(const Versions& versions, const DiscoveryOptions& options) {
		Discovery discovery;
		for (u32 index = 0; index < static_cast<u32>(Component::Count); ++index) {
			const Component component = static_cast<Component>(index);
			Found found;
			found.component = component;
			found.required = GetRequiredVersion(versions, component);
			Found wrong;
			for (const Candidate& candidate : CandidatesFor(component, versions, options)) {
				if (!IsFolder(candidate.folder) || !Present(component, candidate.folder, versions)) {
					continue;
				}
				const str version = ProbeVersion(component, candidate.folder, versions);
				const bool matches = candidate.line ? MajorOf(version) == versions.jdkLine && versions.jdkLine > 0 : version == found.required;
				if (matches) {
					found.status = Status::Found;
					found.folder = candidate.folder;
					found.version = version;
					found.source = candidate.source;
					break;
				}
				if (wrong.status == Status::Missing) {
					wrong.status = Status::WrongVersion;
					wrong.folder = candidate.folder;
					wrong.version = version.empty() ? str("unknown") : version;
					wrong.source = candidate.source;
				}
			}
			if (found.status != Status::Found && wrong.status == Status::Missing && !options.androidHome.empty()) {
				Vector<str> others{GetMemoryResource(MemTag::Editor)};
				const str sdk = SDKFolder(component, options.androidHome, versions);
				if (!sdk.empty() && component != Component::Platform && component != Component::PlatformTools) {
					OtherVersions(fs::path{sdk}.parent_path().generic_string(), others);
				}
				for (const str& folder : others) {
					if (Present(component, folder, versions)) {
						wrong.status = Status::WrongVersion;
						wrong.folder = folder;
						wrong.version = ProbeVersion(component, folder, versions);
						wrong.source = "ANDROID_HOME";
						break;
					}
				}
			}
			if (found.status != Status::Found && wrong.status == Status::WrongVersion) {
				found.status = Status::WrongVersion;
				found.folder = wrong.folder;
				found.version = wrong.version;
				found.source = wrong.source;
			}
			discovery.components.push_back(std::move(found));
		}
		return discovery;
	}

	str Describe(const Discovery& discovery) {
		str out;
		for (const Found& found : discovery.components) {
			const std::string_view name = GetComponentName(found.component);
			switch (found.status) {
			case Status::Found:
				out += std::format("  {:<17} {}  ({}, {})\n", name, found.version, found.folder, found.source);
				break;
			case Status::WrongVersion:
				out += std::format("  {:<17} FOUND {} (required {}) at {}\n", name, found.version, found.required, found.folder);
				break;
			default:
				out += std::format("  {:<17} NOT FOUND (required {}){}\n", name, found.required,
								   found.component == Component::Gradle ? ", fetched by the 1st Gradle build" : "");
				break;
			}
		}
		return out;
	}

	str DescribeMissing(const Discovery& discovery) {
		str out;
		for (Component component : {Component::JDK, Component::NDK, Component::BuildTools, Component::Platform}) {
			const Found& found = discovery.Get(component);
			if (found.status == Status::Found) {
				continue;
			}
			out += out.empty() ? "" : ", ";
			out += found.status == Status::WrongVersion ? std::format("{} {} (found {})", GetComponentName(component), found.required, found.version)
														: std::format("{} {}", GetComponentName(component), found.required);
		}
		return out;
	}

	void FillTools(const Versions& versions, const Discovery& discovery, AndroidTools& tools) {
		tools.minAPI = versions.minAPI;
		tools.targetAPI = versions.targetAPI;
		tools.apkMegabytes = versions.apkMegabytes;
		tools.baseModuleMegabytes = versions.baseModuleMegabytes;
		tools.assetPackMegabytes = versions.assetPackMegabytes;
		const str exe = Exe();
		const str buildTools = discovery.Get(Component::BuildTools).folder;
		tools.aapt2 = buildTools + "/aapt2" + exe;
		tools.zipalign = buildTools + "/zipalign" + exe;
		tools.apksigner = buildTools + "/lib/apksigner.jar";
		tools.d8 = buildTools + "/lib/d8.jar";
		tools.androidJar = discovery.Get(Component::Platform).folder + "/android.jar";
		const str jdk = discovery.Get(Component::JDK).folder;
		tools.java = jdk + "/bin/java" + exe;
		tools.keytool = jdk + "/bin/keytool" + exe;
		tools.jarsigner = jdk + "/bin/jarsigner" + exe;
		tools.bundletool = discovery.Get(Component::Bundletool).folder + "/bundletool-all-" + versions.bundletoolVersion + ".jar";
		tools.adb = discovery.Get(Component::PlatformTools).folder + "/adb" + exe;
		tools.validationLayer = discovery.Get(Component::ValidationLayer).folder;
		tools.ndk = discovery.Get(Component::NDK).folder;
		tools.sdkRoot = buildTools.empty() ? str() : fs::path{buildTools}.parent_path().parent_path().generic_string();
		tools.jdkHome = jdk;
		tools.buildToolsVersion = versions.buildToolsVersion;
		const Found& gradle = discovery.Get(Component::Gradle);
		tools.gradle = gradle.status == Status::Found ? gradle.folder : str();
		tools.gradleVersion = versions.gradleVersion;
		tools.gradleURL = versions.gradle.url;
		tools.gradleSHA256 = versions.gradle.sha256;
		tools.gradlePluginVersion = versions.gradlePluginVersion;
		tools.missing.clear();
		for (Component component : {Component::JDK, Component::NDK, Component::BuildTools, Component::Platform}) {
			const Found& found = discovery.Get(component);
			if (found.status != Status::Found) {
				tools.missing.push_back(found.status == Status::WrongVersion
											? std::format("{} {} (found {})", GetComponentName(component), found.required, found.version)
											: std::format("{} {}", GetComponentName(component), found.required));
			}
		}
	}

	bool ExtractLicenseText(std::string_view manifest, std::string_view id, str& out) {
		const str attribute = std::format("id=\"{}\"", id);
		size_t at = 0;
		while ((at = manifest.find(attribute, at)) != std::string_view::npos) {
			const size_t open = manifest.rfind('<', at);
			if (open != std::string_view::npos && manifest.substr(open, 8) == "<license") {
				break;
			}
			at += attribute.size();
		}
		if (at == std::string_view::npos) {
			return false;
		}
		const size_t start = manifest.find('>', at);
		const size_t end = manifest.find("</license>", at);
		if (start == std::string_view::npos || end == std::string_view::npos || end < start) {
			return false;
		}
		const std::string_view body = manifest.substr(start + 1, end - start - 1);
		out.clear();
		for (size_t index = 0; index < body.size(); ++index) {
			const char c = body[index];
			if (c == '\r') {
				continue;
			}
			if (c != '&') {
				out += c;
				continue;
			}
			const size_t semicolon = body.find(';', index);
			const std::string_view entity = semicolon == std::string_view::npos ? std::string_view() : body.substr(index + 1, semicolon - index - 1);
			if (entity == "lt") {
				out += '<';
			} else if (entity == "gt") {
				out += '>';
			} else if (entity == "amp") {
				out += '&';
			} else if (entity == "quot") {
				out += '"';
			} else if (entity == "apos") {
				out += '\'';
			} else if (entity.size() > 1 && entity[0] == '#') {
				const bool hex = entity[1] == 'x';
				const u32 code = static_cast<u32>(std::strtoul(str(entity.substr(hex ? 2 : 1)).c_str(), nullptr, hex ? 16 : 10));
				if (code < 0x80) {
					out += static_cast<char>(code);
				} else if (code < 0x800) {
					out += static_cast<char>(0xC0 | (code >> 6));
					out += static_cast<char>(0x80 | (code & 0x3F));
				} else {
					out += static_cast<char>(0xE0 | (code >> 12));
					out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
					out += static_cast<char>(0x80 | (code & 0x3F));
				}
			} else {
				out += c;
				continue;
			}
			index = semicolon;
		}
		return !out.empty();
	}

	str NormalizeLicenseText(std::string_view text) {
		auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; };
		str spaced;
		for (size_t index = 0; index < text.size(); ++index) {
			const char c = text[index];
			if ((c == ' ' || c == '\t') && index > 0 && space(text[index - 1])) {
				continue;
			}
			spaced += c;
		}
		str joined;
		for (size_t index = 0; index < spaced.size(); ++index) {
			const char c = spaced[index];
			const bool lone = c == '\n' && (index == 0 || spaced[index - 1] != '\n') && (index + 1 >= spaced.size() || spaced[index + 1] != '\n');
			joined += lone ? ' ' : c;
		}
		str collapsed;
		for (char c : joined) {
			if (c == ' ' && !collapsed.empty() && collapsed.back() == ' ') {
				continue;
			}
			collapsed += c;
		}
		const size_t begin = collapsed.find_first_not_of(" \t\r\n\f\v");
		if (begin == str::npos) {
			return {};
		}
		size_t end = collapsed.size();
		while (end > begin && static_cast<unsigned char>(collapsed[end - 1]) <= ' ') {
			--end;
		}
		return collapsed.substr(begin, end - begin);
	}

	str GetAcceptanceHash(std::string_view text) {
		const str normalized = NormalizeLicenseText(text);
		Checksums::SHA1 hash;
		hash.Update({reinterpret_cast<const u8*>(normalized.data()), normalized.size()});
		return hash.Finish();
	}

	bool WriteAcceptance(const str& root, std::string_view id, std::string_view hash, str& error) {
		const str path = std::format("{}/licenses/{}", root, id);
		str text = ReadSmallFile(path);
		if (text.find(hash) != str::npos) {
			return true;
		}
		if (text.empty() || text.back() != '\n') {
			text += '\n';
		}
		text += str(hash) + "\n";
		if (!WriteText(path, text)) {
			error = std::format("couldn't write '{}'", path);
			return false;
		}
		return true;
	}

	str DescribeLicenseChange(const Versions& versions, std::string_view text) {
		Checksums::SHA256 hash;
		hash.Update({reinterpret_cast<const u8*>(text.data()), text.size()});
		const str digest = hash.Finish();
		if (digest == versions.licenseTextSHA256) {
			return {};
		}
		return std::format("Google's license text changed (SHA-256 {}, expected {}, the text shown is accepted)", digest,
						   versions.licenseTextSHA256);
	}

	void LicenseFetch::Start(const str& folder, std::string_view id, const str& curl, const str& url) {
		_id = str(id);
		_text.clear();
		_error.clear();
		_finished = false;
		_manifest = folder + "/repository2-3.xml";
		std::error_code ec;
		fs::create_directories(fs::path{folder}, ec);
		fs::remove(fs::path{_manifest}, ec);
		const str tool = curl.empty() ? EditorPlatform::FindSystemTool("curl") : curl;
		const str command = std::format("{} --silent --show-error --location --fail --output {} {}", QuoteCommandArgument(tool),
										QuoteCommandArgument(_manifest), QuoteCommandArgument(url));
		_started = _child.Start(command, folder);
		if (!_started) {
			_error = std::format("curl was not found. Read the license at {}", LicenseURL);
			_finished = true;
		}
	}

	void LicenseFetch::Pump() {
		if (_finished || !_started) {
			return;
		}
		i32 exitCode = 0;
		if (!_child.TryFinish(exitCode)) {
			return;
		}
		_finished = true;
		Vector<str> lines{GetMemoryResource(MemTag::Editor)};
		_child.DrainLines(lines);
		if (exitCode != 0) {
			_error = std::format("Google's repository manifest couldn't be fetched ({}). Check the connection, then try again",
								 lines.empty() ? std::format("curl exit {}", exitCode) : lines.back());
			return;
		}
		if (!ExtractLicenseText(ReadSmallFile(_manifest), _id, _text)) {
			_error = std::format("Google's repository manifest has no license '{}'. Read it at {}", _id, LicenseURL);
		}
		std::error_code ec;
		fs::remove(fs::path{_manifest}, ec);
	}

	void LicenseFetch::Cancel() {
		if (_finished) {
			return;
		}
		_child.Kill();
		std::error_code ec;
		fs::remove(fs::path{_manifest}, ec);
		_error = "cancelled";
		_finished = true;
	}

	void SetBatchMode(bool batch, bool acceptLicense) {
		_batch = batch;
		_acceptLicense = acceptLicense;
	}

	bool IsBatchMode() {
		return _batch;
	}

	bool IsLicenseAccepted() {
		return _acceptLicense;
	}

	Vector<Component> GetMissingComponents(const Discovery& discovery) {
		Vector<Component> out{GetMemoryResource(MemTag::Editor)};
		for (const Found& found : discovery.components) {
			if (found.status != Status::Found && found.component != Component::Gradle) {
				out.push_back(found.component);
			}
		}
		return out;
	}

	WantedFn GetWanted(const Versions& versions, Component component) {
		switch (component) {
		case Component::NDK: {
			const str sysroot = "toolchains/llvm/prebuilt/" + HostTag() + "/sysroot/";
			Vector<str> triples;
			Vector<str> architectures;
			for (const str& abi : versions.abis) {
				triples.push_back(ArchitectureOf(abi) + "-linux-android");
				architectures.push_back(ArchitectureOf(abi));
			}
			return [sysroot, triples, architectures](std::string_view name) -> str {
				const str relative = BelowTop(name);
				if (relative.empty()) {
					return {};
				}
				if (relative.starts_with(sysroot)) {
					const std::string_view rest = std::string_view(relative).substr(sysroot.size());
					const size_t first = rest.find('/');
					const size_t second = first == std::string_view::npos ? std::string_view::npos : rest.find('/', first + 1);
					if (second != std::string_view::npos) {
						const std::string_view top = rest.substr(0, first);
						const std::string_view sub = rest.substr(first + 1);
						const std::string_view kind = sub.substr(0, sub.find('/'));
						const size_t third = rest.find('/', second + 1);
						if (top == "usr" && (kind == "lib" || kind == "include") && third != std::string_view::npos) {
							const std::string_view folder = rest.substr(second + 1, third - second - 1);
							if (folder.find("-linux-android") != std::string_view::npos &&
								std::find(triples.begin(), triples.end(), folder) == triples.end()) {
								return {};
							}
						}
					}
					return relative;
				}
				if (relative.ends_with("/lldb-server")) {
					const fs::path parent = fs::path(relative).parent_path().filename();
					return std::find(architectures.begin(), architectures.end(), parent.generic_string()) != architectures.end() ? relative : str();
				}
				if (relative.starts_with("simpleperf/")) {
					return relative;
				}
				return std::find(std::begin(NDKFiles), std::end(NDKFiles), relative) != std::end(NDKFiles) ? relative : str();
			};
		}
		case Component::ValidationLayer: {
			const Vector<str> abis(versions.abis.begin(), versions.abis.end());
			return [abis](std::string_view name) -> str {
				const fs::path path(name);
				const str abi = path.parent_path().filename().generic_string();
				return std::find(abis.begin(), abis.end(), abi) != abis.end() && name.ends_with(".so") ? abi + "/" + path.filename().generic_string() : str();
			};
		}
		default:
			return [](std::string_view name) { return BelowTop(name); };
		}
	}

	bool ExtractZip(const str& archive, const str& target, const WantedFn& wanted, const std::atomic<bool>* cancel, u32& extracted, str& error) {
		extracted = 0;
		ZipReader reader;
		if (!reader.Open(archive, error)) {
			return false;
		}
		const bool linuxHost = GetHostName() == "linux";
		Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
		for (const ZipEntryInfo& entry : reader.GetEntries()) {
			if (cancel && cancel->load()) {
				error = "cancelled";
				return false;
			}
			if (entry.name.empty() || entry.name.back() == '/') {
				continue;
			}
			const str relative = wanted(entry.name);
			if (relative.empty()) {
				continue;
			}
			if (relative.find("..") != str::npos || fs::path(relative).is_absolute()) {
				error = std::format("'{}' in '{}' points outside its folder", entry.name, archive);
				return false;
			}
			if (!reader.Read(entry, bytes, error)) {
				return false;
			}
			const fs::path out = fs::path(target) / relative;
			std::error_code ec;
			fs::create_directories(out.parent_path(), ec);
			if (ec) {
				error = std::format("couldn't create '{}' ({})", out.parent_path().generic_string(), ec.message());
				return false;
			}
			const u32 mode = ZipReader::GetUnixMode(entry);
			constexpr u32 LINK_TYPE = 0120000;
			constexpr u32 TYPE_MASK = 0170000;
			if ((mode & TYPE_MASK) == LINK_TYPE) {
				if (!linuxHost) {
					error = std::format("'{}' in '{}' is a symbolic link (layout changed?)", entry.name, archive);
					return false;
				}
				fs::remove(out, ec);
				fs::create_symlink(fs::path(str(bytes.begin(), bytes.end())), out, ec);
				if (ec) {
					error = std::format("couldn't link '{}' ({})", out.generic_string(), ec.message());
					return false;
				}
				++extracted;
				continue;
			}
			std::ofstream stream(out, std::ios::binary | std::ios::trunc);
			stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			stream.close();
			if (!stream) {
				error = std::format("couldn't write '{}'", out.generic_string());
				return false;
			}
			if (linuxHost && (mode & 0777) != 0) {
				fs::permissions(out, static_cast<fs::perms>(mode & 0777), fs::perm_options::replace, ec);
			}
			++extracted;
		}
		return true;
	}

	Acquire::Acquire(AcquireOptions options)
		: _options(std::move(options)) {
		if (_options.curl.empty()) {
			_options.curl = EditorPlatform::FindSystemTool("curl");
		}
		if (_options.tar.empty()) {
			_options.tar = EditorPlatform::FindSystemTool("tar");
		}
		_status.count = static_cast<u32>(_options.components.size());
	}

	Acquire::~Acquire() {
		if (!IsFinished() && _status.step != Step::Idle) {
			Cancel();
		}
		Join();
	}

	bool Acquire::IsFinished() const {
		return _status.step == Step::Done || _status.step == Step::Failed || _status.step == Step::Cancelled;
	}

	void Acquire::Join() {
		if (_worker.joinable()) {
			_worker.join();
		}
	}

	const Archive& Acquire::CurrentArchive() const {
		return GetArchive(_options.versions, _status.component);
	}

	str Acquire::FinalFolder() const {
		return LayoutFolder(_status.component, _options.cacheRoot, _options.versions);
	}

	void Acquire::Fail(str message) {
		_child.Kill();
		_cancel = true;
		Join();
		RemoveTree(_work);
		_status.error = std::move(message);
		_status.step = Step::Failed;
	}

	void Acquire::Start() {
		if (_status.step != Step::Idle) {
			return;
		}
		std::error_code ec;
		fs::create_directories(fs::path{_options.cacheRoot}, ec);
		if (ec) {
			Fail(std::format("couldn't create '{}' ({})", _options.cacheRoot, ec.message()));
			return;
		}
		_status.index = 0;
		BeginComponent();
	}

	void Acquire::BeginComponent() {
		if (_status.index >= _options.components.size()) {
			str error;
			if (!_options.licenseHash.empty() && !WriteAcceptance(_options.cacheRoot, _options.versions.licenseId, _options.licenseHash, error)) {
				Fail(error);
				return;
			}
			_status.step = Step::Done;
			return;
		}
		_status.component = _options.components[_status.index];
		_retried = false;
		_extractRetried = false;
		_work = std::format("{}/{}.partial", _options.cacheRoot, StringUtil::Replace(str(GetComponentName(_status.component)), " ", "-"));
		RemoveTree(_work);
		std::error_code ec;
		fs::create_directories(fs::path{_work} / "staged", ec);
		_archive = _work + "/" + FileNameOf(CurrentArchive().url);
		_staged = _work + "/staged";
		BeginDownload();
	}

	void Acquire::BeginDownload() {
		_status.step = Step::Downloading;
		_status.bytesDone = 0;
		_status.bytesTotal = CurrentArchive().size;
		const str command = std::format("{} --silent --show-error --location --fail --output {} {}", QuoteCommandArgument(_options.curl),
										QuoteCommandArgument(_archive), QuoteCommandArgument(CurrentArchive().url));
		if (_options.curl.empty() || !_child.Start(command, _work)) {
			Fail(std::format("curl was not found. Download {} manually into '{}'", CurrentArchive().url, FinalFolder()));
		}
	}

	bool Acquire::Retry() {
		if (_retried) {
			return false;
		}
		_retried = true;
		++_status.retries;
		std::error_code ec;
		fs::remove(fs::path{_archive}, ec);
		RemoveTree(_staged);
		fs::create_directories(fs::path{_staged}, ec);
		BeginDownload();
		return true;
	}

	bool Acquire::RetryExtract() {
		if (_extractRetried || _cancel) {
			return false;
		}
		_extractRetried = true;
		++_status.retries;
		RemoveTree(_staged);
		std::error_code ec;
		fs::create_directories(fs::path{_staged}, ec);
		BeginExtract();
		return true;
	}

	void Acquire::BeginVerify() {
		_status.step = Step::Verifying;
		_workerDone = false;
		_worker = std::thread([this] {
			_workerResult = Checksums::HashFileSHA256(_archive);
			_workerDone = true;
		});
	}

	void Acquire::BeginExtract() {
		_status.step = Step::Extracting;
		if (_status.component == Component::JDK) {
			const str command = std::format("{} -xf {} -C {}", QuoteCommandArgument(_options.tar), QuoteCommandArgument(_archive), QuoteCommandArgument(_staged));
			if (_options.tar.empty() || !_child.Start(command, _work)) {
				Fail(std::format("tar was not found. Extract '{}' into '{}'", _archive, FinalFolder()));
			}
			return;
		}
		_workerDone = false;
		_workerOk = false;
		const Component component = _status.component;
		_worker = std::thread([this, component] {
			if (component == Component::Bundletool) {
				std::error_code ec;
				fs::copy_file(fs::path{_archive}, fs::path{_staged} / FileNameOf(CurrentArchive().url), fs::copy_options::overwrite_existing, ec);
				_workerOk = !ec;
				_workerResult = ec ? ec.message() : str();
			} else {
				u32 extracted = 0;
				str error;
				_workerOk = ExtractZip(_archive, _staged, GetWanted(_options.versions, component), &_cancel, extracted, error) && extracted > 0;
				_workerResult = _workerOk ? str() : (error.empty() ? str("nothing to extract (layout changed?)") : error);
			}
			_workerDone = true;
		});
	}

	void Acquire::FinishComponent() {
		str source = _staged;
		if (_status.component == Component::JDK) {
			std::error_code ec;
			for (fs::directory_iterator it(fs::path{_staged}, ec), end; !ec && it != end; it.increment(ec)) {
				if (it->is_directory(ec)) {
					source = it->path().generic_string();
					break;
				}
			}
		}
		const str target = FinalFolder();
		RemoveTree(target);
		std::error_code ec;
		fs::create_directories(fs::path{target}.parent_path(), ec);
		fs::rename(fs::path{source}, fs::path{target}, ec);
		if (ec) {
			Fail(std::format("couldn't move {} into '{}' ({})", GetComponentName(_status.component), target, ec.message()));
			return;
		}
		if (!Present(_status.component, target, _options.versions)) {
			const str name(GetComponentName(_status.component));
			RemoveTree(target);
			Fail(std::format("the {} archive has no {} {} inside (layout changed?)", name, name, GetRequiredVersion(_options.versions, _status.component)));
			return;
		}
		WriteText(target + "/.fetched", GetRequiredVersion(_options.versions, _status.component) + "\n");
		RemoveTree(_work);
		++_status.index;
		BeginComponent();
	}

	void Acquire::Pump() {
		i32 exitCode = 0;
		switch (_status.step) {
		case Step::Downloading: {
			std::error_code ec;
			const std::uintmax_t size = fs::file_size(fs::path{_archive}, ec);
			_status.bytesDone = ec ? _status.bytesDone : static_cast<u64>(size);
			if (!_child.TryFinish(exitCode)) {
				return;
			}
			Vector<str> lines{GetMemoryResource(MemTag::Editor)};
			_child.DrainLines(lines);
			if (exitCode != 0 && !Retry()) {
				Fail(std::format("{} download failed ({}). Check the connection, then try again", GetComponentName(_status.component),
								 lines.empty() ? std::format("curl exit {}", exitCode) : lines.back()));
			} else if (exitCode == 0) {
				BeginVerify();
			}
			return;
		}
		case Step::Verifying:
			if (!_workerDone) {
				return;
			}
			Join();
			if (_workerResult != CurrentArchive().sha256) {
				if (!Retry()) {
					Fail(std::format("{} archive has SHA-256 {}, expected {}. Try again", GetComponentName(_status.component),
									 _workerResult.empty() ? str("(unreadable)") : _workerResult, CurrentArchive().sha256));
				}
				return;
			}
			BeginExtract();
			return;
		case Step::Extracting:
			if (_status.component == Component::JDK) {
				if (!_child.TryFinish(exitCode)) {
					return;
				}
				if (exitCode != 0 && !RetryExtract()) {
					Fail(std::format("the JDK archive couldn't be extracted (tar exit {})", exitCode));
				} else if (exitCode == 0) {
					FinishComponent();
				}
				return;
			}
			if (!_workerDone) {
				return;
			}
			Join();
			if (!_workerOk && !RetryExtract()) {
				Fail(std::format("{} archive couldn't be extracted ({})", GetComponentName(_status.component), _workerResult));
			} else if (_workerOk) {
				FinishComponent();
			}
			return;
		default:
			return;
		}
	}

	void Acquire::Cancel() {
		if (IsFinished() || _status.step == Step::Idle) {
			return;
		}
		_cancel = true;
		_child.Kill();
		Join();
		RemoveTree(_work);
		_status.step = Step::Cancelled;
	}

	bool Acquire::Run() {
		Start();
		while (!IsFinished()) {
			Pump();
			if (!IsFinished()) {
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
		}
		return _status.step == Step::Done;
	}

	str Acquire::DescribeStep() const {
		const std::string_view name = GetComponentName(_status.component);
		const str version = GetRequiredVersion(_options.versions, _status.component);
		switch (_status.step) {
		case Step::Downloading:
			return std::format("Downloading {} {} ({} of {} MB, {} of {})", name, version, _status.bytesDone / MEGABYTE, _status.bytesTotal / MEGABYTE,
							   _status.index + 1, _status.count);
		case Step::Verifying:
			return std::format("Checking {} {}", name, version);
		case Step::Extracting:
			return std::format("Extracting {} {}", name, version);
		case Step::Done:
			return "Android tools are ready";
		case Step::Failed:
			return _status.error;
		case Step::Cancelled:
			return "Download cancelled";
		default:
			return {};
		}
	}

} // namespace Shalltear::AndroidToolchain
