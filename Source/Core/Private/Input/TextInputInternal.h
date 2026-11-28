#pragma once

#include "Platform/TextInputBackend.h"

#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Input/TextInput.h"
#include "Shalltear/Core/Types.h"

namespace Shalltear::TextInputInternal {

	// null to restore family's backend
	SHALLTEAR_CORE_API void InstallBackend(const TextInputBackend* backend);

	// a state stamped below count is dropped
	SHALLTEAR_CORE_API void Deliver(const TextInputState& state, u64 stamp);
	SHALLTEAR_CORE_API void Submit();

	// serials of Begin calls, accepted states and submits
	u64 GetSession();
	u64 GetDeliveredSerial();
	const TextInputState& GetDelivered();
	u64 GetSubmitSerial();

} // namespace Shalltear::TextInputInternal
