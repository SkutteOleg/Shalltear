#include "Platform/AudioDevicePlatform.h"

#include "Shalltear/Core/Memory.h"

#include <emscripten/atomic.h>
#include <emscripten/proxying.h>
#include <emscripten/threading.h>
#include <emscripten/webaudio.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>

extern "C" void ShalltearHostAudioWanted(EMSCRIPTEN_WEBAUDIO_T context, int wanted);

namespace Shalltear::AudioImpl::DevicePlatform {

	namespace {

		// as miniaudio's null backend (MA_DEFAULT_CHANNELS, MA_DEFAULT_SAMPLE_RATE)
		constexpr ma_uint32 NULL_CHANNELS = 2;
		constexpr ma_uint32 NULL_SAMPLE_RATE = 48000;

		constexpr ma_backend SYSTEM_BACKENDS[] = {ma_backend_custom};
		constexpr const char* PROCESSOR_NAME = "shalltear-device";
		constexpr u32 WORKLET_CHANNELS = 2;
		constexpr u32 QUANTUM_FRAMES = 128;
		// pthread record + TLS carved from stack base
		constexpr u32 WORKLET_STACK_BYTES = 1024 * 1024;
		constexpr u32 OPEN_TIMEOUT_MS = 5000;
		constexpr u32 SLOT_COUNT = 4;
		constexpr uintptr_t SLOT_BITS = 2;

		enum class ContextState : u32 { Unstarted = 0,
										Starting,
										Ready,
										Failed };

		// 1 per process, worklet's pthread record linked into Emscripten's thread list
		struct WorkletContext {
			EMSCRIPTEN_WEBAUDIO_T context = 0;
			void* stack = nullptr;
			u32 sampleRate = 0;
			std::atomic<u32> state{static_cast<u32>(ContextState::Unstarted)};
		};

		// never freed, a closed node's processor may still be called
		struct Slot {
			ma_device* device = nullptr;
			EMSCRIPTEN_WEBAUDIO_T node = 0;
			bool started = false;
			std::atomic<u32> generation{0};
			std::atomic<u32> rendering{0};
			alignas(16) f32 scratch[QUANTUM_FRAMES * WORKLET_CHANNELS] = {};
		};

		WorkletContext _shared;
		Slot _slots[SLOT_COUNT];

		Slot* Find(const ma_device* device) {
			for (Slot& slot : _slots) {
				if (slot.device == device) {
					return &slot;
				}
			}
			return nullptr;
		}

		void* KeyOf(const Slot& slot) {
			const uintptr_t index = static_cast<uintptr_t>(&slot - _slots);
			return reinterpret_cast<void*>((static_cast<uintptr_t>(slot.generation.load(std::memory_order_relaxed)) << SLOT_BITS) | index);
		}

		void DescribeNullDevice(ma_device_info& info) {
			info = {};
			std::snprintf(info.name, sizeof(info.name), "%s", "NULL Playback Device");
			info.isDefault = MA_TRUE;
			info.nativeDataFormatCount = 1;
			info.nativeDataFormats[0].format = ma_format_unknown;
		}

		void DescribeWorklet(ma_device_info& info) {
			info = {};
			std::snprintf(info.name, sizeof(info.name), "%s", "Web Audio");
			info.isDefault = MA_TRUE;
			info.nativeDataFormatCount = 1;
			info.nativeDataFormats[0].format = ma_format_f32;
			info.nativeDataFormats[0].channels = WORKLET_CHANNELS;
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

		void Settle(ContextState state) {
			_shared.state.store(static_cast<u32>(state), std::memory_order_release);
			emscripten_futex_wake(&_shared.state, INT32_MAX);
		}

		bool Process(int, const AudioSampleFrame*, int outputCount, AudioSampleFrame* outputs, int, const AudioParamFrame*, void* user) {
			const uintptr_t key = reinterpret_cast<uintptr_t>(user);
			Slot& slot = _slots[key & ((1u << SLOT_BITS) - 1)];
			if (outputCount < 1) {
				return true;
			}
			AudioSampleFrame& output = outputs[0];
			const u32 frames = static_cast<u32>(output.samplesPerChannel);
			const u32 channels = static_cast<u32>(output.numberOfChannels);
			// paired with Uninit's generation change + wait
			slot.rendering.store(1, std::memory_order_seq_cst);
			const bool current = slot.generation.load(std::memory_order_seq_cst) == static_cast<u32>(key >> SLOT_BITS);
			if (!current || channels != WORKLET_CHANNELS || ma_device_get_state(slot.device) != ma_device_state_started) {
				for (u32 sample = 0; sample < frames * channels; ++sample) {
					output.data[sample] = 0.0f;
				}
				slot.rendering.store(0, std::memory_order_release);
				return current;
			}
			for (u32 done = 0; done < frames;) {
				const u32 chunk = frames - done < QUANTUM_FRAMES ? frames - done : QUANTUM_FRAMES;
				ma_device_handle_backend_data_callback(slot.device, slot.scratch, nullptr, chunk);
				for (u32 channel = 0; channel < channels; ++channel) {
					f32* plane = output.data + static_cast<size_t>(channel) * frames + done;
					for (u32 frame = 0; frame < chunk; ++frame) {
						plane[frame] = slot.scratch[frame * channels + channel];
					}
				}
				done += chunk;
			}
			slot.rendering.store(0, std::memory_order_release);
			return true;
		}

		void WaitForQuantum(Slot& slot) {
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
			while (slot.rendering.load(std::memory_order_seq_cst) != 0 && std::chrono::steady_clock::now() < deadline) {
				std::this_thread::sleep_for(std::chrono::microseconds(500));
			}
		}

		void OnProcessorCreated(EMSCRIPTEN_WEBAUDIO_T, bool success, void*) {
			Settle(success ? ContextState::Ready : ContextState::Failed);
		}

		void OnThreadStarted(EMSCRIPTEN_WEBAUDIO_T context, bool success, void*) {
			if (!success) {
				Settle(ContextState::Failed);
				return;
			}
			WebAudioWorkletProcessorCreateOptions options{};
			options.name = PROCESSOR_NAME;
			emscripten_create_wasm_audio_worklet_processor_async(context, &options, &OnProcessorCreated, nullptr);
		}

		// page thread only (no AudioContext on a worker)
		void CreateContextOnPage(void*) {
			EmscriptenWebAudioCreateAttributes attributes{};
			attributes.latencyHint = "interactive";
			attributes.renderSizeHint = AUDIO_CONTEXT_RENDER_SIZE_DEFAULT;
			_shared.context = emscripten_create_audio_context(&attributes);
			if (_shared.context <= 0) {
				Settle(ContextState::Failed);
				return;
			}
			_shared.sampleRate = static_cast<u32>(emscripten_audio_context_sample_rate(_shared.context));
			emscripten_start_wasm_audio_worklet_thread_async(_shared.context, _shared.stack, WORKLET_STACK_BYTES, &OnThreadStarted, nullptr);
		}

		void CreateNodeOnPage(void* user) {
			Slot& slot = _slots[reinterpret_cast<uintptr_t>(user) & ((1u << SLOT_BITS) - 1)];
			int outputChannels[1] = {static_cast<int>(WORKLET_CHANNELS)};
			EmscriptenAudioWorkletNodeCreateOptions options{};
			options.numberOfInputs = 0;
			options.numberOfOutputs = 1;
			options.outputChannelCounts = outputChannels;
			options.channelCount = WORKLET_CHANNELS;
			options.channelCountMode = WEBAUDIO_CHANNEL_COUNT_MODE_EXPLICIT;
			options.channelInterpretation = WEBAUDIO_CHANNEL_INTERPRETATION_SPEAKERS;
			slot.node = emscripten_create_wasm_audio_worklet_node(_shared.context, PROCESSOR_NAME, &options, &Process, user);
			if (slot.node > 0) {
				emscripten_audio_node_connect(slot.node, _shared.context, 0, 0);
			}
		}

		void DestroyNodeOnPage(void* user) {
			emscripten_destroy_web_audio_node(static_cast<EMSCRIPTEN_WEBAUDIO_T>(reinterpret_cast<intptr_t>(user)));
		}

		bool RunOnPage(void (*task)(void*), void* user, bool wait) {
			em_proxying_queue* queue = emscripten_proxy_get_system_queue();
			const pthread_t page = emscripten_main_runtime_thread_id();
			return wait ? emscripten_proxy_sync(queue, page, task, user) : emscripten_proxy_async(queue, page, task, user);
		}

		bool StartContext() {
			u32 expected = static_cast<u32>(ContextState::Unstarted);
			if (_shared.state.compare_exchange_strong(expected, static_cast<u32>(ContextState::Starting), std::memory_order_acq_rel)) {
				_shared.stack = Allocate(WORKLET_STACK_BYTES, MemTag::Audio, 16);
				if (!RunOnPage(&CreateContextOnPage, nullptr, false)) {
					Settle(ContextState::Failed);
				}
			}
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(OPEN_TIMEOUT_MS);
			while (_shared.state.load(std::memory_order_acquire) == static_cast<u32>(ContextState::Starting) &&
				   std::chrono::steady_clock::now() < deadline) {
				emscripten_futex_wait(&_shared.state, static_cast<u32>(ContextState::Starting), 50.0);
			}
			return _shared.state.load(std::memory_order_acquire) == static_cast<u32>(ContextState::Ready);
		}

		void ApplyWanted() {
			bool wanted = false;
			for (const Slot& slot : _slots) {
				wanted = wanted || (slot.device && slot.started);
			}
			ShalltearHostAudioWanted(_shared.context, wanted ? 1 : 0);
		}

		ma_result EnumerateWorklets(ma_context* context, ma_enum_devices_callback_proc callback, void* user) {
			ma_device_info info;
			DescribeWorklet(info);
			callback(context, ma_device_type_playback, &info, user);
			return MA_SUCCESS;
		}

		ma_result GetWorkletInfo(ma_context*, ma_device_type type, const ma_device_id*, ma_device_info* info) {
			if (type != ma_device_type_playback) {
				return MA_NO_DEVICE;
			}
			DescribeWorklet(*info);
			return MA_SUCCESS;
		}

		ma_result InitWorklet(ma_device* device, const ma_device_config* config, ma_device_descriptor* playback, ma_device_descriptor*) {
			if (config->deviceType != ma_device_type_playback) {
				return MA_DEVICE_TYPE_NOT_SUPPORTED;
			}
			if (!StartContext()) {
				return MA_FAILED_TO_OPEN_BACKEND_DEVICE;
			}
			Slot* slot = Find(nullptr);
			if (!slot) {
				return MA_TOO_MANY_OPEN_FILES;
			}
			slot->device = device;
			slot->started = false;
			slot->generation.fetch_add(1, std::memory_order_seq_cst);
			RunOnPage(&CreateNodeOnPage, KeyOf(*slot), true);
			if (slot->node <= 0) {
				slot->device = nullptr;
				return MA_FAILED_TO_OPEN_BACKEND_DEVICE;
			}
			ApplyWanted();
			playback->format = ma_format_f32;
			playback->channels = WORKLET_CHANNELS;
			playback->sampleRate = _shared.sampleRate;
			ma_channel_map_init_standard(ma_standard_channel_map_default, playback->channelMap, MA_MAX_CHANNELS, WORKLET_CHANNELS);
			playback->periodSizeInFrames = QUANTUM_FRAMES;
			playback->periodCount = 1;
			return MA_SUCCESS;
		}

		ma_result UninitWorklet(ma_device* device) {
			Slot* slot = Find(device);
			if (!slot) {
				return MA_SUCCESS;
			}
			slot->generation.fetch_add(1, std::memory_order_seq_cst);
			WaitForQuantum(*slot);
			RunOnPage(&DestroyNodeOnPage, reinterpret_cast<void*>(static_cast<intptr_t>(slot->node)), true);
			slot->node = 0;
			slot->started = false;
			slot->device = nullptr;
			ApplyWanted();
			return MA_SUCCESS;
		}

		ma_result StartWorklet(ma_device* device) {
			Slot* slot = Find(device);
			if (!slot) {
				return MA_INVALID_OPERATION;
			}
			slot->started = true;
			ApplyWanted();
			return MA_SUCCESS;
		}

		ma_result StopWorklet(ma_device* device) {
			Slot* slot = Find(device);
			if (!slot) {
				return MA_INVALID_OPERATION;
			}
			slot->started = false;
			ApplyWanted();
			WaitForQuantum(*slot);
			return MA_SUCCESS;
		}

		ma_result InitWorkletContext(ma_context*, const ma_context_config*, ma_backend_callbacks* callbacks) {
			callbacks->onContextEnumerateDevices = EnumerateWorklets;
			callbacks->onContextGetDeviceInfo = GetWorkletInfo;
			callbacks->onDeviceInit = InitWorklet;
			callbacks->onDeviceUninit = UninitWorklet;
			callbacks->onDeviceStart = StartWorklet;
			callbacks->onDeviceStop = StopWorklet;
			return MA_SUCCESS;
		}

	} // anonymous namespace

	std::span<const ma_backend> GetSystemBackends() {
		return SYSTEM_BACKENDS;
	}

	ma_backend GetNullBackend() {
		return ma_backend_custom;
	}

	void ConfigureContext(ma_context_config& config, AudioBackendKind kind) {
		config.custom.onContextInit = kind == AudioBackendKind::Null ? InitNullContext : InitWorkletContext;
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
