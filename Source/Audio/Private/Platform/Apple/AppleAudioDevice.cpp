#include "Platform/AudioDevicePlatform.h"

#include <TargetConditionals.h>

namespace Shalltear::AudioImpl::DevicePlatform {

	namespace {
		constexpr ma_backend SYSTEM_BACKENDS[] = {ma_backend_coreaudio};
	}

	std::span<const ma_backend> GetSystemBackends() {
		return SYSTEM_BACKENDS;
	}

	ma_backend GetNullBackend() {
		return ma_backend_null;
	}

	void ConfigureContext(ma_context_config& config, AudioBackendKind kind) {
#if TARGET_OS_IPHONE
		if (kind == AudioBackendKind::System) {
			config.coreaudio.sessionCategory = ma_ios_session_category_playback;
			config.coreaudio.sessionCategoryOptions = ma_ios_session_category_option_mix_with_others;
			config.coreaudio.noAudioSessionActivate = MA_FALSE;
			config.coreaudio.noAudioSessionDeactivate = MA_FALSE;
		}
#else
		(void)config;
		(void)kind;
#endif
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
