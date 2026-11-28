#pragma once

#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/StringHash.h"
#include "Shalltear/Core/Types.h"

namespace Shalltear {

	enum class TextInputKind : u8 {
		Text = 0,
		Number,
		Decimal,
		Email,
		URL,
		Password,
	};

	struct TextInputDesc {
		TextInputKind kind = TextInputKind::Text;
		bool multiline = false;
	};

	// offsets in code points (not UTF-8 bytes)
	struct TextInputState {
		str text;
		u32 selectionStart = 0;
		u32 selectionEnd = 0;
		i32 composingStart = -1;
		i32 composingEnd = -1;
	};

	struct TextInputStateEvent {
		TextInputState state;
	};

	struct TextInputSubmittedEvent {};

	namespace TextInputEvents {
		inline constexpr Event<TextInputStateEvent> StateChanged{"TextInput.StateChanged"_hash};
		inline constexpr Event<TextInputSubmittedEvent> Submitted{"TextInput.Submitted"_hash};
	} // namespace TextInputEvents

	class SHALLTEAR_CORE_API TextInput {
	public:
		static bool UsesSharedState();
		static void Begin(const TextInputDesc& desc, const TextInputState& state);
		static void SetState(const TextInputState& state);
		static void End();
		static bool IsActive();
	};

} // namespace Shalltear
