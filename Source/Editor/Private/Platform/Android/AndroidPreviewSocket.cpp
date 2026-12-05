#include "Platform/PreviewSocket.h"

namespace Shalltear::EditorPlatform::PreviewSocket {

	Handle ListenLoopback(u16& outPort) {
		outPort = 0;
		return INVALID;
	}

	Handle AcceptWithTimeout(Handle, i32) {
		return INVALID;
	}

	i32 Receive(Handle, std::span<u8>) {
		return -1;
	}

	bool SendAll(Handle, std::span<const u8>) {
		return false;
	}

	void Close(Handle) {
	}

} // namespace Shalltear::EditorPlatform::PreviewSocket
