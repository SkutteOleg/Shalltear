#pragma once

#include "Shalltear/Core/Input/TextInput.h"
#include "Shalltear/Core/Types.h"

namespace Shalltear {

	// count = Begin + SetState calls so far, stamped on posted states
	struct TextInputBackend {
		bool sharedState = false;
		void (*begin)(const TextInputDesc& desc, const TextInputState& state, u64 count) = nullptr;
		void (*setState)(const TextInputState& state, u64 count) = nullptr;
		void (*end)() = nullptr;
	};

} // namespace Shalltear

namespace Shalltear::Platform {

	const TextInputBackend& GetTextInputBackend();

} // namespace Shalltear::Platform
