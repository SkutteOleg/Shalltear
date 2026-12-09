#pragma once

#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/BuildPipeline.h"

#include <string_view>

namespace Shalltear {

	namespace iOSPackaging {

		str BuildInfoPlist(std::string_view displayName, std::string_view executableName, std::string_view bundleId,
						   std::string_view version, u32 buildNumber, std::string_view minimumVersion,
						   std::string_view orientation, bool hasIcon);

		bool ExtractEntitlementsFromProfilePlist(std::string_view cmsPlist, str& outEntitlementsPlist);

		bool PackageIpa(const str& appBundlePath, const str& ipaOutputPath, str& outError);

		BuildStepStatus RunPackageStep(BuildContext& context);

	} // namespace iOSPackaging

} // namespace Shalltear
