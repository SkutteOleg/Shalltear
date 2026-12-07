#include "Graphics/PrebuiltShaders.h"

#include "Shalltear/Core/Asset/PakFormat.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/StringHash.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <format>
#include <mutex>
#include <shared_mutex>
#include <string_view>

namespace Shalltear {

	namespace {

		constexpr u8 PREBUILT_MAGIC[8] = {'S', 'L', 'P', 'S', 0x0D, 0x0A, 0x1A, 0x0A};
		constexpr u32 PREBUILT_FORMAT = 1;
		constexpr size_t DEPENDENCY_BYTES = sizeof(u32) + sizeof(u64);

		struct Record {
			u64 sourceHash = 0;
			ShaderTarget target = ShaderTarget::Spirv;
			const u8* dependencies = nullptr;
			u32 dependencyCount = 0;
			const u8* descriptor = nullptr;
			u32 descriptorSize = 0;
			const u8* payload = nullptr;
			u64 payloadSize = 0;
			const u8* importState = nullptr;
			u32 importStateSize = 0;
		};

		struct MountedSet {
			Buffer bytes;
			PakStringTable strings;
			Vector<Record> records{GetMemoryResource(MemTag::Graphics)};
		};

		std::shared_mutex _mutex;
		MountedSet* _mounted = nullptr;
		std::atomic<bool> _anyMounted{false};

		u32 ImporterVersion() {
			return ShaderAssetImporter().GetImporterVersion();
		}

		bool Before(const Record& record, u64 sourceHash, ShaderTarget target) {
			return record.sourceHash != sourceHash ? record.sourceHash < sourceHash : record.target < target;
		}

		bool ReadRecords(MountedSet& set, CookReader& reader, u32 count) {
			set.records.reserve(count);
			for (u32 i = 0; i < count; ++i) {
				Record record;
				u8 target = 0;
				reader.Read(record.sourceHash);
				reader.Read(target);
				reader.Read(record.dependencyCount);
				record.target = static_cast<ShaderTarget>(target);
				if (reader.Failed() || target > static_cast<u8>(ShaderTarget::WGSL) || record.dependencyCount > reader.Remaining() / DEPENDENCY_BYTES) {
					return false;
				}
				record.dependencies = reader.ReadSpan(record.dependencyCount * DEPENDENCY_BYTES);
				reader.Read(record.descriptorSize);
				reader.Read(record.importStateSize);
				reader.Read(record.payloadSize);
				if (reader.Failed() || record.payloadSize > reader.Remaining()) {
					return false;
				}
				record.descriptor = reader.ReadSpan(record.descriptorSize);
				record.payload = reader.ReadSpan(static_cast<size_t>(record.payloadSize));
				record.importState = reader.ReadSpan(record.importStateSize);
				if (reader.Failed()) {
					return false;
				}
				set.records.push_back(record);
			}
			std::sort(set.records.begin(), set.records.end(),
					  [](const Record& a, const Record& b) { return Before(a, b.sourceHash, b.target); });
			return reader.Remaining() == 0;
		}

		str VirtualSource(const ShaderAsset& shader) {
			return shader.virtualPath.empty() ? FileSystem::Virtualize(Path(shader.dependencies[0].physicalPath)).ToString() : shader.virtualPath;
		}

	} // anonymous namespace

	bool PrebuiltShaders::Write(std::span<const ShaderAsset* const> shaders, Vector<u8>& out, str& outError) {
		PakStringPool strings;
		Vector<u8> records{GetMemoryResource(MemTag::Graphics)};
		CookWriter writer(records, strings);
		for (const ShaderAsset* shader : shaders) {
			if (!shader || shader->dependencies.empty()) {
				outError = "a shader without source dependencies can't be written (import it from source)";
				return false;
			}
			Vector<u8> descriptor{GetMemoryResource(MemTag::Graphics)};
			Vector<u8> payload{GetMemoryResource(MemTag::Graphics)};
			Vector<u8> importState{GetMemoryResource(MemTag::Graphics)};
			{
				CookWriter descriptorWriter(descriptor, strings);
				CookWriter payloadWriter(payload, strings);
				CookWriter importStateWriter(importState, strings);
				if (!shader->Cook(descriptorWriter, payloadWriter) || !shader->CookImportState(importStateWriter)) {
					outError = std::format("'{}' didn't cook", VirtualSource(*shader));
					return false;
				}
			}
			writer.Write(shader->dependencies[0].contentHash);
			writer.Write(static_cast<u8>(shader->target));
			writer.Write(static_cast<u32>(shader->dependencies.size() - 1));
			for (size_t i = 1; i < shader->dependencies.size(); ++i) {
				const ShaderAsset::Dependency& dependency = shader->dependencies[i];
				const str virtualPath = FileSystem::Virtualize(Path(dependency.physicalPath)).ToString();
				if (virtualPath.find("://") == str::npos) {
					outError = std::format("'{}' reads '{}', outside all mounts", VirtualSource(*shader), dependency.physicalPath);
					return false;
				}
				writer.WriteString(virtualPath);
				writer.Write(dependency.contentHash);
			}
			writer.Write(static_cast<u32>(descriptor.size()));
			writer.Write(static_cast<u32>(importState.size()));
			writer.Write(static_cast<u64>(payload.size()));
			writer.WriteBytes(descriptor.data(), descriptor.size());
			writer.WriteBytes(payload.data(), payload.size());
			writer.WriteBytes(importState.data(), importState.size());
		}

		Vector<u8> blob{GetMemoryResource(MemTag::Graphics)};
		PakWriteStringBlob(blob, strings.Texts());
		out.clear();
		PakStringPool noStrings;
		CookWriter header(out, noStrings);
		header.WriteBytes(PREBUILT_MAGIC, sizeof(PREBUILT_MAGIC));
		header.Write(PREBUILT_FORMAT);
		header.Write(ImporterVersion());
		header.Write(static_cast<u32>(shaders.size()));
		header.Write(static_cast<u32>(blob.size()));
		header.WriteBytes(blob.data(), blob.size());
		header.WriteBytes(records.data(), records.size());
		return true;
	}

	bool PrebuiltShaders::Mount(const Path& file, str& outError) {
		MountedSet* set = New<MountedSet>(MemTag::Graphics);
		set->bytes = FileSystem::ReadFile(file, MemTag::Graphics);
		if (!set->bytes) {
			Delete(set);
			outError = std::format("'{}' couldn't be read", file.ToString());
			return false;
		}
		CookReader reader(set->bytes.data, set->bytes.size);
		u8 magic[sizeof(PREBUILT_MAGIC)] = {};
		u32 format = 0;
		u32 importer = 0;
		u32 count = 0;
		u32 blobSize = 0;
		reader.ReadBytes(magic, sizeof(magic));
		reader.Read(format);
		reader.Read(importer);
		reader.Read(count);
		reader.Read(blobSize);
		const u8* blob = reader.ReadSpan(blobSize);
		if (reader.Failed() || std::memcmp(magic, PREBUILT_MAGIC, sizeof(magic)) != 0) {
			outError = std::format("'{}' isn't a prebuilt shader file", file.ToString());
		} else if (format != PREBUILT_FORMAT) {
			outError = std::format("'{}' is format {} (this build reads {})", file.ToString(), format, PREBUILT_FORMAT);
		} else if (importer != ImporterVersion()) {
			outError = std::format("'{}' came from shader importer {} (this build has {})", file.ToString(), importer, ImporterVersion());
		} else if (!PakReadStringBlob(blob, blobSize, set->strings)) {
			outError = std::format("'{}' is damaged (its string table)", file.ToString());
		} else {
			CookReader records(blob + blobSize, set->bytes.size - static_cast<size_t>(blob + blobSize - set->bytes.data), set->strings);
			if (!ReadRecords(*set, records, count)) {
				outError = std::format("'{}' is damaged (its records)", file.ToString());
			}
		}
		if (!outError.empty()) {
			Delete(set);
			return false;
		}
		std::unique_lock lock(_mutex);
		Delete(_mounted);
		_mounted = set;
		_anyMounted.store(true, std::memory_order_release);
		return true;
	}

	void PrebuiltShaders::Unmount() {
		std::unique_lock lock(_mutex);
		Delete(_mounted);
		_mounted = nullptr;
		_anyMounted.store(false, std::memory_order_release);
	}

	bool PrebuiltShaders::Load(u64 sourceHash, const Path& sourcePath, ShaderTarget target, ShaderAsset& out) {
		if (!_anyMounted.load(std::memory_order_acquire)) {
			return false;
		}
		std::shared_lock lock(_mutex);
		if (!_mounted) {
			return false;
		}
		const Vector<Record>& records = _mounted->records;
		auto it = std::lower_bound(records.begin(), records.end(), sourceHash,
								   [target](const Record& record, u64 hash) { return Before(record, hash, target); });
		if (it == records.end() || it->sourceHash != sourceHash || it->target != target) {
			return false;
		}
		const Record& record = *it;

		Vector<ShaderAsset::Dependency> dependencies{GetMemoryResource(MemTag::Asset)};
		dependencies.push_back({sourcePath.ToString(), sourceHash});
		CookReader table(record.dependencies, record.dependencyCount * DEPENDENCY_BYTES, _mounted->strings);
		for (u32 i = 0; i < record.dependencyCount; ++i) {
			const std::string_view virtualPath = table.ReadString();
			u64 contentHash = 0;
			table.Read(contentHash);
			const Path physical = FileSystem::Resolve(Path(str(virtualPath)));
			const bool found = physical.ToString().find("://") == str::npos && FileSystem::Exists(physical);
			if (!found || StringHash(std::string_view(FileSystem::ReadTextFile(physical, MemTag::Asset))).GetValue() != contentHash) {
				SLT_LOG_WARN("Graphics", "'{}' has a prebuilt form made from another '{}' (importing from source)", sourcePath.ToString(), virtualPath);
				return false;
			}
			dependencies.push_back({physical.ToString(), contentHash});
		}

		CookReader descriptor(record.descriptor, record.descriptorSize, _mounted->strings);
		CookReader payload(record.payload, static_cast<size_t>(record.payloadSize), _mounted->strings);
		CookReader importState(record.importState, record.importStateSize, _mounted->strings);
		if (!out.LoadCooked(descriptor, payload) || !out.LoadImportState(importState)) {
			SLT_LOG_ERROR("Graphics", "'{}': its prebuilt form is damaged", sourcePath.ToString());
			return false;
		}
		out.dependencies = std::move(dependencies);
		return true;
	}

} // namespace Shalltear
