#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include <chrono>

namespace Shalltear::JobSystemInternal {

	void GetWorkerThreadIds(Vector<i32>& out);
	void SetLongRunningIdleTime(std::chrono::milliseconds time);

} // namespace Shalltear::JobSystemInternal
