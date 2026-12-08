#include "Platform/EditorPlatform.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <format>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace Shalltear::EditorPlatform {

	namespace {

#ifdef MSG_NOSIGNAL
		constexpr int SEND_FLAGS = MSG_NOSIGNAL;
#else
		constexpr int SEND_FLAGS = 0;
#endif

		void ConfigureSocket(int handle) {
			::fcntl(handle, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
			const int one = 1;
			::setsockopt(handle, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
		}

		bool WaitFor(int handle, short events, u32 timeoutMs) {
			pollfd entry{handle, events, 0};
			int ready = 0;
			do {
				ready = ::poll(&entry, 1, static_cast<int>(timeoutMs));
			} while (ready < 0 && errno == EINTR);
			return ready > 0 && (entry.revents & POLLNVAL) == 0;
		}

	} // anonymous namespace

	bool ProbeLocalPort(u16 port, std::string_view request, str& reply, u32 timeoutMs) {
		reply.clear();
		const int handle = ::socket(AF_INET, SOCK_STREAM, 0);
		if (handle < 0) {
			return false;
		}
		ConfigureSocket(handle);
		::fcntl(handle, F_SETFL, ::fcntl(handle, F_GETFL, 0) | O_NONBLOCK);
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_port = htons(port);
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		bool connected = ::connect(handle, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0;
		if (!connected && errno == EINPROGRESS && WaitFor(handle, POLLOUT, timeoutMs)) {
			int failure = 0;
			socklen_t size = sizeof(failure);
			connected = ::getsockopt(handle, SOL_SOCKET, SO_ERROR, &failure, &size) == 0 && failure == 0;
		}
		if (connected && !request.empty() && ::send(handle, request.data(), request.size(), SEND_FLAGS) == static_cast<ssize_t>(request.size())) {
			char buffer[256];
			while (reply.size() < sizeof(buffer) && WaitFor(handle, POLLIN, timeoutMs)) {
				const ssize_t got = ::recv(handle, buffer, sizeof(buffer) - reply.size(), 0);
				if (got <= 0) {
					break;
				}
				reply.append(buffer, static_cast<size_t>(got));
			}
		}
		::close(handle);
		return connected;
	}

	bool ListenLocal(u16 port, i64& outListener, u16& outPort, str& outError) {
		// not inherited by children (listener would outlive Stop)
		const int handle = ::socket(AF_INET, SOCK_STREAM, 0);
		if (handle < 0) {
			outError = std::format("no socket ({})", std::strerror(errno));
			return false;
		}
		ConfigureSocket(handle);
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_port = htons(port);
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		if (::bind(handle, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 || ::listen(handle, SOMAXCONN) != 0) {
			outError = std::format("couldn't listen on 127.0.0.1:{} ({})", port, std::strerror(errno));
			::close(handle);
			return false;
		}
		socklen_t size = sizeof(address);
		::getsockname(handle, reinterpret_cast<sockaddr*>(&address), &size);
		outPort = ntohs(address.sin_port);
		outListener = handle;
		return true;
	}

	bool AcceptLocal(i64 listener, i64& outClient, u32 timeoutMs) {
		if (!WaitFor(static_cast<int>(listener), POLLIN, timeoutMs)) {
			return false;
		}
		const int client = ::accept(static_cast<int>(listener), nullptr, nullptr);
		if (client < 0) {
			return false;
		}
		ConfigureSocket(client);
		timeval timeout{10, 0};
		::setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
		outClient = client;
		return true;
	}

	SocketRead ReceiveLocal(i64 socket, char* buffer, u32 capacity, u32 timeoutMs, u32& outCount) {
		outCount = 0;
		if (!WaitFor(static_cast<int>(socket), POLLIN, timeoutMs)) {
			return SocketRead::Timeout;
		}
		const ssize_t got = ::recv(static_cast<int>(socket), buffer, capacity, 0);
		if (got <= 0) {
			return SocketRead::Closed;
		}
		outCount = static_cast<u32>(got);
		return SocketRead::Data;
	}

	bool SendLocal(i64 socket, std::string_view bytes) {
		size_t sent = 0;
		while (sent < bytes.size()) {
			const ssize_t done = ::send(static_cast<int>(socket), bytes.data() + sent, std::min<size_t>(bytes.size() - sent, size_t(1) << 20), SEND_FLAGS);
			if (done <= 0) {
				if (done < 0 && errno == EINTR) {
					continue;
				}
				return false;
			}
			sent += static_cast<size_t>(done);
		}
		return true;
	}

	void CloseLocal(i64 socket) {
		::close(static_cast<int>(socket));
	}

} // namespace Shalltear::EditorPlatform
