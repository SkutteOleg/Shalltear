#include "HostLibrary.h"

#include "Shalltear/Core/StringUtil.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <format>

namespace Shalltear::CSharpImpl {

	void* OpenHostLibrary(const str& utf8Path, str& outError) {
		HMODULE image = ::LoadLibraryW(StringUtil::UTF8ToWide(utf8Path).c_str());
		if (!image) {
			outError = std::format("error {}", ::GetLastError());
		}
		return image;
	}

	void* FindHostSymbol(void* library, const char* name) {
		return reinterpret_cast<void*>(::GetProcAddress(static_cast<HMODULE>(library), name));
	}

	std::string_view GetSharedLibrarySuffix() {
		return ".dll";
	}

	ThreadSlot CreateThreadSlot(ThreadSlotDestructor destructor) {
		const DWORD index = ::FlsAlloc(reinterpret_cast<PFLS_CALLBACK_FUNCTION>(destructor));
		return index == FLS_OUT_OF_INDEXES ? 0 : static_cast<ThreadSlot>(index) + 1;
	}

	void DestroyThreadSlot(ThreadSlot slot) {
		if (slot != 0) {
			::FlsFree(static_cast<DWORD>(slot - 1));
		}
	}

	void* GetThreadSlot(ThreadSlot slot) {
		return slot != 0 ? ::FlsGetValue(static_cast<DWORD>(slot - 1)) : nullptr;
	}

	void SetThreadSlot(ThreadSlot slot, void* value) {
		if (slot != 0) {
			::FlsSetValue(static_cast<DWORD>(slot - 1), value);
		}
	}

} // namespace Shalltear::CSharpImpl
