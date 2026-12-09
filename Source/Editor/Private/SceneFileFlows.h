#pragma once

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Input/TextInput.h"
#include "Shalltear/Core/Types.h"
#include "Shalltear/Core/UI/Context.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <functional>
#include <span>

namespace Shalltear {

	class Scene;

	namespace SceneFileFlows {

		UI::ElementHandle OpenConfirmPopup(UI::Context& context, str message,
										   str acceptLabel, std::function<void()> onAccept,
										   str altLabel, std::function<void()> onAlt,
										   str cancelLabel = "Cancel", std::function<void()> onCancel = {});

		UI::ElementHandle OpenDetailedConfirmPopup(UI::Context& context, str message, std::span<const str> details,
												   str acceptLabel, std::function<void()> onAccept,
												   str altLabel, std::function<void()> onAlt,
												   str cancelLabel = "Cancel", std::function<void()> onCancel = {});

		UI::ElementHandle OpenTextInputPopup(UI::Context& context, str title, str initialText,
											 std::function<void(const str&)> onAccept, str acceptLabel = "OK");

		// a scrolled body, closing it without a button is a decline
		UI::ElementHandle OpenDocumentPopup(UI::Context& context, str title, str body, str acceptLabel, std::function<void()> onAccept,
											str declineLabel, std::function<void()> onDecline);

		struct FormField {
			str label;
			str text;
			TextInputKind kind = TextInputKind::Text;
		};

		// onAccept's error shown under fields (form left open), empty to close
		UI::ElementHandle OpenFormPopup(UI::Context& context, str title, std::span<const FormField> fields, str acceptLabel,
										std::function<str(std::span<const str> values)> onAccept);

		void ConfirmUnsavedThen(UI::Context& context, std::function<void()> proceed);

		bool LoadIntoFreshWorld(const Path& path);
		SHALLTEAR_EDITOR_API void SetNoticeListener(std::function<void()> listener);
		SHALLTEAR_EDITOR_API void RunAfterNotice(str text, std::function<void()> work);
		SHALLTEAR_EDITOR_API void PumpMainThread();

		void NewScene(UI::Context& context);
		void OpenScene(UI::Context& context);
		void OpenScenePath(UI::Context& context, Path path);
		void AddScenePath(Path path);
		void OpenPrefabPath(UI::Context& context, Path path);
		void LeavePrefabStage(UI::Context& context, std::function<void()> then = {});
		void SaveScene(UI::Context& context, Handle<Scene> scene);
		void SaveSceneAs(UI::Context& context, Handle<Scene> scene);

	} // namespace SceneFileFlows

} // namespace Shalltear
