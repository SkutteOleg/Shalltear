#pragma once

#include "Shalltear.h"

// a dot under each finger, a color per finger
class FingerPaint : public Behavior {
public:
	SLT_REFLECT_COMPONENT(FingerPaint, Behavior)
	SLT_REFLECT_FIELD(dotSizePx)
	SLT_REFLECT_FIELD(maxDots)
	SLT_END_REFLECT()

	f32 dotSizePx = 28.0f;
	// oldest dot removed once there are more
	u32 maxDots = 600;

	u32 GetDotCount() const { return static_cast<u32>(_dots.size()); }

protected:
	void OnEnable() override;
	void OnDisable() override;
	void OnUpdate() override;

private:
	UI::Context *GetContext() const;
	void AddDot(UI::Context &context, Vec2I positionPx, u32 finger);
	void Clear();

	UI::ElementHandle _canvas;
	Vector<UI::ElementHandle> _dots;
};
