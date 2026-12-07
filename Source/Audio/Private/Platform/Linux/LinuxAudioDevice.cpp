#include "Platform/AudioDevicePlatform.h"

namespace Shalltear::AudioImpl::DevicePlatform {

	namespace {
		constexpr ma_backend SYSTEM_BACKENDS[] = {ma_backend_pulseaudio, ma_backend_alsa};
	}

	std::span<const ma_backend> GetSystemBackends() {
		return SYSTEM_BACKENDS;
	}

	ma_backend GetNullBackend() {
		return ma_backend_null;
	}

	void ConfigureContext(ma_context_config&, AudioBackendKind) {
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
