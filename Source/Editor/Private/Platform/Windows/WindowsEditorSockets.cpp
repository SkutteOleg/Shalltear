#include "Platform/EditorPlatform.h"

#include <winsock2.h>
#include <ws2tcpip.h>

namespace Shalltear::EditorPlatform {

	bool ProbeLocalPort(u16 port, std::string_view request, str& reply, u32 timeoutMs) {
		reply.clear();
		WSADATA data;
		if (::WSAStartup(MAKEWORD(2, 2), &data) != 0) {
			return false;
		}
		bool connected = false;
		const SOCKET handle = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (handle != INVALID_SOCKET) {
			u_long nonBlocking = 1;
			::ioctlsocket(handle, FIONBIO, &nonBlocking);
			sockaddr_in address{};
			address.sin_family = AF_INET;
			address.sin_port = ::htons(port);
			address.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
			::connect(handle, reinterpret_cast<const sockaddr*>(&address), sizeof(address));
			fd_set writable;
			fd_set failed;
			FD_ZERO(&writable);
			FD_ZERO(&failed);
			FD_SET(handle, &writable);
			FD_SET(handle, &failed);
			timeval wait{static_cast<long>(timeoutMs / 1000), static_cast<long>((timeoutMs % 1000) * 1000)};
			connected = ::select(0, nullptr, &writable, &failed, &wait) > 0 && FD_ISSET(handle, &writable);
			if (connected && !request.empty()) {
				u_long blocking = 0;
				::ioctlsocket(handle, FIONBIO, &blocking);
				const DWORD timeout = timeoutMs;
				::setsockopt(handle, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
				::setsockopt(handle, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
				if (::send(handle, request.data(), static_cast<int>(request.size()), 0) == static_cast<int>(request.size())) {
					char buffer[256];
					while (reply.size() < sizeof(buffer)) {
						const int got = ::recv(handle, buffer, static_cast<int>(sizeof(buffer) - reply.size()), 0);
						if (got <= 0) {
							break;
						}
						reply.append(buffer, static_cast<size_t>(got));
					}
				}
			}
			::closesocket(handle);
		}
		::WSACleanup();
		return connected;
	}

} // namespace Shalltear::EditorPlatform
