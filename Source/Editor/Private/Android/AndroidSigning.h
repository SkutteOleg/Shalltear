#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/EditorAPI.h"

#include "Targets/AndroidTarget.h"

#include <string_view>

namespace Shalltear::AndroidSigning {

	inline constexpr std::string_view DebugAlias = "androiddebugkey";
	inline constexpr std::string_view DebugPassword = "android";

	struct Key {
		str keystore;
		str alias;
		str storePassword;
		str keyPassword;
		bool debug = false;
	};

	// passwords in variables only, never in commandLine
	struct Command {
		str commandLine;
		Vector<ChildVariable> variables;
	};

	SHALLTEAR_EDITOR_API str GetDebugKeystorePath();

	SHALLTEAR_EDITOR_API Key MakeDebugKey(const str& keystore);

	SHALLTEAR_EDITOR_API str GetKeystorePath(const str& projectPath, const ResolvedProfile& profile);

	SHALLTEAR_EDITOR_API bool ResolveKey(const str& projectPath, const ResolvedProfile& profile, Key& out, str& error);

	enum class PasswordSource : u8 {
		DebugKey,
		Environment,
		Remembered,
		Missing
	};

	SHALLTEAR_EDITOR_API PasswordSource GetPasswordSource(const str& projectPath, const ResolvedProfile& profile);

	// typed in this editor, held in memory until it closes (never written)
	SHALLTEAR_EDITOR_API void RememberPasswords(const str& keystore, const str& alias, str storePassword, str keyPassword);
	SHALLTEAR_EDITOR_API bool ForgetPasswords(const str& keystore);
	SHALLTEAR_EDITOR_API void ForgetAllPasswords();

	SHALLTEAR_EDITOR_API Command MakeDebugKeystoreCommand(const AndroidTools& tools, const Key& key);

	SHALLTEAR_EDITOR_API Command MakeSignCommand(const AndroidTools& tools, const Key& key, const str& input, const str& output);

	// a bundle needs a JAR signature (apksigner can't sign one)
	SHALLTEAR_EDITOR_API Command MakeBundleSignCommand(const AndroidTools& tools, const Key& key, const str& input, const str& output);

	SHALLTEAR_EDITOR_API str MakeVariableName();

} // namespace Shalltear::AndroidSigning
