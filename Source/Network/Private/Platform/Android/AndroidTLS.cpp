#include "TLSBackend.h"

#include "Platform/Android/AndroidNetworkJava.h"

#include "Shalltear/Core/Memory.h"

namespace Shalltear::Net::TLSBackend {

	namespace {

		constexpr const char* NO_BACKEND = "no TLS backend on this system";

		// must match NetworkBridge.java
		constexpr jint STEP_PENDING = 0;
		constexpr jint STEP_OPEN = 1;
		constexpr jint STEP_CLOSED = 2;

		struct Identity {
			Vector<u8> pkcs12{GetMemoryResource(MemTag::Platform)};
			str password;
		};

		void ReleaseIdentity(void* native) {
			Delete(static_cast<Identity*>(native));
		}

	} // anonymous namespace

	struct Session {
		jobject java = nullptr;
	};

	namespace {

		Session* Wrap(JNIEnv* env, jobject local, str& error) {
			if (!local) {
				error = AndroidJava::TakeException(env);
				if (error.empty()) {
					error = "TLS session couldn't start";
				}
				return nullptr;
			}
			Session* session = New<Session>(MemTag::Platform);
			session->java = env->NewGlobalRef(local);
			env->DeleteLocalRef(local);
			return session;
		}

		void TakeOutput(JNIEnv* env, const AndroidJava::Methods& java, Session* session, Vector<u8>& rawOut, Vector<u8>* plainOut) {
			auto* raw = static_cast<jbyteArray>(env->CallObjectMethod(session->java, java.takeRaw));
			AndroidJava::AppendBytes(env, raw, rawOut);
			env->DeleteLocalRef(raw);
			if (plainOut) {
				auto* plain = static_cast<jbyteArray>(env->CallObjectMethod(session->java, java.takePlain));
				AndroidJava::AppendBytes(env, plain, *plainOut);
				env->DeleteLocalRef(plain);
			}
		}

		str SessionError(JNIEnv* env, const AndroidJava::Methods& java, Session* session) {
			auto* text = static_cast<jstring>(env->CallObjectMethod(session->java, java.error));
			str error = AndroidJava::FromJava(env, text);
			env->DeleteLocalRef(text);
			return error.empty() ? str("TLS failed") : error;
		}

	} // anonymous namespace

	bool IsAvailable() {
		AndroidJava::ScopedEnv env;
		return AndroidJava::GetMethods(env.Get()) != nullptr;
	}

	Session* CreateClient(const str& serverName, str& error) {
		AndroidJava::ScopedEnv scoped;
		JNIEnv* env = scoped.Get();
		const AndroidJava::Methods* java = AndroidJava::GetMethods(env);
		if (!java) {
			error = NO_BACKEND;
			return nullptr;
		}
		jstring name = AndroidJava::ToJava(env, serverName);
		jobject local = env->CallStaticObjectMethod(java->bridge, java->client, name);
		env->DeleteLocalRef(name);
		return Wrap(env, local, error);
	}

	Session* CreateServer(const TLSIdentityData& identity, str& error) {
		AndroidJava::ScopedEnv scoped;
		JNIEnv* env = scoped.Get();
		const AndroidJava::Methods* java = AndroidJava::GetMethods(env);
		const auto* native = static_cast<const Identity*>(identity.native);
		if (!java || !native) {
			error = java ? "TLS identity has no key" : NO_BACKEND;
			return nullptr;
		}
		jbyteArray pkcs12 = AndroidJava::ToJava(env, std::span<const u8>(native->pkcs12.data(), native->pkcs12.size()));
		jstring password = AndroidJava::ToJava(env, native->password);
		jobject local = env->CallStaticObjectMethod(java->bridge, java->server, pkcs12, password);
		env->DeleteLocalRef(pkcs12);
		env->DeleteLocalRef(password);
		return Wrap(env, local, error);
	}

	void Destroy(Session* session) {
		if (!session) {
			return;
		}
		AndroidJava::ScopedEnv scoped;
		if (JNIEnv* env = scoped.Get()) {
			env->DeleteGlobalRef(session->java);
		}
		Delete(session);
	}

	Step Advance(Session* session, Vector<u8>& rawIn, Vector<u8>& rawOut, Vector<u8>& plainOut, str& error) {
		AndroidJava::ScopedEnv scoped;
		JNIEnv* env = scoped.Get();
		const AndroidJava::Methods* java = AndroidJava::GetMethods(env);
		if (!java || !session) {
			error = NO_BACKEND;
			return Step::Failed;
		}
		jbyteArray raw = AndroidJava::ToJava(env, std::span<const u8>(rawIn.data(), rawIn.size()));
		const jint step = env->CallIntMethod(session->java, java->advance, raw);
		env->DeleteLocalRef(raw);
		rawIn.clear();
		const str thrown = AndroidJava::TakeException(env);
		TakeOutput(env, *java, session, rawOut, &plainOut);
		if (!thrown.empty()) {
			error = thrown;
			return Step::Failed;
		}
		switch (step) {
		case STEP_PENDING:
			return Step::Pending;
		case STEP_OPEN:
			return Step::Open;
		case STEP_CLOSED:
			return Step::Closed;
		default:
			error = SessionError(env, *java, session);
			return Step::Failed;
		}
	}

	bool Encrypt(Session* session, std::span<const u8> plain, Vector<u8>& rawOut, str& error) {
		AndroidJava::ScopedEnv scoped;
		JNIEnv* env = scoped.Get();
		const AndroidJava::Methods* java = AndroidJava::GetMethods(env);
		if (!java || !session) {
			error = NO_BACKEND;
			return false;
		}
		jbyteArray bytes = AndroidJava::ToJava(env, plain);
		const bool encrypted = env->CallBooleanMethod(session->java, java->encrypt, bytes) == JNI_TRUE;
		env->DeleteLocalRef(bytes);
		const str thrown = AndroidJava::TakeException(env);
		TakeOutput(env, *java, session, rawOut, nullptr);
		if (!encrypted || !thrown.empty()) {
			error = thrown.empty() ? SessionError(env, *java, session) : thrown;
			return false;
		}
		return true;
	}

	void Shutdown(Session* session, Vector<u8>& rawOut) {
		AndroidJava::ScopedEnv scoped;
		JNIEnv* env = scoped.Get();
		const AndroidJava::Methods* java = AndroidJava::GetMethods(env);
		if (!java || !session) {
			return;
		}
		env->CallVoidMethod(session->java, java->shutdown);
		env->ExceptionClear();
		TakeOutput(env, *java, session, rawOut, nullptr);
	}

	bool PeerCertificateHash(Session* session, CertificateHash& out) {
		AndroidJava::ScopedEnv scoped;
		JNIEnv* env = scoped.Get();
		const AndroidJava::Methods* java = AndroidJava::GetMethods(env);
		if (!java || !session) {
			return false;
		}
		auto* hash = static_cast<jbyteArray>(env->CallObjectMethod(session->java, java->peerHash));
		env->ExceptionClear();
		const bool found = hash && env->GetArrayLength(hash) == static_cast<jsize>(out.size());
		if (found) {
			env->GetByteArrayRegion(hash, 0, static_cast<jsize>(out.size()), reinterpret_cast<jbyte*>(out.data()));
		}
		env->DeleteLocalRef(hash);
		return found;
	}

	bool ValidatePeer(Session* session, const str& serverName, str& error) {
		AndroidJava::ScopedEnv scoped;
		JNIEnv* env = scoped.Get();
		const AndroidJava::Methods* java = AndroidJava::GetMethods(env);
		if (!java || !session) {
			error = NO_BACKEND;
			return false;
		}
		jstring host = AndroidJava::ToJava(env, serverName);
		auto* refused = static_cast<jstring>(env->CallObjectMethod(session->java, java->validate, host));
		env->DeleteLocalRef(host);
		const str thrown = AndroidJava::TakeException(env);
		if (!thrown.empty() || refused) {
			error = thrown.empty() ? AndroidJava::FromJava(env, refused) : thrown;
			env->DeleteLocalRef(refused);
			return false;
		}
		return true;
	}

	bool LoadPKCS12(std::span<const u8> pfx, std::string_view password, TLSIdentityData& out, str& error) {
		AndroidJava::ScopedEnv scoped;
		JNIEnv* env = scoped.Get();
		const AndroidJava::Methods* java = AndroidJava::GetMethods(env);
		if (!java) {
			error = NO_BACKEND;
			return false;
		}
		jbyteArray bytes = AndroidJava::ToJava(env, pfx);
		jstring secret = AndroidJava::ToJava(env, password);
		auto* hash = static_cast<jbyteArray>(env->CallStaticObjectMethod(java->bridge, java->identityHash, bytes, secret));
		env->DeleteLocalRef(bytes);
		env->DeleteLocalRef(secret);
		const str thrown = AndroidJava::TakeException(env);
		if (!thrown.empty() || !hash || env->GetArrayLength(hash) != static_cast<jsize>(out.hash.size())) {
			error = thrown.empty() ? str("can't open PKCS #12 data") : "can't open PKCS #12 data: " + thrown;
			env->DeleteLocalRef(hash);
			return false;
		}
		env->GetByteArrayRegion(hash, 0, static_cast<jsize>(out.hash.size()), reinterpret_cast<jbyte*>(out.hash.data()));
		env->DeleteLocalRef(hash);
		auto* identity = New<Identity>(MemTag::Platform);
		identity->pkcs12.assign(pfx.begin(), pfx.end());
		identity->password = str(password);
		out.native = identity;
		out.release = &ReleaseIdentity;
		return true;
	}

} // namespace Shalltear::Net::TLSBackend
