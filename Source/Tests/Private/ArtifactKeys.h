#pragma once

#include "Asset/ImportArtifact.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Serialization/JSON.h"

#include <cstring>

namespace Shalltear::ArtifactKeys {

	inline u64 PlainSettingsHash(const Path& virtualSource) {
		const str meta = FileSystem::ReadTextFile(FileSystem::Resolve(AssetDatabase::GetMetaPath(virtualSource)), MemTag::Asset);
		LinearAllocator arena(meta.size() + 64, MemTag::Asset);
		return ImportArtifactHashSettings(JSONParse(meta, arena)["importer"]["settings"]);
	}

	inline u64 SettingsHashOf(const Guid& guid) {
		Buffer bytes = FileSystem::ReadFile(ImportArtifactPath(guid), MemTag::Asset);
		ImportArtifactView view;
		return ImportArtifactRead(bytes.data, bytes.size, view) ? view.header.settingsHash : 0;
	}

	inline bool Rekey(const Guid& guid, const Path& virtualSource, u64 settingsHash) {
		const Path artifact = ImportArtifactPath(guid);
		Buffer bytes = FileSystem::ReadFile(artifact, MemTag::Asset);
		if (bytes.size < IMPORT_ARTIFACT_HEADER_SIZE) {
			return false;
		}
		ImportArtifactHeader header{};
		std::memcpy(&header, bytes.data, sizeof(header));
		const Buffer source = FileSystem::ReadFile(FileSystem::Resolve(virtualSource), MemTag::Asset);
		header.settingsHash = settingsHash;
		header.key = ImportArtifactComputeKey(ImportArtifactHashSource(source.data, source.size), settingsHash, header.importerVersion);
		std::memcpy(bytes.data, &header, sizeof(header));
		return FileSystem::WriteFile(artifact, bytes);
	}

} // namespace Shalltear::ArtifactKeys
