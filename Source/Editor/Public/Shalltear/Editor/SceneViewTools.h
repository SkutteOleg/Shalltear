#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Input/InputCodes.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/StringHash.h"
#include "Shalltear/Core/Types.h"
#include "Shalltear/Core/UI/UITypes.h"

#include "Shalltear/Editor/EditorAPI.h"
#include "Shalltear/Editor/EditorGizmos.h"
#include "Shalltear/Editor/EditorIcons.h"

#include <functional>
#include <span>
#include <string_view>

namespace Shalltear {

	class Component;
	class Object;
	namespace UI {
		class Context;
	} // namespace UI

	namespace SceneViewTools {

		enum class PointerKind : u8 {
			Hover,
			Press,
			Drag,
			Release,
			Cancel,
			Leave,
		};

		struct PointerEvent {
			PointerKind kind = PointerKind::Hover;
			Ray ray;
			Vec2 viewPosition{};
			f64 time = 0.0;
			bool shift = false;
			bool control = false;
			bool alt = false;
		};

		struct ModeDesc {
			str name;
			str tooltip;
			EditorIcons::Icon icon;
			bool separatorBefore = false;
		};

		using PanelRefreshFn = std::function<void(UI::Context& context)>;
		using PanelBuildFn = std::function<PanelRefreshFn(UI::Context& context, UI::ElementHandle body, u32 mode)>;

		struct ToolDesc {
			str name;
			str tooltip;
			EditorIcons::Icon icon;
			StringHash component;
			Vector<ModeDesc> modes{GetMemoryResource(MemTag::Editor)};
			std::function<void(std::span<const Handle<Component>> targets, u32 mode)> activate;
			std::function<void()> deactivate;
			std::function<void(u32 mode)> setMode;
			std::function<bool(const PointerEvent& event)> pointer;
			std::function<bool(Key key, bool shift, bool control)> key;
			std::function<void(f32 deltaSeconds)> tick;
			std::function<void(GizmoDrawContext& context)> draw;
			// card built while active, titled with active mode's name
			PanelBuildFn panel;
		};

		SHALLTEAR_EDITOR_API bool Register(ToolDesc desc, const void* owner);
		SHALLTEAR_EDITOR_API u32 UnregisterOwnedBy(const void* owner);

		// in tool's last mode
		SHALLTEAR_EDITOR_API bool Activate(std::string_view name);
		SHALLTEAR_EDITOR_API bool Activate(std::string_view name, u32 mode);
		SHALLTEAR_EDITOR_API void Deactivate();
		SHALLTEAR_EDITOR_API std::string_view GetActive();
		SHALLTEAR_EDITOR_API u32 GetActiveMode();
		SHALLTEAR_EDITOR_API bool SetMode(u32 mode);

		SHALLTEAR_EDITOR_API void SetStatus(std::string_view text);
		SHALLTEAR_EDITOR_API std::string_view GetStatus();
		SHALLTEAR_EDITOR_API void RequestFrame(const AABB& bounds);
		SHALLTEAR_EDITOR_API bool TakeFrameRequest(AABB& outBounds);

		SHALLTEAR_EDITOR_API const ToolDesc* FindTool(std::string_view name);
		SHALLTEAR_EDITOR_API void GetOffered(std::span<const Handle<Object>> selection, Vector<str>& outNames);
		SHALLTEAR_EDITOR_API void SyncSelection(std::span<const Handle<Object>> selection);
		SHALLTEAR_EDITOR_API bool RoutePointer(const PointerEvent& event);
		SHALLTEAR_EDITOR_API bool RouteKey(Key key, bool shift, bool control);
		SHALLTEAR_EDITOR_API bool IsStroking();
		SHALLTEAR_EDITOR_API void Tick(f32 deltaSeconds);
		SHALLTEAR_EDITOR_API void Draw(GizmoDrawContext& context);
		// bumped by registrations, sweeps, active tool/mode changes
		SHALLTEAR_EDITOR_API u64 GetGeneration();

		SHALLTEAR_EDITOR_API bool BuildPanel(UI::Context& context, UI::ElementHandle parent, const void* view);
		SHALLTEAR_EDITOR_API void RefreshPanel(UI::Context& context, const void* view);
		SHALLTEAR_EDITOR_API void ReleasePanel(const void* view);

		SHALLTEAR_EDITOR_API void Terminate();

	} // namespace SceneViewTools

} // namespace Shalltear
