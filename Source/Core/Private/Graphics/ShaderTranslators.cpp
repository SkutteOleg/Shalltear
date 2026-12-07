#include "Graphics/ShaderTranslatorsInternal.h"

#include <mutex>

namespace Shalltear::ShaderTranslators {

	namespace {

		struct Entry {
			TranslateFn translate = nullptr;
			u64 stamp = 0;
			const void* owner = nullptr;
		};

		constexpr size_t TARGET_COUNT = static_cast<size_t>(ShaderTarget::WGSL) + 1;

		struct Registry {
			std::mutex mutex;
			Entry entries[TARGET_COUNT] = {};
		};

		Registry& GetRegistry() {
			static Registry registry;
			return registry;
		}

		bool Translatable(ShaderTarget target) {
			return target != ShaderTarget::Spirv && static_cast<size_t>(target) < TARGET_COUNT;
		}

	} // anonymous namespace

	bool Register(ShaderTarget target, TranslateFn translate, u64 stamp, const void* owner) {
		if (!Translatable(target) || !translate) {
			return false;
		}
		Registry& registry = GetRegistry();
		std::lock_guard lock(registry.mutex);
		Entry& entry = registry.entries[static_cast<size_t>(target)];
		if (entry.translate) {
			return false;
		}
		entry = Entry{translate, stamp, owner};
		return true;
	}

	u32 UnregisterOwnedBy(const void* owner) {
		if (!owner) {
			return 0;
		}
		Registry& registry = GetRegistry();
		std::lock_guard lock(registry.mutex);
		u32 removed = 0;
		for (Entry& entry : registry.entries) {
			if (entry.translate && entry.owner == owner) {
				entry = Entry{};
				++removed;
			}
		}
		return removed;
	}

	bool IsRegistered(ShaderTarget target) {
		if (!Translatable(target)) {
			return false;
		}
		Registry& registry = GetRegistry();
		std::lock_guard lock(registry.mutex);
		return registry.entries[static_cast<size_t>(target)].translate != nullptr;
	}

	TranslateResult Translate(ShaderTarget target, std::span<const u8> spirv, Vector<u8>& outBlob, str& outError) {
		TranslateFn translate = nullptr;
		if (Translatable(target)) {
			Registry& registry = GetRegistry();
			std::lock_guard lock(registry.mutex);
			translate = registry.entries[static_cast<size_t>(target)].translate;
		}
		if (!translate) {
			return TranslateResult::Missing;
		}
		outBlob.clear();
		return translate(spirv, outBlob, outError) ? TranslateResult::Translated : TranslateResult::Refused;
	}

	u64 GetStamp(ShaderTarget target) {
		if (!Translatable(target)) {
			return 0;
		}
		Registry& registry = GetRegistry();
		std::lock_guard lock(registry.mutex);
		return registry.entries[static_cast<size_t>(target)].stamp;
	}

} // namespace Shalltear::ShaderTranslators
