#include "SocketBackend.h"

#include <arpa/inet.h>
#include <netinet/in.h>

namespace Shalltear::Net::SocketBackend {

	bool ParseIP(std::string_view text, Address& out) {
		const str copy(text);
		Address parsed;
		if (::inet_pton(AF_INET, copy.c_str(), parsed.bytes) == 1) {
			parsed.v6 = false;
		} else if (::inet_pton(AF_INET6, copy.c_str(), parsed.bytes) == 1) {
			parsed.v6 = true;
		} else {
			return false;
		}
		parsed.port = out.port;
		out = parsed;
		return true;
	}

	str FormatIP(const Address& address) {
		char buffer[INET6_ADDRSTRLEN] = {};
		if (!::inet_ntop(address.v6 ? AF_INET6 : AF_INET, address.bytes, buffer, sizeof(buffer))) {
			return {};
		}
		return str(buffer);
	}

} // namespace Shalltear::Net::SocketBackend
