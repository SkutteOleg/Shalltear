#include "Platform/iOS/iOSBridge.h"

namespace Shalltear::iOS {

	// USB HID Usage Page 0x07 (matches UIKeyboardHIDUsage)
	Key KeyFromUsageCode(i64 usage) {
		if (usage >= 0x04 && usage <= 0x1D) {
			return static_cast<Key>(static_cast<u16>(Key::A) + static_cast<u16>(usage - 0x04));
		}
		if (usage >= 0x1E && usage <= 0x26) {
			return static_cast<Key>(static_cast<u16>(Key::D1) + static_cast<u16>(usage - 0x1E));
		}
		if (usage == 0x27) {
			return Key::D0;
		}
		if (usage >= 0x3A && usage <= 0x45) {
			return static_cast<Key>(static_cast<u16>(Key::F1) + static_cast<u16>(usage - 0x3A));
		}
		if (usage >= 0x68 && usage <= 0x73) {
			return static_cast<Key>(static_cast<u16>(Key::F13) + static_cast<u16>(usage - 0x68));
		}

		switch (usage) {
		case 0x28:
			return Key::Enter;
		case 0x29:
			return Key::Escape;
		case 0x2A:
			return Key::Backspace;
		case 0x2B:
			return Key::Tab;
		case 0x2C:
			return Key::Space;
		case 0x2D:
			return Key::Minus;
		case 0x2E:
			return Key::Equal;
		case 0x2F:
			return Key::LeftBracket;
		case 0x30:
			return Key::RightBracket;
		case 0x31:
			return Key::Backslash;
		case 0x33:
			return Key::Semicolon;
		case 0x34:
			return Key::Apostrophe;
		case 0x35:
			return Key::GraveAccent;
		case 0x36:
			return Key::Comma;
		case 0x37:
			return Key::Period;
		case 0x38:
			return Key::Slash;
		case 0x39:
			return Key::CapsLock;
		case 0x46:
			return Key::PrintScreen;
		case 0x47:
			return Key::ScrollLock;
		case 0x48:
			return Key::Pause;
		case 0x49:
			return Key::Insert;
		case 0x4A:
			return Key::Home;
		case 0x4B:
			return Key::PageUp;
		case 0x4C:
			return Key::Delete;
		case 0x4D:
			return Key::End;
		case 0x4E:
			return Key::PageDown;
		case 0x4F:
			return Key::Right;
		case 0x50:
			return Key::Left;
		case 0x51:
			return Key::Down;
		case 0x52:
			return Key::Up;
		case 0x53:
			return Key::NumLock;
		case 0x54:
			return Key::KpDivide;
		case 0x55:
			return Key::KpMultiply;
		case 0x56:
			return Key::KpSubtract;
		case 0x57:
			return Key::KpAdd;
		case 0x58:
			return Key::KpEnter;
		case 0x59:
			return Key::Kp1;
		case 0x5A:
			return Key::Kp2;
		case 0x5B:
			return Key::Kp3;
		case 0x5C:
			return Key::Kp4;
		case 0x5D:
			return Key::Kp5;
		case 0x5E:
			return Key::Kp6;
		case 0x5F:
			return Key::Kp7;
		case 0x60:
			return Key::Kp8;
		case 0x61:
			return Key::Kp9;
		case 0x62:
			return Key::Kp0;
		case 0x63:
			return Key::KpDecimal;
		case 0x65:
			return Key::Menu;
		case 0x67:
			return Key::KpEqual;
		case 0xE0:
			return Key::LeftCtrl;
		case 0xE1:
			return Key::LeftShift;
		case 0xE2:
			return Key::LeftAlt;
		case 0xE3:
			return Key::LeftSuper;
		case 0xE4:
			return Key::RightCtrl;
		case 0xE5:
			return Key::RightShift;
		case 0xE6:
			return Key::RightAlt;
		case 0xE7:
			return Key::RightSuper;
		default:
			return Key::Unknown;
		}
	}

} // namespace Shalltear::iOS
