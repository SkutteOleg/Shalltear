#include "Android/AndroidKeystore.h"

#include "Shalltear/Core/Memory.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <format>
#include <fstream>
#include <system_error>

namespace Shalltear::AndroidKeystore {

	namespace {

		namespace fs = std::filesystem;

		constexpr u8 TAG_INTEGER = 0x02;
		constexpr u8 TAG_OCTETS = 0x04;
		constexpr u8 TAG_OID = 0x06;
		constexpr u8 TAG_BMP = 0x1E;
		constexpr u8 TAG_SEQUENCE = 0x30;
		constexpr u8 TAG_SET = 0x31;
		constexpr u8 TAG_EXPLICIT0 = 0xA0;
		constexpr u32 JKS_MAGIC = 0xFEEDFEED;
		constexpr u32 JKS_PRIVATE_KEY = 1;
		constexpr u32 JKS_TRUSTED_CERT = 2;
		constexpr u32 MAX_BAG_DEPTH = 4;
		constexpr u32 DAYS_PER_YEAR = 365;
		constexpr u32 MAX_VALIDITY_YEARS = 100;

		constexpr std::array<u8, 9> DataContentType{0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x07, 0x01};
		constexpr std::array<u8, 11> KeyBagType{0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x0C, 0x0A, 0x01, 0x01};
		constexpr std::array<u8, 11> ShroudedKeyBagType{0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x0C, 0x0A, 0x01, 0x02};
		constexpr std::array<u8, 11> SafeContentsBagType{0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x0C, 0x0A, 0x01, 0x06};
		constexpr std::array<u8, 9> FriendlyNameAttribute{0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x09, 0x14};

		struct Node {
			u8 tag = 0;
			std::span<const u8> content;
		};

		// DER only (an indefinite length isn't read)
		bool ReadNode(std::span<const u8> bytes, size_t& at, Node& out) {
			if (at + 2 > bytes.size()) {
				return false;
			}
			out.tag = bytes[at++];
			if ((out.tag & 0x1F) == 0x1F) {
				return false;
			}
			const u8 first = bytes[at++];
			size_t length = first;
			if (first >= 0x80) {
				const u32 count = first & 0x7F;
				if (count == 0 || count > 4 || at + count > bytes.size()) {
					return false;
				}
				length = 0;
				for (u32 i = 0; i < count; ++i) {
					length = (length << 8) | bytes[at++];
				}
			}
			if (length > bytes.size() - at) {
				return false;
			}
			out.content = bytes.subspan(at, length);
			at += length;
			return true;
		}

		bool Children(std::span<const u8> content, Vector<Node>& out) {
			out.clear();
			size_t at = 0;
			while (at < content.size()) {
				Node node;
				if (!ReadNode(content, at, node)) {
					return false;
				}
				out.push_back(node);
			}
			return true;
		}

		template <size_t N>
		bool IsObjectId(const Node& node, const std::array<u8, N>& oid) {
			return node.tag == TAG_OID && node.content.size() == N && std::equal(oid.begin(), oid.end(), node.content.begin());
		}

		// [0] EXPLICIT OCTET STRING -> the bytes inside
		bool ExplicitOctets(const Node& wrapper, std::span<const u8>& out) {
			if (wrapper.tag != TAG_EXPLICIT0) {
				return false;
			}
			size_t at = 0;
			Node octets;
			if (!ReadNode(wrapper.content, at, octets) || octets.tag != TAG_OCTETS) {
				return false;
			}
			out = octets.content;
			return true;
		}

		str FromUTF16BigEndian(std::span<const u8> bytes) {
			str out;
			for (size_t i = 0; i + 1 < bytes.size(); i += 2) {
				char32_t code = static_cast<char32_t>((bytes[i] << 8) | bytes[i + 1]);
				if (code >= 0xD800 && code < 0xDC00 && i + 3 < bytes.size()) {
					const char32_t low = static_cast<char32_t>((bytes[i + 2] << 8) | bytes[i + 3]);
					code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
					i += 2;
				}
				if (code < 0x80) {
					out.push_back(static_cast<char>(code));
				} else if (code < 0x800) {
					out.push_back(static_cast<char>(0xC0 | (code >> 6)));
					out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
				} else if (code < 0x10000) {
					out.push_back(static_cast<char>(0xE0 | (code >> 12)));
					out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
					out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
				} else {
					out.push_back(static_cast<char>(0xF0 | (code >> 18)));
					out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
					out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
					out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
				}
			}
			return out;
		}

		bool FriendlyName(const Node& attributes, str& out) {
			Vector<Node> list{GetMemoryResource(MemTag::Editor)};
			if (attributes.tag != TAG_SET || !Children(attributes.content, list)) {
				return false;
			}
			Vector<Node> attribute{GetMemoryResource(MemTag::Editor)};
			Vector<Node> values{GetMemoryResource(MemTag::Editor)};
			for (const Node& node : list) {
				if (node.tag != TAG_SEQUENCE || !Children(node.content, attribute) || attribute.size() != 2 || !IsObjectId(attribute[0], FriendlyNameAttribute)) {
					continue;
				}
				if (attribute[1].tag != TAG_SET || !Children(attribute[1].content, values) || values.empty() || values[0].tag != TAG_BMP) {
					return false;
				}
				out = FromUTF16BigEndian(values[0].content);
				return !out.empty();
			}
			return false;
		}

		bool ReadBags(std::span<const u8> safeContents, Contents& out, u32 depth) {
			size_t at = 0;
			Node sequence;
			Vector<Node> bags{GetMemoryResource(MemTag::Editor)};
			if (depth > MAX_BAG_DEPTH || !ReadNode(safeContents, at, sequence) || sequence.tag != TAG_SEQUENCE || !Children(sequence.content, bags)) {
				return false;
			}
			Vector<Node> parts{GetMemoryResource(MemTag::Editor)};
			for (const Node& bag : bags) {
				if (bag.tag != TAG_SEQUENCE || !Children(bag.content, parts) || parts.size() < 2) {
					return false;
				}
				if (IsObjectId(parts[0], SafeContentsBagType)) {
					if (parts[1].tag != TAG_EXPLICIT0 || !ReadBags(parts[1].content, out, depth + 1)) {
						return false;
					}
					continue;
				}
				if (!IsObjectId(parts[0], KeyBagType) && !IsObjectId(parts[0], ShroudedKeyBagType)) {
					continue;
				}
				str alias;
				if (parts.size() > 2 && FriendlyName(parts[2], alias)) {
					out.aliases.push_back(std::move(alias));
				} else {
					out.complete = false;
				}
			}
			return true;
		}

		bool ReadPKCS12(std::span<const u8> bytes, Contents& out, str& error) {
			error = "not a PKCS #12 keystore known to this reader";
			size_t at = 0;
			Node pfx;
			Vector<Node> top{GetMemoryResource(MemTag::Editor)};
			if (!ReadNode(bytes, at, pfx) || pfx.tag != TAG_SEQUENCE || !Children(pfx.content, top) || top.size() < 2 || top[0].tag != TAG_INTEGER ||
				top[1].tag != TAG_SEQUENCE) {
				return false;
			}
			Vector<Node> authSafe{GetMemoryResource(MemTag::Editor)};
			std::span<const u8> safes;
			if (!Children(top[1].content, authSafe) || authSafe.size() != 2 || !IsObjectId(authSafe[0], DataContentType) || !ExplicitOctets(authSafe[1], safes)) {
				return false;
			}
			at = 0;
			Node list;
			Vector<Node> infos{GetMemoryResource(MemTag::Editor)};
			if (!ReadNode(safes, at, list) || list.tag != TAG_SEQUENCE || !Children(list.content, infos)) {
				return false;
			}
			out = Contents{};
			out.format = Format::PKCS12;
			out.complete = true;
			Vector<Node> info{GetMemoryResource(MemTag::Editor)};
			for (const Node& node : infos) {
				if (node.tag != TAG_SEQUENCE || !Children(node.content, info) || info.empty()) {
					return false;
				}
				std::span<const u8> contents;
				if (!IsObjectId(info[0], DataContentType) || info.size() < 2 || !ExplicitOctets(info[1], contents)) {
					out.complete = false;
					continue;
				}
				if (!ReadBags(contents, out, 0)) {
					return false;
				}
			}
			error.clear();
			return true;
		}

		struct Reader {
			std::span<const u8> bytes;
			size_t at = 0;
			bool ok = true;

			u64 Read(u32 width) {
				if (!ok || bytes.size() - at < width) {
					ok = false;
					return 0;
				}
				u64 value = 0;
				for (u32 i = 0; i < width; ++i) {
					value = (value << 8) | bytes[at++];
				}
				return value;
			}

			void Skip(u64 count) {
				if (!ok || bytes.size() - at < count) {
					ok = false;
					return;
				}
				at += static_cast<size_t>(count);
			}

			str ReadUTF() {
				const u64 length = Read(2);
				if (!ok || bytes.size() - at < length) {
					ok = false;
					return {};
				}
				str text(reinterpret_cast<const char*>(bytes.data() + at), static_cast<size_t>(length));
				at += static_cast<size_t>(length);
				return text;
			}
		};

		bool ReadJavaKeyStore(std::span<const u8> bytes, Contents& out, str& error) {
			Reader reader{bytes};
			if (reader.Read(4) != JKS_MAGIC) {
				error = "not a JKS keystore";
				return false;
			}
			const u64 version = reader.Read(4);
			const u64 count = reader.Read(4);
			out = Contents{};
			out.format = Format::JavaKeyStore;
			out.complete = true;
			for (u64 entry = 0; entry < count && reader.ok; ++entry) {
				const u64 tag = reader.Read(4);
				str alias = reader.ReadUTF();
				reader.Skip(8);
				if (tag == JKS_PRIVATE_KEY) {
					reader.Skip(reader.Read(4));
					const u64 chain = reader.Read(4);
					for (u64 link = 0; link < chain && reader.ok; ++link) {
						if (version == 2) {
							reader.Skip(reader.Read(2));
						}
						reader.Skip(reader.Read(4));
					}
					out.aliases.push_back(std::move(alias));
				} else if (tag == JKS_TRUSTED_CERT) {
					if (version == 2) {
						reader.Skip(reader.Read(2));
					}
					reader.Skip(reader.Read(4));
				} else {
					out.complete = false;
					break;
				}
			}
			if (!reader.ok) {
				error = "the JKS keystore ends early";
				return false;
			}
			return true;
		}

		bool NeedsEscape(char c) {
			return c == ',' || c == '+' || c == '"' || c == '\\' || c == '<' || c == '>' || c == ';' || c == '=';
		}

		str Escaped(std::string_view value) {
			str out;
			for (char c : value) {
				if (NeedsEscape(c)) {
					out.push_back('\\');
				}
				out.push_back(c);
			}
			return out;
		}

		str Trimmed(std::string_view value) {
			const size_t begin = value.find_first_not_of(" \t");
			const size_t end = value.find_last_not_of(" \t");
			return begin == std::string_view::npos ? str() : str(value.substr(begin, end - begin + 1));
		}

	} // anonymous namespace

	bool ReadAliases(std::span<const u8> bytes, Contents& out, str& error) {
		out = Contents{};
		if (bytes.size() >= 4 && bytes[0] == 0xFE && bytes[1] == 0xED && bytes[2] == 0xFE && bytes[3] == 0xED) {
			return ReadJavaKeyStore(bytes, out, error);
		}
		return ReadPKCS12(bytes, out, error);
	}

	bool ReadAliasesFromFile(const str& path, Contents& out, str& error) {
		std::ifstream stream(fs::path{path}, std::ios::binary);
		if (!stream) {
			out = Contents{};
			error = std::format("couldn't open '{}'", path);
			return false;
		}
		const Vector<u8> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>(), GetMemoryResource(MemTag::Editor));
		return ReadAliases(bytes, out, error);
	}

	bool HasAlias(const Contents& contents, std::string_view alias) {
		auto lower = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };
		for (const str& candidate : contents.aliases) {
			if (candidate.size() == alias.size() &&
				std::equal(candidate.begin(), candidate.end(), alias.begin(), [&lower](char a, char b) { return lower(a) == lower(b); })) {
				return true;
			}
		}
		return false;
	}

	str CheckCreateDesc(const CreateDesc& desc, std::string_view repeated) {
		std::error_code ec;
		if (Trimmed(desc.keystore).empty()) {
			return "Choose a file for the keystore.";
		}
		if (fs::exists(fs::path{desc.keystore}, ec)) {
			return std::format("'{}' already exists. Choose another file (a keystore is never overwritten).", desc.keystore);
		}
		if (Trimmed(desc.alias).empty()) {
			return "Enter an alias for the key.";
		}
		if (desc.password.size() < MIN_PASSWORD_LENGTH) {
			return std::format("A keystore password needs {} or more characters.", MIN_PASSWORD_LENGTH);
		}
		if (desc.password != repeated) {
			return "The 2 passwords differ.";
		}
		if (desc.validityYears < 1 || desc.validityYears > MAX_VALIDITY_YEARS) {
			return std::format("Validity is 1 to {} years.", MAX_VALIDITY_YEARS);
		}
		if (Trimmed(desc.ownerName).empty()) {
			return "Enter the owner's name (written into the key's certificate).";
		}
		return {};
	}

	str MakeDistinguishedName(std::string_view ownerName, std::string_view organization) {
		const str name = Trimmed(ownerName);
		const str company = Trimmed(organization);
		return company.empty() ? "CN=" + Escaped(name) : std::format("CN={}, O={}", Escaped(name), Escaped(company));
	}

	AndroidSigning::Command MakeCreateCommand(const AndroidTools& tools, const CreateDesc& desc) {
		AndroidSigning::Command command;
		const str password = AndroidSigning::MakeVariableName();
		command.commandLine = std::format("{} -genkeypair -noprompt -keystore {} -storetype PKCS12 -alias {} -keyalg RSA -keysize 2048 -validity {} -dname {} "
										  "-storepass:env {} -keypass:env {}",
										  QuoteCommandArgument(tools.keytool), QuoteCommandArgument(desc.keystore), QuoteCommandArgument(Trimmed(desc.alias)),
										  desc.validityYears * DAYS_PER_YEAR, QuoteCommandArgument(MakeDistinguishedName(desc.ownerName, desc.organization)),
										  password, password);
		command.variables.push_back(ChildVariable{password, desc.password});
		return command;
	}

} // namespace Shalltear::AndroidKeystore
