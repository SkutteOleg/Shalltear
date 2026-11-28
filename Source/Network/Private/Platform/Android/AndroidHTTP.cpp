#include "HTTPBackend.h"

namespace Shalltear::Net::HTTPBackend {

	bool IsAvailable() {
		return false;
	}

	void Perform(const HTTP::Request&, HTTP::Response& response, Control&) {
		response.error = "no HTTP backend on this system";
	}

} // namespace Shalltear::Net::HTTPBackend
