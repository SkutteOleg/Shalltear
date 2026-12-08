#include "HostLibrary.h"

#include <vector>

namespace Shalltear::CSharpImpl {

	namespace {

		struct WebSlot {
			void* value = nullptr;
			ThreadSlotDestructor destructor = nullptr;
			bool active = false;
		};

		std::vector<WebSlot>& GetWebSlots() {
			static std::vector<WebSlot> slots;
			return slots;
		}

	} // anonymous namespace

	void* OpenHostLibrary(const str&, str& outError) {
		outError = "dynamic script libraries are not supported on Web";
		return nullptr;
	}

	void* FindHostSymbol(void*, const char*) {
		return nullptr;
	}

	std::string_view GetSharedLibrarySuffix() {
		return ".wasm";
	}

	str GetPlayerLibraryName() {
		return {};
	}

	str FindPlayerLibrary(const str&) {
		return {};
	}

	ThreadSlot CreateThreadSlot(ThreadSlotDestructor destructor) {
		auto& slots = GetWebSlots();
		slots.push_back({nullptr, destructor, true});
		return static_cast<ThreadSlot>(slots.size());
	}

	void DestroyThreadSlot(ThreadSlot slot) {
		auto& slots = GetWebSlots();
		if (slot == 0 || slot > slots.size()) {
			return;
		}
		WebSlot& entry = slots[static_cast<size_t>(slot - 1)];
		if (entry.active && entry.value && entry.destructor) {
			void* value = entry.value;
			entry.value = nullptr;
			entry.destructor(value);
		}
		entry.active = false;
	}

	void* GetThreadSlot(ThreadSlot slot) {
		auto& slots = GetWebSlots();
		if (slot == 0 || slot > slots.size()) {
			return nullptr;
		}
		const WebSlot& entry = slots[static_cast<size_t>(slot - 1)];
		return entry.active ? entry.value : nullptr;
	}

	void SetThreadSlot(ThreadSlot slot, void* value) {
		auto& slots = GetWebSlots();
		if (slot == 0 || slot > slots.size()) {
			return;
		}
		WebSlot& entry = slots[static_cast<size_t>(slot - 1)];
		if (entry.active) {
			entry.value = value;
		}
	}

} // namespace Shalltear::CSharpImpl
