#include "Platform/Android/AndroidNetworkJava.h"

#include "Shalltear/Core/Application.h"

#include <mutex>

namespace Shalltear::Net::AndroidJava {

	namespace {

		constexpr const char* BRIDGE_CLASS = "dev.shalltear.network.NetworkBridge";
		constexpr const char* TRANSFER_CLASS = "dev.shalltear.network.NetworkBridge$Transfer";
		constexpr const char* SESSION_CLASS = "dev.shalltear.network.NetworkBridge$Session";

		JavaVM* GetVM() {
			return static_cast<JavaVM*>(Application::GetNativeHandle().javaVM);
		}

		jclass LoadClass(JNIEnv* env, jobject loader, jmethodID loadClass, const char* name) {
			jstring text = env->NewStringUTF(name);
			auto* local = static_cast<jclass>(env->CallObjectMethod(loader, loadClass, text));
			env->DeleteLocalRef(text);
			if (env->ExceptionCheck() || !local) {
				env->ExceptionClear();
				return nullptr;
			}
			auto* global = static_cast<jclass>(env->NewGlobalRef(local));
			env->DeleteLocalRef(local);
			return global;
		}

		bool Resolve(JNIEnv* env, Methods& out) {
			auto* loader = static_cast<jobject>(Application::GetNativeHandle().classLoader);
			if (!loader) {
				return false;
			}
			jclass loaderClass = env->GetObjectClass(loader);
			const jmethodID loadClass = env->GetMethodID(loaderClass, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
			env->DeleteLocalRef(loaderClass);
			if (!loadClass) {
				env->ExceptionClear();
				return false;
			}
			out.bridge = LoadClass(env, loader, loadClass, BRIDGE_CLASS);
			out.transfer = LoadClass(env, loader, loadClass, TRANSFER_CLASS);
			out.session = LoadClass(env, loader, loadClass, SESSION_CLASS);
			jclass string = env->FindClass("java/lang/String");
			out.string = string ? static_cast<jclass>(env->NewGlobalRef(string)) : nullptr;
			env->DeleteLocalRef(string);
			if (!out.bridge || !out.transfer || !out.session || !out.string) {
				return false;
			}
			auto staticMethod = [&](const char* name, const char* signature) {
				return env->GetStaticMethodID(out.bridge, name, signature);
			};
			auto method = [&](const char* name, const char* signature) {
				return env->GetMethodID(out.session, name, signature);
			};
			const str transfer = "Ldev/shalltear/network/NetworkBridge$Transfer;";
			const str session = "Ldev/shalltear/network/NetworkBridge$Session;";
			out.newTransfer = staticMethod("transfer", ("()" + transfer).c_str());
			out.open = staticMethod("open", ("(" + transfer + "Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;[BII)V").c_str());
			out.status = staticMethod("status", ("(" + transfer + ")I").c_str());
			out.headers = staticMethod("headers", ("(" + transfer + ")[Ljava/lang/String;").c_str());
			out.finalAddress = staticMethod("finalAddress", ("(" + transfer + ")Ljava/lang/String;").c_str());
			out.contentLength = staticMethod("contentLength", ("(" + transfer + ")J").c_str());
			out.read = staticMethod("read", ("(" + transfer + "[B)I").c_str());
			out.abort = staticMethod("abort", ("(" + transfer + ")V").c_str());
			out.close = staticMethod("close", ("(" + transfer + ")V").c_str());
			out.client = staticMethod("client", ("(Ljava/lang/String;)" + session).c_str());
			out.server = staticMethod("server", ("([BLjava/lang/String;)" + session).c_str());
			out.identityHash = staticMethod("identityHash", "([BLjava/lang/String;)[B");
			out.advance = method("advance", "([B)I");
			out.encrypt = method("encrypt", "([B)Z");
			out.shutdown = method("shutdown", "()V");
			out.takeRaw = method("takeRaw", "()[B");
			out.takePlain = method("takePlain", "()[B");
			out.error = method("error", "()Ljava/lang/String;");
			out.peerHash = method("peerHash", "()[B");
			out.validate = method("validate", "(Ljava/lang/String;)Ljava/lang/String;");
			if (env->ExceptionCheck()) {
				env->ExceptionClear();
				return false;
			}
			return out.newTransfer && out.open && out.status && out.headers && out.finalAddress && out.contentLength && out.read &&
				   out.abort && out.close && out.client && out.server && out.identityHash && out.advance && out.encrypt && out.shutdown &&
				   out.takeRaw && out.takePlain && out.error && out.peerHash && out.validate;
		}

	} // anonymous namespace

	ScopedEnv::ScopedEnv() {
		JavaVM* vm = GetVM();
		if (!vm) {
			return;
		}
		if (vm->GetEnv(reinterpret_cast<void**>(&_env), JNI_VERSION_1_6) == JNI_OK) {
			return;
		}
		JavaVMAttachArgs arguments{JNI_VERSION_1_6, "ShalltearNetwork", nullptr};
		_env = nullptr;
		_attached = vm->AttachCurrentThread(&_env, &arguments) == JNI_OK;
		if (!_attached) {
			_env = nullptr;
		}
	}

	ScopedEnv::~ScopedEnv() {
		if (_attached) {
			GetVM()->DetachCurrentThread();
		}
	}

	const Methods* GetMethods(JNIEnv* env) {
		static Methods methods;
		static bool attempted = false;
		static bool resolved = false;
		static std::mutex lock;
		if (!env) {
			return nullptr;
		}
		const std::scoped_lock guard(lock);
		if (!attempted) {
			attempted = true;
			resolved = Resolve(env, methods);
		}
		return resolved ? &methods : nullptr;
	}

	jstring ToJava(JNIEnv* env, std::string_view utf8) {
		std::u16string units;
		units.reserve(utf8.size());
		for (size_t at = 0; at < utf8.size();) {
			const u8 lead = static_cast<u8>(utf8[at]);
			size_t length = 1;
			char32_t codepoint = lead;
			if (lead >= 0xF0) {
				length = 4;
				codepoint = lead & 0x07;
			} else if (lead >= 0xE0) {
				length = 3;
				codepoint = lead & 0x0F;
			} else if (lead >= 0xC0) {
				length = 2;
				codepoint = lead & 0x1F;
			}
			if (at + length > utf8.size()) {
				units.push_back(static_cast<char16_t>(0xFFFD));
				break;
			}
			for (size_t next = 1; next < length; ++next) {
				codepoint = (codepoint << 6) | (static_cast<u8>(utf8[at + next]) & 0x3F);
			}
			at += length;
			if (codepoint >= 0x10000) {
				codepoint -= 0x10000;
				units.push_back(static_cast<char16_t>(0xD800 + (codepoint >> 10)));
				units.push_back(static_cast<char16_t>(0xDC00 + (codepoint & 0x3FF)));
			} else {
				units.push_back(static_cast<char16_t>(codepoint));
			}
		}
		return env->NewString(reinterpret_cast<const jchar*>(units.data()), static_cast<jsize>(units.size()));
	}

	str FromJava(JNIEnv* env, jstring text) {
		if (!text) {
			return {};
		}
		const jsize length = env->GetStringLength(text);
		const jchar* units = env->GetStringChars(text, nullptr);
		str utf8;
		utf8.reserve(static_cast<size_t>(length));
		for (jsize at = 0; at < length; ++at) {
			char32_t codepoint = units[at];
			if (codepoint >= 0xD800 && codepoint < 0xDC00 && at + 1 < length && units[at + 1] >= 0xDC00 && units[at + 1] < 0xE000) {
				codepoint = 0x10000 + ((codepoint - 0xD800) << 10) + (units[at + 1] - 0xDC00);
				++at;
			}
			if (codepoint < 0x80) {
				utf8 += static_cast<char>(codepoint);
			} else if (codepoint < 0x800) {
				utf8 += static_cast<char>(0xC0 | (codepoint >> 6));
				utf8 += static_cast<char>(0x80 | (codepoint & 0x3F));
			} else if (codepoint < 0x10000) {
				utf8 += static_cast<char>(0xE0 | (codepoint >> 12));
				utf8 += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
				utf8 += static_cast<char>(0x80 | (codepoint & 0x3F));
			} else {
				utf8 += static_cast<char>(0xF0 | (codepoint >> 18));
				utf8 += static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F));
				utf8 += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
				utf8 += static_cast<char>(0x80 | (codepoint & 0x3F));
			}
		}
		env->ReleaseStringChars(text, units);
		return utf8;
	}

	jbyteArray ToJava(JNIEnv* env, std::span<const u8> bytes) {
		jbyteArray array = env->NewByteArray(static_cast<jsize>(bytes.size()));
		if (array && !bytes.empty()) {
			env->SetByteArrayRegion(array, 0, static_cast<jsize>(bytes.size()), reinterpret_cast<const jbyte*>(bytes.data()));
		}
		return array;
	}

	void AppendBytes(JNIEnv* env, jbyteArray bytes, Vector<u8>& out) {
		if (!bytes) {
			return;
		}
		const jsize length = env->GetArrayLength(bytes);
		const size_t start = out.size();
		out.resize(start + static_cast<size_t>(length));
		env->GetByteArrayRegion(bytes, 0, length, reinterpret_cast<jbyte*>(out.data() + start));
	}

	str TakeException(JNIEnv* env, bool* timedOut) {
		jthrowable thrown = env->ExceptionOccurred();
		if (!thrown) {
			return {};
		}
		env->ExceptionClear();
		jclass thrownClass = env->GetObjectClass(thrown);
		const jmethodID toString = env->GetMethodID(thrownClass, "toString", "()Ljava/lang/String;");
		str text = "Java exception";
		if (toString) {
			auto* described = static_cast<jstring>(env->CallObjectMethod(thrown, toString));
			if (env->ExceptionCheck()) {
				env->ExceptionClear();
			} else {
				text = FromJava(env, described);
			}
			env->DeleteLocalRef(described);
		}
		if (timedOut) {
			jclass timeout = env->FindClass("java/net/SocketTimeoutException");
			*timedOut = timeout && env->IsInstanceOf(thrown, timeout);
			env->DeleteLocalRef(timeout);
		}
		env->DeleteLocalRef(thrownClass);
		env->DeleteLocalRef(thrown);
		return text;
	}

} // namespace Shalltear::Net::AndroidJava
