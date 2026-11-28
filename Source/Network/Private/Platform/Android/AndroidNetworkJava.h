#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include <span>
#include <string_view>

#include <jni.h>

namespace Shalltear::Net::AndroidJava {

	// JNIEnv of this thread (attached for scope's lifetime if needed)
	class ScopedEnv {
	public:
		ScopedEnv();
		~ScopedEnv();
		ScopedEnv(const ScopedEnv&) = delete;
		ScopedEnv& operator=(const ScopedEnv&) = delete;

		JNIEnv* Get() const { return _env; }
		explicit operator bool() const { return _env != nullptr; }
	private:
		JNIEnv* _env = nullptr;
		bool _attached = false;
	};

	struct Methods {
		jclass bridge = nullptr;
		jclass transfer = nullptr;
		jclass session = nullptr;
		jclass string = nullptr;
		jmethodID newTransfer = nullptr;
		jmethodID open = nullptr;
		jmethodID status = nullptr;
		jmethodID headers = nullptr;
		jmethodID finalAddress = nullptr;
		jmethodID contentLength = nullptr;
		jmethodID read = nullptr;
		jmethodID abort = nullptr;
		jmethodID close = nullptr;
		jmethodID client = nullptr;
		jmethodID server = nullptr;
		jmethodID identityHash = nullptr;
		jmethodID advance = nullptr;
		jmethodID encrypt = nullptr;
		jmethodID shutdown = nullptr;
		jmethodID takeRaw = nullptr;
		jmethodID takePlain = nullptr;
		jmethodID error = nullptr;
		jmethodID peerHash = nullptr;
		jmethodID validate = nullptr;
	};

	// null without a VM or without the package's classes in the app
	const Methods* GetMethods(JNIEnv* env);

	jstring ToJava(JNIEnv* env, std::string_view utf8);
	str FromJava(JNIEnv* env, jstring text);
	jbyteArray ToJava(JNIEnv* env, std::span<const u8> bytes);
	void AppendBytes(JNIEnv* env, jbyteArray bytes, Vector<u8>& out);

	// pending exception's text (cleared), empty without one
	str TakeException(JNIEnv* env, bool* timedOut = nullptr);

} // namespace Shalltear::Net::AndroidJava
