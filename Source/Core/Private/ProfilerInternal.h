#pragma once

#include "Shalltear/Core/CoreAPI.h"

namespace Shalltear::ProfilerInternal {

	struct TraceBackend {
		bool (*isTracing)() = nullptr;
		void (*beginSection)(const char* name) = nullptr;
		void (*endSection)() = nullptr;
	};

	// null to restore the platform's (Android's system trace)
	SHALLTEAR_CORE_API void SetTraceBackend(const TraceBackend* backend) noexcept;

	// cached flag read by zones, refreshed once a frame
	SHALLTEAR_CORE_API void RefreshTracing() noexcept;

} // namespace Shalltear::ProfilerInternal
