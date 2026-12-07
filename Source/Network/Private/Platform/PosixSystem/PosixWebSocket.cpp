#include "WebSocketBackend.h"

namespace Shalltear::Net::WebSocketBackend {

	bool IsAvailable() {
		return true;
	}

	std::shared_ptr<WebSocketCore> Connect(const WebSocketURL& url, std::span<const str> protocols) {
		return ConnectStreamWebSocket(url, protocols);
	}

} // namespace Shalltear::Net::WebSocketBackend
