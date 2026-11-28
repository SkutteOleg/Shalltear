#include "Platform/Android/AndroidInput.h"

namespace Shalltear::Android {

	namespace {

		struct KeyCodeEntry {
			KeyCode code;
			Key key;
		};

		constexpr KeyCodeEntry KeyCodes[] = {
			{KeyCode::Back, Key::Escape},
			{KeyCode::Escape, Key::Escape},
			{KeyCode::DpadUp, Key::Up},
			{KeyCode::DpadDown, Key::Down},
			{KeyCode::DpadLeft, Key::Left},
			{KeyCode::DpadRight, Key::Right},
			{KeyCode::Comma, Key::Comma},
			{KeyCode::Period, Key::Period},
			{KeyCode::AltLeft, Key::LeftAlt},
			{KeyCode::AltRight, Key::RightAlt},
			{KeyCode::ShiftLeft, Key::LeftShift},
			{KeyCode::ShiftRight, Key::RightShift},
			{KeyCode::Tab, Key::Tab},
			{KeyCode::Space, Key::Space},
			{KeyCode::Enter, Key::Enter},
			{KeyCode::Del, Key::Backspace},
			{KeyCode::Grave, Key::GraveAccent},
			{KeyCode::Minus, Key::Minus},
			{KeyCode::Equals, Key::Equal},
			{KeyCode::LeftBracket, Key::LeftBracket},
			{KeyCode::RightBracket, Key::RightBracket},
			{KeyCode::Backslash, Key::Backslash},
			{KeyCode::Semicolon, Key::Semicolon},
			{KeyCode::Apostrophe, Key::Apostrophe},
			{KeyCode::Slash, Key::Slash},
			{KeyCode::Menu, Key::Menu},
			{KeyCode::PageUp, Key::PageUp},
			{KeyCode::PageDown, Key::PageDown},
			{KeyCode::ForwardDel, Key::Delete},
			{KeyCode::CtrlLeft, Key::LeftCtrl},
			{KeyCode::CtrlRight, Key::RightCtrl},
			{KeyCode::CapsLock, Key::CapsLock},
			{KeyCode::ScrollLock, Key::ScrollLock},
			{KeyCode::MetaLeft, Key::LeftSuper},
			{KeyCode::MetaRight, Key::RightSuper},
			{KeyCode::Sysrq, Key::PrintScreen},
			{KeyCode::Break, Key::Pause},
			{KeyCode::MoveHome, Key::Home},
			{KeyCode::MoveEnd, Key::End},
			{KeyCode::Insert, Key::Insert},
			{KeyCode::NumLock, Key::NumLock},
			{KeyCode::NumpadDivide, Key::KpDivide},
			{KeyCode::NumpadMultiply, Key::KpMultiply},
			{KeyCode::NumpadSubtract, Key::KpSubtract},
			{KeyCode::NumpadAdd, Key::KpAdd},
			{KeyCode::NumpadDot, Key::KpDecimal},
			{KeyCode::NumpadComma, Key::KpDecimal},
			{KeyCode::NumpadEnter, Key::KpEnter},
			{KeyCode::NumpadEquals, Key::KpEqual},
		};

		Key Offset(Key first, i32 steps) {
			return static_cast<Key>(static_cast<i32>(first) + steps);
		}

		bool InRange(i32 code, KeyCode first, KeyCode last) {
			return code >= static_cast<i32>(first) && code <= static_cast<i32>(last);
		}

	} // anonymous namespace

	Key KeyFromKeyCode(i32 keyCode) {
		if (InRange(keyCode, KeyCode::A, KeyCode::Z)) {
			return Offset(Key::A, keyCode - static_cast<i32>(KeyCode::A));
		}
		if (InRange(keyCode, KeyCode::D0, KeyCode::D9)) {
			return Offset(Key::D0, keyCode - static_cast<i32>(KeyCode::D0));
		}
		if (InRange(keyCode, KeyCode::F1, KeyCode::F12)) {
			return Offset(Key::F1, keyCode - static_cast<i32>(KeyCode::F1));
		}
		if (InRange(keyCode, KeyCode::Numpad0, KeyCode::Numpad9)) {
			return Offset(Key::Kp0, keyCode - static_cast<i32>(KeyCode::Numpad0));
		}
		for (const KeyCodeEntry& entry : KeyCodes) {
			if (static_cast<i32>(entry.code) == keyCode) {
				return entry.key;
			}
		}
		return Key::Unknown;
	}

	KeyMod ModsFromMetaState(i32 metaState) {
		KeyMod mods = KeyMod::None;
		if ((metaState & META_CTRL_ON) != 0) {
			mods |= KeyMod::Ctrl;
		}
		if ((metaState & META_SHIFT_ON) != 0) {
			mods |= KeyMod::Shift;
		}
		if ((metaState & META_ALT_ON) != 0) {
			mods |= KeyMod::Alt;
		}
		if ((metaState & META_META_ON) != 0) {
			mods |= KeyMod::Super;
		}
		return mods;
	}

} // namespace Shalltear::Android
