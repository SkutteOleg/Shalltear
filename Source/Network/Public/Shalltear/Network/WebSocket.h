#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"
#include "Shalltear/Network/NetworkAPI.h"
#include "Shalltear/Network/Socket.h"

#include <functional>
#include <memory>
#include <span>
#include <string_view>

namespace Shalltear::Net {

	enum class WebSocketEvent : u8 {
		Opened,
		Message,
		Closed,
		Failed,
	};

	// invoked from Dispatch (never from network thread)
	using WebSocketCallback = std::function<void(WebSocketEvent event)>;

	struct WebSocketMessage {
		Vector<u8> bytes{GetMemoryResource(MemTag::Platform)};
		// UTF-8 when true
		bool text = false;
	};

	struct WebSocketCore;

	class SHALLTEAR_NETWORK_API WebSocket {
	public:
		explicit WebSocket(std::shared_ptr<WebSocketCore> core);
		// closes with 1000, no callback after
		~WebSocket();
		WebSocket(const WebSocket&) = delete;
		WebSocket& operator=(const WebSocket&) = delete;

		// ws:// or wss://, opened in background
		static std::unique_ptr<WebSocket> Connect(std::string_view url, std::span<const str> protocols = {});
		static bool IsAvailable();

		// Connecting during upgrade
		SocketState GetState() const;
		// false unless Open, or past 16 MiB unsent
		bool SendText(std::string_view text);
		bool SendBytes(std::span<const u8> bytes);
		// oldest whole message, false when none is waiting
		bool Receive(WebSocketMessage& out);
		void Close(u16 code = 1000, std::string_view reason = {});

		// once Closed, 1005 when peer sent no code
		u16 GetCloseCode() const;
		str GetCloseReason() const;
		str GetError() const;
		// empty when server picked none
		str GetProtocol() const;
		void SetCallback(WebSocketCallback callback);
	private:
		std::shared_ptr<WebSocketCore> _core;
	};

} // namespace Shalltear::Net
