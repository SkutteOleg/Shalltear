#pragma once

#include "NetworkInternal.h"

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"
#include "Shalltear/Network/WebSocket.h"

#include <memory>
#include <span>
#include <string_view>

namespace Shalltear::Net {

	inline constexpr size_t MAX_WEB_SOCKET_MESSAGE = 16u << 20;

	struct WebSocketURL {
		bool secure = false;
		str host;
		u16 port = 0;
		// path + query, "/" when URL has neither
		str target;
		str text;
	};

	bool ParseWebSocketURL(std::string_view url, WebSocketURL& out, str& error);

	// main thread only (Pump called from Dispatch, events emitted there)
	struct WebSocketCore : WatchedCore {
		SocketBackend::Handle PollHandle() override { return SocketBackend::INVALID; }

		virtual bool Send(std::span<const u8> bytes, bool text) = 0;
		virtual void Close(u16 code, std::string_view reason) = 0;
		// owner gone: no callback after, a pending close may still finish
		virtual void Abandon() = 0;

		void Opened(str chosenProtocol);
		void Received(WebSocketMessage message);
		void Ended(u16 code, str reason);
		void Failed(str message);
		bool TakeMessage(WebSocketMessage& out);

		SocketState state = SocketState::Connecting;
		str error;
		str protocol;
		str closeReason;
		u16 closeCode = 0;
		WebSocketCallback callback;
		Vector<WebSocketMessage> received{GetMemoryResource(MemTag::Platform)};
		size_t receivedHead = 0;
	private:
		void Emit(WebSocketEvent event);
	};

	std::shared_ptr<WebSocketCore> ConnectStreamWebSocket(const WebSocketURL& url, std::span<const str> protocols);
	SHALLTEAR_NETWORK_API str WebSocketAcceptKey(std::string_view key);

	namespace WebSocketBackend {
		bool IsAvailable();
		std::shared_ptr<WebSocketCore> Connect(const WebSocketURL& url, std::span<const str> protocols);
	} // namespace WebSocketBackend

} // namespace Shalltear::Net
