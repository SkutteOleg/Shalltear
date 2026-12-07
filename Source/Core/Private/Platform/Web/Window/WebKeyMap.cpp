#include "Platform/Web/Window/WebKeyMap.h"

namespace Shalltear::Web {

	namespace {

		struct CodeEntry {
			std::string_view code;
			Key key;
			// evdev's code of the same physical key
			u16 scancode;
		};

		constexpr CodeEntry Codes[] = {
			{"KeyA", Key::A, 30},
			{"KeyB", Key::B, 48},
			{"KeyC", Key::C, 46},
			{"KeyD", Key::D, 32},
			{"KeyE", Key::E, 18},
			{"KeyF", Key::F, 33},
			{"KeyG", Key::G, 34},
			{"KeyH", Key::H, 35},
			{"KeyI", Key::I, 23},
			{"KeyJ", Key::J, 36},
			{"KeyK", Key::K, 37},
			{"KeyL", Key::L, 38},
			{"KeyM", Key::M, 50},
			{"KeyN", Key::N, 49},
			{"KeyO", Key::O, 24},
			{"KeyP", Key::P, 25},
			{"KeyQ", Key::Q, 16},
			{"KeyR", Key::R, 19},
			{"KeyS", Key::S, 31},
			{"KeyT", Key::T, 20},
			{"KeyU", Key::U, 22},
			{"KeyV", Key::V, 47},
			{"KeyW", Key::W, 17},
			{"KeyX", Key::X, 45},
			{"KeyY", Key::Y, 21},
			{"KeyZ", Key::Z, 44},
			{"Digit0", Key::D0, 11},
			{"Digit1", Key::D1, 2},
			{"Digit2", Key::D2, 3},
			{"Digit3", Key::D3, 4},
			{"Digit4", Key::D4, 5},
			{"Digit5", Key::D5, 6},
			{"Digit6", Key::D6, 7},
			{"Digit7", Key::D7, 8},
			{"Digit8", Key::D8, 9},
			{"Digit9", Key::D9, 10},
			{"Escape", Key::Escape, 1},
			{"Minus", Key::Minus, 12},
			{"Equal", Key::Equal, 13},
			{"Backspace", Key::Backspace, 14},
			{"Tab", Key::Tab, 15},
			{"BracketLeft", Key::LeftBracket, 26},
			{"BracketRight", Key::RightBracket, 27},
			{"Enter", Key::Enter, 28},
			{"ControlLeft", Key::LeftCtrl, 29},
			{"Semicolon", Key::Semicolon, 39},
			{"Quote", Key::Apostrophe, 40},
			{"Backquote", Key::GraveAccent, 41},
			{"ShiftLeft", Key::LeftShift, 42},
			{"Backslash", Key::Backslash, 43},
			{"Comma", Key::Comma, 51},
			{"Period", Key::Period, 52},
			{"Slash", Key::Slash, 53},
			{"ShiftRight", Key::RightShift, 54},
			{"NumpadMultiply", Key::KpMultiply, 55},
			{"AltLeft", Key::LeftAlt, 56},
			{"Space", Key::Space, 57},
			{"CapsLock", Key::CapsLock, 58},
			{"F1", Key::F1, 59},
			{"F2", Key::F2, 60},
			{"F3", Key::F3, 61},
			{"F4", Key::F4, 62},
			{"F5", Key::F5, 63},
			{"F6", Key::F6, 64},
			{"F7", Key::F7, 65},
			{"F8", Key::F8, 66},
			{"F9", Key::F9, 67},
			{"F10", Key::F10, 68},
			{"NumLock", Key::NumLock, 69},
			{"ScrollLock", Key::ScrollLock, 70},
			{"Numpad7", Key::Kp7, 71},
			{"Numpad8", Key::Kp8, 72},
			{"Numpad9", Key::Kp9, 73},
			{"NumpadSubtract", Key::KpSubtract, 74},
			{"Numpad4", Key::Kp4, 75},
			{"Numpad5", Key::Kp5, 76},
			{"Numpad6", Key::Kp6, 77},
			{"NumpadAdd", Key::KpAdd, 78},
			{"Numpad1", Key::Kp1, 79},
			{"Numpad2", Key::Kp2, 80},
			{"Numpad3", Key::Kp3, 81},
			{"Numpad0", Key::Kp0, 82},
			{"NumpadDecimal", Key::KpDecimal, 83},
			{"F11", Key::F11, 87},
			{"F12", Key::F12, 88},
			{"NumpadEnter", Key::KpEnter, 96},
			{"ControlRight", Key::RightCtrl, 97},
			{"NumpadDivide", Key::KpDivide, 98},
			{"PrintScreen", Key::PrintScreen, 99},
			{"AltRight", Key::RightAlt, 100},
			{"Home", Key::Home, 102},
			{"ArrowUp", Key::Up, 103},
			{"PageUp", Key::PageUp, 104},
			{"ArrowLeft", Key::Left, 105},
			{"ArrowRight", Key::Right, 106},
			{"End", Key::End, 107},
			{"ArrowDown", Key::Down, 108},
			{"PageDown", Key::PageDown, 109},
			{"Insert", Key::Insert, 110},
			{"Delete", Key::Delete, 111},
			{"NumpadEqual", Key::KpEqual, 117},
			{"Pause", Key::Pause, 119},
			{"MetaLeft", Key::LeftSuper, 125},
			{"MetaRight", Key::RightSuper, 126},
			{"ContextMenu", Key::Menu, 127},
			{"F13", Key::F13, 183},
			{"F14", Key::F14, 184},
			{"F15", Key::F15, 185},
			{"F16", Key::F16, 186},
			{"F17", Key::F17, 187},
			{"F18", Key::F18, 188},
			{"F19", Key::F19, 189},
			{"F20", Key::F20, 190},
			{"F21", Key::F21, 191},
			{"F22", Key::F22, 192},
			{"F23", Key::F23, 193},
			{"F24", Key::F24, 194},
			{"OSLeft", Key::LeftSuper, 125},
			{"OSRight", Key::RightSuper, 126},
		};

		const CodeEntry* Find(std::string_view code) {
			for (const CodeEntry& entry : Codes) {
				if (entry.code == code) {
					return &entry;
				}
			}
			return nullptr;
		}

		Key Offset(Key first, u32 offset) {
			return static_cast<Key>(static_cast<u16>(first) + offset);
		}

	} // anonymous namespace

	Key KeyFromEvent(std::string_view code, char32_t produced) {
		// no physical key, text only
		if (code.empty()) {
			return Key::Unknown;
		}
		// numpad digits mapped by position
		if (!code.starts_with("Numpad")) {
			if (produced >= U'a' && produced <= U'z') {
				return Offset(Key::A, static_cast<u32>(produced - U'a'));
			}
			if (produced >= U'A' && produced <= U'Z') {
				return Offset(Key::A, static_cast<u32>(produced - U'A'));
			}
			if (produced >= U'0' && produced <= U'9') {
				return Offset(Key::D0, static_cast<u32>(produced - U'0'));
			}
		}
		const CodeEntry* entry = Find(code);
		return entry ? entry->key : Key::Unknown;
	}

	u16 ScancodeFromCode(std::string_view code) {
		const CodeEntry* entry = Find(code);
		return entry ? entry->scancode : 0;
	}

	std::string_view CodeOfKey(Key key) {
		for (const CodeEntry& entry : Codes) {
			if (entry.key == key) {
				return entry.code;
			}
		}
		return {};
	}

} // namespace Shalltear::Web
