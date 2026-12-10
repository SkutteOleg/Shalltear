#include "Apple/AppleSigning.h"

#include "Platform/EditorPlatform.h"

#include "Shalltear/Core/StringUtil.h"
#include "Shalltear/Editor/ChildProcess.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <system_error>
#include <thread>

namespace Shalltear::AppleSigning {

	namespace {

		namespace fs = std::filesystem;

		constexpr u32 SECURITY_TIMEOUT_SECONDS = 10;

		bool IsHexDigit(char c) {
			return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
		}

		str ToUpperHex(std::string_view text) {
			str out;
			out.reserve(text.size());
			for (char c : text) {
				if (c >= 'a' && c <= 'f') {
					out.push_back(static_cast<char>(c - 'a' + 'A'));
				} else {
					out.push_back(c);
				}
			}
			return out;
		}

		bool DecodeBase64(std::string_view encoded, Vector<u8>& out) {
			out.clear();
			out.reserve((encoded.size() * 3) / 4);
			auto decodeChar = [](char c) -> i32 {
				if (c >= 'A' && c <= 'Z') {
					return c - 'A';
				}
				if (c >= 'a' && c <= 'z') {
					return c - 'a' + 26;
				}
				if (c >= '0' && c <= '9') {
					return c - '0' + 52;
				}
				if (c == '+') {
					return 62;
				}
				if (c == '/') {
					return 63;
				}
				return -1;
			};

			u32 accumulator = 0;
			i32 bits = -8;
			for (char c : encoded) {
				if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
					continue;
				}
				if (c == '=') {
					break;
				}
				const i32 value = decodeChar(c);
				if (value < 0) {
					return false;
				}
				accumulator = (accumulator << 6) | static_cast<u32>(value);
				bits += 6;
				if (bits >= 0) {
					out.push_back(static_cast<u8>((accumulator >> bits) & 0xFFu));
					bits -= 8;
				}
			}
			return !out.empty();
		}

		u32 RotateLeft(u32 value, u32 shift) {
			return (value << shift) | (value >> (32u - shift));
		}

		// RFC 3174 SHA-1 thumbprint matching security find-identity output
		str ComputeCertificateThumbprint(std::span<const u8> bytes) {
			u32 h0 = 0x67452301u;
			u32 h1 = 0xEFCDAB89u;
			u32 h2 = 0x98BADCFEu;
			u32 h3 = 0x10325476u;
			u32 h4 = 0xC3D2E1F0u;

			const u64 bitLength = static_cast<u64>(bytes.size()) * 8ull;
			const size_t paddedSize = ((bytes.size() + 9u + 63u) / 64u) * 64u;
			Vector<u8> message{GetMemoryResource(MemTag::Editor)};
			message.assign(paddedSize, 0u);
			if (!bytes.empty()) {
				std::copy(bytes.begin(), bytes.end(), message.begin());
			}
			message[bytes.size()] = 0x80u;
			for (u32 i = 0; i < 8; ++i) {
				message[paddedSize - 1 - i] = static_cast<u8>((bitLength >> (i * 8u)) & 0xFFu);
			}

			u32 w[80]{};
			for (size_t chunk = 0; chunk < paddedSize; chunk += 64u) {
				for (u32 i = 0; i < 16; ++i) {
					const size_t base = chunk + static_cast<size_t>(i) * 4u;
					w[i] = (static_cast<u32>(message[base]) << 24u) |
						   (static_cast<u32>(message[base + 1]) << 16u) |
						   (static_cast<u32>(message[base + 2]) << 8u) |
						   static_cast<u32>(message[base + 3]);
				}
				for (u32 i = 16; i < 80; ++i) {
					w[i] = RotateLeft(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1u);
				}

				u32 a = h0;
				u32 b = h1;
				u32 c = h2;
				u32 d = h3;
				u32 e = h4;
				for (u32 i = 0; i < 80; ++i) {
					u32 f = 0;
					u32 k = 0;
					if (i < 20) {
						f = (b & c) | ((~b) & d);
						k = 0x5A827999u;
					} else if (i < 40) {
						f = b ^ c ^ d;
						k = 0x6ED9EBA1u;
					} else if (i < 60) {
						f = (b & c) | (b & d) | (c & d);
						k = 0x8F1BBCDCu;
					} else {
						f = b ^ c ^ d;
						k = 0xCA62C1D6u;
					}
					const u32 temp = RotateLeft(a, 5u) + f + e + k + w[i];
					e = d;
					d = c;
					c = RotateLeft(b, 30u);
					b = a;
					a = temp;
				}
				h0 += a;
				h1 += b;
				h2 += c;
				h3 += d;
				h4 += e;
			}

			return std::format("{:08X}{:08X}{:08X}{:08X}{:08X}", h0, h1, h2, h3, h4);
		}

		bool ParseUnsignedRange(std::string_view text, i32& out) {
			const char* begin = text.data();
			const char* end = begin + text.size();
			i32 value = 0;
			const auto [ptr, ec] = std::from_chars(begin, end, value);
			if (ec != std::errc{} || ptr != end) {
				return false;
			}
			out = value;
			return true;
		}

		// Howard Hinnant civil-from-days formula (portable across Windows/macOS/Linux)
		i64 DaysFromCivil(i64 year, u32 month, u32 day) {
			year -= month <= 2 ? 1 : 0;
			const i64 era = (year >= 0 ? year : year - 399) / 400;
			const u32 yoe = static_cast<u32>(year - era * 400);
			const u32 doy = (153u * (month + (month > 2 ? -3u : 9u)) + 2u) / 5u + day - 1u;
			const u32 doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
			return era * 146097 + static_cast<i64>(doe) - 719468;
		}

		bool ParseExpirationTimestamp(std::string_view text, i64& outUnix) {
			// YYYY-MM-DDTHH:MM:SSZ
			if (text.size() < 20 || text[4] != '-' || text[7] != '-' || text[10] != 'T' || text[13] != ':' || text[16] != ':') {
				return false;
			}
			i32 year = 0;
			i32 month = 0;
			i32 day = 0;
			i32 hour = 0;
			i32 minute = 0;
			i32 second = 0;
			if (!ParseUnsignedRange(text.substr(0, 4), year) ||
				!ParseUnsignedRange(text.substr(5, 2), month) ||
				!ParseUnsignedRange(text.substr(8, 2), day) ||
				!ParseUnsignedRange(text.substr(11, 2), hour) ||
				!ParseUnsignedRange(text.substr(14, 2), minute) ||
				!ParseUnsignedRange(text.substr(17, 2), second)) {
				return false;
			}
			if (month < 1 || month > 12 || day < 1 || day > 31 || hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 60) {
				return false;
			}
			const i64 days = DaysFromCivil(year, static_cast<u32>(month), static_cast<u32>(day));
			outUnix = days * 86400 + static_cast<i64>(hour) * 3600 + static_cast<i64>(minute) * 60 + second;
			return true;
		}

		str UnescapeXML(std::string_view text) {
			str out;
			out.reserve(text.size());
			for (size_t i = 0; i < text.size();) {
				if (text[i] == '&') {
					if (text.substr(i).starts_with("&amp;")) {
						out.push_back('&');
						i += 5;
						continue;
					}
					if (text.substr(i).starts_with("&lt;")) {
						out.push_back('<');
						i += 4;
						continue;
					}
					if (text.substr(i).starts_with("&gt;")) {
						out.push_back('>');
						i += 4;
						continue;
					}
					if (text.substr(i).starts_with("&quot;")) {
						out.push_back('"');
						i += 6;
						continue;
					}
					if (text.substr(i).starts_with("&apos;")) {
						out.push_back('\'');
						i += 6;
						continue;
					}
				}
				out.push_back(text[i++]);
			}
			return out;
		}

		bool ExtractTagValueAfterKey(std::string_view plist, std::string_view keyName,
									 std::string_view openTag, std::string_view closeTag,
									 std::string_view& outInner) {
			const str keyToken = "<key>" + str(keyName) + "</key>";
			const size_t keyPos = plist.find(keyToken);
			if (keyPos == std::string_view::npos) {
				return false;
			}
			size_t cursor = keyPos + keyToken.size();
			while (cursor < plist.size() && (plist[cursor] == ' ' || plist[cursor] == '\t' || plist[cursor] == '\r' || plist[cursor] == '\n')) {
				++cursor;
			}
			if (!plist.substr(cursor).starts_with(openTag)) {
				return false;
			}
			const size_t valueStart = cursor + openTag.size();
			const size_t valueEnd = plist.find(closeTag, valueStart);
			if (valueEnd == std::string_view::npos) {
				return false;
			}
			outInner = plist.substr(valueStart, valueEnd - valueStart);
			return true;
		}

		bool ExtractBlockAfterKey(std::string_view plist, std::string_view keyName,
								  std::string_view openTag, std::string_view closeTag,
								  std::string_view& outBlock) {
			const str keyToken = "<key>" + str(keyName) + "</key>";
			const size_t keyPos = plist.find(keyToken);
			if (keyPos == std::string_view::npos) {
				return false;
			}
			size_t cursor = keyPos + keyToken.size();
			while (cursor < plist.size() && (plist[cursor] == ' ' || plist[cursor] == '\t' || plist[cursor] == '\r' || plist[cursor] == '\n')) {
				++cursor;
			}
			if (!plist.substr(cursor).starts_with(openTag)) {
				return false;
			}
			i32 depth = 0;
			const size_t blockStart = cursor;
			while (cursor < plist.size()) {
				const size_t nextOpen = plist.find(openTag, cursor);
				const size_t nextClose = plist.find(closeTag, cursor);
				if (nextClose == std::string_view::npos) {
					return false;
				}
				if (nextOpen != std::string_view::npos && nextOpen < nextClose) {
					++depth;
					cursor = nextOpen + openTag.size();
				} else {
					--depth;
					cursor = nextClose + closeTag.size();
					if (depth == 0) {
						outBlock = plist.substr(blockStart, cursor - blockStart);
						return true;
					}
				}
			}
			return false;
		}

		i64 CurrentUnixSeconds() {
			return static_cast<i64>(std::time(nullptr));
		}

		bool HasThumbprint(std::span<const str> list, std::string_view target) {
			for (const str& candidate : list) {
				if (candidate == target) {
					return true;
				}
			}
			return false;
		}

		bool IsDevelopmentIdentity(std::string_view name) {
			return name.starts_with("Apple Development:") || name.starts_with("iPhone Developer:");
		}

		bool IsDistributionIdentity(std::string_view name) {
			return name.starts_with("Apple Distribution:") || name.starts_with("iPhone Distribution:");
		}

		void CollectProfileSearchFolders(Vector<str>& out) {
			out.clear();
			if (EditorPlatform::GetHostPlatformName() != "MacOS") {
				return;
			}
			const char* home = std::getenv("HOME");
			if (!home || home[0] == '\0') {
				return;
			}
			const fs::path homePath(home);
			out.push_back((homePath / "Library" / "Developer" / "Xcode" / "UserData" / "Provisioning Profiles").generic_string());
			out.push_back((homePath / "Library" / "MobileDevice" / "Provisioning Profiles").generic_string());
		}

	} // anonymous namespace

	void ParseSigningIdentities(std::string_view securityOutput, Vector<SigningIdentity>& out) {
		out.clear();
		while (!securityOutput.empty()) {
			const size_t nl = std::min(securityOutput.find('\n'), securityOutput.size());
			std::string_view line = securityOutput.substr(0, nl);
			securityOutput.remove_prefix(std::min(nl + 1, securityOutput.size()));
			if (!line.empty() && line.back() == '\r') {
				line.remove_suffix(1);
			}
			const size_t paren = line.find(')');
			if (paren == std::string_view::npos) {
				continue;
			}
			const str rest = StringUtil::Trim(line.substr(paren + 1));
			if (rest.size() < 42) {
				continue;
			}
			const std::string_view hashPart = std::string_view(rest).substr(0, 40);
			bool allHex = true;
			for (char c : hashPart) {
				if (!IsHexDigit(c)) {
					allHex = false;
					break;
				}
			}
			if (!allHex) {
				continue;
			}
			const size_t firstQuote = rest.find('"', 40);
			const size_t lastQuote = firstQuote != std::string_view::npos ? rest.find('"', firstQuote + 1) : std::string_view::npos;
			if (firstQuote == std::string_view::npos || lastQuote == std::string_view::npos || lastQuote <= firstQuote + 1) {
				continue;
			}
			// skip identities marked CSSMERR_* or revoked after closing quote
			const str trailing = StringUtil::Trim(std::string_view(rest).substr(lastQuote + 1));
			if (!trailing.empty() && trailing.find("CSSMERR_") != std::string_view::npos) {
				continue;
			}
			const str name(rest.substr(firstQuote + 1, lastQuote - firstQuote - 1));
			const str thumbprint = ToUpperHex(hashPart);
			bool duplicate = false;
			for (const SigningIdentity& existing : out) {
				if (existing.thumbprint == thumbprint) {
					duplicate = true;
					break;
				}
			}
			if (!duplicate) {
				out.push_back({name, thumbprint});
			}
		}
	}

	bool ExtractPlistFromProvisioningData(std::string_view bytes, std::string_view& outPlist) {
		size_t start = bytes.find("<?xml");
		if (start == std::string_view::npos) {
			start = bytes.find("<plist");
		}
		if (start == std::string_view::npos) {
			return false;
		}
		const size_t closeTag = bytes.find("</plist>", start);
		if (closeTag == std::string_view::npos) {
			return false;
		}
		outPlist = bytes.substr(start, closeTag + 8 - start);
		return true;
	}

	bool ParseProvisioningProfilePlist(std::string_view plist, const str& path,
									   ProvisioningProfileInfo& out, i64 nowUnixSeconds) {
		out = ProvisioningProfileInfo{};
		out.path = path;

		std::string_view inner;
		if (ExtractTagValueAfterKey(plist, "Name", "<string>", "</string>", inner)) {
			out.name = UnescapeXML(inner);
		}
		if (ExtractTagValueAfterKey(plist, "TeamName", "<string>", "</string>", inner)) {
			out.teamName = UnescapeXML(inner);
		}
		if (ExtractTagValueAfterKey(plist, "ExpirationDate", "<date>", "</date>", inner)) {
			out.expirationDate = str(StringUtil::Trim(inner));
			if (ParseExpirationTimestamp(out.expirationDate, out.expirationUnix)) {
				const i64 now = nowUnixSeconds > 0 ? nowUnixSeconds : CurrentUnixSeconds();
				out.expired = out.expirationUnix <= now;
			}
		}

		std::string_view teamArray;
		if (ExtractBlockAfterKey(plist, "TeamIdentifier", "<array>", "</array>", teamArray)) {
			const size_t openStr = teamArray.find("<string>");
			const size_t closeStr = openStr != std::string_view::npos ? teamArray.find("</string>", openStr + 8) : std::string_view::npos;
			if (openStr != std::string_view::npos && closeStr != std::string_view::npos) {
				out.teamId = UnescapeXML(teamArray.substr(openStr + 8, closeStr - (openStr + 8)));
			}
		}

		std::string_view prefixArray;
		if (ExtractBlockAfterKey(plist, "ApplicationIdentifierPrefix", "<array>", "</array>", prefixArray)) {
			const size_t openStr = prefixArray.find("<string>");
			const size_t closeStr = openStr != std::string_view::npos ? prefixArray.find("</string>", openStr + 8) : std::string_view::npos;
			if (openStr != std::string_view::npos && closeStr != std::string_view::npos) {
				out.appIdPrefix = UnescapeXML(prefixArray.substr(openStr + 8, closeStr - (openStr + 8)));
			}
		}

		std::string_view entitlementsDict;
		if (ExtractBlockAfterKey(plist, "Entitlements", "<dict>", "</dict>", entitlementsDict)) {
			std::string_view appId;
			if (ExtractTagValueAfterKey(entitlementsDict, "application-identifier", "<string>", "</string>", appId)) {
				const str fullId = UnescapeXML(appId);
				const size_t dot = fullId.find('.');
				if (dot != str::npos) {
					if (out.appIdPrefix.empty()) {
						out.appIdPrefix = fullId.substr(0, dot);
					}
					out.bundleIdPattern = fullId.substr(dot + 1);
				} else {
					out.bundleIdPattern = fullId;
				}
			}
			if (out.teamId.empty()) {
				std::string_view teamEnt;
				if (ExtractTagValueAfterKey(entitlementsDict, "com.apple.developer.team-identifier", "<string>", "</string>", teamEnt)) {
					out.teamId = UnescapeXML(teamEnt);
				}
			}
		}

		std::string_view certsArray;
		if (ExtractBlockAfterKey(plist, "DeveloperCertificates", "<array>", "</array>", certsArray)) {
			Vector<u8> decoded{GetMemoryResource(MemTag::Editor)};
			size_t cursor = 0;
			while (cursor < certsArray.size()) {
				const size_t openData = certsArray.find("<data>", cursor);
				if (openData == std::string_view::npos) {
					break;
				}
				const size_t closeData = certsArray.find("</data>", openData + 6);
				if (closeData == std::string_view::npos) {
					break;
				}
				const std::string_view b64 = certsArray.substr(openData + 6, closeData - (openData + 6));
				if (DecodeBase64(b64, decoded)) {
					const str thumb = ComputeCertificateThumbprint({decoded.data(), decoded.size()});
					if (!HasThumbprint({out.certificateThumbprints.data(), out.certificateThumbprints.size()}, thumb)) {
						out.certificateThumbprints.push_back(thumb);
					}
				}
				cursor = closeData + 7;
			}
		}

		return !out.name.empty() || !out.bundleIdPattern.empty() || !out.teamId.empty();
	}

	bool LoadProvisioningProfileFile(const str& path, ProvisioningProfileInfo& out, i64 nowUnixSeconds) {
		std::ifstream file(fs::path(path), std::ios::binary | std::ios::ate);
		if (!file.is_open()) {
			return false;
		}
		const std::streamoff size = file.tellg();
		if (size <= 0 || size > 4 * 1024 * 1024) {
			return false;
		}
		str bytes(static_cast<size_t>(size), '\0');
		file.seekg(0);
		if (!file.read(bytes.data(), size)) {
			return false;
		}
		std::string_view plist;
		if (!ExtractPlistFromProvisioningData(bytes, plist)) {
			return false;
		}
		return ParseProvisioningProfilePlist(plist, path, out, nowUnixSeconds);
	}

	i32 BundleIdMatchScore(std::string_view bundleId, std::string_view pattern) {
		if (bundleId.empty() || pattern.empty()) {
			return -1;
		}
		if (pattern == bundleId) {
			return 10000;
		}
		if (pattern == "*") {
			return 1;
		}
		if (pattern.back() == '*') {
			const std::string_view prefix = pattern.substr(0, pattern.size() - 1);
			if (bundleId.starts_with(prefix)) {
				return 100 + static_cast<i32>(prefix.size());
			}
		}
		return -1;
	}

	bool ChooseMatchingProfile(std::span<const ProvisioningProfileInfo> profiles,
							   std::string_view bundleId, std::string_view teamId,
							   ProvisioningProfileInfo& out) {
		const ProvisioningProfileInfo* best = nullptr;
		i32 bestScore = -1;
		for (const ProvisioningProfileInfo& candidate : profiles) {
			if (candidate.expired) {
				continue;
			}
			if (!teamId.empty() && candidate.teamId != teamId) {
				continue;
			}
			const i32 score = BundleIdMatchScore(bundleId, candidate.bundleIdPattern);
			if (score < 0) {
				continue;
			}
			if (!best || score > bestScore || (score == bestScore && candidate.expirationUnix > best->expirationUnix)) {
				best = &candidate;
				bestScore = score;
			}
		}
		if (!best) {
			return false;
		}
		out = *best;
		return true;
	}

	bool ChooseMatchingIdentity(std::span<const SigningIdentity> identities,
								const ProvisioningProfileInfo* profile,
								bool preferDevelopment, SigningIdentity& out) {
		const SigningIdentity* best = nullptr;
		i32 bestRank = -1;
		const bool filterByProfile = profile && !profile->certificateThumbprints.empty();
		for (const SigningIdentity& candidate : identities) {
			if (filterByProfile &&
				!HasThumbprint({profile->certificateThumbprints.data(), profile->certificateThumbprints.size()}, candidate.thumbprint)) {
				continue;
			}
			i32 rank = 1;
			if (preferDevelopment && IsDevelopmentIdentity(candidate.name)) {
				rank = 3;
			} else if (!preferDevelopment && IsDistributionIdentity(candidate.name)) {
				rank = 3;
			} else if (IsDevelopmentIdentity(candidate.name) || IsDistributionIdentity(candidate.name)) {
				rank = 2;
			}
			if (!best || rank > bestRank) {
				best = &candidate;
				bestRank = rank;
			}
		}
		if (!best) {
			return false;
		}
		out = *best;
		return true;
	}

	str FormatProfileLabel(const ProvisioningProfileInfo& profile) {
		str label = !profile.name.empty() ? profile.name : str(fs::path(profile.path).filename().generic_string());
		if (!profile.bundleIdPattern.empty()) {
			label += " — " + profile.bundleIdPattern;
		}
		if (!profile.teamId.empty()) {
			label += " (" + profile.teamId + ")";
		}
		if (profile.expired) {
			label += " [expired]";
		}
		return label;
	}

	str GetPrimaryProvisioningProfileFolder() {
		Vector<str> folders{GetMemoryResource(MemTag::Editor)};
		CollectProfileSearchFolders(folders);
		std::error_code ec;
		for (const str& folder : folders) {
			if (fs::is_directory(fs::path(folder), ec)) {
				return folder;
			}
		}
		return folders.empty() ? str{} : folders.front();
	}

	void ListSigningIdentities(Vector<SigningIdentity>& out) {
		out.clear();
		if (EditorPlatform::GetHostPlatformName() != "MacOS") {
			return;
		}
		ChildProcess process;
		if (!process.Start(QuoteCommandArgument(EditorPlatform::FindSystemTool("security")) + " find-identity -v -p codesigning", ".")) {
			return;
		}
		Vector<str> lines{GetMemoryResource(MemTag::Editor)};
		i32 exitCode = -1;
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(SECURITY_TIMEOUT_SECONDS);
		bool finished = false;
		while (!(finished = process.TryFinish(exitCode)) && std::chrono::steady_clock::now() < deadline) {
			process.DrainLines(lines);
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		if (!finished) {
			process.Kill();
			return;
		}
		process.DrainLines(lines);
		if (exitCode != 0) {
			return;
		}
		str combined;
		for (const str& line : lines) {
			combined += line + "\n";
		}
		ParseSigningIdentities(combined, out);
	}

	void ListInstalledProvisioningProfiles(Vector<ProvisioningProfileInfo>& out) {
		out.clear();
		Vector<str> folders{GetMemoryResource(MemTag::Editor)};
		CollectProfileSearchFolders(folders);
		const i64 now = CurrentUnixSeconds();
		std::error_code ec;
		for (const str& folder : folders) {
			if (!fs::is_directory(fs::path(folder), ec)) {
				continue;
			}
			for (fs::directory_iterator it(fs::path(folder), ec), end; !ec && it != end; it.increment(ec)) {
				std::error_code entryEc;
				if (!it->is_regular_file(entryEc) || entryEc) {
					continue;
				}
				if (it->path().extension() != ".mobileprovision") {
					continue;
				}
				ProvisioningProfileInfo info;
				if (LoadProvisioningProfileFile(it->path().generic_string(), info, now)) {
					out.push_back(std::move(info));
				}
			}
		}
		std::sort(out.begin(), out.end(), [](const ProvisioningProfileInfo& a, const ProvisioningProfileInfo& b) {
			if (a.expired != b.expired) {
				return !a.expired;
			}
			if (a.name != b.name) {
				return a.name < b.name;
			}
			return a.expirationUnix > b.expirationUnix;
		});
	}

} // namespace Shalltear::AppleSigning
