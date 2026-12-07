#include "WebSocketBackend.h"

#include <charconv>
#include <format>

namespace Shalltear::Net {

	namespace {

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

		// URL didn't parse -> Failed at next Dispatch
		struct RefusedCore final : WebSocketCore {
			explicit RefusedCore(str message) : _message(std::move(message)) {}

			void Pump(bool, bool) override {
				if (!_message.empty()) {
					Failed(std::move(_message));
					_message.clear();
				}
			}

			bool Send(std::span<const u8>, bool) override { return false; }
			void Close(u16, std::string_view) override {}
			void Abandon() override {}
		private:
			str _message;
		};

	} // anonymous namespace

	bool ParseWebSocketURL(std::string_view url, WebSocketURL& out, str& error) {
		out = {};
		out.text = str(url);
		const size_t scheme = url.find("://");
		if (scheme == std::string_view::npos) {
			error = std::format("'{}' isn't a WebSocket URL (ws:// or wss://)", url);
			return false;
		}
		const std::string_view name = url.substr(0, scheme);
		if (SameText(name, "wss")) {
			out.secure = true;
		} else if (!SameText(name, "ws")) {
			error = std::format("'{}' isn't a WebSocket URL (ws:// or wss://)", url);
			return false;
		}
		std::string_view rest = url.substr(scheme + 3);
		const size_t slash = rest.find_first_of("/?");
		std::string_view authority = rest.substr(0, slash);
		out.target = slash == std::string_view::npos ? str("/") : str(rest.substr(slash));
		if (!out.target.empty() && out.target.front() == '?') {
			out.target.insert(out.target.begin(), '/');
		}
		if (const size_t fragment = out.target.find('#'); fragment != str::npos) {
			out.target.resize(fragment);
		}
		out.port = out.secure ? 443 : 80;
		std::string_view host = authority;
		if (!authority.empty() && authority.front() == '[') {
			const size_t close = authority.find(']');
			if (close == std::string_view::npos) {
				error = std::format("'{}' has an unclosed IPv6 address", url);
				return false;
			}
			host = authority.substr(1, close - 1);
			authority = authority.substr(close + 1);
		} else {
			const size_t colon = authority.rfind(':');
			host = authority.substr(0, colon);
			authority = colon == std::string_view::npos ? std::string_view() : authority.substr(colon);
		}
		if (!authority.empty()) {
			if (authority.front() != ':') {
				error = std::format("'{}' has text after its host", url);
				return false;
			}
			const std::string_view digits = authority.substr(1);
			u32 port = 0;
			const auto [end, code] = std::from_chars(digits.data(), digits.data() + digits.size(), port);
			if (code != std::errc() || end != digits.data() + digits.size() || port == 0 || port > 65535) {
				error = std::format("'{}' has a bad port", url);
				return false;
			}
			out.port = static_cast<u16>(port);
		}
		if (host.empty()) {
			error = std::format("'{}' has no host", url);
			return false;
		}
		out.host = str(host);
		return true;
	}

	void WebSocketCore::Emit(WebSocketEvent event) {
		const WebSocketCallback call = callback;
		if (call) {
			call(event);
		}
	}

	void WebSocketCore::Opened(str chosenProtocol) {
		if (state != SocketState::Connecting) {
			return;
		}
		state = SocketState::Open;
		protocol = std::move(chosenProtocol);
		Emit(WebSocketEvent::Opened);
	}

	void WebSocketCore::Received(WebSocketMessage message) {
		if (state != SocketState::Open) {
			return;
		}
		received.push_back(std::move(message));
		Emit(WebSocketEvent::Message);
	}

	void WebSocketCore::Ended(u16 code, str reason) {
		if (state == SocketState::Closed || state == SocketState::Failed) {
			return;
		}
		state = SocketState::Closed;
		closeCode = code;
		closeReason = std::move(reason);
		Emit(WebSocketEvent::Closed);
	}

	void WebSocketCore::Failed(str message) {
		if (state == SocketState::Closed || state == SocketState::Failed) {
			return;
		}
		state = SocketState::Failed;
		error = std::move(message);
		Emit(WebSocketEvent::Failed);
	}

	bool WebSocketCore::TakeMessage(WebSocketMessage& out) {
		if (receivedHead >= received.size()) {
			return false;
		}
		out = std::move(received[receivedHead++]);
		if (receivedHead == received.size()) {
			received.clear();
			receivedHead = 0;
		}
		return true;
	}

	WebSocket::WebSocket(std::shared_ptr<WebSocketCore> core) : _core(std::move(core)) {
	}

	WebSocket::~WebSocket() {
		if (_core) {
			_core->callback = nullptr;
			_core->Abandon();
		}
	}

	std::unique_ptr<WebSocket> WebSocket::Connect(std::string_view url, std::span<const str> protocols) {
		WebSocketURL parsed;
		str error;
		std::shared_ptr<WebSocketCore> core;
		if (!ParseWebSocketURL(url, parsed, error)) {
			core = std::make_shared<RefusedCore>(std::move(error));
		} else if (!WebSocketBackend::IsAvailable()) {
			core = std::make_shared<RefusedCore>(str("no WebSocket client on this platform"));
		} else {
			core = WebSocketBackend::Connect(parsed, protocols);
		}
		Dispatcher::Watch(core);
		return std::make_unique<WebSocket>(std::move(core));
	}

	bool WebSocket::IsAvailable() {
		return WebSocketBackend::IsAvailable();
	}

	SocketState WebSocket::GetState() const {
		return _core->state;
	}

	bool WebSocket::SendText(std::string_view text) {
		return _core->state == SocketState::Open && _core->Send({reinterpret_cast<const u8*>(text.data()), text.size()}, true);
	}

	bool WebSocket::SendBytes(std::span<const u8> bytes) {
		return _core->state == SocketState::Open && _core->Send(bytes, false);
	}

	bool WebSocket::Receive(WebSocketMessage& out) {
		return _core->TakeMessage(out);
	}

	void WebSocket::Close(u16 code, std::string_view reason) {
		_core->Close(code, reason);
	}

	u16 WebSocket::GetCloseCode() const {
		return _core->closeCode;
	}

	str WebSocket::GetCloseReason() const {
		return _core->closeReason;
	}

	str WebSocket::GetError() const {
		return _core->error;
	}

	str WebSocket::GetProtocol() const {
		return _core->protocol;
	}

	void WebSocket::SetCallback(WebSocketCallback callback) {
		_core->callback = std::move(callback);
	}

} // namespace Shalltear::Net
