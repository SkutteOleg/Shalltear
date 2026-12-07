#include "Graphics/WebGPU/WebGPUInternal.h"

#include "Graphics/RHIBackend.h"
#include "Shalltear/Core/Memory.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <mutex>

extern "C" void ShalltearHostSettleWorkDone();

namespace Shalltear::RHI {

	namespace {

		struct LiveDevice {
			u64 serial = 0;
			DeviceImpl* impl = nullptr;
			const Device* owner = nullptr;
		};

		std::mutex _liveMutex;
		Vector<LiveDevice> _liveDevices{GetMemoryResource(MemTag::Graphics)};
		u64 _nextSerial = 1;
		WGPUFeatureName _extraRequiredFeature = static_cast<WGPUFeatureName>(0);

		u64 RegisterLive(DeviceImpl* impl) {
			std::lock_guard lock(_liveMutex);
			const u64 serial = _nextSerial++;
			_liveDevices.push_back({serial, impl});
			return serial;
		}

		void UnregisterLive(DeviceImpl* impl) {
			std::lock_guard lock(_liveMutex);
			std::erase_if(_liveDevices, [impl](const LiveDevice& live) { return live.impl == impl; });
		}

		DeviceImpl* FindLive(u64 serial) {
			std::lock_guard lock(_liveMutex);
			for (const LiveDevice& live : _liveDevices) {
				if (live.serial == serial) {
					return live.impl;
				}
			}
			return nullptr;
		}

		void SetLiveOwner(DeviceImpl* impl, const Device* owner) {
			std::lock_guard lock(_liveMutex);
			for (LiveDevice& live : _liveDevices) {
				if (live.impl == impl) {
					live.owner = owner;
				}
			}
		}

		void OnDeviceLost(WGPUDevice const*, WGPUDeviceLostReason reason, WGPUStringView message, void* userdata1, void*) {
			DeviceImpl* impl = FindLive(reinterpret_cast<uintptr_t>(userdata1));
			if (!impl || reason == WGPUDeviceLostReason_Destroyed || reason == WGPUDeviceLostReason_CallbackCancelled) {
				return;
			}
			impl->lostMessage = str(FromStringView(message));
			impl->MarkLost(impl->lostMessage.empty() ? "the browser gave no reason" : impl->lostMessage.c_str());
		}

		void OnUncapturedError(WGPUDevice const*, WGPUErrorType type, WGPUStringView message, void*, void*) {
			const char* kind = "validation";
			if (type == WGPUErrorType_OutOfMemory) {
				kind = "out of memory";
			} else if (type == WGPUErrorType_Internal) {
				kind = "internal";
			}
			SLT_LOG_ERROR("Graphics", "WebGPU {} error: {}", kind, FromStringView(message));
		}

		struct AdapterRequest {
			WGPURequestAdapterStatus status = WGPURequestAdapterStatus_Error;
			WGPUAdapter adapter = nullptr;
			str message;
		};

		struct DeviceRequest {
			WGPURequestDeviceStatus status = WGPURequestDeviceStatus_Error;
			WGPUDevice device = nullptr;
			str message;
		};

		struct WorkDone {
			bool done = false;
		};

		struct RequiredFeature {
			const char* name = nullptr;
			bool present = false;
		};

		const char* BackendName(WGPUBackendType type) {
			switch (type) {
			case WGPUBackendType_D3D11:
				return "D3D11";
			case WGPUBackendType_D3D12:
				return "D3D12";
			case WGPUBackendType_Metal:
				return "Metal";
			case WGPUBackendType_Vulkan:
				return "Vulkan";
			case WGPUBackendType_OpenGL:
				return "OpenGL";
			case WGPUBackendType_OpenGLES:
				return "OpenGL ES";
			default:
				return nullptr;
			}
		}

		str APIName(WGPUBackendType type) {
			const char* backend = BackendName(type);
			return backend ? std::format("WebGPU over {}", backend) : str("WebGPU");
		}

		str AdapterName(const WGPUAdapterInfo& info) {
			const std::string_view description = FromStringView(info.description);
			if (!description.empty()) {
				return str(description);
			}
			str name(FromStringView(info.vendor));
			const std::string_view architecture = FromStringView(info.architecture);
			if (!architecture.empty()) {
				name += name.empty() ? "" : " ";
				name += architecture;
			}
			const std::string_view device = FromStringView(info.device);
			if (!device.empty()) {
				name += name.empty() ? "" : " ";
				name += device;
			}
			return name.empty() ? str("WebGPU adapter") : name;
		}

		const char* FormatLabel(Format format) {
			switch (format) {
			case Format::R8Unorm:
				return "R8Unorm";
			case Format::RGBA8Unorm:
				return "RGBA8Unorm";
			case Format::RGBA8SRGB:
				return "RGBA8SRGB";
			case Format::BGRA8Unorm:
				return "BGRA8Unorm";
			case Format::BGRA8SRGB:
				return "BGRA8SRGB";
			case Format::RGBA16Float:
				return "RGBA16Float";
			case Format::RG16Float:
				return "RG16Float";
			case Format::R32Uint:
				return "R32Uint";
			case Format::D32Float:
				return "D32Float";
			case Format::BC5Unorm:
				return "BC5Unorm";
			case Format::BC7Unorm:
				return "BC7Unorm";
			case Format::BC7SRGB:
				return "BC7SRGB";
			case Format::BC6HUFloat:
				return "BC6HUFloat";
			case Format::RGBA32Float:
				return "RGBA32Float";
			case Format::ASTC4x4Unorm:
				return "ASTC4x4Unorm";
			case Format::ASTC4x4SRGB:
				return "ASTC4x4SRGB";
			case Format::E5B9G9R9UFloat:
				return "E5B9G9R9UFloat";
			case Format::Unknown:
			case Format::Count:
				break;
			}
			return "?";
		}

	} // anonymous namespace

	WGPUStringView ToStringView(std::string_view text) {
		WGPUStringView view = WGPU_STRING_VIEW_INIT;
		view.data = text.data();
		view.length = text.size();
		return view;
	}

	std::string_view FromStringView(WGPUStringView view) {
		if (!view.data) {
			return {};
		}
		return view.length == WGPU_STRLEN ? std::string_view(view.data) : std::string_view(view.data, view.length);
	}

	const char* FeatureName(WGPUFeatureName feature) {
		switch (feature) {
		case WGPUFeatureName_DepthClipControl:
			return "depth-clip-control";
		case WGPUFeatureName_TextureCompressionBC:
			return "texture-compression-bc";
		case WGPUFeatureName_TextureCompressionETC2:
			return "texture-compression-etc2";
		case WGPUFeatureName_TextureCompressionASTC:
			return "texture-compression-astc";
		case WGPUFeatureName_TimestampQuery:
			return "timestamp-query";
		case WGPUFeatureName_IndirectFirstInstance:
			return "indirect-first-instance";
		case WGPUFeatureName_RG11B10UfloatRenderable:
			return "rg11b10ufloat-renderable";
		case WGPUFeatureName_Float32Filterable:
			return "float32-filterable";
		case WGPUFeatureName_Float32Blendable:
			return "float32-blendable";
		case WGPUFeatureName_ClipDistances:
			return "clip-distances";
		case WGPUFeatureName_DualSourceBlending:
			return "dual-source-blending";
		case WGPUFeatureName_TextureComponentSwizzle:
			return "texture-component-swizzle";
		default:
			return "an unknown feature";
		}
	}

	bool DeviceImpl::Wait(WGPUFuture future) {
		if (!instance || future.id == 0) {
			return false;
		}
		WGPUFutureWaitInfo info = WGPU_FUTURE_WAIT_INFO_INIT;
		info.future = future;
		return wgpuInstanceWaitAny(instance, 1, &info, UINT64_MAX) == WGPUWaitStatus_Success;
	}

	bool DeviceImpl::Poll(WGPUFuture future) {
		if (!instance || future.id == 0) {
			return true;
		}
		WGPUFutureWaitInfo info = WGPU_FUTURE_WAIT_INFO_INIT;
		info.future = future;
		return wgpuInstanceWaitAny(instance, 1, &info, 0) == WGPUWaitStatus_Success;
	}

	void DeviceImpl::TrackWorkDone(FrameContext& frame) {
		if (frame.pending || lost || !queue) {
			return;
		}
		WGPUQueueWorkDoneCallbackInfo callback = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
		callback.mode = WGPUCallbackMode_WaitAnyOnly;
		callback.callback = [](WGPUQueueWorkDoneStatus, WGPUStringView, void*, void*) {};
		frame.workDone = wgpuQueueOnSubmittedWorkDone(queue, callback);
		frame.pending = true;
	}

	void DeviceImpl::ReapRetiring(bool waitAll) {
		size_t keep = 0;
		for (size_t i = 0; i < retiring.size(); ++i) {
			RetiredFrame& entry = retiring[i];
			const bool ready = waitAll ? (Wait(entry.workDone), true) : Poll(entry.workDone);
			if (ready) {
				FlushDeletionQueue(entry.deletions);
			} else {
				if (keep != i) {
					retiring[keep] = std::move(entry);
				}
				++keep;
			}
		}
		retiring.erase(retiring.begin() + static_cast<std::ptrdiff_t>(keep), retiring.end());
	}

	namespace {
#if defined(SLT_ENABLE_ASSERTS)
		constexpr bool SCOPE_EVERY_CREATION = true;
#else
		constexpr bool SCOPE_EVERY_CREATION = false;
#endif
	} // anonymous namespace

	void DeviceImpl::PushErrorScope(bool always) {
		if (device && !lost && (always || SCOPE_EVERY_CREATION)) {
			wgpuDevicePushErrorScope(device, WGPUErrorFilter_Validation);
		}
	}

	WGPUErrorType DeviceImpl::PopScope(str& outMessage) {
		struct Popped {
			WGPUErrorType type = WGPUErrorType_NoError;
			str message;
		} popped;
		WGPUPopErrorScopeCallbackInfo callback = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
		callback.mode = WGPUCallbackMode_WaitAnyOnly;
		callback.callback = [](WGPUPopErrorScopeStatus status, WGPUErrorType type, WGPUStringView message, void* userdata1, void*) {
			Popped* out = static_cast<Popped*>(userdata1);
			out->type = status == WGPUPopErrorScopeStatus_Success ? type : WGPUErrorType_NoError;
			out->message = str(FromStringView(message));
		};
		callback.userdata1 = &popped;
		Wait(wgpuDevicePopErrorScope(device, callback));
		outMessage = std::move(popped.message);
		return popped.type;
	}

	bool DeviceImpl::PopErrorScope(const char* what, std::string_view name, bool always) {
		if (!device || lost || !(always || SCOPE_EVERY_CREATION)) {
			return true;
		}
		str message;
		if (PopScope(message) != WGPUErrorType_NoError) {
			SLT_LOG_ERROR("Graphics", "{} failed ('{}'): {}", what, name, message);
			return false;
		}
		return true;
	}

	bool DeviceImpl::CreateCore(bool rebuild) {
		auto fail = [&](const str& reason) {
			if (rebuild) {
				rebuildFailure = reason;
			} else {
				SLT_LOG_ERROR("Graphics", "Device::Create failed: {}", reason);
			}
			DestroyCore();
			return false;
		};

		ShalltearHostSettleWorkDone();
		if (!instance) {
			const WGPUInstanceFeatureName timedWait = WGPUInstanceFeatureName_TimedWaitAny;
			WGPUInstanceDescriptor instanceDesc = WGPU_INSTANCE_DESCRIPTOR_INIT;
			instanceDesc.requiredFeatureCount = 1;
			instanceDesc.requiredFeatures = &timedWait;
			instance = wgpuCreateInstance(&instanceDesc);
			if (!instance) {
				return fail("this browser has no WebGPU instance with blocking waits");
			}
		}

		AdapterRequest adapterRequest;
		WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
		options.featureLevel = WGPUFeatureLevel_Core;
		options.powerPreference = WGPUPowerPreference_HighPerformance;
		WGPURequestAdapterCallbackInfo adapterCallback = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
		adapterCallback.mode = WGPUCallbackMode_WaitAnyOnly;
		adapterCallback.callback = [](WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message, void* userdata1, void*) {
			AdapterRequest* out = static_cast<AdapterRequest*>(userdata1);
			out->status = status;
			out->adapter = adapter;
			out->message = str(FromStringView(message));
		};
		adapterCallback.userdata1 = &adapterRequest;
		if (!Wait(wgpuInstanceRequestAdapter(instance, &options, adapterCallback)) || adapterRequest.status != WGPURequestAdapterStatus_Success ||
			!adapterRequest.adapter) {
			if (adapterRequest.adapter) {
				wgpuAdapterRelease(adapterRequest.adapter);
			}
			return fail(adapterRequest.message.empty() ? str("the browser has no WebGPU adapter")
													   : std::format("the browser has no WebGPU adapter ({})", adapterRequest.message));
		}
		adapter = adapterRequest.adapter;

		WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
		AdapterInfo described;
		if (wgpuAdapterGetInfo(adapter, &info) == WGPUStatus_Success) {
			described.name = AdapterName(info);
			described.discrete = info.adapterType == WGPUAdapterType_DiscreteGPU;
			adapterType = info.adapterType;
			backendType = info.backendType;
			vendorId = info.vendorID;
			deviceId = info.deviceID;
			wgpuAdapterInfoFreeMembers(info);
		} else {
			described.name = "WebGPU adapter";
		}
		adapters.clear();
		adapters.push_back(described);

		const bool bc = wgpuAdapterHasFeature(adapter, WGPUFeatureName_TextureCompressionBC);
		const bool astc = wgpuAdapterHasFeature(adapter, WGPUFeatureName_TextureCompressionASTC);
		const RequiredFeature required[] = {
			{FeatureName(WGPUFeatureName_Float32Filterable), wgpuAdapterHasFeature(adapter, WGPUFeatureName_Float32Filterable) != 0},
			{FeatureName(WGPUFeatureName_IndirectFirstInstance), wgpuAdapterHasFeature(adapter, WGPUFeatureName_IndirectFirstInstance) != 0},
			{"texture-compression-bc or texture-compression-astc", bc || astc},
			{_extraRequiredFeature != 0 ? FeatureName(_extraRequiredFeature) : nullptr,
			 _extraRequiredFeature == 0 || wgpuAdapterHasFeature(adapter, _extraRequiredFeature) != 0},
		};
		for (const RequiredFeature& feature : required) {
			if (feature.name && !feature.present) {
				SLT_LOG_ERROR("Graphics", "  adapter 0: '{}' rejected: {} missing", described.name, feature.name);
				return fail("no adapter satisfies the WebGPU feature contract");
			}
		}
		const bool swizzle = wgpuAdapterHasFeature(adapter, WGPUFeatureName_TextureComponentSwizzle) != 0;
		const bool timestamp = wgpuAdapterHasFeature(adapter, WGPUFeatureName_TimestampQuery) != 0;
		if (rebuild && ((compressionBC && !bc) || (compressionASTC && !astc) || (componentSwizzle && !swizzle))) {
			return fail("adapter lost feature in use");
		}
		compressionBC = bc;
		compressionASTC = astc;
		componentSwizzle = swizzle;
		timestamps = timestamp;

		Vector<WGPUFeatureName> features{GetMemoryResource(MemTag::Graphics)};
		features.push_back(WGPUFeatureName_Float32Filterable);
		features.push_back(WGPUFeatureName_IndirectFirstInstance);
		for (const auto& [wanted, taken] : {std::pair{WGPUFeatureName_TextureCompressionBC, bc}, std::pair{WGPUFeatureName_TextureCompressionASTC, astc},
											std::pair{WGPUFeatureName_TextureComponentSwizzle, swizzle},
											std::pair{WGPUFeatureName_TimestampQuery, timestamp}}) {
			if (taken) {
				features.push_back(wanted);
			}
		}

		WGPULimits supported = WGPU_LIMITS_INIT;
		if (wgpuAdapterGetLimits(adapter, &supported) != WGPUStatus_Success) {
			return fail("the adapter's limits couldn't be read");
		}

		DeviceRequest deviceRequest;
		const uintptr_t serial = static_cast<uintptr_t>(RegisterLive(this));
		WGPUDeviceDescriptor deviceDesc = WGPU_DEVICE_DESCRIPTOR_INIT;
		deviceDesc.label = ToStringView("Shalltear");
		deviceDesc.requiredFeatureCount = features.size();
		deviceDesc.requiredFeatures = features.data();
		deviceDesc.requiredLimits = &supported;
		deviceDesc.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
		deviceDesc.deviceLostCallbackInfo.callback = &OnDeviceLost;
		deviceDesc.deviceLostCallbackInfo.userdata1 = reinterpret_cast<void*>(serial);
		deviceDesc.uncapturedErrorCallbackInfo.callback = &OnUncapturedError;
		WGPURequestDeviceCallbackInfo deviceCallback = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
		deviceCallback.mode = WGPUCallbackMode_WaitAnyOnly;
		deviceCallback.callback = [](WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message, void* userdata1, void*) {
			DeviceRequest* out = static_cast<DeviceRequest*>(userdata1);
			out->status = status;
			out->device = device;
			out->message = str(FromStringView(message));
		};
		deviceCallback.userdata1 = &deviceRequest;
		if (!Wait(wgpuAdapterRequestDevice(adapter, &deviceDesc, deviceCallback)) || deviceRequest.status != WGPURequestDeviceStatus_Success ||
			!deviceRequest.device) {
			if (deviceRequest.device) {
				wgpuDeviceRelease(deviceRequest.device);
			}
			return fail(std::format("the device request failed ({})", deviceRequest.message.empty() ? "no reason given" : deviceRequest.message));
		}
		device = deviceRequest.device;
		if (wgpuDeviceGetLimits(device, &limits) != WGPUStatus_Success) {
			limits = supported;
		}
		queue = wgpuDeviceGetQueue(device);
		heapLimit = std::min<u64>(limits.maxStorageBufferBindingSize, limits.maxBufferSize) & ~(HEAP_ALIGNMENT - 1);

		if (!rebuild) {
			SLT_LOG_INFO("Graphics", "Selected adapter: '{}' ({})", described.name, APIName(backendType));
			str lacking;
			for (u32 index = 1; index < static_cast<u32>(Format::Count); ++index) {
				const Format format = static_cast<Format>(index);
				if (!SupportsTextureFormat(format, TextureUsage::Sampled)) {
					lacking += lacking.empty() ? "" : ", ";
					lacking += FormatLabel(format);
				}
			}
			if (!lacking.empty()) {
				SLT_LOG_INFO("Graphics", "texture formats this device lacks: {}", lacking);
			}
		}
		return true;
	}

	void DeviceImpl::DestroyCore() {
		UnregisterLive(this);
		if (queue) {
			wgpuQueueRelease(queue);
		}
		if (device) {
			wgpuDeviceDestroy(device);
			wgpuDeviceRelease(device);
		}
		if (adapter) {
			wgpuAdapterRelease(adapter);
		}
		queue = nullptr;
		device = nullptr;
		adapter = nullptr;
	}

	bool DeviceImpl::CreateObjects() {
		if (!CreateHeap(heapCapacity > 0 ? heapCapacity : std::min(HEAP_INITIAL_CAPACITY, heapLimit))) {
			return false;
		}
		WGPUBindGroupLayoutDescriptor emptyDesc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
		emptyLayout = wgpuDeviceCreateBindGroupLayout(device, &emptyDesc);
		WGPUBindGroupDescriptor emptyGroupDesc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
		emptyGroupDesc.layout = emptyLayout;
		emptyGroup = wgpuDeviceCreateBindGroup(device, &emptyGroupDesc);
		for (FrameContext& frame : frames) {
			frame.commandListImpl.device = this;
			frame.commandList._impl = &frame.commandListImpl;
		}
		return emptyLayout && emptyGroup && CreateTableObjects();
	}

	void DeviceImpl::ReleaseObjects() {
		if (device && !lost) {
			WorkDone done;
			WGPUQueueWorkDoneCallbackInfo callback = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
			callback.mode = WGPUCallbackMode_WaitAnyOnly;
			callback.callback = [](WGPUQueueWorkDoneStatus, WGPUStringView, void* userdata1, void*) { static_cast<WorkDone*>(userdata1)->done = true; };
			callback.userdata1 = &done;
			Wait(wgpuQueueOnSubmittedWorkDone(queue, callback));
		}
		UnconfigureSurfaces();
		ReapRetiring(true);
		for (FrameContext& frame : frames) {
			if (frame.pending) {
				Wait(frame.workDone);
				frame.pending = false;
			}
			CommandListImpl& list = frame.commandListImpl;
			if (list.renderPass) {
				wgpuRenderPassEncoderRelease(list.renderPass);
			}
			if (list.computePass) {
				wgpuComputePassEncoderRelease(list.computePass);
			}
			if (list.encoder) {
				wgpuCommandEncoderRelease(list.encoder);
			}
			list.renderPass = nullptr;
			list.computePass = nullptr;
			list.encoder = nullptr;
			for (RingBlock& block : frame.ring) {
				if (BufferResource* resource = buffers.Resolve(block.handle)) {
					Free(resource->cpu);
					if (resource->inHeap) {
						FreeHeapRange(resource->range);
					}
					*resource = BufferResource{};
					buffers.Release(block.handle.index);
				}
			}
			frame.ring.clear();
			frame.ringActive = 0;
			ReleaseRecords(frame);
			for (StagingPage& page : frame.staging) {
				wgpuBufferDestroy(page.buffer);
				wgpuBufferRelease(page.buffer);
			}
			frame.staging.clear();
			frame.readbacks.clear();
			FlushDeletionQueue(frame.deletionQueue);
		}
		FlushDeletionQueue(immediateDeletions);

		ClearGroupCaches();
		for (GroupLayout& layout : groupLayouts) {
			wgpuBindGroupLayoutRelease(layout.layout);
		}
		groupLayouts.clear();
		groupLayoutByHash.clear();
		if (emptyGroup) {
			wgpuBindGroupRelease(emptyGroup);
		}
		if (emptyLayout) {
			wgpuBindGroupLayoutRelease(emptyLayout);
		}
		emptyGroup = nullptr;
		emptyLayout = nullptr;
		ReleaseTableObjects();
		ReleaseUnwrittenObjects();
		for (auto& [key, pipeline] : blitPipelines) {
			wgpuRenderPipelineRelease(pipeline);
		}
		blitPipelines.clear();
		if (blitPipelineLayout) {
			wgpuPipelineLayoutRelease(blitPipelineLayout);
		}
		if (blitLayout) {
			wgpuBindGroupLayoutRelease(blitLayout);
		}
		if (blitModule) {
			wgpuShaderModuleRelease(blitModule);
		}
		if (blitSampler) {
			wgpuSamplerRelease(blitSampler);
		}
		blitPipelineLayout = nullptr;
		blitLayout = nullptr;
		blitModule = nullptr;
		blitSampler = nullptr;

		for (SlotPage& page : slotPages) {
			wgpuBufferDestroy(page.buffer);
			wgpuBufferRelease(page.buffer);
			Free(page.cpu);
		}
		slotPages.clear();
		slotPage = 0;
		zeroPush = {};
		for (WGPUBuffer* owned : {&indirectArguments, &copyScratch, &heap}) {
			if (*owned) {
				wgpuBufferDestroy(*owned);
				wgpuBufferRelease(*owned);
			}
			*owned = nullptr;
		}
		indirectCapacity = 0;
		indirectUsed = 0;
		copyScratchCapacity = 0;

		for (auto& slot : buffers.slots) {
			BufferResource& resource = slot.resource;
			if (slot.alive && resource.buffer) {
				wgpuBufferDestroy(resource.buffer);
				wgpuBufferRelease(resource.buffer);
			}
			resource.buffer = nullptr;
		}
		for (auto& slot : textures.slots) {
			TextureResource& resource = slot.resource;
			if (slot.alive) {
				for (WGPUTextureView view : resource.levelViews) {
					if (view) {
						wgpuTextureViewRelease(view);
					}
				}
				if (resource.view) {
					wgpuTextureViewRelease(resource.view);
				}
				if (resource.texture) {
					wgpuTextureDestroy(resource.texture);
					wgpuTextureRelease(resource.texture);
				}
			}
			resource.levelViews.clear();
			resource.view = nullptr;
			resource.texture = nullptr;
		}
		for (auto& slot : samplers.slots) {
			if (slot.alive && slot.resource.sampler) {
				wgpuSamplerRelease(slot.resource.sampler);
			}
			slot.resource.sampler = nullptr;
		}
		for (auto& slot : pipelines.slots) {
			PipelineResource& resource = slot.resource;
			for (PipelineVariant& variant : resource.variants) {
				wgpuRenderPipelineRelease(variant.pipeline);
			}
			resource.variants.clear();
			if (resource.computePipeline) {
				wgpuComputePipelineRelease(resource.computePipeline);
			}
			for (WGPUShaderModule* module : {&resource.vertexModule, &resource.pixelModule, &resource.computeModule}) {
				if (*module) {
					wgpuShaderModuleRelease(*module);
				}
				*module = nullptr;
			}
			if (resource.layout) {
				wgpuPipelineLayoutRelease(resource.layout);
			}
			resource.computePipeline = nullptr;
			resource.layout = nullptr;
		}
		dirtyBuffers.clear();
		frameIndex = 0;
	}

	bool DeviceImpl::RestoreObjects() {
		if (!CreateObjects()) {
			rebuildFailure = "object creation failed";
			return false;
		}
		for (u32 index = 1; index < buffers.slots.size(); ++index) {
			auto& slot = buffers.slots[index];
			if (!slot.alive) {
				continue;
			}
			if (!CreateBufferObject(slot.resource, nullptr)) {
				rebuildFailure = "buffer creation failed";
				return false;
			}
			if (slot.resource.access == MemoryAccess::CPUToGPU) {
				MarkDirty(index, slot.resource, 0, slot.resource.size);
			}
		}
		for (auto& slot : textures.slots) {
			if (slot.alive && !CreateTextureObjects(slot.resource, nullptr)) {
				rebuildFailure = "texture creation failed";
				return false;
			}
			slot.resource.tableFilled = false;
		}
		for (auto& slot : samplers.slots) {
			if (slot.alive && !CreateSamplerObject(slot.resource)) {
				rebuildFailure = "sampler creation failed";
				return false;
			}
		}
		ConfigureSurfaces();
		if (lost) {
			rebuildFailure = "lost again";
			return false;
		}
		return true;
	}

	Device* Device::Create(const DeviceDesc& desc) {
		DeviceImpl* impl = New<DeviceImpl>(MemTag::Graphics);
		impl->desc = desc;
		impl->mainThread = std::this_thread::get_id();
		if (!impl->CreateCore(false)) {
			if (impl->instance) {
				wgpuInstanceRelease(impl->instance);
			}
			Delete(impl);
			return nullptr;
		}
		if (!impl->CreateObjects()) {
			SLT_LOG_ERROR("Graphics", "Device::Create failed: object creation failed");
			impl->ReleaseObjects();
			impl->DestroyCore();
			wgpuInstanceRelease(impl->instance);
			Delete(impl);
			return nullptr;
		}

		Device* device = New<Device>(MemTag::Graphics);
		device->_impl = impl;
		SetLiveOwner(impl, device);
		return device;
	}

	void Device::Destroy(Device* device) {
		if (!device) {
			return;
		}
		DeviceImpl* impl = device->_impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		SLT_CORE_ASSERT_MSG(!impl->inFrame, "Device::Destroy called inside a frame");

		if (!impl->swapChains.empty()) {
			SLT_LOG_ERROR("Graphics", "{} swapchain(s) still alive at device teardown. Destroying", impl->swapChains.size());
			while (!impl->swapChains.empty()) {
				device->DestroySwapChain(impl->swapChains.back());
			}
		}

		impl->ReleaseObjects();

		auto reportLeaks = [](const char* kind, u32 count) {
			if (count > 0) {
				SLT_LOG_ERROR("Graphics", "{} {} object(s) leaked at device teardown", count, kind);
			}
		};
		reportLeaks("buffer", impl->buffers.liveCount);
		reportLeaks("texture", impl->textures.liveCount);
		reportLeaks("sampler", impl->samplers.liveCount);
		reportLeaks("pipeline", impl->pipelines.liveCount);
		SLT_CORE_ASSERT_MSG(impl->buffers.liveCount == 0 && impl->textures.liveCount == 0 && impl->samplers.liveCount == 0 &&
								impl->pipelines.liveCount == 0,
							"GPU resources leaked at device teardown (see log)");
		for (auto& slot : impl->buffers.slots) {
			Free(slot.resource.cpu);
			slot.resource.cpu = nullptr;
		}

		impl->DestroyCore();
		if (impl->instance) {
			wgpuInstanceRelease(impl->instance);
		}
		Delete(impl);
		Delete(device);
	}

	bool Device::IsLost() const {
		return _impl->lost;
	}

	u32 Device::GetFailedRebuildCount() const {
		return _impl->failedRebuilds;
	}

	void Device::SimulateLoss(u32 failedRebuilds) {
		SLT_RHI_ASSERT_MAIN_THREAD(_impl);
		_impl->simulatedFailures = failedRebuilds;
		_impl->MarkLost(nullptr);
		if (_impl->device) {
			wgpuDeviceDestroy(_impl->device);
		}
	}

	bool Device::Recover() {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		SLT_CORE_ASSERT_MSG(!impl->inFrame, "Recover called inside a frame");
		if (!impl->lost) {
			return true;
		}
		const auto started = std::chrono::steady_clock::now();
		if (started < impl->nextRebuild) {
			return false;
		}

		impl->ReleaseObjects();
		impl->DestroyCore();
		impl->lost = false;
		const auto lostAt = impl->lostAt;
		bool rebuilt = false;
		if (impl->simulatedFailures > 0) {
			--impl->simulatedFailures;
			impl->rebuildFailure = "simulated";
		} else {
			rebuilt = impl->CreateCore(true) && impl->RestoreObjects();
		}
		if (!rebuilt) {
			impl->ReleaseObjects();
			impl->DestroyCore();
			const bool lostAgain = impl->lost;
			impl->lost = true;
			impl->lostAt = lostAt;
			if (!lostAgain) {
				impl->nextRebuild = started + std::chrono::milliseconds(REBUILD_RETRY_MS);
			}
			++impl->failedRebuilds;
			if (LogsFailedRebuild(impl->failedRebuilds)) {
				SLT_LOG_WARN("Graphics", "couldn't rebuild device ({}, {} attempt(s) in {} s). Retrying", impl->rebuildFailure, impl->failedRebuilds,
							 std::chrono::duration_cast<std::chrono::seconds>(started - lostAt).count());
			}
			return false;
		}

		SetLiveOwner(impl, this);
		impl->failedRebuilds = 0;
		impl->deadPipelineWarned = false;
		const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
		SLT_LOG_INFO("Graphics", "device rebuilt in {} ms ({} buffer(s), {} texture(s), {} sampler(s), {} swapchain(s))", elapsed.count(),
					 impl->buffers.liveCount, impl->textures.liveCount, impl->samplers.liveCount, impl->swapChains.size());
		return true;
	}

	void DeviceImpl::MarkLost(const char* reason) {
		if (lost) {
			return;
		}
		lost = true;
		lossSimulated = reason == nullptr;
		const auto now = std::chrono::steady_clock::now();
		lostAt = now;
		if (lossSimulated) {
			nextRebuild = now;
			SLT_LOG_WARN("Graphics", "device loss simulated");
			return;
		}
		const u32 inWindow = losses.Note(static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(now - created).count()));
		const u64 delayMs = RebuildDelayMs(inWindow);
		nextRebuild = now + std::chrono::milliseconds(delayMs);
		SLT_LOG_ERROR("Graphics", "device lost ({}, {} loss(es) in last {} s). Rebuilding in {} s", reason, inWindow, LOSS_WINDOW_MS / 1000,
					  delayMs / 1000);
	}

	std::span<const AdapterInfo> Device::GetAdapters() const {
		return {_impl->adapters.data(), _impl->adapters.size()};
	}

	const AdapterInfo& Device::GetSelectedAdapter() const {
		return _impl->adapters[0];
	}

	u32 Device::GetSupportedSampleCounts(Format format, TextureUsage usage) const {
		switch (format) {
		case Format::R8Unorm:
		case Format::RGBA8Unorm:
		case Format::RGBA8SRGB:
		case Format::BGRA8Unorm:
		case Format::BGRA8SRGB:
		case Format::RGBA16Float:
		case Format::RG16Float:
		case Format::D32Float:
			break;
		default:
			return 1;
		}
		const bool depth = IsDepthFormat(format);
		if ((HasFlag(usage, TextureUsage::DepthStencil) && !depth) || (HasFlag(usage, TextureUsage::RenderTarget) && depth)) {
			return 1;
		}
		return 1u | 4u;
	}

	bool Device::SupportsFormat(Format format, TextureUsage usage) const {
		return _impl->SupportsTextureFormat(format, usage);
	}

	bool Device::SupportsFillMode(FillMode fill) const {
		return fill == FillMode::Solid;
	}

	bool DeviceImpl::SupportsTextureFormat(Format format, TextureUsage usage) const {
		if (ToWebGPUFormat(format) == WGPUTextureFormat_Undefined) {
			return false;
		}
		if (IsBlockCompressed(format)) {
			const bool present = IsASTC(format) ? compressionASTC : compressionBC;
			return present && !HasFlag(usage, TextureUsage::RenderTarget) && !HasFlag(usage, TextureUsage::DepthStencil);
		}
		if (HasFlag(usage, TextureUsage::DepthStencil) && !IsDepthFormat(format)) {
			return false;
		}
		if (HasFlag(usage, TextureUsage::RenderTarget) && !IsColorRenderable(format)) {
			return false;
		}
		return true;
	}

	str Device::BuildReport() const {
		const DeviceImpl& impl = *_impl;
		str out;
		if (!impl.adapter) {
			return out;
		}
		const WGPULimits& limits = impl.limits;
		out += std::format("device '{}': {}, vendor {:#06x}, device {:#06x}\n", impl.adapters[0].name, APIName(impl.backendType),
						   impl.vendorId, impl.deviceId);
		auto row = [&](std::string_view kind, std::string_view name, bool present) { out += std::format("{} {}: {}\n", kind, name, present ? "yes" : "no"); };
		auto limit = [&out](std::string_view name, u64 value) { out += std::format("limit {}: {}\n", name, value); };
		auto has = [&impl](WGPUFeatureName feature) { return wgpuAdapterHasFeature(impl.adapter, feature) != 0; };
		row("required", FeatureName(WGPUFeatureName_Float32Filterable), has(WGPUFeatureName_Float32Filterable));
		row("required", FeatureName(WGPUFeatureName_IndirectFirstInstance), has(WGPUFeatureName_IndirectFirstInstance));
		row("required", "texture-compression-bc or texture-compression-astc", impl.compressionBC || impl.compressionASTC);
		row("optional", FeatureName(WGPUFeatureName_TextureCompressionBC), impl.compressionBC);
		row("optional", FeatureName(WGPUFeatureName_TextureCompressionASTC), impl.compressionASTC);
		row("optional", FeatureName(WGPUFeatureName_TextureComponentSwizzle), impl.componentSwizzle);
		row("optional", FeatureName(WGPUFeatureName_TimestampQuery), impl.timestamps);
		for (WGPUFeatureName listed : {WGPUFeatureName_DepthClipControl, WGPUFeatureName_RG11B10UfloatRenderable, WGPUFeatureName_Float32Blendable,
									   WGPUFeatureName_ClipDistances, WGPUFeatureName_DualSourceBlending, WGPUFeatureName_TextureCompressionETC2}) {
			row("listed", FeatureName(listed), has(listed));
		}
		limit("maxTextureDimension2D", limits.maxTextureDimension2D);
		limit("maxTextureArrayLayers", limits.maxTextureArrayLayers);
		limit("maxBindGroups", limits.maxBindGroups);
		limit("maxBufferSize", limits.maxBufferSize);
		limit("maxStorageBufferBindingSize", limits.maxStorageBufferBindingSize);
		limit("maxUniformBufferBindingSize", limits.maxUniformBufferBindingSize);
		limit("maxSampledTexturesPerShaderStage", limits.maxSampledTexturesPerShaderStage);
		limit("maxSamplersPerShaderStage", limits.maxSamplersPerShaderStage);
		limit("maxStorageBuffersPerShaderStage", limits.maxStorageBuffersPerShaderStage);
		limit("maxDynamicUniformBuffersPerPipelineLayout", limits.maxDynamicUniformBuffersPerPipelineLayout);
		limit("maxColorAttachments", limits.maxColorAttachments);
		limit("maxColorAttachmentBytesPerSample", limits.maxColorAttachmentBytesPerSample);
		limit("maxComputeInvocationsPerWorkgroup", limits.maxComputeInvocationsPerWorkgroup);
		limit("minUniformBufferOffsetAlignment", limits.minUniformBufferOffsetAlignment);
		limit("heap capacity", impl.heapCapacity);
		limit("heap limit", impl.heapLimit);
		return out;
	}

	VideoMemoryInfo Device::GetVideoMemoryInfo() const {
		return {};
	}

	u32 Device::GetLiveBufferCount() const {
		return _impl->buffers.liveCount;
	}

	u32 Device::GetLiveTextureCount() const {
		return _impl->textures.liveCount;
	}

	u32 Device::GetLiveSamplerCount() const {
		return _impl->samplers.liveCount;
	}

	u32 Device::GetLivePipelineCount() const {
		return _impl->pipelines.liveCount;
	}

	void Device::WaitIdle() {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		if (impl->lost || !impl->queue) {
			return;
		}
		impl->FlushCPUWrites();
		WorkDone done;
		WGPUQueueWorkDoneCallbackInfo callback = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
		callback.mode = WGPUCallbackMode_WaitAnyOnly;
		callback.callback = [](WGPUQueueWorkDoneStatus, WGPUStringView, void* userdata1, void*) { static_cast<WorkDone*>(userdata1)->done = true; };
		callback.userdata1 = &done;
		impl->Wait(wgpuQueueOnSubmittedWorkDone(impl->queue, callback));
		impl->ReapRetiring(true);
		for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
			FrameContext& frame = impl->frames[i];
			if (frame.pending && !(impl->inFrame && i == impl->frameIndex)) {
				impl->Wait(frame.workDone);
				frame.pending = false;
				impl->RefreshReadbacks(frame);
			}
		}
	}

	void Device::FreeDestroyedResources() {
		SLT_RHI_ASSERT_MAIN_THREAD(_impl);
		SLT_CORE_ASSERT_MSG(!_impl->inFrame, "FreeDestroyedResources inside a frame");
		WaitIdle();
		for (FrameContext& frame : _impl->frames) {
			_impl->FlushDeletionQueue(frame.deletionQueue);
		}
		_impl->FlushDeletionQueue(_impl->immediateDeletions);
	}

	void Device::LoadPipelineCache(std::span<const u8>) {
	}

	size_t Device::SavePipelineCache(std::span<u8>) const {
		return 0;
	}

	CommandList* Device::BeginFrame() {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		SLT_CORE_ASSERT_MSG(!impl->inFrame, "BeginFrame called twice without EndFrame");

		if (impl->instance) {
			wgpuInstanceProcessEvents(impl->instance);
		}
		impl->ReapRetiring(false);

		FrameContext& frame = impl->frames[impl->frameIndex];
		if (frame.pending) {
			if (!frame.readbacks.empty()) {
				impl->Wait(frame.workDone);
				frame.pending = false;
				impl->RefreshReadbacks(frame);
				impl->FlushDeletionQueue(frame.deletionQueue);
			} else if (impl->Poll(frame.workDone)) {
				frame.pending = false;
				impl->FlushDeletionQueue(frame.deletionQueue);
			} else if (impl->retiring.size() < MAX_RETIRING_FRAMES) {
				impl->retiring.push_back(RetiredFrame{frame.workDone, std::move(frame.deletionQueue)});
				frame.deletionQueue = DeletionQueue{};
				frame.workDone = {};
				frame.pending = false;
			} else {
				impl->Wait(frame.workDone);
				frame.pending = false;
				impl->FlushDeletionQueue(frame.deletionQueue);
			}
		} else {
			impl->FlushDeletionQueue(frame.deletionQueue);
		}
		if (!impl->lost) {
			std::erase_if(frame.ring, [impl](const RingBlock& block) {
				BufferResource* resource = impl->buffers.Resolve(block.handle);
				if (resource && resource->inHeap) {
					return false;
				}
				if (resource) {
					Free(resource->cpu);
					*resource = BufferResource{};
					impl->buffers.Release(block.handle.index);
				}
				return true;
			});
		}
		for (RingBlock& block : frame.ring) {
			block.used = 0;
		}
		frame.ringActive = 0;
		impl->ReleaseRecords(frame);
		impl->ResetSlots();
		impl->TrimGroupCache();
		impl->indirectUsed = 0;
		impl->frameHeapGrowth = 0;
		++impl->frameNumber;
		if (!impl->lost) {
			impl->EnsureHeapReserve();
		}

		CommandListImpl& list = frame.commandListImpl;
		list = CommandListImpl{};
		list.device = impl;
		if (!impl->lost) {
			WGPUCommandEncoderDescriptor encoderDesc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
			list.encoder = wgpuDeviceCreateCommandEncoder(impl->device, &encoderDesc);
		}
		impl->inFrame = true;
		return &frame.commandList;
	}

	void Device::EndFrame() {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		SLT_CORE_ASSERT_MSG(impl->inFrame, "EndFrame without BeginFrame");

		FrameContext& frame = impl->frames[impl->frameIndex];
		CommandListImpl& list = frame.commandListImpl;
		SLT_CORE_ASSERT_MSG(!list.inRenderPass, "EndFrame inside an open render pass");
		impl->EndComputePass(list);

		if (impl->lost || !list.encoder) {
			if (list.encoder) {
				wgpuCommandEncoderRelease(list.encoder);
				list.encoder = nullptr;
			}
			frame.readbacks.clear();
			impl->inFrame = false;
			return;
		}

		impl->FlushCPUWrites();
		Vector<WGPUTexture> presentedTextures{GetMemoryResource(MemTag::Graphics)};
		impl->EncodeSwapChainPresents(list.encoder, presentedTextures);
		WGPUCommandBufferDescriptor bufferDesc = WGPU_COMMAND_BUFFER_DESCRIPTOR_INIT;
		WGPUCommandBuffer commands = wgpuCommandEncoderFinish(list.encoder, &bufferDesc);
		wgpuCommandEncoderRelease(list.encoder);
		list.encoder = nullptr;
		wgpuQueueSubmit(impl->queue, 1, &commands);
		wgpuCommandBufferRelease(commands);
		for (WGPUTexture texture : presentedTextures) {
			wgpuTextureRelease(texture);
		}

		if (!frame.readbacks.empty() || !frame.deletionQueue.IsEmpty()) {
			impl->TrackWorkDone(frame);
		} else {
			frame.workDone = {};
			frame.pending = false;
		}
		impl->heapPeak = std::max(impl->heapPeak, impl->frameHeapGrowth);

		impl->inFrame = false;
		impl->frameIndex = (impl->frameIndex + 1) % FRAMES_IN_FLIGHT;
	}

	bool Device::IsInFrame() const {
		return _impl->inFrame;
	}

	TransientAllocation Device::AllocateTransient(u64 size, u64 alignment) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		SLT_CORE_ASSERT_MSG(impl->inFrame, "AllocateTransient outside a frame");
		SLT_CORE_ASSERT(size > 0 && IsPowerOfTwo(alignment));

		RingBlock& block = impl->EnsureRingSpace(size, alignment);
		const u64 offset = AlignUp(block.used, alignment);
		block.used = offset + size;

		BufferResource* resource = impl->buffers.Resolve(block.handle);
		TransientAllocation allocation;
		if (!resource) {
			return allocation;
		}
		impl->MarkDirty(block.handle.index, *resource, offset, offset + size);
		allocation.buffer = block.handle;
		allocation.offset = offset;
		allocation.cpu = resource->cpu + offset;
		return allocation;
	}

	ShaderTarget GetDeviceShaderTarget() {
		return ShaderTarget::WGSL;
	}

	DeviceImpl* WebGPUInternal::ImplOf(const Device& device) {
		std::lock_guard lock(_liveMutex);
		for (const LiveDevice& live : _liveDevices) {
			if (live.owner == &device) {
				return live.impl;
			}
		}
		return nullptr;
	}

	void WebGPUInternal::RequireFeatureForTest(WGPUFeatureName feature) {
		_extraRequiredFeature = feature;
	}

	u64 WebGPUInternal::GetHeapCapacity(const Device& device) {
		const DeviceImpl* impl = ImplOf(device);
		return impl ? impl->heapCapacity : 0;
	}

	u32 WebGPUInternal::GetPipelineVariantCount(const Device& device, PipelineHandle pipeline) {
		DeviceImpl* impl = ImplOf(device);
		PipelineResource* resource = impl ? impl->pipelines.Resolve(pipeline) : nullptr;
		return resource ? static_cast<u32>(resource->variants.size()) : 0;
	}

	bool WebGPUInternal::GrowHeapForTest(Device& device, u64 capacity) {
		DeviceImpl* impl = ImplOf(device);
		return impl && capacity > impl->heapCapacity && impl->GrowHeap(capacity - impl->heapCapacity);
	}

} // namespace Shalltear::RHI
