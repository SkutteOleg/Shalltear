#include "Shalltear/Editor/SceneViewTools.h"

#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/Component.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Editor/EditorSelection.h"
#include "Shalltear/Editor/EditorTheme.h"

#include <algorithm>

namespace Shalltear {

	namespace {

		using EditorTheme::ColorToken;
		using EditorTheme::MetricToken;

		struct Entry {
			SceneViewTools::ToolDesc desc;
			const void* owner = nullptr;
			u32 lastMode = 0;
		};

		struct LiveCard {
			const void* view = nullptr;
			const void* owner = nullptr;
			SceneViewTools::PanelRefreshFn refresh;
		};

		struct ToolsState {
			Vector<Entry> entries{GetMemoryResource(MemTag::Editor)};
			Vector<LiveCard> cards{GetMemoryResource(MemTag::Editor)};
			str active;
			u32 activeMode = 0;
			Vector<Handle<Component>> targets{GetMemoryResource(MemTag::Editor)};
			bool stroking = false;
			u64 generation = 1;
			str status;
			AABB frame;
			bool frameAsked = false;
		};

		ToolsState* _state = nullptr;

		ToolsState& State() {
			if (!_state) {
				_state = New<ToolsState>(MemTag::Editor);
			}
			return *_state;
		}

		Entry* FindEntry(std::string_view name) {
			if (!_state) {
				return nullptr;
			}
			auto found = std::find_if(_state->entries.begin(), _state->entries.end(), [name](const Entry& entry) { return entry.desc.name == name; });
			return found == _state->entries.end() ? nullptr : &*found;
		}

		Entry* ActiveEntry() {
			return _state && !_state->active.empty() ? FindEntry(_state->active) : nullptr;
		}

		void Matching(std::span<const Handle<Object>> selection, StringHash component, Vector<Handle<Component>>& out) {
			out.clear();
			const TypeInfo* type = TypeRegistry::FindType(component);
			if (!type) {
				return;
			}
			auto take = [&](Component* found) {
				if (found && TypeRegistry::IsDerivedFrom(found->GetType(), type)) {
					out.push_back(Handle<Component>(found));
				}
			};
			for (const Handle<Object>& held : selection) {
				Object* object = held.Get();
				if (!object) {
					continue;
				}
				if (TypeRegistry::IsDerivedFrom(object->GetType(), SceneObject::GetReflectType())) {
					const SceneObject& owner = *static_cast<SceneObject*>(object);
					for (u32 index = 0; index < owner.GetComponentCount(); ++index) {
						take(owner.GetComponentAt(index).Get());
					}
				} else if (TypeRegistry::IsDerivedFrom(object->GetType(), Component::GetReflectType())) {
					take(static_cast<Component*>(object));
				}
			}
		}

		bool SameTargets(std::span<const Handle<Component>> a, std::span<const Handle<Component>> b) {
			return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const Handle<Component>& left, const Handle<Component>& right) {
					   return left.GetInstanceId() == right.GetInstanceId();
				   });
		}

		void Changed() {
			++_state->generation;
			_state->cards.clear();
		}

		void CancelStroke() {
			Entry* entry = ActiveEntry();
			if (!entry || !_state->stroking) {
				return;
			}
			_state->stroking = false;
			const std::function<bool(const SceneViewTools::PointerEvent&)> pointer = entry->desc.pointer;
			if (pointer) {
				SceneViewTools::PointerEvent cancel;
				cancel.kind = SceneViewTools::PointerKind::Cancel;
				pointer(cancel);
			}
		}

		u32 ClampMode(const Entry& entry, u32 mode) {
			return entry.desc.modes.empty() ? 0 : std::min<u32>(mode, static_cast<u32>(entry.desc.modes.size()) - 1);
		}

	} // anonymous namespace

	namespace SceneViewTools {

		bool Register(ToolDesc desc, const void* owner) {
			if (!owner || desc.name.empty() || desc.component.GetValue() == 0) {
				SLT_LOG_WARN("Editor", "ignoring Scene View tool '{}' (no owner to sweep it with, no name or no component)", desc.name);
				return false;
			}
			if (FindEntry(desc.name)) {
				SLT_LOG_WARN("Editor", "ignoring Scene View tool '{}' (already registered)", desc.name);
				return false;
			}
			ToolsState& state = State();
			state.entries.push_back(Entry{std::move(desc), owner, 0});
			++state.generation;
			return true;
		}

		u32 UnregisterOwnedBy(const void* owner) {
			if (!_state || !owner) {
				return 0;
			}
			if (Entry* active = ActiveEntry(); active && active->owner == owner) {
				Deactivate();
			}
			u32 removed = static_cast<u32>(std::erase_if(_state->entries, [owner](const Entry& entry) { return entry.owner == owner; }));
			removed += static_cast<u32>(std::erase_if(_state->cards, [owner](const LiveCard& card) { return card.owner == owner; }));
			if (removed > 0) {
				++_state->generation;
			}
			return removed;
		}

		bool Activate(std::string_view name) {
			const Entry* entry = FindEntry(name);
			return entry && Activate(name, entry->lastMode);
		}

		bool Activate(std::string_view name, u32 mode) {
			const str wanted(name);
			Entry* entry = FindEntry(wanted);
			if (!entry) {
				return false;
			}
			if (_state->active == wanted) {
				return SetMode(ClampMode(*entry, mode));
			}
			Vector<Handle<Component>> targets{GetMemoryResource(MemTag::Editor)};
			Matching(EditorSelection::GetSelection(), entry->desc.component, targets);
			if (targets.empty()) {
				return false;
			}
			if (!_state->active.empty()) {
				Deactivate();
				entry = FindEntry(wanted);
				if (!entry) {
					return false;
				}
			}
			ToolsState& state = *_state;
			state.active = wanted;
			state.activeMode = ClampMode(*entry, mode);
			entry->lastMode = state.activeMode;
			state.targets = targets;
			state.stroking = false;
			Changed();
			const auto activate = entry->desc.activate;
			if (activate) {
				activate({targets.data(), targets.size()}, state.activeMode);
			}
			return true;
		}

		void Deactivate() {
			Entry* entry = ActiveEntry();
			if (!entry) {
				if (_state) {
					_state->active.clear();
				}
				return;
			}
			CancelStroke();
			entry = ActiveEntry();
			if (!entry) {
				return;
			}
			const std::function<void()> deactivate = entry->desc.deactivate;
			_state->active.clear();
			_state->targets.clear();
			_state->activeMode = 0;
			_state->status.clear();
			_state->frameAsked = false;
			Changed();
			if (deactivate) {
				deactivate();
			}
		}

		std::string_view GetActive() {
			return _state ? std::string_view(_state->active) : std::string_view();
		}

		u32 GetActiveMode() {
			return _state ? _state->activeMode : 0;
		}

		bool SetMode(u32 mode) {
			Entry* entry = ActiveEntry();
			if (!entry || mode >= entry->desc.modes.size()) {
				return false;
			}
			if (mode == _state->activeMode) {
				return true;
			}
			CancelStroke();
			entry = ActiveEntry();
			if (!entry) {
				return false;
			}
			_state->activeMode = mode;
			entry->lastMode = mode;
			_state->status.clear();
			Changed();
			const std::function<void(u32)> setMode = entry->desc.setMode;
			if (setMode) {
				setMode(mode);
			}
			return true;
		}

		void SetStatus(std::string_view text) {
			if (_state && !_state->active.empty()) {
				_state->status = str(text);
			}
		}

		std::string_view GetStatus() {
			return _state ? std::string_view(_state->status) : std::string_view();
		}

		void RequestFrame(const AABB& bounds) {
			if (_state && bounds.IsValid()) {
				_state->frame = bounds;
				_state->frameAsked = true;
			}
		}

		bool TakeFrameRequest(AABB& outBounds) {
			if (!_state || !_state->frameAsked) {
				return false;
			}
			_state->frameAsked = false;
			outBounds = _state->frame;
			return true;
		}

		const ToolDesc* FindTool(std::string_view name) {
			const Entry* entry = FindEntry(name);
			return entry ? &entry->desc : nullptr;
		}

		void GetOffered(std::span<const Handle<Object>> selection, Vector<str>& outNames) {
			outNames.clear();
			if (!_state) {
				return;
			}
			Vector<Handle<Component>> matched{GetMemoryResource(MemTag::Editor)};
			for (const Entry& entry : _state->entries) {
				Matching(selection, entry.desc.component, matched);
				if (!matched.empty()) {
					outNames.push_back(entry.desc.name);
				}
			}
		}

		void SyncSelection(std::span<const Handle<Object>> selection) {
			Entry* entry = ActiveEntry();
			if (!entry) {
				return;
			}
			Vector<Handle<Component>> targets{GetMemoryResource(MemTag::Editor)};
			Matching(selection, entry->desc.component, targets);
			if (targets.empty()) {
				Deactivate();
				return;
			}
			if (SameTargets(targets, _state->targets)) {
				return;
			}
			CancelStroke();
			entry = ActiveEntry();
			if (!entry) {
				return;
			}
			_state->targets = targets;
			_state->status.clear();
			Changed();
			const std::function<void()> deactivate = entry->desc.deactivate;
			const auto activate = entry->desc.activate;
			const u32 mode = _state->activeMode;
			if (deactivate) {
				deactivate();
			}
			if (activate) {
				activate({targets.data(), targets.size()}, mode);
			}
		}

		bool RoutePointer(const PointerEvent& event) {
			Entry* entry = ActiveEntry();
			if (!entry || !entry->desc.pointer) {
				return false;
			}
			const std::function<bool(const PointerEvent&)> pointer = entry->desc.pointer;
			switch (event.kind) {
			case PointerKind::Hover:
			case PointerKind::Leave:
				return !_state->stroking && pointer(event);
			case PointerKind::Press: {
				if (event.alt || _state->stroking) {
					return false;
				}
				const bool consumed = pointer(event);
				if (consumed && _state && !_state->active.empty()) {
					_state->stroking = true;
				}
				return consumed;
			}
			case PointerKind::Drag:
				if (!_state->stroking) {
					return false;
				}
				pointer(event);
				return true;
			case PointerKind::Release:
			case PointerKind::Cancel:
				if (!_state->stroking) {
					return false;
				}
				_state->stroking = false;
				pointer(event);
				return true;
			}
			return false;
		}

		bool RouteKey(Key key, bool shift, bool control) {
			Entry* entry = ActiveEntry();
			if (!entry) {
				return false;
			}
			if (key == Key::Escape && !shift && !control) {
				Deactivate();
				return true;
			}
			const std::function<bool(Key, bool, bool)> handler = entry->desc.key;
			return handler && handler(key, shift, control);
		}

		bool IsStroking() {
			return _state && _state->stroking;
		}

		void Tick(f32 deltaSeconds) {
			const Entry* entry = ActiveEntry();
			if (!entry || !entry->desc.tick) {
				return;
			}
			const std::function<void(f32)> tick = entry->desc.tick;
			tick(deltaSeconds);
		}

		void Draw(GizmoDrawContext& context) {
			const Entry* entry = ActiveEntry();
			if (!entry || !entry->desc.draw) {
				return;
			}
			const std::function<void(GizmoDrawContext&)> draw = entry->desc.draw;
			draw(context);
		}

		u64 GetGeneration() {
			return _state ? _state->generation : 0;
		}

		bool BuildPanel(UI::Context& context, UI::ElementHandle parent, const void* view) {
			ReleasePanel(view);
			const Entry* entry = ActiveEntry();
			if (!entry || !entry->desc.panel) {
				return false;
			}
			const PanelBuildFn build = entry->desc.panel;
			const void* owner = entry->owner;
			const u32 mode = _state->activeMode;
			const str title = mode < entry->desc.modes.size() ? entry->desc.modes[mode].name : entry->desc.name;

			UI::ElementHandle card = context.CreateElement();
			context.AppendChild(parent, card);
			context.AddClass(card, EditorTheme::Class::SceneOverlayCard);
			UI::ElementHandle heading = context.CreateElement();
			context.AppendChild(card, heading);
			context.SetHoverable(heading, false);
			context.SetText(heading, UISystem::GetDefaultFont(), EditorTheme::GetMetric(MetricToken::FontSmall), EditorTheme::GetColor(ColorToken::TextStrong), title);
			UI::ElementHandle body = context.CreateElement();
			context.AppendChild(card, body);
			UI::Style column;
			column.flexDirection = UI::FlexDirection::Column;
			context.SetStyle(body, column);

			PanelRefreshFn refresh = build(context, body, mode);
			if (refresh && _state) {
				_state->cards.push_back({view, owner, std::move(refresh)});
			}
			return true;
		}

		void RefreshPanel(UI::Context& context, const void* view) {
			if (!_state) {
				return;
			}
			Vector<PanelRefreshFn> refreshes{GetMemoryResource(MemTag::Editor)};
			for (const LiveCard& card : _state->cards) {
				if (card.view == view) {
					refreshes.push_back(card.refresh);
				}
			}
			for (const PanelRefreshFn& refresh : refreshes) {
				refresh(context);
			}
		}

		void ReleasePanel(const void* view) {
			if (_state) {
				std::erase_if(_state->cards, [view](const LiveCard& card) { return card.view == view; });
			}
		}

		void Terminate() {
			if (_state) {
				Delete(_state);
				_state = nullptr;
			}
		}

	} // namespace SceneViewTools

} // namespace Shalltear
