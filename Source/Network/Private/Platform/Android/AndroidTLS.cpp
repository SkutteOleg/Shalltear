#include "TLSBackend.h"

namespace Shalltear::Net::TLSBackend {

	namespace {
		constexpr const char* NO_BACKEND = "no TLS backend on this system";
	}

	bool IsAvailable() {
		return false;
	}

	Session* CreateClient(const str&, str& error) {
		error = NO_BACKEND;
		return nullptr;
	}

	Session* CreateServer(const TLSIdentityData&, str& error) {
		error = NO_BACKEND;
		return nullptr;
	}

	void Destroy(Session*) {
	}

	Step Advance(Session*, Vector<u8>&, Vector<u8>&, Vector<u8>&, str& error) {
		error = NO_BACKEND;
		return Step::Failed;
	}

	bool Encrypt(Session*, std::span<const u8>, Vector<u8>&, str& error) {
		error = NO_BACKEND;
		return false;
	}

	void Shutdown(Session*, Vector<u8>&) {
	}

	bool PeerCertificateHash(Session*, CertificateHash&) {
		return false;
	}

	bool ValidatePeer(Session*, const str&, str& error) {
		error = NO_BACKEND;
		return false;
	}

	bool LoadPKCS12(std::span<const u8>, std::string_view, TLSIdentityData&, str& error) {
		error = NO_BACKEND;
		return false;
	}

} // namespace Shalltear::Net::TLSBackend
