#include "WebSocketBackend.h"

#include "Shalltear/Network/TLS.h"

#include <array>
#include <bit>
#include <chrono>
#include <format>
#include <random>

namespace Shalltear::Net {

	namespace {

		constexpr std::string_view AcceptGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
		constexpr size_t MAX_HANDSHAKE = 16 * 1024;
		constexpr size_t MAX_UNSENT = 16u << 20;
		constexpr size_t SEND_PIECE = 64 * 1024;
		constexpr f64 CLOSE_SECONDS = 2.0;

		enum class Opcode : u8 {
			Continuation = 0,
			Text = 1,
			Binary = 2,
			Close = 8,
			Ping = 9,
			Pong = 10,
		};

		constexpr u16 CLOSE_NORMAL = 1000;
		constexpr u16 CLOSE_PROTOCOL = 1002;
		constexpr u16 CLOSE_NO_CODE = 1005;
		constexpr u16 CLOSE_ABNORMAL = 1006;
		constexpr u16 CLOSE_BAD_TEXT = 1007;
		constexpr u16 CLOSE_TOO_BIG = 1009;

		std::array<u8, 20> SHA1(std::span<const u8> data) {
			u32 h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
			Vector<u8> message(data.begin(), data.end(), GetMemoryResource(MemTag::Platform));
			const u64 bits = static_cast<u64>(data.size()) * 8;
			message.push_back(0x80);
			while (message.size() % 64 != 56) {
				message.push_back(0);
			}
			for (int shift = 56; shift >= 0; shift -= 8) {
				message.push_back(static_cast<u8>(bits >> shift));
			}
			for (size_t block = 0; block < message.size(); block += 64) {
				u32 w[80];
				for (int i = 0; i < 16; ++i) {
					const u8* p = &message[block + static_cast<size_t>(i) * 4];
					w[i] = (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | u32(p[3]);
				}
				for (int i = 16; i < 80; ++i) {
					w[i] = std::rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
				}
				u32 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
				for (int i = 0; i < 80; ++i) {
					u32 f = 0;
					u32 k = 0;
					if (i < 20) {
						f = (b & c) | (~b & d);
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
					const u32 next = std::rotl(a, 5) + f + e + k + w[i];
					e = d;
					d = c;
					c = std::rotl(b, 30);
					b = a;
					a = next;
				}
				h[0] += a;
				h[1] += b;
				h[2] += c;
				h[3] += d;
				h[4] += e;
			}
			std::array<u8, 20> digest{};
			for (int i = 0; i < 20; ++i) {
				digest[static_cast<size_t>(i)] = static_cast<u8>(h[i / 4] >> (24 - (i % 4) * 8));
			}
			return digest;
		}

		str Base64(std::span<const u8> data) {
			constexpr std::string_view Alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
			str out;
			for (size_t i = 0; i < data.size(); i += 3) {
				const u32 chunk = (u32(data[i]) << 16) | (i + 1 < data.size() ? u32(data[i + 1]) << 8 : 0) | (i + 2 < data.size() ? u32(data[i + 2]) : 0);
				out += Alphabet[(chunk >> 18) & 63];
				out += Alphabet[(chunk >> 12) & 63];
				out += i + 1 < data.size() ? Alphabet[(chunk >> 6) & 63] : '=';
				out += i + 2 < data.size() ? Alphabet[chunk & 63] : '=';
			}
			return out;
		}

		bool SameText(std::string_view a, std::string_view b) {
			if (a.size() != b.size()) {
				return false;
			}
			for (size_t i = 0; i < a.size(); ++i) {
				const char x = a[i] >= 'A' && a[i] <= 'Z' ? static_cast<char>(a[i] - 'A' + 'a') : a[i];
				const char y = b[i] >= 'A' && b[i] <= 'Z' ? static_cast<char>(b[i] - 'A' + 'a') : b[i];
				if (x != y) {
					return false;
				}
			}
			return true;
		}

		std::string_view Trim(std::string_view text) {
			while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
				text.remove_prefix(1);
			}
			while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
				text.remove_suffix(1);
			}
			return text;
		}

		bool ListHas(std::string_view list, std::string_view token) {
			while (!list.empty()) {
				const size_t comma = list.find(',');
				if (SameText(Trim(list.substr(0, comma)), token)) {
					return true;
				}
				list = comma == std::string_view::npos ? std::string_view() : list.substr(comma + 1);
			}
			return false;
		}

		bool ValidUTF8(std::span<const u8> bytes) {
			size_t i = 0;
			while (i < bytes.size()) {
				const u8 lead = bytes[i];
				size_t extra = 0;
				u32 code = 0;
				if (lead < 0x80) {
					++i;
					continue;
				} else if ((lead & 0xE0) == 0xC0) {
					extra = 1;
					code = lead & 0x1F;
				} else if ((lead & 0xF0) == 0xE0) {
					extra = 2;
					code = lead & 0x0F;
				} else if ((lead & 0xF8) == 0xF0) {
					extra = 3;
					code = lead & 0x07;
				} else {
					return false;
				}
				if (i + extra >= bytes.size()) {
					return false;
				}
				for (size_t k = 1; k <= extra; ++k) {
					if ((bytes[i + k] & 0xC0) != 0x80) {
						return false;
					}
					code = (code << 6) | (bytes[i + k] & 0x3F);
				}
				const bool overlong = (extra == 1 && code < 0x80) || (extra == 2 && code < 0x800) || (extra == 3 && code < 0x10000);
				if (overlong || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) {
					return false;
				}
				i += extra + 1;
			}
			return true;
		}

		struct StreamCore final : WebSocketCore, std::enable_shared_from_this<StreamCore> {
			std::unique_ptr<TCPSocket> tcp;
			std::unique_ptr<TLSStream> tls;
			WebSocketURL url;
			str offered;
			str expectedAccept;
			bool requestSent = false;
			bool upgraded = false;
			bool closeSent = false;
			bool abandoned = false;
			std::chrono::steady_clock::time_point closeStarted{};
			Vector<u8> inbox{GetMemoryResource(MemTag::Platform)};
			Vector<u8> outbox{GetMemoryResource(MemTag::Platform)};
			Vector<u8> partial{GetMemoryResource(MemTag::Platform)};
			bool partialText = false;
			bool fragmenting = false;
			std::mt19937 random{std::random_device{}()};

			SocketState StreamState() const {
				if (tls) {
					return tls->GetState();
				}
				return tcp ? tcp->GetState() : SocketState::Failed;
			}

			str StreamError() const {
				if (tls) {
					return tls->GetError();
				}
				return tcp ? tcp->GetError() : str();
			}

			void CloseStream() {
				if (tls) {
					tls->Close();
				}
				if (tcp) {
					tcp->Close();
				}
			}

			void Start(std::span<const str> protocols) {
				for (const str& protocol : protocols) {
					offered += offered.empty() ? protocol : ", " + protocol;
				}
				std::array<u8, 16> nonce{};
				for (u8& byte : nonce) {
					byte = static_cast<u8>(random());
				}
				const str key = Base64(nonce);
				expectedAccept = WebSocketAcceptKey(key);
				const bool defaultPort = url.port == (url.secure ? 443 : 80);
				const str host = url.host.find(':') != str::npos ? "[" + url.host + "]" : url.host;
				str request = std::format("GET {} HTTP/1.1\r\nHost: {}{}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
										  "Sec-WebSocket-Key: {}\r\nSec-WebSocket-Version: 13\r\n",
										  url.target, host, defaultPort ? str() : std::format(":{}", url.port), key);
				if (!offered.empty()) {
					request += std::format("Sec-WebSocket-Protocol: {}\r\n", offered);
				}
				request += "\r\n";
				outbox.assign(request.begin(), request.end());
				if (url.secure) {
					TLSOptions options;
					options.serverName = url.host;
					tls = TLSStream::Connect(url.host, url.port, options);
				} else {
					tcp = TCPSocket::Connect(url.host, url.port);
				}
			}

			void Flush() {
				while (!outbox.empty()) {
					const size_t piece = outbox.size() < SEND_PIECE ? outbox.size() : SEND_PIECE;
					const std::span<const u8> bytes(outbox.data(), piece);
					const size_t sent = tls ? tls->Send(bytes) : tcp->Send(bytes);
					if (sent == 0) {
						return;
					}
					outbox.erase(outbox.begin(), outbox.begin() + static_cast<std::ptrdiff_t>(sent));
				}
			}

			void Frame(Opcode opcode, std::span<const u8> payload) {
				outbox.push_back(static_cast<u8>(0x80 | static_cast<u8>(opcode)));
				if (payload.size() < 126) {
					outbox.push_back(static_cast<u8>(0x80 | payload.size()));
				} else if (payload.size() <= 0xFFFF) {
					outbox.push_back(0x80 | 126);
					outbox.push_back(static_cast<u8>(payload.size() >> 8));
					outbox.push_back(static_cast<u8>(payload.size()));
				} else {
					outbox.push_back(0x80 | 127);
					for (int shift = 56; shift >= 0; shift -= 8) {
						outbox.push_back(static_cast<u8>(static_cast<u64>(payload.size()) >> shift));
					}
				}
				const u32 key = random();
				const u8 mask[4] = {static_cast<u8>(key >> 24), static_cast<u8>(key >> 16), static_cast<u8>(key >> 8), static_cast<u8>(key)};
				outbox.insert(outbox.end(), mask, mask + 4);
				const size_t start = outbox.size();
				outbox.insert(outbox.end(), payload.begin(), payload.end());
				for (size_t i = 0; i < payload.size(); ++i) {
					outbox[start + i] ^= mask[i % 4];
				}
			}

			void SendClose(u16 code, std::string_view reason) {
				if (closeSent) {
					return;
				}
				closeSent = true;
				closeStarted = std::chrono::steady_clock::now();
				Vector<u8> payload{GetMemoryResource(MemTag::Platform)};
				if (code != CLOSE_NO_CODE) {
					payload.push_back(static_cast<u8>(code >> 8));
					payload.push_back(static_cast<u8>(code));
					payload.insert(payload.end(), reason.begin(), reason.begin() + static_cast<std::ptrdiff_t>(reason.size() < 123 ? reason.size() : 123));
				}
				Frame(Opcode::Close, payload);
				Flush();
			}

			void Fail(u16 code, str message) {
				if (upgraded) {
					SendClose(code, {});
				}
				CloseStream();
				Failed(std::move(message));
			}

			bool ReadHandshake() {
				const std::string_view text(reinterpret_cast<const char*>(inbox.data()), inbox.size());
				const size_t end = text.find("\r\n\r\n");
				if (end == std::string_view::npos) {
					if (inbox.size() > MAX_HANDSHAKE) {
						Fail(0, std::format("'{}' answered with a header over 16 KiB", url.text));
					}
					return false;
				}
				std::string_view lines = text.substr(0, end);
				const size_t lineEnd = lines.find("\r\n");
				const std::string_view status = lines.substr(0, lineEnd);
				lines = lineEnd == std::string_view::npos ? std::string_view() : lines.substr(lineEnd + 2);
				const size_t space = status.find(' ');
				const std::string_view code = space == std::string_view::npos ? std::string_view() : status.substr(space + 1, 3);
				bool upgrade = false;
				bool connection = false;
				str accept;
				str chosen;
				while (!lines.empty()) {
					const size_t next = lines.find("\r\n");
					const std::string_view line = lines.substr(0, next);
					lines = next == std::string_view::npos ? std::string_view() : lines.substr(next + 2);
					const size_t colon = line.find(':');
					if (colon == std::string_view::npos) {
						continue;
					}
					const std::string_view name = Trim(line.substr(0, colon));
					const std::string_view value = Trim(line.substr(colon + 1));
					if (SameText(name, "Upgrade")) {
						upgrade = SameText(value, "websocket");
					} else if (SameText(name, "Connection")) {
						connection = ListHas(value, "upgrade");
					} else if (SameText(name, "Sec-WebSocket-Accept")) {
						accept = str(value);
					} else if (SameText(name, "Sec-WebSocket-Protocol")) {
						chosen = str(value);
					}
				}
				if (code != "101" || !upgrade || !connection || accept != expectedAccept) {
					Fail(0, std::format("'{}' refused the WebSocket upgrade ({})", url.text, Trim(status)));
					return false;
				}
				if (!chosen.empty() && !ListHas(offered, chosen)) {
					Fail(0, std::format("'{}' picked protocol '{}' (not offered)", url.text, chosen));
					return false;
				}
				inbox.erase(inbox.begin(), inbox.begin() + static_cast<std::ptrdiff_t>(end + 4));
				upgraded = true;
				Opened(std::move(chosen));
				return true;
			}

			bool ReadFrame() {
				if (inbox.size() < 2) {
					return false;
				}
				const u8 first = inbox[0];
				const u8 second = inbox[1];
				const bool fin = (first & 0x80) != 0;
				const Opcode opcode = static_cast<Opcode>(first & 0x0F);
				u64 length = second & 0x7F;
				size_t header = 2;
				if ((first & 0x70) != 0 || (second & 0x80) != 0) {
					Fail(CLOSE_PROTOCOL, std::format("'{}' sent a frame a client can't take", url.text));
					return false;
				}
				if (length == 126) {
					if (inbox.size() < 4) {
						return false;
					}
					length = (u64(inbox[2]) << 8) | inbox[3];
					header = 4;
				} else if (length == 127) {
					if (inbox.size() < 10) {
						return false;
					}
					length = 0;
					for (size_t i = 2; i < 10; ++i) {
						length = (length << 8) | inbox[i];
					}
					header = 10;
				}
				const bool control = static_cast<u8>(opcode) >= 8;
				if (control && (!fin || length > 125)) {
					Fail(CLOSE_PROTOCOL, std::format("'{}' sent a control frame fragmented or over 125 B", url.text));
					return false;
				}
				if (!control && partial.size() + length > MAX_WEB_SOCKET_MESSAGE) {
					Fail(CLOSE_TOO_BIG, std::format("'{}' sent a message over 16 MiB", url.text));
					return false;
				}
				if (inbox.size() < header + length) {
					return false;
				}
				const std::span<const u8> payload(inbox.data() + header, static_cast<size_t>(length));
				bool keepReading = true;
				switch (opcode) {
				case Opcode::Text:
				case Opcode::Binary:
					if (fragmenting) {
						Fail(CLOSE_PROTOCOL, std::format("'{}' started a message inside another", url.text));
						return false;
					}
					fragmenting = true;
					partialText = opcode == Opcode::Text;
					partial.assign(payload.begin(), payload.end());
					break;
				case Opcode::Continuation:
					if (!fragmenting) {
						Fail(CLOSE_PROTOCOL, std::format("'{}' continued no message", url.text));
						return false;
					}
					partial.insert(partial.end(), payload.begin(), payload.end());
					break;
				case Opcode::Ping:
					Frame(Opcode::Pong, payload);
					Flush();
					break;
				case Opcode::Pong:
					break;
				case Opcode::Close: {
					const u16 code = payload.size() >= 2 ? static_cast<u16>((payload[0] << 8) | payload[1]) : CLOSE_NO_CODE;
					const str reason(payload.size() > 2 ? std::string_view(reinterpret_cast<const char*>(payload.data() + 2), payload.size() - 2) : std::string_view());
					SendClose(code, {});
					CloseStream();
					Ended(code, reason);
					keepReading = false;
					break;
				}
				default:
					Fail(CLOSE_PROTOCOL, std::format("'{}' sent an unknown opcode", url.text));
					return false;
				}
				inbox.erase(inbox.begin(), inbox.begin() + static_cast<std::ptrdiff_t>(header + length));
				if (keepReading && fin && !control && (opcode == Opcode::Continuation || opcode == Opcode::Text || opcode == Opcode::Binary)) {
					fragmenting = false;
					if (partialText && !ValidUTF8(partial)) {
						Fail(CLOSE_BAD_TEXT, std::format("'{}' sent text that isn't UTF-8", url.text));
						return false;
					}
					WebSocketMessage message;
					message.bytes = std::move(partial);
					message.text = partialText;
					partial = Vector<u8>{GetMemoryResource(MemTag::Platform)};
					Received(std::move(message));
				}
				return keepReading && state != SocketState::Closed && state != SocketState::Failed;
			}

			void Pump(bool, bool) override {
				const SocketState stream = StreamState();
				if (state == SocketState::Closed || state == SocketState::Failed) {
					if (stream == SocketState::Open) {
						Flush();
					}
					return;
				}
				if (stream == SocketState::Connecting) {
					return;
				}
				if (stream != SocketState::Open) {
					if (closeSent) {
						Ended(CLOSE_ABNORMAL, {});
						return;
					}
					const str reason = StreamError();
					Failed(std::format("connection to '{}' ended{}{}", url.text, reason.empty() ? "" : ": ", reason));
					return;
				}
				Flush();
				u8 buffer[16 * 1024];
				for (;;) {
					const size_t read = tls ? tls->Receive(buffer) : tcp->Receive(buffer);
					if (read == 0) {
						break;
					}
					inbox.insert(inbox.end(), buffer, buffer + read);
				}
				if (!upgraded && !ReadHandshake()) {
					return;
				}
				while (ReadFrame()) {
				}
				if (closeSent && state == SocketState::Open &&
					std::chrono::steady_clock::now() - closeStarted > std::chrono::duration<f64>(CLOSE_SECONDS)) {
					CloseStream();
					Ended(CLOSE_NO_CODE, {});
				}
			}

			bool Lingering() override {
				if (state == SocketState::Closed || state == SocketState::Failed) {
					return false;
				}
				return std::chrono::steady_clock::now() - closeStarted < std::chrono::duration<f64>(CLOSE_SECONDS);
			}

			bool Send(std::span<const u8> bytes, bool text) override {
				if (outbox.size() + bytes.size() > MAX_UNSENT) {
					return false;
				}
				Frame(text ? Opcode::Text : Opcode::Binary, bytes);
				Flush();
				return true;
			}

			void Close(u16 code, std::string_view reason) override {
				if (state == SocketState::Connecting) {
					CloseStream();
					Ended(code, str(reason));
					return;
				}
				if (state == SocketState::Open) {
					SendClose(code, reason);
				}
			}

			void Abandon() override {
				if (abandoned) {
					return;
				}
				abandoned = true;
				if (state == SocketState::Open && !closeSent) {
					SendClose(CLOSE_NORMAL, {});
				}
				if (state == SocketState::Open) {
					Dispatcher::Linger(shared_from_this());
				} else if (state == SocketState::Connecting) {
					CloseStream();
				}
			}
		};

	} // anonymous namespace

	str WebSocketAcceptKey(std::string_view key) {
		const str joined = str(key) + str(AcceptGuid);
		return Base64(SHA1({reinterpret_cast<const u8*>(joined.data()), joined.size()}));
	}

	std::shared_ptr<WebSocketCore> ConnectStreamWebSocket(const WebSocketURL& url, std::span<const str> protocols) {
		auto core = std::make_shared<StreamCore>();
		core->url = url;
		core->Start(protocols);
		return core;
	}

} // namespace Shalltear::Net
