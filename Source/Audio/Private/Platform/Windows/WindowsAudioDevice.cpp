#include "Platform/AudioDevicePlatform.h"

namespace Shalltear::AudioImpl::DevicePlatform {

	namespace {
		constexpr ma_backend SYSTEM_BACKENDS[] = {ma_backend_wasapi};
	}

	std::span<const ma_backend> GetSystemBackends() {
		return SYSTEM_BACKENDS;
	}

	ma_backend GetNullBackend() {
		return ma_backend_null;
	}

	void ConfigureContext(ma_context_config&, AudioBackendKind) {
	}

	void ConfigureDevice(ma_device_config& config) {
		config.wasapi.usage = ma_wasapi_usage_pro_audio;
	}

	void ReadPeriod(const ma_device&, u32&, u32&) {
	}

	// WASAPI notification thread writes these under this lock. crap API
	void LockFormat(ma_device& device) {
		ma_mutex_lock(&device.wasapi.rerouteLock);
	}

	void UnlockFormat(ma_device& device) {
		ma_mutex_unlock(&device.wasapi.rerouteLock);
	}

} // namespace Shalltear::AudioImpl::DevicePlatform
