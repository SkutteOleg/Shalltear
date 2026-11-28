#pragma once

#include "Platform/Android/AndroidBridge.h"

#include "Shalltear/Core/Input/InputCodes.h"
#include "Shalltear/Core/Types.h"

#include <string>
#include <string_view>

namespace Shalltear::Android {

	// android.view.KeyEvent codes
	enum class KeyCode : i32 {
		Back = 4,
		D0 = 7,
		D9 = 16,
		DpadUp = 19,
		DpadDown = 20,
		DpadLeft = 21,
		DpadRight = 22,
		A = 29,
		Z = 54,
		Comma = 55,
		Period = 56,
		AltLeft = 57,
		AltRight = 58,
		ShiftLeft = 59,
		ShiftRight = 60,
		Tab = 61,
		Space = 62,
		Enter = 66,
		Del = 67,
		Grave = 68,
		Minus = 69,
		Equals = 70,
		LeftBracket = 71,
		RightBracket = 72,
		Backslash = 73,
		Semicolon = 74,
		Apostrophe = 75,
		Slash = 76,
		Menu = 82,
		PageUp = 92,
		PageDown = 93,
		ButtonA = 96,
		ButtonB = 97,
		ButtonX = 99,
		ButtonY = 100,
		ButtonL1 = 102,
		ButtonR1 = 103,
		ButtonL2 = 104,
		ButtonR2 = 105,
		ButtonThumbL = 106,
		ButtonThumbR = 107,
		ButtonStart = 108,
		ButtonSelect = 109,
		ButtonMode = 110,
		Escape = 111,
		ForwardDel = 112,
		CtrlLeft = 113,
		CtrlRight = 114,
		CapsLock = 115,
		ScrollLock = 116,
		MetaLeft = 117,
		MetaRight = 118,
		Sysrq = 120,
		Break = 121,
		MoveHome = 122,
		MoveEnd = 123,
		Insert = 124,
		F1 = 131,
		F12 = 142,
		NumLock = 143,
		Numpad0 = 144,
		Numpad9 = 153,
		NumpadDivide = 154,
		NumpadMultiply = 155,
		NumpadSubtract = 156,
		NumpadAdd = 157,
		NumpadDot = 158,
		NumpadComma = 159,
		NumpadEnter = 160,
		NumpadEquals = 161,
	};

	// android.view.KeyEvent meta state bits
	inline constexpr i32 META_SHIFT_ON = 0x1;
	inline constexpr i32 META_ALT_ON = 0x2;
	inline constexpr i32 META_CTRL_ON = 0x1000;
	inline constexpr i32 META_META_ON = 0x10000;

	// android.view.MotionEvent button bits
	inline constexpr i32 BUTTON_PRIMARY = 0x1;
	inline constexpr i32 BUTTON_SECONDARY = 0x2;
	inline constexpr i32 BUTTON_TERTIARY = 0x4;
	inline constexpr i32 BUTTON_BACK = 0x8;
	inline constexpr i32 BUTTON_FORWARD = 0x10;

	// GamepadAxes record order, must match PlayerView.java
	enum class PadAxis : u8 {
		LeftX = 0,
		LeftY,
		RightX,
		RightY,
		LeftTrigger,
		RightTrigger,
		HatX,
		HatY,
		Count,
	};

	static_assert(static_cast<size_t>(PadAxis::Count) <= RECORD_AXES);

	Key KeyFromKeyCode(i32 keyCode);
	KeyMod ModsFromMetaState(i32 metaState);

	void ConnectGamepad(i32 device);
	void DisconnectGamepad(i32 device);
	void SetGamepadKey(i32 device, i32 keyCode, bool down);
	void SetGamepadAxes(i32 device, const f32 (&axes)[RECORD_AXES]);
	void ForgetGamepads();

	// a split pair counted as 1
	u32 CodePointsBeforeUTF16(std::u16string_view units, i32 offset);
	i32 UTF16Before(std::string_view utf8, u32 codePoints);
	std::u16string UTF8ToUTF16(std::string_view utf8);
	str UTF16ToUTF8(std::u16string_view units);

} // namespace Shalltear::Android
