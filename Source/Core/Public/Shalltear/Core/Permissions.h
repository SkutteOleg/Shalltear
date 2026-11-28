#pragma once

#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Reflection/Reflect.h"
#include "Shalltear/Core/StringHash.h"
#include "Shalltear/Core/Types.h"

#include <string_view>

namespace Shalltear {

	enum class PermissionStatus : u8 {
		Granted = 0,
		Denied,
		NotAsked
	};

} // namespace Shalltear

SLT_REFLECT_ENUM(::Shalltear::PermissionStatus)
SLT_ENUM_VALUE(Granted)
SLT_ENUM_VALUE(Denied)
SLT_ENUM_VALUE(NotAsked)
SLT_END_ENUM()

namespace Shalltear {

	struct PermissionAnsweredEvent {
		str name;
		PermissionStatus status = PermissionStatus::Denied;
	};

	namespace PermissionEvents {
		inline constexpr Event<PermissionAnsweredEvent> Answered{"Permissions.Answered"_hash};
	} // namespace PermissionEvents

	namespace Permissions {

		// platform's name ("android.permission.CAMERA")
		SHALLTEAR_CORE_API PermissionStatus GetStatus(std::string_view name);
		SHALLTEAR_CORE_API void Request(std::string_view name);

	} // namespace Permissions

} // namespace Shalltear
