#include "HostLibrary.h"

#include <dlfcn.h>
#include <pthread.h>

namespace Shalltear::CSharpImpl {

	void* OpenHostLibrary(const str& utf8Path, str& outError) {
		void* image = ::dlopen(utf8Path.c_str(), RTLD_NOW | RTLD_LOCAL);
		if (!image) {
			const char* reason = ::dlerror();
			outError = reason ? reason : "dlopen failed";
		}
		return image;
	}

	void* FindHostSymbol(void* library, const char* name) {
		return ::dlsym(library, name);
	}

	ThreadSlot CreateThreadSlot(ThreadSlotDestructor destructor) {
		pthread_key_t key{};
		if (::pthread_key_create(&key, destructor) != 0) {
			return 0;
		}
		return static_cast<ThreadSlot>(key) + 1;
	}

	void DestroyThreadSlot(ThreadSlot slot) {
		if (slot != 0) {
			::pthread_key_delete(static_cast<pthread_key_t>(slot - 1));
		}
	}

	void* GetThreadSlot(ThreadSlot slot) {
		return slot != 0 ? ::pthread_getspecific(static_cast<pthread_key_t>(slot - 1)) : nullptr;
	}

	void SetThreadSlot(ThreadSlot slot, void* value) {
		if (slot != 0) {
			::pthread_setspecific(static_cast<pthread_key_t>(slot - 1), value);
		}
	}

} // namespace Shalltear::CSharpImpl
