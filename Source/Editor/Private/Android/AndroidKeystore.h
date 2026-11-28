#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include "Android/AndroidSigning.h"
#include "Targets/AndroidTarget.h"

#include <span>
#include <string_view>

namespace Shalltear::AndroidKeystore {

	inline constexpr u32 MIN_PASSWORD_LENGTH = 6;
	inline constexpr u32 DEFAULT_VALIDITY_YEARS = 25;

	enum class Format : u8 {
		Unknown,
		PKCS12,
		JavaKeyStore
	};

	struct Contents {
		Format format = Format::Unknown;
		Vector<str> aliases;
		// false when an encrypted part may list more
		bool complete = false;
	};

	// private key aliases readable with no password (PKCS #12 key bags, JKS)
	SHALLTEAR_EDITOR_API bool ReadAliases(std::span<const u8> bytes, Contents& out, str& error);
	SHALLTEAR_EDITOR_API bool ReadAliasesFromFile(const str& path, Contents& out, str& error);

	// aliases compared without case (as in the JDK's stores)
	SHALLTEAR_EDITOR_API bool HasAlias(const Contents& contents, std::string_view alias);

	struct CreateDesc {
		str keystore;
		str alias;
		str password;
		u32 validityYears = DEFAULT_VALIDITY_YEARS;
		str ownerName;
		str organization;
	};

	SHALLTEAR_EDITOR_API str CheckCreateDesc(const CreateDesc& desc, std::string_view repeated);

	SHALLTEAR_EDITOR_API str MakeDistinguishedName(std::string_view ownerName, std::string_view organization);

	SHALLTEAR_EDITOR_API AndroidSigning::Command MakeCreateCommand(const AndroidTools& tools, const CreateDesc& desc);

} // namespace Shalltear::AndroidKeystore
