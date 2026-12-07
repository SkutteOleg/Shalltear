#include "Platform/AudioDevicePlatform.h"

namespace Shalltear::AudioImpl::DevicePlatform {

	namespace {
		constexpr ma_backend SYSTEM_BACKENDS[] = {ma_backend_aaudio};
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
		config.aaudio.usage = ma_aaudio_usage_game;
		config.aaudio.contentType = ma_aaudio_content_type_sonification;
	}

	void ReadPeriod(const ma_device& device, u32& periodFrames, u32& periods) {
		// asked no callback size, AAudio calls back once a burst
		const auto burstOf = reinterpret_cast<int32_t (*)(ma_ptr)>(device.pContext->aaudio.AAudioStream_getFramesPerBurst);
		if (device.pContext->backend != ma_backend_aaudio || !burstOf || !device.aaudio.pStreamPlayback || periods != 1) {
			return;
		}
		const int32_t burst = burstOf(device.aaudio.pStreamPlayback);
		if (burst > 0 && static_cast<u32>(burst) < periodFrames) {
			periods = periodFrames / static_cast<u32>(burst);
			periodFrames = static_cast<u32>(burst);
		}
	}

	void LockFormat(ma_device&) {
	}

	void UnlockFormat(ma_device&) {
	}

} // namespace Shalltear::AudioImpl::DevicePlatform
