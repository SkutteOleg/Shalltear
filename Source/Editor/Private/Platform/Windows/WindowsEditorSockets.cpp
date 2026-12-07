#include "Platform/EditorPlatform.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <format>

namespace Shalltear::EditorPlatform {

	namespace {

		constexpr DWORD SEND_TIMEOUT_MS = 10000;

		bool StartWinsock() {
			static const bool started = [] {
				WSADATA data;
				return ::WSAStartup(MAKEWORD(2, 2), &data) == 0;
			}();
			return started;
		}

		SOCKET ToSocket(i64 handle) {
			return static_cast<SOCKET>(handle);
		}

		bool Readable(SOCKET socket, u32 timeoutMs) {
			fd_set set;
			FD_ZERO(&set);
			FD_SET(socket, &set);
			timeval wait{static_cast<long>(timeoutMs / 1000), static_cast<long>((timeoutMs % 1000) * 1000)};
			return ::select(0, &set, nullptr, nullptr, &wait) > 0;
		}

	} // anonymous namespace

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

	bool ListenLocal(u16 port, i64& outListener, u16& outPort, str& outError) {
		if (!StartWinsock()) {
			outError = "Winsock didn't start";
			return false;
		}
		// not inherited by children (listener would outlive Stop)
		const SOCKET handle = ::WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_NO_HANDLE_INHERIT);
		if (handle == INVALID_SOCKET) {
			outError = std::format("no socket ({})", ::WSAGetLastError());
			return false;
		}
		BOOL exclusive = TRUE;
		::setsockopt(handle, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_port = ::htons(port);
		address.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
		if (::bind(handle, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 || ::listen(handle, SOMAXCONN) != 0) {
			outError = std::format("couldn't listen on 127.0.0.1:{} ({})", port, ::WSAGetLastError());
			::closesocket(handle);
			return false;
		}
		int size = sizeof(address);
		::getsockname(handle, reinterpret_cast<sockaddr*>(&address), &size);
		outPort = ::ntohs(address.sin_port);
		outListener = static_cast<i64>(handle);
		return true;
	}

	bool AcceptLocal(i64 listener, i64& outClient, u32 timeoutMs) {
		if (!Readable(ToSocket(listener), timeoutMs)) {
			return false;
		}
		const SOCKET client = ::accept(ToSocket(listener), nullptr, nullptr);
		if (client == INVALID_SOCKET) {
			return false;
		}
		::SetHandleInformation(reinterpret_cast<HANDLE>(client), HANDLE_FLAG_INHERIT, 0);
		const DWORD timeout = SEND_TIMEOUT_MS;
		::setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
		outClient = static_cast<i64>(client);
		return true;
	}

	SocketRead ReceiveLocal(i64 socket, char* buffer, u32 capacity, u32 timeoutMs, u32& outCount) {
		outCount = 0;
		if (!Readable(ToSocket(socket), timeoutMs)) {
			return SocketRead::Timeout;
		}
		const int got = ::recv(ToSocket(socket), buffer, static_cast<int>(capacity), 0);
		if (got <= 0) {
			return SocketRead::Closed;
		}
		outCount = static_cast<u32>(got);
		return SocketRead::Data;
	}

	bool SendLocal(i64 socket, std::string_view bytes) {
		size_t sent = 0;
		while (sent < bytes.size()) {
			const int chunk = static_cast<int>(std::min<size_t>(bytes.size() - sent, size_t(1) << 20));
			const int done = ::send(ToSocket(socket), bytes.data() + sent, chunk, 0);
			if (done <= 0) {
				return false;
			}
			sent += static_cast<size_t>(done);
		}
		return true;
	}

	void CloseLocal(i64 socket) {
		::closesocket(ToSocket(socket));
	}

} // namespace Shalltear::EditorPlatform
