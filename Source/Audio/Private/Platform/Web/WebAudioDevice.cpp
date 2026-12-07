#include "Platform/AudioDevicePlatform.h"

#include <chrono>
#include <cstdio>
#include <thread>

namespace Shalltear::AudioImpl::DevicePlatform {

	namespace {

		// as miniaudio's null backend (MA_DEFAULT_CHANNELS, MA_DEFAULT_SAMPLE_RATE)
		constexpr ma_uint32 NULL_CHANNELS = 2;
		constexpr ma_uint32 NULL_SAMPLE_RATE = 48000;

		void DescribeNullDevice(ma_device_info& info) {
			info = {};
			std::snprintf(info.name, sizeof(info.name), "%s", "NULL Playback Device");
			info.isDefault = MA_TRUE;
			info.nativeDataFormatCount = 1;
			info.nativeDataFormats[0].format = ma_format_unknown;
		}

		ma_result EnumerateNullDevices(ma_context* context, ma_enum_devices_callback_proc callback, void* user) {
			ma_device_info info;
			DescribeNullDevice(info);
			callback(context, ma_device_type_playback, &info, user);
			return MA_SUCCESS;
		}

		ma_result GetNullDeviceInfo(ma_context*, ma_device_type type, const ma_device_id*, ma_device_info* info) {
			if (type != ma_device_type_playback) {
				return MA_NO_DEVICE;
			}
			DescribeNullDevice(*info);
			return MA_SUCCESS;
		}

		ma_result InitNullDevice(ma_device*, const ma_device_config* config, ma_device_descriptor* playback, ma_device_descriptor*) {
			if (config->deviceType != ma_device_type_playback) {
				return MA_DEVICE_TYPE_NOT_SUPPORTED;
			}
			if (playback->format == ma_format_unknown) {
				playback->format = ma_format_f32;
			}
			if (playback->channels == 0) {
				playback->channels = NULL_CHANNELS;
			}
			if (playback->sampleRate == 0) {
				playback->sampleRate = NULL_SAMPLE_RATE;
			}
			if (playback->channelMap[0] == MA_CHANNEL_NONE) {
				ma_channel_map_init_standard(ma_standard_channel_map_default, playback->channelMap, MA_MAX_CHANNELS, playback->channels);
			}
			playback->periodSizeInFrames = ma_calculate_buffer_size_in_frames_from_descriptor(playback, playback->sampleRate, config->performanceProfile);
			return MA_SUCCESS;
		}

		ma_result RunNullDevice(ma_device* device) {
			const ma_uint32 frames = device->playback.internalPeriodSizeInFrames;
			const ma_uint32 rate = device->playback.internalSampleRate;
			const size_t bytes = static_cast<size_t>(frames) * ma_get_bytes_per_frame(device->playback.internalFormat, device->playback.internalChannels);
			void* period = ma_malloc(bytes, &device->pContext->allocationCallbacks);
			if (!period) {
				return MA_OUT_OF_MEMORY;
			}
			const auto started = std::chrono::steady_clock::now();
			u64 rendered = 0;
			while (ma_device_get_state(device) == ma_device_state_started) {
				ma_device_handle_backend_data_callback(device, period, nullptr, frames);
				rendered += frames;
				std::this_thread::sleep_until(started + std::chrono::microseconds(rendered * 1'000'000 / rate));
			}
			ma_free(period, &device->pContext->allocationCallbacks);
			return MA_SUCCESS;
		}

		ma_result InitNullContext(ma_context*, const ma_context_config*, ma_backend_callbacks* callbacks) {
			callbacks->onContextEnumerateDevices = EnumerateNullDevices;
			callbacks->onContextGetDeviceInfo = GetNullDeviceInfo;
			callbacks->onDeviceInit = InitNullDevice;
			callbacks->onDeviceDataLoop = RunNullDevice;
			return MA_SUCCESS;
		}

	} // anonymous namespace

	std::span<const ma_backend> GetSystemBackends() {
		return {};
	}

	ma_backend GetNullBackend() {
		return ma_backend_custom;
	}

	void ConfigureContext(ma_context_config& config, AudioBackendKind kind) {
		if (kind == AudioBackendKind::Null) {
			config.custom.onContextInit = InitNullContext;
		}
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
