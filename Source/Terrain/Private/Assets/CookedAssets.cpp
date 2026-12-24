#include "Assets/CookedAssets.h"

#include <cstring>
#include <map>
#include <mutex>

namespace Shalltear::TerrainImpl {

	namespace {

		struct SharedFile {
			std::weak_ptr<const FileReader> reader;
			u64 size = 0;
		};

		struct SharedFiles {
			std::mutex mutex;
			std::map<const FileReader*, SharedFile> files;
		};

		SharedFiles& Files() {
			[[clang::no_destroy]] static SharedFiles files;
			return files;
		}

	} // anonymous namespace

	bool CookedPayload::Read(u64 at, std::span<u8> out) const {
		if (at > size || out.size() > size - at) {
			return false;
		}
		if (file) {
			return file->ReadAt(offset + at, out);
		}
		if (!out.empty()) {
			std::memcpy(out.data(), bytes.data() + at, out.size());
		}
		return true;
	}

	std::shared_ptr<const FileReader> ShareCookedFile(const FileReader& packageFile) {
		SharedFiles& shared = Files();
		std::lock_guard<std::mutex> lock(shared.mutex);
		for (auto at = shared.files.begin(); at != shared.files.end();) {
			at = at->second.reader.expired() ? shared.files.erase(at) : std::next(at);
		}
		SharedFile& entry = shared.files[&packageFile];
		if (std::shared_ptr<const FileReader> held = entry.reader.lock(); held && entry.size == packageFile.GetSize()) {
			return held;
		}
		auto reader = std::make_shared<FileReader>();
		if (!reader->Open(packageFile)) {
			shared.files.erase(&packageFile);
			return nullptr;
		}
		entry.reader = reader;
		entry.size = packageFile.GetSize();
		return reader;
	}

	bool TakeCookedPayload(CookReader& payload, CookedPayload& out) {
		out = CookedPayload{};
		if (const PakPayloadLocator* locator = payload.GetLocator(); locator && locator->file) {
			out.file = ShareCookedFile(*locator->file);
			out.offset = locator->offset;
			out.size = locator->size;
			return out.file != nullptr && out.offset <= out.file->GetSize() && out.size <= out.file->GetSize() - out.offset;
		}
		if (!payload.ReadInto(out.bytes, payload.Remaining())) {
			return false;
		}
		out.size = out.bytes.size();
		return true;
	}

	bool IsPageFormats(const PageFormats& formats) {
		const PageFormats plain;
		return formats == plain || formats == PageFormatsFor(TextureFamily::Desktop) || formats == PageFormatsFor(TextureFamily::Mobile);
	}

} // namespace Shalltear::TerrainImpl
