#include "Platform/Apple/ApplePKCS12.h"

#include <mbedtls/asn1.h>
#include <mbedtls/oid.h>
#include <mbedtls/pkcs12.h>
#include <mbedtls/pkcs5.h>

#include <cstring>
#include <utility>

namespace Shalltear::Net::TLSBackend {

	namespace {

		// PKCS#7 / PKCS#12 DER OID bytes
		constexpr u8 OID_PKCS7_DATA[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x07, 0x01};
		constexpr u8 OID_PKCS7_ENCRYPTED_DATA[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x07, 0x06};
		constexpr u8 OID_BAG_KEY[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x0C, 0x0A, 0x01, 0x01};
		constexpr u8 OID_BAG_SHROUDED_KEY[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x0C, 0x0A, 0x01, 0x02};
		constexpr u8 OID_BAG_CERT[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x0C, 0x0A, 0x01, 0x03};
		constexpr u8 OID_CERT_X509[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x09, 0x16, 0x01};
		constexpr u8 OID_PBES2[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x05, 0x0D};

		template <size_t N>
		bool MatchesObjectId(const mbedtls_asn1_buf& oid, const u8 (&expected)[N]) {
			return oid.len == N && std::memcmp(oid.p, expected, N) == 0;
		}

		bool DecryptPasswordBlock(const mbedtls_asn1_buf& algId, const mbedtls_asn1_buf& params, std::string_view password,
								  const u8* cipher, size_t cipherLen, std::vector<u8>& outPlain) {
			outPlain.resize(cipherLen);
			size_t outLen = 0;
			int rc = -1;

			if (MatchesObjectId(algId, OID_PBES2)) {
				rc = mbedtls_pkcs5_pbes2_ext(
					&params,
					MBEDTLS_PKCS5_DECRYPT,
					reinterpret_cast<const unsigned char*>(password.data()),
					password.size(),
					cipher,
					cipherLen,
					outPlain.data(),
					outPlain.size(),
					&outLen);
			} else {
				mbedtls_md_type_t md = MBEDTLS_MD_NONE;
				mbedtls_cipher_type_t cipherType = MBEDTLS_CIPHER_NONE;
				if (mbedtls_oid_get_pkcs12_pbe_alg(&algId, &md, &cipherType) != 0) {
					return false;
				}
				mbedtls_asn1_buf mutableParams = params;
				rc = mbedtls_pkcs12_pbe_ext(
					&mutableParams,
					MBEDTLS_PKCS12_PBE_DECRYPT,
					cipherType,
					md,
					reinterpret_cast<const unsigned char*>(password.data()),
					password.size(),
					cipher,
					cipherLen,
					outPlain.data(),
					outPlain.size(),
					&outLen);
			}
			if (rc != 0) {
				outPlain.clear();
				return false;
			}
			outPlain.resize(outLen);
			return true;
		}

		// collect concatenated OCTET STRING fragments (handles BER constructed strings)
		bool ReadOctetContent(const u8*& p, const u8* end, std::vector<u8>& out) {
			if (p >= end) {
				return false;
			}
			if (*p == MBEDTLS_ASN1_OCTET_STRING) {
				size_t len = 0;
				if (mbedtls_asn1_get_tag(const_cast<unsigned char**>(&p), end, &len, MBEDTLS_ASN1_OCTET_STRING) != 0) {
					return false;
				}
				out.insert(out.end(), p, p + len);
				p += len;
				return true;
			}
			if (*p == (MBEDTLS_ASN1_OCTET_STRING | MBEDTLS_ASN1_CONSTRUCTED)) {
				size_t len = 0;
				if (mbedtls_asn1_get_tag(const_cast<unsigned char**>(&p), end, &len, MBEDTLS_ASN1_OCTET_STRING | MBEDTLS_ASN1_CONSTRUCTED) != 0) {
					return false;
				}
				const u8* seqEnd = p + len;
				while (p < seqEnd) {
					if (!ReadOctetContent(p, seqEnd, out)) {
						return false;
					}
				}
				return true;
			}
			return false;
		}

		bool ParseSafeBags(const u8* data, size_t size, std::string_view password, ParsedPKCS12& out) {
			unsigned char* p = const_cast<unsigned char*>(data);
			const unsigned char* end = data + size;
			size_t seqLen = 0;
			if (mbedtls_asn1_get_tag(&p, end, &seqLen, MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE) != 0) {
				return false;
			}
			const unsigned char* bagsEnd = p + seqLen;
			while (p < bagsEnd) {
				size_t bagLen = 0;
				if (mbedtls_asn1_get_tag(&p, bagsEnd, &bagLen, MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE) != 0) {
					return false;
				}
				const unsigned char* bagEnd = p + bagLen;
				mbedtls_asn1_buf bagId{};
				if (mbedtls_asn1_get_tag(&p, bagEnd, &bagId.len, MBEDTLS_ASN1_OID) != 0) {
					return false;
				}
				bagId.p = p;
				p += bagId.len;

				size_t valLen = 0;
				if (mbedtls_asn1_get_tag(&p, bagEnd, &valLen, MBEDTLS_ASN1_CONTEXT_SPECIFIC | MBEDTLS_ASN1_CONSTRUCTED | 0) != 0) {
					return false;
				}
				const unsigned char* valStart = p;
				const unsigned char* valEnd = p + valLen;

				if (MatchesObjectId(bagId, OID_BAG_CERT)) {
					unsigned char* cp = const_cast<unsigned char*>(valStart);
					size_t certBagLen = 0;
					if (mbedtls_asn1_get_tag(&cp, valEnd, &certBagLen, MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE) == 0) {
						const unsigned char* certBagEnd = cp + certBagLen;
						mbedtls_asn1_buf certId{};
						if (mbedtls_asn1_get_tag(&cp, certBagEnd, &certId.len, MBEDTLS_ASN1_OID) == 0) {
							certId.p = cp;
							cp += certId.len;
							size_t innerLen = 0;
							if (MatchesObjectId(certId, OID_CERT_X509) &&
								mbedtls_asn1_get_tag(&cp, certBagEnd, &innerLen, MBEDTLS_ASN1_CONTEXT_SPECIFIC | MBEDTLS_ASN1_CONSTRUCTED | 0) == 0) {
								const u8* octP = cp;
								std::vector<u8> certDer;
								if (ReadOctetContent(octP, cp + innerLen, certDer) && !certDer.empty()) {
									out.certsDer.push_back(std::move(certDer));
								}
							}
						}
					}
				} else if (MatchesObjectId(bagId, OID_BAG_SHROUDED_KEY) || MatchesObjectId(bagId, OID_BAG_KEY)) {
					if (out.keyDer.empty()) {
						out.keyDer.assign(valStart, valEnd);
						out.keyPassword = MatchesObjectId(bagId, OID_BAG_SHROUDED_KEY) ? str(password) : str();
					}
				}
				p = const_cast<unsigned char*>(bagEnd);
			}
			return true;
		}

	} // anonymous namespace

	bool ParsePKCS12Buffer(std::span<const u8> pfx, std::string_view password, ParsedPKCS12& out, str& error) {
		unsigned char* p = const_cast<unsigned char*>(pfx.data());
		const unsigned char* end = pfx.data() + pfx.size();

		size_t topLen = 0;
		if (mbedtls_asn1_get_tag(&p, end, &topLen, MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE) != 0) {
			error = "invalid PKCS#12 envelope";
			return false;
		}
		const unsigned char* topEnd = p + topLen;

		int version = 0;
		if (mbedtls_asn1_get_int(&p, topEnd, &version) != 0 || version != 3) {
			error = "unsupported PKCS#12 version";
			return false;
		}

		size_t authSafeLen = 0;
		if (mbedtls_asn1_get_tag(&p, topEnd, &authSafeLen, MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE) != 0) {
			error = "invalid PKCS#12 authSafe";
			return false;
		}
		const unsigned char* authEnd = p + authSafeLen;
		mbedtls_asn1_buf authId{};
		if (mbedtls_asn1_get_tag(&p, authEnd, &authId.len, MBEDTLS_ASN1_OID) != 0) {
			error = "missing PKCS#12 authSafe OID";
			return false;
		}
		authId.p = p;
		p += authId.len;
		if (!MatchesObjectId(authId, OID_PKCS7_DATA)) {
			error = "unsupported PKCS#12 authSafe type";
			return false;
		}

		size_t contentTagLen = 0;
		if (mbedtls_asn1_get_tag(&p, authEnd, &contentTagLen, MBEDTLS_ASN1_CONTEXT_SPECIFIC | MBEDTLS_ASN1_CONSTRUCTED | 0) != 0) {
			error = "missing PKCS#12 authSafe content";
			return false;
		}
		const u8* octP = p;
		std::vector<u8> authContent;
		if (!ReadOctetContent(octP, p + contentTagLen, authContent)) {
			error = "invalid PKCS#12 authSafe octet string";
			return false;
		}

		unsigned char* sp = authContent.data();
		const unsigned char* sEnd = authContent.data() + authContent.size();
		size_t safeSeqLen = 0;
		if (mbedtls_asn1_get_tag(&sp, sEnd, &safeSeqLen, MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE) != 0) {
			error = "invalid PKCS#12 SafeContents sequence";
			return false;
		}
		const unsigned char* safeSeqEnd = sp + safeSeqLen;

		while (sp < safeSeqEnd) {
			size_t ciLen = 0;
			if (mbedtls_asn1_get_tag(&sp, safeSeqEnd, &ciLen, MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE) != 0) {
				error = "invalid PKCS#12 ContentInfo";
				return false;
			}
			const unsigned char* ciEnd = sp + ciLen;
			mbedtls_asn1_buf contentId{};
			if (mbedtls_asn1_get_tag(&sp, ciEnd, &contentId.len, MBEDTLS_ASN1_OID) != 0) {
				error = "invalid PKCS#12 ContentInfo OID";
				return false;
			}
			contentId.p = sp;
			sp += contentId.len;

			size_t ciContentLen = 0;
			if (mbedtls_asn1_get_tag(&sp, ciEnd, &ciContentLen, MBEDTLS_ASN1_CONTEXT_SPECIFIC | MBEDTLS_ASN1_CONSTRUCTED | 0) != 0) {
				error = "missing PKCS#12 ContentInfo content";
				return false;
			}
			const unsigned char* ciContentEnd = sp + ciContentLen;

			if (MatchesObjectId(contentId, OID_PKCS7_DATA)) {
				const u8* dataP = sp;
				std::vector<u8> bagBytes;
				if (!ReadOctetContent(dataP, ciContentEnd, bagBytes) ||
					!ParseSafeBags(bagBytes.data(), bagBytes.size(), password, out)) {
					error = "invalid PKCS#12 data bag";
					return false;
				}
			} else if (MatchesObjectId(contentId, OID_PKCS7_ENCRYPTED_DATA)) {
				unsigned char* ep = sp;
				size_t encDataLen = 0;
				int encVer = 0;
				size_t encInfoLen = 0;
				if (mbedtls_asn1_get_tag(&ep, ciContentEnd, &encDataLen, MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE) != 0) {
					error = "invalid PKCS#12 EncryptedData";
					return false;
				}
				const unsigned char* encDataEnd = ep + encDataLen;
				if (mbedtls_asn1_get_int(&ep, encDataEnd, &encVer) != 0 ||
					mbedtls_asn1_get_tag(&ep, encDataEnd, &encInfoLen, MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE) != 0) {
					error = "invalid PKCS#12 EncryptedData";
					return false;
				}
				const unsigned char* encInfoEnd = ep + encInfoLen;
				mbedtls_asn1_buf innerType{};
				if (mbedtls_asn1_get_tag(&ep, encInfoEnd, &innerType.len, MBEDTLS_ASN1_OID) != 0) {
					error = "invalid PKCS#12 EncryptedContentInfo OID";
					return false;
				}
				ep += innerType.len;

				mbedtls_asn1_buf algId{};
				mbedtls_asn1_buf algParams{};
				if (mbedtls_asn1_get_alg(&ep, encInfoEnd, &algId, &algParams) != 0) {
					error = "invalid PKCS#12 encryption algorithm";
					return false;
				}
				std::vector<u8> cipherBytes;
				if (ep < encInfoEnd && *ep == (MBEDTLS_ASN1_CONTEXT_SPECIFIC | 0)) {
					size_t cipherLen = 0;
					if (mbedtls_asn1_get_tag(&ep, encInfoEnd, &cipherLen, MBEDTLS_ASN1_CONTEXT_SPECIFIC | 0) != 0) {
						error = "missing PKCS#12 encrypted content";
						return false;
					}
					cipherBytes.assign(ep, ep + cipherLen);
				} else if (ep < encInfoEnd && *ep == (MBEDTLS_ASN1_CONTEXT_SPECIFIC | MBEDTLS_ASN1_CONSTRUCTED | 0)) {
					if (ep + 1 < encInfoEnd && ep[1] == 0x80) {
						const u8* cp = ep + 2;
						bool foundEoc = false;
						while (cp + 1 < encInfoEnd) {
							if (cp[0] == 0x00 && cp[1] == 0x00) {
								foundEoc = true;
								break;
							}
							if (!ReadOctetContent(cp, encInfoEnd, cipherBytes)) {
								error = "invalid PKCS#12 constructed encrypted content";
								return false;
							}
						}
						if (!foundEoc) {
							error = "unterminated PKCS#12 indefinite encrypted content";
							return false;
						}
					} else {
						size_t cipherLen = 0;
						if (mbedtls_asn1_get_tag(&ep, encInfoEnd, &cipherLen,
												 MBEDTLS_ASN1_CONTEXT_SPECIFIC | MBEDTLS_ASN1_CONSTRUCTED | 0) != 0) {
							error = "missing PKCS#12 encrypted content";
							return false;
						}
						const u8* cp = ep;
						const u8* cipherEnd = ep + cipherLen;
						while (cp < cipherEnd) {
							if (!ReadOctetContent(cp, cipherEnd, cipherBytes)) {
								error = "invalid PKCS#12 constructed encrypted content";
								return false;
							}
						}
					}
				} else {
					error = "missing PKCS#12 encrypted content";
					return false;
				}
				std::vector<u8> decrypted;
				if (!DecryptPasswordBlock(algId, algParams, password, cipherBytes.data(), cipherBytes.size(), decrypted)) {
					error = "PKCS#12 decryption failed (wrong password or unsupported cipher)";
					return false;
				}
				if (!ParseSafeBags(decrypted.data(), decrypted.size(), password, out)) {
					error = "invalid decrypted PKCS#12 bag (wrong password)";
					return false;
				}
			}
			sp = const_cast<unsigned char*>(ciEnd);
		}

		if (out.certsDer.empty() || out.keyDer.empty()) {
			error = "PKCS#12 missing certificate or private key";
			return false;
		}
		return true;
	}

} // namespace Shalltear::Net::TLSBackend
