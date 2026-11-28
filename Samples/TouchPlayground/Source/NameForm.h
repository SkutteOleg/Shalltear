#pragma once

#include "Shalltear.h"

// a name from the soft keyboard, greeted clear of notches
class NameForm : public Behavior {
public:
	SLT_REFLECT_COMPONENT(NameForm, Behavior)
	SLT_END_REFLECT()

	const str &GetName() const { return _name; }
	UI::ElementHandle GetField() const { return _field; }

protected:
	void OnEnable() override;
	void OnUpdate() override;

private:
	UI::Context *GetContext() const;
	void Greet(std::string_view name);

	UI::ElementHandle _field;
	str _name;
	RectI _safeArea;
};
