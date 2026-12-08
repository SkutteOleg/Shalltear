#include "Platform/MacOS/Window/MacOSWindowInternal.h"

#include <array>

namespace Shalltear::MacOS {

	namespace {

		struct KeyMapping {
			u16 macCode;
			Key key;
			u16 scancode;
		};

		// Carbon virtual keycodes mapped to engine Key and AT Set 1 scancodes
		constexpr KeyMapping KeyTable[] = {
			{0x00, Key::A, 0x1E},
			{0x0B, Key::B, 0x30},
			{0x08, Key::C, 0x2E},
			{0x02, Key::D, 0x20},
			{0x0E, Key::E, 0x12},
			{0x03, Key::F, 0x21},
			{0x05, Key::G, 0x22},
			{0x04, Key::H, 0x23},
			{0x22, Key::I, 0x17},
			{0x26, Key::J, 0x24},
			{0x28, Key::K, 0x25},
			{0x25, Key::L, 0x26},
			{0x2E, Key::M, 0x32},
			{0x2D, Key::N, 0x31},
			{0x1F, Key::O, 0x18},
			{0x23, Key::P, 0x19},
			{0x0C, Key::Q, 0x10},
			{0x0F, Key::R, 0x13},
			{0x01, Key::S, 0x1F},
			{0x11, Key::T, 0x14},
			{0x20, Key::U, 0x16},
			{0x09, Key::V, 0x2F},
			{0x0D, Key::W, 0x11},
			{0x07, Key::X, 0x2D},
			{0x10, Key::Y, 0x15},
			{0x06, Key::Z, 0x2C},

			{0x1D, Key::D0, 0x0B},
			{0x12, Key::D1, 0x02},
			{0x13, Key::D2, 0x03},
			{0x14, Key::D3, 0x04},
			{0x15, Key::D4, 0x05},
			{0x17, Key::D5, 0x06},
			{0x16, Key::D6, 0x07},
			{0x1A, Key::D7, 0x08},
			{0x1C, Key::D8, 0x09},
			{0x19, Key::D9, 0x0A},

			{0x7A, Key::F1, 0x3B},
			{0x78, Key::F2, 0x3C},
			{0x63, Key::F3, 0x3D},
			{0x76, Key::F4, 0x3E},
			{0x60, Key::F5, 0x3F},
			{0x61, Key::F6, 0x40},
			{0x62, Key::F7, 0x41},
			{0x64, Key::F8, 0x42},
			{0x65, Key::F9, 0x43},
			{0x6D, Key::F10, 0x44},
			{0x67, Key::F11, 0x57},
			{0x6F, Key::F12, 0x58},
			{0x69, Key::F13, 0x64},
			{0x6B, Key::F14, 0x65},
			{0x71, Key::F15, 0x66},
			{0x6A, Key::F16, 0x67},
			{0x40, Key::F17, 0x68},
			{0x4F, Key::F18, 0x69},
			{0x50, Key::F19, 0x6A},
			{0x5A, Key::F20, 0x6B},

			{0x52, Key::Kp0, 0x52},
			{0x53, Key::Kp1, 0x4F},
			{0x54, Key::Kp2, 0x50},
			{0x55, Key::Kp3, 0x51},
			{0x56, Key::Kp4, 0x4B},
			{0x57, Key::Kp5, 0x4C},
			{0x58, Key::Kp6, 0x4D},
			{0x59, Key::Kp7, 0x47},
			{0x5B, Key::Kp8, 0x48},
			{0x5C, Key::Kp9, 0x49},
			{0x41, Key::KpDecimal, 0x53},
			{0x4B, Key::KpDivide, 0xE035},
			{0x43, Key::KpMultiply, 0x37},
			{0x4E, Key::KpSubtract, 0x4A},
			{0x45, Key::KpAdd, 0x4E},
			{0x4C, Key::KpEnter, 0xE01C},
			{0x51, Key::KpEqual, 0x59},

			{0x35, Key::Escape, 0x01},
			{0x24, Key::Enter, 0x1C},
			{0x30, Key::Tab, 0x0F},
			{0x33, Key::Backspace, 0x0E},
			{0x72, Key::Insert, 0xE052},
			{0x75, Key::Delete, 0xE053},
			{0x73, Key::Home, 0xE047},
			{0x77, Key::End, 0xE04F},
			{0x74, Key::PageUp, 0xE049},
			{0x79, Key::PageDown, 0xE051},
			{0x7B, Key::Left, 0xE04B},
			{0x7C, Key::Right, 0xE04D},
			{0x7E, Key::Up, 0xE048},
			{0x7D, Key::Down, 0xE050},

			{0x31, Key::Space, 0x39},
			{0x39, Key::CapsLock, 0x3A},
			{0x47, Key::NumLock, 0x45},
			{0x6E, Key::Menu, 0xE05D},

			{0x38, Key::LeftShift, 0x2A},
			{0x3B, Key::LeftCtrl, 0x1D},
			{0x3A, Key::LeftAlt, 0x38},
			{0x37, Key::LeftSuper, 0xE05B},
			{0x3C, Key::RightShift, 0x36},
			{0x3E, Key::RightCtrl, 0xE01D},
			{0x3D, Key::RightAlt, 0xE038},
			{0x36, Key::RightSuper, 0xE05C},

			{0x27, Key::Apostrophe, 0x28},
			{0x2B, Key::Comma, 0x33},
			{0x1B, Key::Minus, 0x0C},
			{0x2F, Key::Period, 0x34},
			{0x2C, Key::Slash, 0x35},
			{0x29, Key::Semicolon, 0x27},
			{0x18, Key::Equal, 0x0D},
			{0x21, Key::LeftBracket, 0x1A},
			{0x2A, Key::Backslash, 0x2B},
			{0x1E, Key::RightBracket, 0x1B},
			{0x32, Key::GraveAccent, 0x29},
		};

		constexpr u64 FLAG_SHIFT = 1ull << 17;
		constexpr u64 FLAG_CONTROL = 1ull << 18;
		constexpr u64 FLAG_OPTION = 1ull << 19;
		constexpr u64 FLAG_COMMAND = 1ull << 20;

	} // anonymous namespace

	Key KeyFromMacKeyCode(u16 keyCode) {
		for (const KeyMapping& entry : KeyTable) {
			if (entry.macCode == keyCode) {
				return entry.key;
			}
		}
		return Key::Unknown;
	}

	u16 MacKeyCodeFromKey(Key key) {
		for (const KeyMapping& entry : KeyTable) {
			if (entry.key == key) {
				return entry.macCode;
			}
		}
		return 0xFFFFu;
	}

	u16 ScancodeFromKey(Key key) {
		for (const KeyMapping& entry : KeyTable) {
			if (entry.key == key) {
				return entry.scancode;
			}
		}
		return 0;
	}

	KeyMod ModsFromFlags(u64 modifierFlags) {
		KeyMod mods = KeyMod::None;
		if ((modifierFlags & FLAG_SHIFT) != 0) {
			mods = mods | KeyMod::Shift;
		}
		if ((modifierFlags & FLAG_CONTROL) != 0) {
			mods = mods | KeyMod::Ctrl;
		}
		if ((modifierFlags & FLAG_OPTION) != 0) {
			mods = mods | KeyMod::Alt;
		}
		if ((modifierFlags & FLAG_COMMAND) != 0) {
			mods = mods | KeyMod::Super;
		}
		return mods;
	}

	bool IsModifierKey(Key key) {
		switch (key) {
		case Key::LeftShift:
		case Key::RightShift:
		case Key::LeftCtrl:
		case Key::RightCtrl:
		case Key::LeftAlt:
		case Key::RightAlt:
		case Key::LeftSuper:
		case Key::RightSuper:
		case Key::CapsLock:
			return true;
		default:
			return false;
		}
	}

} // namespace Shalltear::MacOS
