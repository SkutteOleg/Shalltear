#include "FingerPaint.h"

SLT_REGISTER_TYPE(FingerPaint)

namespace {

constexpr Color PALETTE[] = {Color(0.95f, 0.30f, 0.25f, 1.0f), Color(0.25f, 0.65f, 0.95f, 1.0f), Color(0.35f, 0.85f, 0.40f, 1.0f),
							 Color(0.98f, 0.80f, 0.20f, 1.0f), Color(0.75f, 0.45f, 0.95f, 1.0f), Color(0.95f, 0.55f, 0.20f, 1.0f)};

} // namespace

UI::Context *FingerPaint::GetContext() const {
	UIPanelRenderer *panel = GetOwner()->GetComponent<UIPanelRenderer>().Get();
	return panel ? panel->GetContext() : nullptr;
}

void FingerPaint::OnEnable() {
	UIPanelRenderer *panel = GetOwner()->GetComponent<UIPanelRenderer>().Get();
	if (!panel || !panel->GetContext()) {
		SLT_LOG_WARN("TouchPlayground", "FingerPaint needs a UIPanelRenderer above it on the same object");
		return;
	}
	_canvas = panel->FindElement("canvas");
	Handle<FingerPaint> self(this);
	panel->GetContext()->Events(panel->FindElement("clear")).onClick = [self] {
		if (FingerPaint *paint = self.Get()) {
			paint->Clear();
		}
	};
}

void FingerPaint::OnDisable() {
	if (UI::Context *context = GetContext()) {
		context->Events(GetOwner()->GetComponent<UIPanelRenderer>()->FindElement("clear")).onClick = nullptr;
	}
	_dots.clear();
}

void FingerPaint::OnUpdate() {
	UI::Context *context = GetContext();
	if (!context || !context->IsAlive(_canvas)) {
		return;
	}
	// a finger has 1 id from touch down to lift
	for (const Touch &touch : Input::GetTouches()) {
		if (touch.phase == TouchPhase::Began || touch.phase == TouchPhase::Moved) {
			AddDot(*context, touch.positionPx, touch.id);
		}
	}
	// a desktop has no touches. Mouse used as finger 0
	if (Input::GetTouches().empty() && Input::IsMouseButtonDown(MouseButton::Left)) {
		AddDot(*context, Input::GetMousePosition(), 0);
	}
}

void FingerPaint::AddDot(UI::Context &context, Vec2I positionPx, u32 finger) {
	// a percent of the screen is right at any UI scale
	const f32 width = static_cast<f32>(std::max(Screen::GetWidth(), 1));
	const f32 height = static_cast<f32>(std::max(Screen::GetHeight(), 1));
	UI::Style style;
	style.position = UI::Position::Absolute;
	style.left = UI::Length::Percent(static_cast<f32>(positionPx.x) / width);
	style.top = UI::Length::Percent(static_cast<f32>(positionPx.y) / height);
	style.margin = UI::Edges{-dotSizePx * 0.5f, -dotSizePx * 0.5f, 0.0f, 0.0f};
	style.width = UI::Length::Pixel(dotSizePx);
	style.height = UI::Length::Pixel(dotSizePx);
	style.borderRadius = UI::Radii::All(dotSizePx * 0.5f);
	style.background = UI::Brush::SolidColor(PALETTE[finger % std::size(PALETTE)]);
	style.pointerEvents = false;

	const UI::ElementHandle dot = context.CreateElement();
	context.SetStyle(dot, style);
	context.AppendChild(_canvas, dot);
	_dots.push_back(dot);
	if (_dots.size() > maxDots) {
		context.DestroyElement(_dots.front());
		_dots.erase(_dots.begin());
	}
}

void FingerPaint::Clear() {
	if (UI::Context *context = GetContext()) {
		context->ClearChildren(_canvas);
	}
	_dots.clear();
}
