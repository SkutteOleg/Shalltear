#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <span>
#include <string_view>

namespace Shalltear::AppleSigning {

	struct SigningIdentity {
		str name;
		str thumbprint;
	};

	struct ProvisioningProfileInfo {
		str path;
		str name;
		str teamId;
		str teamName;
		str appIdPrefix;
		str bundleIdPattern;
		str expirationDate;
		i64 expirationUnix = 0;
		bool expired = false;
		Vector<str> certificateThumbprints{GetMemoryResource(MemTag::Editor)};
	};

	SHALLTEAR_EDITOR_API void ParseSigningIdentities(std::string_view securityOutput, Vector<SigningIdentity>& out);

	SHALLTEAR_EDITOR_API bool ExtractPlistFromProvisioningData(std::string_view bytes, std::string_view& outPlist);

	SHALLTEAR_EDITOR_API bool ParseProvisioningProfilePlist(std::string_view plist, const str& path,
															ProvisioningProfileInfo& out, i64 nowUnixSeconds = 0);

	SHALLTEAR_EDITOR_API bool LoadProvisioningProfileFile(const str& path, ProvisioningProfileInfo& out,
														  i64 nowUnixSeconds = 0);

	SHALLTEAR_EDITOR_API i32 BundleIdMatchScore(std::string_view bundleId, std::string_view pattern);

	SHALLTEAR_EDITOR_API bool ChooseMatchingProfile(std::span<const ProvisioningProfileInfo> profiles,
													std::string_view bundleId, std::string_view teamId,
													ProvisioningProfileInfo& out);

	SHALLTEAR_EDITOR_API bool ChooseMatchingIdentity(std::span<const SigningIdentity> identities,
													 const ProvisioningProfileInfo* profile,
													 bool preferDevelopment, SigningIdentity& out);

	SHALLTEAR_EDITOR_API str FormatProfileLabel(const ProvisioningProfileInfo& profile);

	SHALLTEAR_EDITOR_API str GetPrimaryProvisioningProfileFolder();

	SHALLTEAR_EDITOR_API void ListSigningIdentities(Vector<SigningIdentity>& out);

	SHALLTEAR_EDITOR_API void ListInstalledProvisioningProfiles(Vector<ProvisioningProfileInfo>& out);

} // namespace Shalltear::AppleSigning
