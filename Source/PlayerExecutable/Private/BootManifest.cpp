#include "BootManifest.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Asset/PakFormat.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Module/ModuleEvents.h"
#include "Shalltear/Core/Module/ModuleSystem.h"
#include "Shalltear/Core/Scene/Scene.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/Serialization/JSON.h"

#include <cstdio>
#include <format>

// null for a game without extensions
extern "C" __attribute__((weak)) void ShalltearRegisterCoreExtensions(const void* owner);

namespace Shalltear {

	bool MountStagedContent(str& outError) {
		constexpr std::string_view Content = "Data/Content.slpak";

		FileReader reader;
		if (reader.OpenContent(Content)) {
			return AssetDatabase::MountPackage(std::move(reader), Content, outError);
		}
		const Path exePath = FileSystem::GetExecutablePath();
		if (!exePath.ToString().empty() && FileSystem::Exists(exePath)) {
			str overlayError;
			if (AssetDatabase::MountPackage(exePath, overlayError)) {
				return true;
			}
		}
		outError = std::format("installed content '{}' couldn't be opened for reading", Content);
		return false;
	}

	void UsePackagedProjectSettings(SettingsPaths& paths) {
		paths.project = {};
		AssetDatabase::ReadPackageDocument(PakDocumentKind::ProjectSettings, paths.projectText);
	}

	void RegisterGameCoreExtensions() {
		if (ShalltearRegisterCoreExtensions) {
			ShalltearRegisterCoreExtensions(ModuleSystem::GetExecutableImage());
		}
		ModuleEvents::ExtensionsRegistered.Publish(EventBus::GetGlobal(), {});
	}

	bool LoadBootScene(const BootScene& scene, str& outWhat) {
		outWhat = scene.path.empty() ? scene.guid.ToString() : scene.path;
		return SceneSystem::LoadSceneByGuid(scene.guid).IsValid();
	}

	bool ReadBootManifest(BootManifest& out, str& outError) {
		constexpr std::string_view What = "the package's boot manifest";

		str text;
		if (!AssetDatabase::ReadPackageDocument(PakDocumentKind::BootManifest, text)) {
			outError = std::format("{} is missing (build was cooked incompletely)", What);
			return false;
		}

		LinearAllocator arena(text.size() + 64, MemTag::Core);
		JSONValue root = JSONParse(text, arena);
		if (!root.IsObject()) {
			outError = std::format("{} isn't valid JSON", What);
			return false;
		}

		const JSONValue& version = root["formatVersion"];
		if (!version.IsNumber()) {
			outError = std::format("{} has no formatVersion (not a Shalltear boot manifest)", What);
			return false;
		}
		if (version.AsInt() != BOOT_MANIFEST_FORMAT_VERSION) {
			outError = std::format("{} is format {} (this player reads format {})", What, version.AsInt(),
								   BOOT_MANIFEST_FORMAT_VERSION);
			return false;
		}

		BootManifest parsed;
		parsed.productName = str(root["productName"].AsString());

		const JSONValue& scenes = root["scenes"];
		if (!scenes.IsNull() && !scenes.IsArray()) {
			outError = std::format("{}: \"scenes\" is present but isn't an array", What);
			return false;
		}
		for (size_t i = 0; i < scenes.Size(); ++i) {
			const JSONValue& entry = scenes[i];

			BootScene scene;
			if (!entry.IsObject()) {
				outError = std::format("{}: scene {} isn't an object (expected {{ \"path\", \"guid\" }})",
									   What, i);
				return false;
			}
			scene.path = str(entry["path"].AsString());
			scene.guid = Guid::FromString(entry["guid"].AsString());
			if (!scene.guid.IsValid()) {
				outError = std::format("{}: scene {} ('{}') has no guid",
									   What, i, scene.path);
				return false;
			}
			parsed.scenes.push_back(std::move(scene));
		}

		out = std::move(parsed);
		return true;
	}

	int PrintThirdPartyNotices(const str& executableRoot) {
		const auto readNotice = [&](std::string_view fileName) -> str {
			const Path direct(executableRoot + "/" + str(fileName));
			if (FileSystem::Exists(direct)) {
				return FileSystem::ReadTextFile(direct, MemTag::Core);
			}
			const Path bundled(executableRoot + "/../Resources/" + str(fileName));
			if (FileSystem::Exists(bundled)) {
				return FileSystem::ReadTextFile(bundled, MemTag::Core);
			}
			return {};
		};
		str notices;
		if (!AssetDatabase::ReadPackageDocument(PakDocumentKind::ThirdPartyNotices, notices) || notices.empty()) {
			notices = readNotice("THIRD-PARTY-NOTICES.txt");
			const str dotNet = readNotice("THIRD-PARTY-NOTICES-DotNet.txt");
			if (!dotNet.empty()) {
				if (!notices.empty() && notices.back() != '\n') {
					notices.push_back('\n');
				}
				notices += "\n================================================================================\n\n";
				notices += dotNet;
			}
		}
		if (notices.empty()) {
			std::fputs("no third-party notices are embedded in or beside this executable\n", stderr);
			return 1;
		}
		std::fwrite(notices.data(), 1, notices.size(), stdout);
		if (notices.back() != '\n') {
			std::fputc('\n', stdout);
		}
		std::fflush(stdout);
		return 0;
	}

	void UnpackThirdPartyNotices(const str& executableRoot) {
		str notices;
		if (!AssetDatabase::ReadPackageDocument(PakDocumentKind::ThirdPartyNotices, notices) || notices.empty()) {
			return;
		}
		const Path destination(executableRoot + "/THIRD-PARTY-NOTICES.txt");
		if (FileSystem::Exists(destination) && FileSystem::ReadTextFile(destination, MemTag::Core) == notices) {
			return;
		}
		if (!FileSystem::WriteTextFile(destination, notices)) {
			SLT_LOG_WARN("Player", "couldn't write '{}' (directory may be read-only)", destination.ToString());
		}
	}

} // namespace Shalltear
