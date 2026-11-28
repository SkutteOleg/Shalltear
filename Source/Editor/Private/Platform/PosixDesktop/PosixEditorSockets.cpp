#include "Platform/EditorPlatform.h"

#include <cerrno>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace Shalltear::EditorPlatform {

	namespace {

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
		if (connected && !request.empty() && ::send(handle, request.data(), request.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(request.size())) {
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

} // namespace Shalltear::EditorPlatform
