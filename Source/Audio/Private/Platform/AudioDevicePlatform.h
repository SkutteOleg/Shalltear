#pragma once

#include "AudioDevice.h"
#include "MiniaudioShared.h"

#include <span>

namespace Shalltear::AudioImpl::DevicePlatform {

	// tried in order
	std::span<const ma_backend> GetSystemBackends();

	// ma_backend_custom where miniaudio has no null backend
	ma_backend GetNullBackend();

	// callbacks for kind's backend when ma_backend_custom
	void ConfigureContext(ma_context_config& config, AudioBackendKind kind);

	void ConfigureDevice(ma_device_config& config);

	// callback's size where a backend's buffer is not its period
	void ReadPeriod(const ma_device& device, u32& periodFrames, u32& periods);

	// held while reading device's format
	void LockFormat(ma_device& device);
	void UnlockFormat(ma_device& device);

} // namespace Shalltear::AudioImpl::DevicePlatform
