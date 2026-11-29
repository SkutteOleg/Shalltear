#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Reflection/TypeInfo.h"
#include "Shalltear/Core/StringHash.h"
#include "Shalltear/Core/Types.h"
#include "Shalltear/Core/UI/Context.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <functional>
#include <string_view>

namespace Shalltear::ComponentMenu {

	SHALLTEAR_EDITOR_API void RegisterBuiltIns();

	SHALLTEAR_EDITOR_API void Register(StringHash componentTypeName, std::string_view category,
									   const void* owner = nullptr);

	SHALLTEAR_EDITOR_API u32 UnregisterOwnedBy(const void* owner);

	SHALLTEAR_EDITOR_API std::string_view CategoryFor(const TypeInfo* componentType);

	using NewComponentFn = std::function<void(UI::Context& context, const Path& folder)>;

	SHALLTEAR_EDITOR_API bool RegisterNewComponent(std::string_view language, NewComponentFn open, const void* owner);

	SHALLTEAR_EDITOR_API void GetNewComponentLanguages(Vector<str>& out);

	SHALLTEAR_EDITOR_API bool OpenNewComponent(std::string_view language, UI::Context& context, const Path& folder);

	SHALLTEAR_EDITOR_API void Shutdown();

} // namespace Shalltear::ComponentMenu
