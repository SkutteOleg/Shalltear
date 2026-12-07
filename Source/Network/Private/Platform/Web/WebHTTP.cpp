#include "HTTPBackend.h"

namespace Shalltear::Net::HTTPBackend {

	bool IsAvailable() {
		return false;
	}

	void Perform(const HTTP::Request&, HTTP::Response&, Control&) {
	}

} // namespace Shalltear::Net::HTTPBackend
