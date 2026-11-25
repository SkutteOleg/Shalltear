#pragma once

#include "MiniaudioShared.h"

#include <span>

namespace Shalltear::AudioImpl::DevicePlatform {

	// tried in order
	std::span<const ma_backend> GetSystemBackends();

	void ConfigureDevice(ma_device_config& config);

	// callback's size where a backend's buffer is not its period
	void ReadPeriod(const ma_device& device, u32& periodFrames, u32& periods);

	// held while reading device's format
	void LockFormat(ma_device& device);
	void UnlockFormat(ma_device& device);

	// false while a browser AudioContext is suspended and no render callback can run
	bool IsCallbackActive(const ma_device& device);

} // namespace Shalltear::AudioImpl::DevicePlatform
