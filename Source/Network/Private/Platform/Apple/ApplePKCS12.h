#pragma once

#include "Shalltear/Core/Types.h"

#include <span>
#include <string_view>
#include <vector>

namespace Shalltear::Net::TLSBackend {

	struct ParsedPKCS12 {
		std::vector<std::vector<u8>> certsDer;
		std::vector<u8> keyDer;
		str keyPassword;
	};

	bool ParsePKCS12Buffer(std::span<const u8> pfx, std::string_view password, ParsedPKCS12& out, str& error);

} // namespace Shalltear::Net::TLSBackend
