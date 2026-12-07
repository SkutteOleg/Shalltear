#include "NameForm.h"

SLT_REGISTER_TYPE(NameForm)

Path NameForm::GetSavePath() {
	return FileSystem::GetUserDataDirectory() / "name.txt";
}

UI::Context *NameForm::GetContext() const {
	UIPanelRenderer *panel = GetOwner()->GetComponent<UIPanelRenderer>().Get();
	return panel ? panel->GetContext() : nullptr;
}

void NameForm::OnEnable() {
	UIPanelRenderer *panel = GetOwner()->GetComponent<UIPanelRenderer>().Get();
	if (!panel || !panel->GetContext()) {
		SLT_LOG_WARN("TouchPlayground", "NameForm needs a UIPanelRenderer above it on the same object");
		return;
	}
	const str saved = FileSystem::Exists(GetSavePath()) ? FileSystem::ReadTextFile(GetSavePath()) : str();
	// made in code (a document has no tag for a text field)
	UI::Widgets::TextFieldDesc desc;
	desc.text = saved;
	desc.fontSizePx = 32.0f;
	desc.kind = TextInputKind::Text;
	Handle<NameForm> self(this);
	desc.onCommit = [self](std::string_view text) {
		if (NameForm *form = self.Get()) {
			form->Greet(text);
			Save(text);
		}
	};
	_field = UI::Widgets::TextField(*panel->GetContext(), panel->FindElement("field"), desc);
	_safeArea = {};
	if (!saved.empty()) {
		Greet(saved);
	}
	ApplicationEvents::Suspending.Subscribe(EventBus::GetGlobal(), Handle<NameForm>(this), &NameForm::OnSuspending);
}

void NameForm::OnDisable() {
	EventBus::GetGlobal().UnsubscribeAll(GetInstanceId());
}

void NameForm::OnSuspending(const ApplicationSuspendingEvent &) {
	if (const UI::Context *context = GetContext()) {
		Save(context->GetTextString(_field));
	}
}

void NameForm::Save(std::string_view name) {
	if (!name.empty() && !FileSystem::WriteTextFile(GetSavePath(), str(name))) {
		SLT_LOG_WARN("TouchPlayground", "the name couldn't be saved to {}", GetSavePath().ToString());
	}
}

void NameForm::OnUpdate() {
	UIPanelRenderer *panel = GetOwner()->GetComponent<UIPanelRenderer>().Get();
	UI::Context *context = panel ? panel->GetContext() : nullptr;
	const RectI safe = Screen::GetSafeArea();
	if (!context || safe == _safeArea) {
		return;
	}
	// safe area is in screen pixels (percents right at any UI scale)
	_safeArea = safe;
	const f32 width = static_cast<f32>(std::max(Screen::GetWidth(), 1));
	const f32 height = static_cast<f32>(std::max(Screen::GetHeight(), 1));
	const UI::ElementHandle hud = panel->FindElement("hud");
	UI::Style style = context->GetStyle(hud);
	style.position = UI::Position::Absolute;
	style.left = UI::Length::Percent(static_cast<f32>(safe.position.x) / width);
	style.top = UI::Length::Percent(static_cast<f32>(safe.position.y) / height);
	style.width = UI::Length::Percent(static_cast<f32>(safe.size.x) / width);
	style.height = UI::Length::Percent(static_cast<f32>(safe.size.y) / height);
	context->SetStyle(hud, style);
}

void NameForm::Greet(std::string_view name) {
	_name = str(name);
	UIPanelRenderer *panel = GetOwner()->GetComponent<UIPanelRenderer>().Get();
	if (UI::Context *context = panel ? panel->GetContext() : nullptr) {
		context->SetTextString(panel->FindElement("greeting"), _name.empty() ? str("Type a name") : std::format("Hello, {}!", _name));
	}
}
