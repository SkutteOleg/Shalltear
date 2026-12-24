#include "Graphics/Metal/MetalInternal.h"

#include "Shalltear/Core/Profiler.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <iterator>

namespace Shalltear::RHI {

	namespace {

		bool SupportsASTC(id<MTLDevice> device) {
			return [device supportsFamily:MTLGPUFamilyApple2];
		}

		bool SupportsCubeArray(id<MTLDevice> device) {
#if TARGET_OS_SIMULATOR
			(void)device;
			return false;
#else
			return [device supportsFamily:MTLGPUFamilyApple4] || [device supportsFamily:MTLGPUFamilyMac2];
#endif
		}

		bool SupportsBC(id<MTLDevice> device) {
#if !TARGET_OS_IPHONE
			return [device supportsBCTextureCompression];
#else
			(void)device;
			return false;
#endif
		}

		bool SupportsMemoryless(id<MTLDevice> device) {
#if TARGET_OS_SIMULATOR
			(void)device;
			return false;
#else
			return [device supportsFamily:MTLGPUFamilyApple1];
#endif
		}

		id<MTLDevice> SelectMetalDevice(const DeviceDesc& desc, Vector<AdapterInfo>& outAdapters, u32& outSelected) {
			outAdapters.clear();
			outSelected = 0;
#if !TARGET_OS_IPHONE
			NSArray<id<MTLDevice>>* devices = MTLCopyAllDevices();
			if (devices.count > 0) {
				for (id<MTLDevice> dev in devices) {
					AdapterInfo info;
					info.name = dev.name ? str(dev.name.UTF8String) : str("Apple GPU");
					info.dedicatedVideoMemory = static_cast<u64>(dev.recommendedMaxWorkingSetSize);
					info.discrete = !dev.hasUnifiedMemory;
					info.apiVersion = 0x00030100u;
					outAdapters.push_back(std::move(info));
				}
				if (desc.forceAdapterIndex >= 0) {
					if (static_cast<NSUInteger>(desc.forceAdapterIndex) < devices.count) {
						outSelected = static_cast<u32>(desc.forceAdapterIndex);
						return devices[outSelected];
					}
					SLT_LOG_WARN("Graphics", "forced adapter idx {} unusable (falling back to scored selection)", desc.forceAdapterIndex);
				}
				id<MTLDevice> preferred = MTLCreateSystemDefaultDevice();
				if (preferred) {
					for (NSUInteger i = 0; i < devices.count; ++i) {
						if (devices[i].registryID == preferred.registryID) {
							outSelected = static_cast<u32>(i);
							return devices[i];
						}
					}
				}
				return devices[0];
			}
#else
			(void)desc;
#endif
			id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
			if (dev) {
				AdapterInfo info;
				info.name = dev.name ? str(dev.name.UTF8String) : str("Apple GPU");
				info.dedicatedVideoMemory = static_cast<u64>(dev.recommendedMaxWorkingSetSize);
				info.discrete = false;
				info.apiVersion = 0x00030100u;
				outAdapters.push_back(std::move(info));
				outSelected = 0;
			}
			return dev;
		}

	} // anonymous namespace

	void SetLabel(id object, const char* debugName) {
		if (!object || !debugName || !*debugName) {
			return;
		}
		if ([object respondsToSelector:@selector(setLabel:)]) {
			[object setLabel:[NSString stringWithUTF8String:debugName]];
		}
	}

	bool DeviceImpl::CreateCore() {
		@autoreleasepool {
			DeviceDesc desc;
			desc.headless = headless;
			desc.enableValidation = enableValidation;
			desc.forceAdapterIndex = forceAdapterIndex;
			device = SelectMetalDevice(desc, adapters, selectedAdapter);
			if (!device) {
				rebuildFailure = "no Metal device available";
				return false;
			}
#if !TARGET_OS_SIMULATOR
			if (device.argumentBuffersSupport != MTLArgumentBuffersTier2) {
				rebuildFailure = "Metal device lacks required Tier 2 argument buffer support";
				device = nil;
				return false;
			}
#endif

			queue = [device newCommandQueue];
			if (!queue) {
				rebuildFailure = "failed to create MTLCommandQueue";
				return false;
			}
			SetLabel(queue, "ShalltearMainQueue");

			timelineEvent = [device newSharedEvent];
			timelineCounter = 0;
			presentQueue = {};
			gpuFrameSeconds = std::make_shared<std::atomic<f64>>(PRESENT_WORK_UNKNOWN);
			lastSyncedTick = 0;
			frameAcquireTicks = 0;
			frameAcquireCrossedTick = false;
			acquireStallStreak = 0;
			acquireDrainCooldown = 0;
			usePresentedFallback = false;

#if !TARGET_OS_SIMULATOR
			// Apple Simulator Metal runtime asserts during MTLBinaryArchive serialization
			MTLBinaryArchiveDescriptor* archiveDesc = [[MTLBinaryArchiveDescriptor alloc] init];
			binaryArchive = [device newBinaryArchiveWithDescriptor:archiveDesc error:nil];
#else
			binaryArchive = nil;
#endif
			binaryArchiveDirty = false;
			binaryArchiveHasEntries = false;

			supportsBC = SupportsBC(device);
			supportsASTC = SupportsASTC(device);
			supportsCubeArray = SupportsCubeArray(device);
			supportsWireframe = true;
#if TARGET_OS_SIMULATOR
			supportsTier2ArgumentBuffers = (device.argumentBuffersSupport == MTLArgumentBuffersTier2);
#endif
			supportsMemoryless = SupportsMemoryless(device);
#if TARGET_OS_SIMULATOR
			supportsDisplaySync = false;
#else
			{
				str adapterLower = adapters[selectedAdapter].name;
				for (char& ch : adapterLower) {
					ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
				}
				supportsDisplaySync = adapterLower.find("paravirtual") == str::npos;
			}
#endif

			if (!CreateTable()) {
				rebuildFailure = "failed to create Metal descriptor table";
				return false;
			}

			for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
				frames[i].commandList._impl = &frames[i].commandListImpl;
				frames[i].commandListImpl.device = this;
				frames[i].lastSubmitted = nil;
				frames[i].submissionId = 0;
			}

			residentListDirty = true;
			return true;
		}
	}

	void DeviceImpl::DestroyCore() {
		@autoreleasepool {
			StopDisplayClock();
			DiscardPendingUploads();
			DestroyUploadRings();
			for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
				FlushDeletionQueue(frames[i].deletionQueue);
				frames[i].transientSets.clear();
				frames[i].transientSetBuckets.clear();
				frames[i].commandListImpl.encoderUsedResources.clear();
				frames[i].commandListImpl.commandBuffer = nil;
				frames[i].commandListImpl.renderEncoder = nil;
				frames[i].commandListImpl.computeEncoder = nil;
				frames[i].commandListImpl.blitEncoder = nil;
				frames[i].lastSubmitted = nil;
				frames[i].submissionId = 0;
			}
			DestroyTable();
			unwrittenBuffer = nil;
			unwrittenSampler = nil;
			unwrittenTextures.clear();
			depthClearPipelines.clear();
			depthClearState = nil;
			binaryArchive = nil;
			binaryArchiveDirty = false;
			binaryArchiveHasEntries = false;
			cachedPipelineBlob.clear();
			timelineEvent = nil;
			queue = nil;
			device = nil;
			residentBuffers.clear();
			residentTableTextures.clear();
		}
	}

	void DeviceImpl::WaitForSubmission(u64 targetValue) {
		if (lost || targetValue == 0) {
			return;
		}
		for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
			if (frames[i].submissionId == targetValue && frames[i].lastSubmitted) {
				[frames[i].lastSubmitted waitUntilCompleted];
				frames[i].lastSubmitted = nil;
				return;
			}
		}
	}

	Device* Device::Create(const DeviceDesc& desc, str* outError) {
		DeviceImpl* impl = New<DeviceImpl>(MemTag::Graphics);
		impl->ownerThread = std::this_thread::get_id();
		impl->headless = desc.headless;
		impl->enableValidation = desc.enableValidation;
		impl->forceAdapterIndex = desc.forceAdapterIndex;

		if (!impl->CreateCore()) {
			if (outError) {
				*outError = impl->rebuildFailure;
			}
			SLT_LOG_ERROR("Graphics", "Metal Device::Create failed: {}", impl->rebuildFailure);
			Delete(impl);
			return nullptr;
		}

		const AdapterInfo& selected = impl->adapters[impl->selectedAdapter];
		SLT_LOG_INFO("Graphics", "Selected adapter '{}'", selected.name);

		Device* device = New<Device>(MemTag::Graphics);
		device->_impl = impl;
		return device;
	}

	void Device::Destroy(Device* device) {
		if (!device) {
			return;
		}
		DeviceImpl* impl = device->_impl;
		if (impl) {
			device->WaitIdle();
			while (!impl->swapChains.empty()) {
				device->DestroySwapChain(impl->swapChains.back());
			}
			impl->ReleaseAllObjects();
			impl->DestroyCore();
			Delete(impl);
		}
		Delete(device);
	}

	std::span<const AdapterInfo> Device::GetAdapters() const {
		return {_impl->adapters.data(), _impl->adapters.size()};
	}

	const AdapterInfo& Device::GetSelectedAdapter() const {
		return _impl->adapters[_impl->selectedAdapter];
	}

	u32 Device::GetSupportedSampleCounts(Format format, TextureUsage usage) const {
		const DeviceImpl* impl = _impl;
		if (format == Format::Unknown || !impl->device) {
			return 1;
		}
		if (IsBlockCompressed(format)) {
			return 1;
		}
		u32 mask = 1u;
		for (u32 samples : {2u, 4u, 8u}) {
			if ([impl->device supportsTextureSampleCount:samples]) {
				mask |= samples;
			}
		}
		(void)usage;
		return mask;
	}

	bool Device::SupportsFormat(Format format, TextureUsage usage) const {
		const DeviceImpl* impl = _impl;
		if (format == Format::Unknown || !impl->device) {
			return false;
		}
		if (ToMetalPixelFormat(format) == MTLPixelFormatInvalid) {
			return false;
		}
		if (IsASTC(format) && !impl->supportsASTC) {
			return false;
		}
		if (IsBlockCompressed(format) && !IsASTC(format) && !impl->supportsBC) {
			return false;
		}
		if (IsBlockCompressed(format) && (HasFlag(usage, TextureUsage::RenderTarget) || HasFlag(usage, TextureUsage::DepthStencil))) {
			return false;
		}
		if (format == Format::D32Float && HasFlag(usage, TextureUsage::RenderTarget)) {
			return false;
		}
		if (format != Format::D32Float && HasFlag(usage, TextureUsage::DepthStencil)) {
			return false;
		}
		return true;
	}

	bool Device::SupportsFillMode(FillMode fill) const {
		return fill == FillMode::Solid || _impl->supportsWireframe;
	}

	bool Device::SupportsCubeArray() const {
		return _impl->supportsCubeArray;
	}

	str Device::BuildReport() const {
		const DeviceImpl& impl = *_impl;
		if (!impl.device) {
			return {};
		}
		str out;
		const AdapterInfo& adapter = impl.adapters[impl.selectedAdapter];
		out += std::format("device '{}': Metal 3.1, registry {:#x}\n", adapter.name, static_cast<u64>(impl.device.registryID));
		auto row = [&out](std::string_view kind, std::string_view name, bool present) {
			out += std::format("{} {}: {}\n", kind, name, present ? "yes" : "no");
		};
		auto limit = [&out](std::string_view name, u64 value) { out += std::format("limit {}: {}\n", name, value); };
		row("required", "Metal 3", true);
#if TARGET_OS_SIMULATOR
		row("optional", "Tier 2 argument buffers", impl.supportsTier2ArgumentBuffers);
#else
		row("required", "Tier 2 argument buffers", impl.device.argumentBuffersSupport == MTLArgumentBuffersTier2);
#endif
		row("optional", "textureCompressionBC", impl.supportsBC);
		row("optional", "textureCompressionASTC_LDR", impl.supportsASTC);
		row("optional", "fillModeNonSolid", impl.supportsWireframe);
		row("optional", "imageCubeArray", impl.supportsCubeArray);
		limit("recommendedMaxWorkingSetSize", static_cast<u64>(impl.device.recommendedMaxWorkingSetSize));
		limit("texture table samplers", TABLE_SAMPLERS_COUNT);
		limit("texture table 2D textures", TABLE_TEXTURES_2D_COUNT);
		limit("texture table cube textures", TABLE_TEXTURES_CUBE_COUNT);
		limit("texture table 3D textures", TABLE_TEXTURES_3D_COUNT);
		return out;
	}

	VideoMemoryInfo Device::GetVideoMemoryInfo() const {
		VideoMemoryInfo info;
		if (_impl->device) {
			info.usedBytes = static_cast<u64>(_impl->device.currentAllocatedSize);
			info.budgetBytes = static_cast<u64>(_impl->device.recommendedMaxWorkingSetSize);
		}
		return info;
	}

	u32 Device::GetLiveBufferCount() const { return _impl->buffers.liveCount; }
	u32 Device::GetLiveTextureCount() const { return _impl->textures.liveCount; }
	u32 Device::GetLiveSamplerCount() const { return _impl->samplers.liveCount; }
	u32 Device::GetLivePipelineCount() const { return _impl->pipelines.liveCount; }

	void Device::WaitIdle() {
		SLT_MTL_ASSERT_MAIN_THREAD(_impl);
		_impl->FlushPendingUploads();
		if (_impl->lost || !_impl->queue) {
			return;
		}
		@autoreleasepool {
			for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
				if (_impl->frames[i].lastSubmitted) {
					[_impl->frames[i].lastSubmitted waitUntilCompleted];
					_impl->frames[i].lastSubmitted = nil;
				}
			}
			id<MTLCommandBuffer> barrier = [_impl->queue commandBuffer];
			[barrier commit];
			[barrier waitUntilCompleted];
		}
	}

	void Device::FreeDestroyedResources() {
		SLT_MTL_ASSERT_MAIN_THREAD(_impl);
		SLT_CORE_ASSERT_MSG(!_impl->inFrame, "FreeDestroyedResources inside a frame");
		WaitIdle();
		for (FrameContext& frame : _impl->frames) {
			_impl->FlushDeletionQueue(frame.deletionQueue);
		}
	}

	CommandList* Device::BeginFrame() {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		SLT_CORE_ASSERT_MSG(!impl->inFrame, "BeginFrame called twice without EndFrame");

		FrameContext& frame = impl->frames[impl->frameIndex];
		@autoreleasepool {
			if (!impl->lost && frame.lastSubmitted) {
				[frame.lastSubmitted waitUntilCompleted];
				frame.lastSubmitted = nil;
			}
			if (!impl->lost) {
				impl->FlushDeletionQueue(frame.deletionQueue);
			}
			frame.transientSets.clear();
			std::fill(frame.transientSetBuckets.begin(), frame.transientSetBuckets.end(), 0u);
			for (UploadRingBlock& block : frame.uploadRing) {
				block.used = 0;
			}
			frame.uploadRingActiveBlock = 0;

			CommandListImpl& cl = frame.commandListImpl;
			cl.renderEncoder = nil;
			cl.computeEncoder = nil;
			cl.blitEncoder = nil;
			cl.inRenderPass = false;
			cl.boundPipelineIndex = 0;
			cl.pipelineRefused = false;
			cl.frontFaceSet = false;
			cl.indexBuffer = nil;
			cl.computePipelineApplied = false;
			cl.computePushSize = 0;
			for (u32 s = 0; s < TABLE_SET; ++s) {
				cl.computeSets[s] = TransientSet{};
			}
			for (auto& sets : cl.boundSets) {
				std::fill(std::begin(sets), std::end(sets), BoundSet{});
			}
			cl.setsChecked = false;

			if (!impl->lost) {
				// do NOT enqueue yet so a prologue upload command buffer can commit ahead of it in EndFrame
				cl.commandBuffer = [impl->queue commandBuffer];
			} else {
				cl.commandBuffer = nil;
			}
		}

		impl->frameAcquireTicks = 0;
		impl->frameAcquireCrossedTick = false;
		impl->inFrame = true;
		return &frame.commandList;
	}

	void Device::EndFrame() {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		SLT_CORE_ASSERT_MSG(impl->inFrame, "EndFrame without BeginFrame");

		FrameContext& frame = impl->frames[impl->frameIndex];
		CommandListImpl& cl = frame.commandListImpl;
		SLT_CORE_ASSERT_MSG(!cl.inRenderPass, "EndFrame inside an open render pass");

		if (impl->lost) {
			cl.commandBuffer = nil;
			impl->inFrame = false;
			return;
		}

		@autoreleasepool {
			EndActiveNonRenderEncoder(cl);

			if (impl->HasPendingUploads()) {
				id<MTLCommandBuffer> uploadBuf = [impl->queue commandBuffer];
				impl->RecordPendingUploads(uploadBuf, frame.deletionQueue);
				[uploadBuf commit];
			}

			const u64 signalValue = ++impl->timelineCounter;
			if (impl->timelineEvent) {
				[cl.commandBuffer encodeSignalEvent:impl->timelineEvent value:signalValue];
			}
			if (impl->gpuFrameSeconds && !impl->headless) {
				std::shared_ptr<std::atomic<f64>> gpuSeconds = impl->gpuFrameSeconds;
				[cl.commandBuffer addCompletedHandler:^(id<MTLCommandBuffer> cb) {
				  const f64 duration = cb.GPUEndTime - cb.GPUStartTime;
				  if (duration >= 0.0 && duration < 10.0) {
					  gpuSeconds->store(duration, std::memory_order_relaxed);
				  }
				}];
			}
			[cl.commandBuffer commit];
			frame.lastSubmitted = cl.commandBuffer;
			frame.submissionId = signalValue;
			cl.commandBuffer = nil;
		}

		impl->inFrame = false;
		impl->frameIndex = (impl->frameIndex + 1) % FRAMES_IN_FLIGHT;
	}

	bool Device::IsInFrame() const {
		return _impl->inFrame;
	}

	UploadRingBlock& DeviceImpl::EnsureUploadSpace(u64 size, u64 alignment) {
		FrameContext& frame = frames[frameIndex];
		while (frame.uploadRingActiveBlock < frame.uploadRing.size()) {
			UploadRingBlock& block = frame.uploadRing[frame.uploadRingActiveBlock];
			const u64 aligned = (block.used + alignment - 1) & ~(alignment - 1);
			if (aligned + size <= block.capacity) {
				return block;
			}
			++frame.uploadRingActiveBlock;
		}

		const u64 capacity = std::max(UPLOAD_RING_BLOCK_SIZE, size + alignment);
		if (lost) {
			UploadRingBlock block;
			block.buffer = nil;
			block.mapped = static_cast<u8*>(Allocate(capacity, MemTag::Graphics, 16));
			block.capacity = capacity;
			block.used = 0;
			frame.uploadRing.push_back(block);
			frame.uploadRingActiveBlock = static_cast<u32>(frame.uploadRing.size() - 1);
			return frame.uploadRing.back();
		}
		BufferResource created;
		created.size = capacity;
		created.usage = BufferUsage::Uniform | BufferUsage::Storage | BufferUsage::TransferSrc | BufferUsage::DeviceAddress;
		created.access = MemoryAccess::CPUToGPU;
		CreateBufferObject(created, "TransientUploadRing");
		auto [index, generation] = buffers.Acquire();
		buffers.slots[index].resource = created;

		UploadRingBlock block;
		block.handle = BufferHandle{index, generation};
		block.buffer = created.buffer;
		block.mapped = static_cast<u8*>(created.mapped);
		block.capacity = capacity;
		block.used = 0;
		frame.uploadRing.push_back(block);
		frame.uploadRingActiveBlock = static_cast<u32>(frame.uploadRing.size() - 1);
		return frame.uploadRing.back();
	}

	void DeviceImpl::DestroyUploadRings() {
		for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
			for (UploadRingBlock& block : frames[i].uploadRing) {
				if (BufferResource* resource = buffers.Resolve(block.handle)) {
					*resource = BufferResource{};
					buffers.Release(block.handle.index);
				} else if (!block.buffer && block.mapped) {
					Free(block.mapped);
				}
				block.buffer = nil;
				block.mapped = nullptr;
			}
			frames[i].uploadRing.clear();
			frames[i].uploadRingActiveBlock = 0;
		}
		residentListDirty = true;
		++residentRemovalEpoch;
	}

	TransientAllocation Device::AllocateTransient(u64 size, u64 alignment) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		SLT_CORE_ASSERT_MSG(impl->inFrame, "AllocateTransient outside a frame");
		SLT_CORE_ASSERT(size > 0 && IsPowerOfTwo(alignment));

		UploadRingBlock& block = impl->EnsureUploadSpace(size, alignment);
		const u64 offset = (block.used + alignment - 1) & ~(alignment - 1);
		block.used = offset + size;

		TransientAllocation allocation;
		allocation.buffer = block.handle;
		allocation.offset = offset;
		allocation.cpu = block.mapped + offset;
		return allocation;
	}

	DeletionQueue& DeviceImpl::DeletionQueueForDestroy() {
		if (inFrame) {
			return frames[frameIndex].deletionQueue;
		}
		return frames[(frameIndex + FRAMES_IN_FLIGHT - 1) % FRAMES_IN_FLIGHT].deletionQueue;
	}

	void DeviceImpl::FlushDeletionQueue(DeletionQueue& deletionQueue) {
		for (const TableRelease& rel : deletionQueue.tableReleases) {
			if (rel.binding < TABLE_BINDING_COUNT) {
				ClearTableSlot(rel.binding, rel.index);
				table.freeSlots[rel.binding].push_back(rel.index);
			}
		}
		deletionQueue.tableReleases.clear();
		deletionQueue.buffers.clear();
		deletionQueue.textures.clear();
		deletionQueue.samplers.clear();
		deletionQueue.renderPipelines.clear();
		deletionQueue.computePipelines.clear();
		deletionQueue.depthStates.clear();
	}

	ShaderTarget GetDeviceShaderTarget() {
		return ShaderTarget::MSL;
	}

} // namespace Shalltear::RHI
