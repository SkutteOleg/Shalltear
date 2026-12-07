#include "Platform/AudioDevicePlatform.h"

namespace Shalltear::AudioImpl::DevicePlatform {

	std::span<const ma_backend> GetSystemBackends() {
		return {};
	}

	void ConfigureDevice(ma_device_config&) {
	}

	void ReadPeriod(const ma_device&, u32&, u32&) {
	}

	void LockFormat(ma_device&) {
	}

	void UnlockFormat(ma_device&) {
	}

} // namespace Shalltear::AudioImpl::DevicePlatform
