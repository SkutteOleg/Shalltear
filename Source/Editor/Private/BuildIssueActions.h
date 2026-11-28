#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"
#include "Shalltear/Core/UI/Context.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <functional>
#include <string_view>

namespace Shalltear::BuildIssueActions {

	struct Request {
		UI::Context* context = nullptr;
		str projectPath;
		str profile;
	};

	using RunFn = std::function<void(const Request& request)>;

	struct Action {
		str label;
		RunFn run;
	};

	// false when another owner has the id
	SHALLTEAR_EDITOR_API bool Register(std::string_view id, str label, RunFn run, const void* owner);

	SHALLTEAR_EDITOR_API u32 UnregisterOwnedBy(const void* owner);

	// valid until the next Register, UnregisterOwnedBy or Shutdown
	SHALLTEAR_EDITOR_API const Action* Find(std::string_view id);

	// called by an action at its end (issues validated again)
	SHALLTEAR_EDITOR_API void NotifyFinished();
	SHALLTEAR_EDITOR_API u64 GetFinishedCount();

	SHALLTEAR_EDITOR_API void Shutdown();

} // namespace Shalltear::BuildIssueActions
