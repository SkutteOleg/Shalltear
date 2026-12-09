#include "Graphics/Metal/MetalInternal.h"

#include "Shalltear/Core/Profiler.h"

#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>

namespace Shalltear::RHI {

	namespace {

		struct PipelineCacheHeader {
			u32 magic = 0x434D4C53u; // "SLMC"
			u32 version = 1;
			u64 registryId = 0;
		};

		str MakeTempArchivePath() {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			const auto path = std::filesystem::temp_directory_path() /
							  ("shalltear_mtl_cache_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)) + ".metallib");
			return path.generic_string();
		}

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

			queue = [device newCommandQueue];
			if (!queue) {
				rebuildFailure = "failed to create MTLCommandQueue";
				return false;
			}
			SetLabel(queue, "ShalltearMainQueue");

			timelineEvent = [device newSharedEvent];
			timelineCounter = 0;

			MTLBinaryArchiveDescriptor* archiveDesc = [[MTLBinaryArchiveDescriptor alloc] init];
			binaryArchive = [device newBinaryArchiveWithDescriptor:archiveDesc error:nil];
			binaryArchiveDirty = false;
			binaryArchiveHasEntries = false;

			supportsBC = SupportsBC(device);
			supportsASTC = SupportsASTC(device);
			supportsCubeArray = SupportsCubeArray(device);
			supportsWireframe = true;
			supportsTier2ArgumentBuffers = (device.argumentBuffersSupport == MTLArgumentBuffersTier2);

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
			DiscardPendingUploads();
			DestroyUploadRings();
			for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
				FlushDeletionQueue(frames[i].deletionQueue);
				frames[i].transientSets.clear();
				frames[i].commandListImpl.commandBuffer = nil;
				frames[i].commandListImpl.renderEncoder = nil;
				frames[i].commandListImpl.computeEncoder = nil;
				frames[i].commandListImpl.blitEncoder = nil;
				frames[i].lastSubmitted = nil;
				frames[i].submissionId = 0;
			}
			DestroyTable();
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

	void DeviceImpl::ReleaseAllObjects() {
		for (SwapChain* swapChain : swapChains) {
			if (swapChain && swapChain->_impl) {
				ReleaseSwapChainDrawable(*swapChain->_impl);
			}
		}
		for (u32 i = 1; i < buffers.slots.size(); ++i) {
			if (buffers.slots[i].alive) {
				BufferResource& r = buffers.slots[i].resource;
				r.buffer = nil;
				r.mapped = nullptr;
				r.deviceAddress = 0;
			}
		}
		for (u32 i = 1; i < textures.slots.size(); ++i) {
			if (textures.slots[i].alive) {
				TextureResource& r = textures.slots[i].resource;
				r.texture = nil;
				r.view = nil;
				r.state = ResourceState::Undefined;
			}
		}
		for (u32 i = 1; i < samplers.slots.size(); ++i) {
			if (samplers.slots[i].alive) {
				samplers.slots[i].resource.sampler = nil;
			}
		}
		for (u32 i = 1; i < pipelines.slots.size(); ++i) {
			if (pipelines.slots[i].alive) {
				PipelineResource& r = pipelines.slots[i].resource;
				r.renderState = nil;
				r.depthStencilState = nil;
				r.computeState = nil;
			}
		}
		residentListDirty = true;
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

	void DeviceImpl::MarkLost(const char* call) {
		if (lost) {
			return;
		}
		lost = true;
		lossSimulated = call == nullptr;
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
		SLT_LOG_ERROR("Graphics", "device lost ({}, {} loss(es) in last {} s). Rebuilding in {} s", call, inWindow,
					  LOSS_WINDOW_MS / 1000, delayMs / 1000);
	}

	Device* Device::Create(const DeviceDesc& desc) {
		DeviceImpl* impl = New<DeviceImpl>(MemTag::Graphics);
		impl->ownerThread = std::this_thread::get_id();
		impl->headless = desc.headless;
		impl->enableValidation = desc.enableValidation;
		impl->forceAdapterIndex = desc.forceAdapterIndex;

		if (!impl->CreateCore()) {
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
		row("required", "Tier 2 argument buffers", impl.device.argumentBuffersSupport == MTLArgumentBuffersTier2);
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

	void Device::LoadPipelineCache(std::span<const u8> blob) {
		SLT_MTL_ASSERT_MAIN_THREAD(_impl);
		if (blob.empty() || _impl->lost || !_impl->device) {
			return;
		}
		PipelineCacheHeader header{};
		if (blob.size() < sizeof(header)) {
			SLT_LOG_INFO("Graphics", "pipeline cache of {} B is malformed. Starting with an empty one", blob.size());
			return;
		}
		std::memcpy(&header, blob.data(), sizeof(header));
		if (header.magic != 0x434D4C53u || header.version != 1 || header.registryId != static_cast<u64>(_impl->device.registryID)) {
			SLT_LOG_INFO("Graphics", "pipeline cache of {} B is another device's or driver's. Starting with an empty one", blob.size());
			return;
		}
		const size_t payloadSize = blob.size() - sizeof(header);
		if (payloadSize == 0) {
			return;
		}
		@autoreleasepool {
			const str tempPath = MakeTempArchivePath();
			{
				std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
				out.write(reinterpret_cast<const char*>(blob.data() + sizeof(header)), static_cast<std::streamsize>(payloadSize));
			}
			NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:tempPath.c_str()]];
			MTLBinaryArchiveDescriptor* desc = [[MTLBinaryArchiveDescriptor alloc] init];
			desc.url = url;
			NSError* error = nil;
			id<MTLBinaryArchive> loaded = [_impl->device newBinaryArchiveWithDescriptor:desc error:&error];
			std::error_code ec;
			std::filesystem::remove(tempPath, ec);
			if (!loaded) {
				SLT_LOG_INFO("Graphics", "pipeline cache of {} B couldn't be loaded. Starting with an empty one", blob.size());
				return;
			}
			_impl->binaryArchive = loaded;
			_impl->binaryArchiveHasEntries = true;
			_impl->binaryArchiveDirty = false;
			_impl->cachedPipelineBlob.assign(blob.begin(), blob.end());
		}
	}

	size_t Device::SavePipelineCache(std::span<u8> out) const {
		SLT_MTL_ASSERT_MAIN_THREAD(_impl);
		if (_impl->lost || !_impl->device || !_impl->binaryArchive || !_impl->binaryArchiveHasEntries) {
			return 0;
		}
		if (_impl->binaryArchiveDirty || _impl->cachedPipelineBlob.empty()) {
			@autoreleasepool {
				const str tempPath = MakeTempArchivePath();
				NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:tempPath.c_str()]];
				NSError* error = nil;
				const BOOL ok = [_impl->binaryArchive serializeToURL:url error:&error];
				std::error_code ec;
				if (!ok || !std::filesystem::exists(tempPath, ec)) {
					std::filesystem::remove(tempPath, ec);
					return 0;
				}
				const size_t fileSize = static_cast<size_t>(std::filesystem::file_size(tempPath, ec));
				if (ec || fileSize == 0) {
					std::filesystem::remove(tempPath, ec);
					return 0;
				}
				const size_t totalSize = sizeof(PipelineCacheHeader) + fileSize;
				_impl->cachedPipelineBlob.resize(totalSize);
				PipelineCacheHeader header{};
				header.registryId = static_cast<u64>(_impl->device.registryID);
				std::memcpy(_impl->cachedPipelineBlob.data(), &header, sizeof(header));
				std::ifstream in(tempPath, std::ios::binary);
				in.read(reinterpret_cast<char*>(_impl->cachedPipelineBlob.data() + sizeof(header)), static_cast<std::streamsize>(fileSize));
				const bool readOk = in.gcount() == static_cast<std::streamsize>(fileSize);
				in.close();
				std::filesystem::remove(tempPath, ec);
				if (!readOk) {
					_impl->cachedPipelineBlob.clear();
					return 0;
				}
				_impl->binaryArchiveDirty = false;
			}
		}
		const size_t totalSize = _impl->cachedPipelineBlob.size();
		if (out.empty()) {
			return totalSize;
		}
		if (out.size() < totalSize) {
			return 0;
		}
		std::memcpy(out.data(), _impl->cachedPipelineBlob.data(), totalSize);
		return totalSize;
	}

	bool Device::IsLost() const {
		return _impl->lost;
	}

	u32 Device::GetFailedRebuildCount() const {
		return _impl->failedRebuilds;
	}

	void Device::SimulateLoss(u32 failedRebuilds) {
		SLT_MTL_ASSERT_MAIN_THREAD(_impl);
		_impl->simulatedRebuildFailures = failedRebuilds;
		_impl->MarkLost(nullptr);
	}

	bool Device::Recover() {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		SLT_CORE_ASSERT_MSG(!impl->inFrame, "Recover inside a frame");
		if (!impl->lost) {
			return true;
		}
		const auto started = std::chrono::steady_clock::now();
		if (started < impl->nextRebuild) {
			return false;
		}
		const auto lostAt = impl->lostAt;

		if (impl->simulatedRebuildFailures > 0) {
			--impl->simulatedRebuildFailures;
			impl->rebuildFailure = "simulated";
			impl->nextRebuild = started + std::chrono::milliseconds(REBUILD_RETRY_MS);
			++impl->failedRebuilds;
			if (LogsFailedRebuild(impl->failedRebuilds)) {
				SLT_LOG_WARN("Graphics", "couldn't rebuild device ({}, {} attempt(s) in {} s). Retrying", impl->rebuildFailure, impl->failedRebuilds,
							 std::chrono::duration_cast<std::chrono::seconds>(started - lostAt).count());
			}
			return false;
		}

		WaitIdle();
		impl->ReleaseAllObjects();
		impl->DestroyCore();

		bool rebuilt = impl->CreateCore();
		if (rebuilt) {
			impl->lost = false;
			for (u32 i = 1; i < impl->buffers.slots.size() && rebuilt; ++i) {
				if (impl->buffers.slots[i].alive) {
					rebuilt = impl->CreateBufferObject(impl->buffers.slots[i].resource, "RecoveredBuffer");
				}
			}
			for (u32 i = 1; i < impl->textures.slots.size() && rebuilt; ++i) {
				if (impl->textures.slots[i].alive && !impl->textures.slots[i].resource.external) {
					TextureResource& tex = impl->textures.slots[i].resource;
					rebuilt = impl->CreateTextureObjects(tex, "RecoveredTexture");
					if (rebuilt && tex.tableIndex != TABLE_NONE) {
						impl->WriteTableSlot(TableBindingOf(tex.dimension), tex.tableIndex, tex.view.gpuResourceID._impl);
					}
				}
			}
			for (u32 i = 1; i < impl->samplers.slots.size() && rebuilt; ++i) {
				if (impl->samplers.slots[i].alive) {
					SamplerResource& samp = impl->samplers.slots[i].resource;
					rebuilt = impl->CreateSamplerObject(samp);
					if (rebuilt && samp.tableIndex != TABLE_NONE) {
						impl->WriteTableSlot(TABLE_SAMPLERS_BINDING, samp.tableIndex, samp.sampler.gpuResourceID._impl);
					}
				}
			}
			for (SwapChain* swapChain : impl->swapChains) {
				if (swapChain && swapChain->_impl) {
					ConfigureMetalLayer(*swapChain->_impl);
				}
			}
			impl->residentListDirty = true;
		}

		if (!rebuilt) {
			impl->ReleaseAllObjects();
			impl->DestroyCore();
			impl->lost = true;
			impl->lostAt = lostAt;
			impl->nextRebuild = started + std::chrono::milliseconds(REBUILD_RETRY_MS);
			++impl->failedRebuilds;
			if (LogsFailedRebuild(impl->failedRebuilds)) {
				SLT_LOG_WARN("Graphics", "couldn't rebuild device ({}, {} attempt(s) in {} s). Retrying", impl->rebuildFailure, impl->failedRebuilds,
							 std::chrono::duration_cast<std::chrono::seconds>(started - lostAt).count());
			}
			return false;
		}

		impl->failedRebuilds = 0;
		impl->deadPipelineWarned = false;
		const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
		SLT_LOG_INFO("Graphics", "device rebuilt in {} ms ({} buffer(s), {} texture(s), {} sampler(s), {} swapchain(s))", elapsed.count(),
					 impl->buffers.liveCount, impl->textures.liveCount, impl->samplers.liveCount, impl->swapChains.size());
		return true;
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

			if (!impl->lost) {
				// do NOT enqueue yet so a prologue upload command buffer can commit ahead of it in EndFrame
				cl.commandBuffer = [impl->queue commandBuffer];
			} else {
				cl.commandBuffer = nil;
			}
		}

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
				}
				block.buffer = nil;
				block.mapped = nullptr;
			}
			frames[i].uploadRing.clear();
			frames[i].uploadRingActiveBlock = 0;
		}
		residentListDirty = true;
	}

	TransientAllocation Device::AllocateTransient(u64 size, u64 alignment) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		SLT_CORE_ASSERT_MSG(impl->inFrame, "AllocateTransient outside a frame");
		SLT_CORE_ASSERT(size > 0 && IsPowerOfTwo(alignment));

		if (impl->lost) {
			return {};
		}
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
		return frames[frameIndex].deletionQueue;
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
