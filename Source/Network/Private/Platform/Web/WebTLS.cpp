#include "TLSBackend.h"

namespace Shalltear::Net::TLSBackend {

	namespace {

		constexpr std::string_view NoTLS = "TLS isn't available on this platform";

	} // anonymous namespace

	bool IsAvailable() {
		return false;
	}

	Session* CreateClient(const str&, str& error) {
		error = NoTLS;
		return nullptr;
	}

	Session* CreateServer(const TLSIdentityData&, str& error) {
		error = NoTLS;
		return nullptr;
	}

	void Destroy(Session*) {
	}

	Step Advance(Session*, Vector<u8>&, Vector<u8>&, Vector<u8>&, str& error) {
		error = NoTLS;
		return Step::Failed;
	}

	bool Encrypt(Session*, std::span<const u8>, Vector<u8>&, str& error) {
		error = NoTLS;
		return false;
	}

	void Shutdown(Session*, Vector<u8>&) {
	}

	bool PeerCertificateHash(Session*, CertificateHash&) {
		return false;
	}

	bool ValidatePeer(Session*, const str&, str& error) {
		error = NoTLS;
		return false;
	}

	bool LoadPKCS12(std::span<const u8>, std::string_view, TLSIdentityData&, str& error) {
		error = NoTLS;
		return false;
	}

} // namespace Shalltear::Net::TLSBackend
