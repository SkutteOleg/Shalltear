#include "TLSBackend.h"

#include "Platform/Apple/ApplePKCS12.h"

#import <CoreFoundation/CoreFoundation.h>
#import <Security/Security.h>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#include <algorithm>
#include <cstring>
#include <format>
#include <mutex>
#include <utility>
#include <vector>

namespace Shalltear::Net::TLSBackend {

	namespace {

		struct CryptoRuntime {
			std::mutex rngMutex;
			mbedtls_entropy_context entropy{};
			mbedtls_ctr_drbg_context drbg{};
			bool ready = false;

			CryptoRuntime() {
				if (psa_crypto_init() != PSA_SUCCESS) {
					return;
				}
				mbedtls_entropy_init(&entropy);
				mbedtls_ctr_drbg_init(&drbg);
				constexpr const unsigned char PERS[] = "shalltear-apple-tls";
				if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, PERS, sizeof(PERS) - 1) != 0) {
					mbedtls_ctr_drbg_free(&drbg);
					mbedtls_entropy_free(&entropy);
					return;
				}
				ready = true;
			}

			~CryptoRuntime() {
				if (ready) {
					mbedtls_ctr_drbg_free(&drbg);
					mbedtls_entropy_free(&entropy);
				}
			}

			static int Random(void* ctx, unsigned char* output, size_t len) {
				auto* self = static_cast<CryptoRuntime*>(ctx);
				std::lock_guard lock(self->rngMutex);
				return mbedtls_ctr_drbg_random(&self->drbg, output, len);
			}
		};

		CryptoRuntime& Runtime() {
			static CryptoRuntime runtime;
			return runtime;
		}

		str FormatMbedError(std::string_view context, int code) {
			char message[256] = {};
			mbedtls_strerror(code, message, sizeof(message));
			return std::format("{}: {} (-0x{:04X})", context, message[0] ? message : "TLS error", static_cast<u32>(-code));
		}

		using NativeIdentity = ParsedPKCS12;

		void ReleaseIdentity(void* native) {
			delete static_cast<NativeIdentity*>(native);
		}

		bool ComputeSHA256(const u8* data, size_t size, CertificateHash& out) {
			return mbedtls_sha256(data, size, out.data(), 0) == 0;
		}

		int BIOSend(void* ctx, const unsigned char* buf, size_t len);
		int BIORecv(void* ctx, unsigned char* buf, size_t len);

	} // anonymous namespace

	struct Session {
		mbedtls_ssl_context ssl{};
		mbedtls_ssl_config config{};
		mbedtls_x509_crt ownCert{};
		mbedtls_pk_context ownKey{};
		bool hasOwnCert = false;
		bool handshakeComplete = false;
		bool closed = false;

		// non-owning pointers valid during Advance/Encrypt/Shutdown calls
		Vector<u8>* rawIn = nullptr;
		size_t rawInOffset = 0;
		Vector<u8>* rawOut = nullptr;

		Session() {
			mbedtls_ssl_init(&ssl);
			mbedtls_ssl_config_init(&config);
			mbedtls_x509_crt_init(&ownCert);
			mbedtls_pk_init(&ownKey);
		}

		~Session() {
			mbedtls_ssl_free(&ssl);
			mbedtls_ssl_config_free(&config);
			mbedtls_x509_crt_free(&ownCert);
			mbedtls_pk_free(&ownKey);
		}
	};

	namespace {

		int BIOSend(void* ctx, const unsigned char* buf, size_t len) {
			auto* session = static_cast<Session*>(ctx);
			if (!session->rawOut) {
				return MBEDTLS_ERR_SSL_WANT_WRITE;
			}
			session->rawOut->insert(session->rawOut->end(), buf, buf + len);
			return static_cast<int>(len);
		}

		int BIORecv(void* ctx, unsigned char* buf, size_t len) {
			auto* session = static_cast<Session*>(ctx);
			if (!session->rawIn || session->rawInOffset >= session->rawIn->size()) {
				return MBEDTLS_ERR_SSL_WANT_READ;
			}
			const size_t avail = session->rawIn->size() - session->rawInOffset;
			const size_t take = std::min(avail, len);
			std::memcpy(buf, session->rawIn->data() + session->rawInOffset, take);
			session->rawInOffset += take;
			return static_cast<int>(take);
		}

		void CommitConsumed(Session* session) {
			if (session->rawIn && session->rawInOffset > 0) {
				session->rawIn->erase(
					session->rawIn->begin(),
					session->rawIn->begin() + static_cast<std::ptrdiff_t>(session->rawInOffset));
				session->rawInOffset = 0;
			}
			session->rawIn = nullptr;
			session->rawOut = nullptr;
		}

	} // anonymous namespace

	bool IsAvailable() {
		return Runtime().ready;
	}

	Session* CreateClient(const str& serverName, str& error) {
		CryptoRuntime& rt = Runtime();
		if (!rt.ready) {
			error = "TLS crypto runtime failed to initialize";
			return nullptr;
		}

		auto* session = new Session();
		int rc = mbedtls_ssl_config_defaults(&session->config, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
		if (rc != 0) {
			error = FormatMbedError("ssl_config_defaults", rc);
			delete session;
			return nullptr;
		}
		// peer validation runs in ValidatePeer (SecTrustEvaluateWithError) or by pin in TLS.cpp
		mbedtls_ssl_conf_authmode(&session->config, MBEDTLS_SSL_VERIFY_OPTIONAL);
		mbedtls_ssl_conf_min_tls_version(&session->config, MBEDTLS_SSL_VERSION_TLS1_2);
		mbedtls_ssl_conf_max_tls_version(&session->config, MBEDTLS_SSL_VERSION_TLS1_3);
		mbedtls_ssl_conf_rng(&session->config, &CryptoRuntime::Random, &rt);

		rc = mbedtls_ssl_setup(&session->ssl, &session->config);
		if (rc != 0) {
			error = FormatMbedError("ssl_setup", rc);
			delete session;
			return nullptr;
		}
		if (!serverName.empty()) {
			rc = mbedtls_ssl_set_hostname(&session->ssl, serverName.c_str());
			if (rc != 0) {
				error = FormatMbedError("ssl_set_hostname", rc);
				delete session;
				return nullptr;
			}
		}
		mbedtls_ssl_set_bio(&session->ssl, session, &BIOSend, &BIORecv, nullptr);
		return session;
	}

	Session* CreateServer(const TLSIdentityData& identity, str& error) {
		CryptoRuntime& rt = Runtime();
		if (!rt.ready) {
			error = "TLS crypto runtime failed to initialize";
			return nullptr;
		}
		const auto* native = static_cast<const NativeIdentity*>(identity.native);
		if (!native || native->certsDer.empty() || native->keyDer.empty()) {
			error = "TLS server identity is empty";
			return nullptr;
		}

		auto* session = new Session();
		for (const std::vector<u8>& certDer : native->certsDer) {
			const int rc = mbedtls_x509_crt_parse_der(&session->ownCert, certDer.data(), certDer.size());
			if (rc != 0) {
				error = FormatMbedError("x509_crt_parse_der", rc);
				delete session;
				return nullptr;
			}
		}
		int rc = mbedtls_pk_parse_key(
			&session->ownKey,
			native->keyDer.data(),
			native->keyDer.size(),
			native->keyPassword.empty() ? nullptr : reinterpret_cast<const unsigned char*>(native->keyPassword.data()),
			native->keyPassword.size(),
			&CryptoRuntime::Random,
			&rt);
		if (rc != 0) {
			error = FormatMbedError("pk_parse_key", rc);
			delete session;
			return nullptr;
		}
		session->hasOwnCert = true;

		rc = mbedtls_ssl_config_defaults(&session->config, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
		if (rc != 0) {
			error = FormatMbedError("ssl_config_defaults", rc);
			delete session;
			return nullptr;
		}
		mbedtls_ssl_conf_min_tls_version(&session->config, MBEDTLS_SSL_VERSION_TLS1_2);
		mbedtls_ssl_conf_max_tls_version(&session->config, MBEDTLS_SSL_VERSION_TLS1_3);
		mbedtls_ssl_conf_rng(&session->config, &CryptoRuntime::Random, &rt);
		rc = mbedtls_ssl_conf_own_cert(&session->config, &session->ownCert, &session->ownKey);
		if (rc != 0) {
			error = FormatMbedError("ssl_conf_own_cert", rc);
			delete session;
			return nullptr;
		}

		rc = mbedtls_ssl_setup(&session->ssl, &session->config);
		if (rc != 0) {
			error = FormatMbedError("ssl_setup", rc);
			delete session;
			return nullptr;
		}
		mbedtls_ssl_set_bio(&session->ssl, session, &BIOSend, &BIORecv, nullptr);
		return session;
	}

	void Destroy(Session* session) {
		delete session;
	}

	Step Advance(Session* session, Vector<u8>& rawIn, Vector<u8>& rawOut, Vector<u8>& plainOut, str& error) {
		if (!session) {
			error = "null TLS session";
			return Step::Failed;
		}
		if (session->closed) {
			return Step::Closed;
		}

		session->rawIn = &rawIn;
		session->rawInOffset = 0;
		session->rawOut = &rawOut;

		if (!session->handshakeComplete) {
			const int rc = mbedtls_ssl_handshake(&session->ssl);
			if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE ||
				rc == MBEDTLS_ERR_SSL_CRYPTO_IN_PROGRESS) {
				CommitConsumed(session);
				return Step::Pending;
			}
			if (rc != 0) {
				error = FormatMbedError("TLS handshake failed", rc);
				CommitConsumed(session);
				return Step::Failed;
			}
			session->handshakeComplete = true;
		}

		u8 buffer[16384];
		for (;;) {
			const int got = mbedtls_ssl_read(&session->ssl, buffer, sizeof(buffer));
			if (got > 0) {
				plainOut.insert(plainOut.end(), buffer, buffer + got);
				continue;
			}
			if (got == MBEDTLS_ERR_SSL_WANT_READ || got == MBEDTLS_ERR_SSL_WANT_WRITE ||
				got == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) {
				CommitConsumed(session);
				return Step::Open;
			}
			if (got == 0 || got == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
				session->closed = true;
				CommitConsumed(session);
				return Step::Closed;
			}
			error = FormatMbedError("TLS read failed", got);
			CommitConsumed(session);
			return Step::Failed;
		}
	}

	bool Encrypt(Session* session, std::span<const u8> plain, Vector<u8>& rawOut, str& error) {
		if (!session || !session->handshakeComplete) {
			error = "TLS session is not open";
			return false;
		}
		session->rawIn = nullptr;
		session->rawInOffset = 0;
		session->rawOut = &rawOut;

		size_t written = 0;
		while (written < plain.size()) {
			const int rc = mbedtls_ssl_write(&session->ssl, plain.data() + written, plain.size() - written);
			if (rc > 0) {
				written += static_cast<size_t>(rc);
				continue;
			}
			error = FormatMbedError("TLS write failed", rc);
			CommitConsumed(session);
			return false;
		}
		CommitConsumed(session);
		return true;
	}

	void Shutdown(Session* session, Vector<u8>& rawOut) {
		if (!session || session->closed) {
			return;
		}
		session->rawIn = nullptr;
		session->rawInOffset = 0;
		session->rawOut = &rawOut;
		mbedtls_ssl_close_notify(&session->ssl);
		session->closed = true;
		CommitConsumed(session);
	}

	bool PeerCertificateHash(Session* session, CertificateHash& out) {
		if (!session) {
			return false;
		}
		const mbedtls_x509_crt* peer = mbedtls_ssl_get_peer_cert(&session->ssl);
		if (!peer || !peer->raw.p || peer->raw.len == 0) {
			return false;
		}
		return ComputeSHA256(peer->raw.p, peer->raw.len, out);
	}

	bool ValidatePeer(Session* session, const str& serverName, str& error) {
		if (!session) {
			error = "null TLS session";
			return false;
		}
		const mbedtls_x509_crt* peer = mbedtls_ssl_get_peer_cert(&session->ssl);
		if (!peer) {
			error = "peer presented no certificate";
			return false;
		}

		CFMutableArrayRef certChain = CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks);
		if (!certChain) {
			error = "failed to allocate certificate array";
			return false;
		}

		for (const mbedtls_x509_crt* cur = peer; cur != nullptr; cur = cur->next) {
			CFDataRef der = CFDataCreate(kCFAllocatorDefault, cur->raw.p, static_cast<CFIndex>(cur->raw.len));
			if (!der) {
				continue;
			}
			SecCertificateRef cert = SecCertificateCreateWithData(kCFAllocatorDefault, der);
			CFRelease(der);
			if (cert) {
				CFArrayAppendValue(certChain, cert);
				CFRelease(cert);
			}
		}

		if (CFArrayGetCount(certChain) == 0) {
			CFRelease(certChain);
			error = "could not parse peer X.509 certificate";
			return false;
		}

		CFStringRef host = nullptr;
		if (!serverName.empty()) {
			host = CFStringCreateWithBytes(
				kCFAllocatorDefault,
				reinterpret_cast<const UInt8*>(serverName.data()),
				static_cast<CFIndex>(serverName.size()),
				kCFStringEncodingUTF8,
				false);
		}
		SecPolicyRef policy = SecPolicyCreateSSL(true, host);
		if (host) {
			CFRelease(host);
		}

		SecTrustRef trust = nullptr;
		const OSStatus status = SecTrustCreateWithCertificates(certChain, policy, &trust);
		CFRelease(policy);
		CFRelease(certChain);
		if (status != errSecSuccess || !trust) {
			error = std::format("SecTrustCreateWithCertificates failed ({})", static_cast<i32>(status));
			return false;
		}

		CFErrorRef trustError = nullptr;
		const bool trusted = SecTrustEvaluateWithError(trust, &trustError);
		CFRelease(trust);
		if (!trusted) {
			if (trustError) {
				CFStringRef desc = CFErrorCopyDescription(trustError);
				if (desc) {
					char buf[256] = {};
					if (CFStringGetCString(desc, buf, sizeof(buf), kCFStringEncodingUTF8)) {
						error = buf;
					}
					CFRelease(desc);
				}
				CFRelease(trustError);
			}
			if (error.empty()) {
				error = "peer certificate failed Apple trust evaluation";
			}
			return false;
		}
		return true;
	}

	bool LoadPKCS12(std::span<const u8> pfx, std::string_view password, TLSIdentityData& out, str& error) {
		CryptoRuntime& rt = Runtime();
		if (!rt.ready) {
			error = "TLS crypto runtime failed to initialize";
			return false;
		}

		auto* native = new NativeIdentity();
		if (!ParsePKCS12Buffer(pfx, password, *native, error)) {
			delete native;
			return false;
		}

		// verify private key and certificates parse cleanly, and place matching leaf certificate first
		mbedtls_pk_context key{};
		mbedtls_pk_init(&key);
		int rc = mbedtls_pk_parse_key(
			&key,
			native->keyDer.data(),
			native->keyDer.size(),
			native->keyPassword.empty() ? nullptr : reinterpret_cast<const unsigned char*>(native->keyPassword.data()),
			native->keyPassword.size(),
			&CryptoRuntime::Random,
			&rt);

		size_t leafIndex = native->certsDer.size();
		CertificateHash hash{};
		bool hashed = false;
		if (rc == 0) {
			for (size_t i = 0; i < native->certsDer.size(); ++i) {
				mbedtls_x509_crt candidate{};
				mbedtls_x509_crt_init(&candidate);
				const int certRc = mbedtls_x509_crt_parse_der(&candidate, native->certsDer[i].data(), native->certsDer[i].size());
				if (certRc != 0) {
					rc = certRc;
					mbedtls_x509_crt_free(&candidate);
					break;
				}
				if (leafIndex == native->certsDer.size() &&
					mbedtls_pk_check_pair(&candidate.pk, &key, &CryptoRuntime::Random, &rt) == 0) {
					leafIndex = i;
					hashed = ComputeSHA256(candidate.raw.p, candidate.raw.len, hash);
				}
				mbedtls_x509_crt_free(&candidate);
			}
			if (rc == 0 && leafIndex == native->certsDer.size()) {
				rc = MBEDTLS_ERR_X509_CERT_VERIFY_FAILED;
			}
		}
		mbedtls_pk_free(&key);

		if (rc != 0 || !hashed) {
			error = FormatMbedError("invalid PKCS#12 certificate or private key", rc);
			delete native;
			return false;
		}
		if (leafIndex != 0) {
			std::swap(native->certsDer[0], native->certsDer[leafIndex]);
		}

		out.hash = hash;
		out.native = native;
		out.release = &ReleaseIdentity;
		return true;
	}

} // namespace Shalltear::Net::TLSBackend
