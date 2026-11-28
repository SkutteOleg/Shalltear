#pragma once

#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include "BuildIssueActions.h"
#include "Android/AndroidKeystore.h"

#include <string_view>

namespace Shalltear::AndroidKeyFlow {

	inline constexpr std::string_view EnterPasswordAction = "android-enter-key-password";
	inline constexpr std::string_view CreateKeystoreAction = "android-create-keystore";

	SHALLTEAR_EDITOR_API void AskPassword(const BuildIssueActions::Request& request);
	SHALLTEAR_EDITOR_API void AskNewKeystore(const BuildIssueActions::Request& request);

	SHALLTEAR_EDITOR_API bool StartCreate(const str& projectPath, const str& profile, AndroidKeystore::CreateDesc desc, str& error);
	SHALLTEAR_EDITOR_API void Pump();
	SHALLTEAR_EDITOR_API bool IsBusy();
	SHALLTEAR_EDITOR_API const str& GetLastError();
	SHALLTEAR_EDITOR_API void Shutdown();

} // namespace Shalltear::AndroidKeyFlow
