#include "Graphics/Metal/MetalInternal.h"
#include "Graphics/RHIValidation.h"

#include "Shalltear/Core/Profiler.h"

#include <cstring>

namespace Shalltear::RHI {

	namespace {

		MTLTextureType ToMetalTextureType(TextureDimension dimension, u32 samples) {
			if (samples > 1) {
				return dimension == TextureDimension::Texture2DArray ? MTLTextureType2DMultisampleArray : MTLTextureType2DMultisample;
			}
			switch (dimension) {
			case TextureDimension::Texture2DArray:
				return MTLTextureType2DArray;
			case TextureDimension::Texture3D:
				return MTLTextureType3D;
			case TextureDimension::Cube:
				return MTLTextureTypeCube;
			case TextureDimension::CubeArray:
				return MTLTextureTypeCubeArray;
			case TextureDimension::Texture2D:
			case TextureDimension::Count:
				break;
			}
			return MTLTextureType2D;
		}

		MTLTextureUsage ToMetalTextureUsage(const TextureResource& resource) {
			MTLTextureUsage usage = MTLTextureUsageUnknown;
			if (HasFlag(resource.usage, TextureUsage::Sampled)) {
				usage |= MTLTextureUsageShaderRead;
			}
			if (HasFlag(resource.usage, TextureUsage::RenderTarget) || HasFlag(resource.usage, TextureUsage::DepthStencil)) {
				usage |= MTLTextureUsageRenderTarget;
			}
			// standalone ResolveTexture uses a render pass resolve attachment on TransferDst targets
			if (HasFlag(resource.usage, TextureUsage::TransferDst) && resource.samples == 1 && !IsBlockCompressed(resource.format) &&
				!IsDepthFormat(resource.format) && resource.dimension != TextureDimension::Texture3D &&
				resource.format != Format::E5B9G9R9UFloat) {
				usage |= MTLTextureUsageRenderTarget;
			}
			if (resource.swizzle != TextureSwizzle::Identity) {
				usage |= MTLTextureUsagePixelFormatView;
			}
			return usage == MTLTextureUsageUnknown ? MTLTextureUsageShaderRead : usage;
		}

		MTLSamplerAddressMode ToMetalAddressMode(AddressMode mode) {
			switch (mode) {
			case AddressMode::ClampToEdge:
				return MTLSamplerAddressModeClampToEdge;
			case AddressMode::MirroredRepeat:
				return MTLSamplerAddressModeMirrorRepeat;
			case AddressMode::Repeat:
				break;
			}
			return MTLSamplerAddressModeRepeat;
		}

	} // anonymous namespace

	bool DeviceImpl::CreateBufferObject(BufferResource& resource, const char* debugName) {
		@autoreleasepool {
			MTLResourceOptions options = MTLResourceStorageModePrivate;
			switch (resource.access) {
			case MemoryAccess::GPUOnly:
				options = MTLResourceStorageModePrivate;
				break;
			case MemoryAccess::CPUToGPU:
				options = MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined;
				break;
			case MemoryAccess::Readback:
				options = MTLResourceStorageModeShared;
				break;
			}

			id<MTLBuffer> buf = [device newBufferWithLength:static_cast<NSUInteger>(resource.size) options:options];
			if (!buf) {
				SLT_LOG_ERROR("Graphics", "CreateBufferResource failed ({}): out of memory ({} bytes)", DebugNameOf(debugName), resource.size);
				return false;
			}
			SetLabel(buf, debugName);

			resource.buffer = buf;
			resource.mapped = resource.access == MemoryAccess::GPUOnly ? nullptr : [buf contents];
			resource.deviceAddress = HasFlag(resource.usage, BufferUsage::DeviceAddress) ? static_cast<u64>([buf gpuAddress]) : 0;
			resource.resident = HasFlag(resource.usage, BufferUsage::DeviceAddress);
			if (resource.resident) {
				residentListDirty = true;
			}
			return true;
		}
	}

	BufferHandle Device::CreateBufferResource(const BufferDesc& desc) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		if (!CheckBufferDesc(desc)) {
			return {};
		}

		BufferResource created;
		created.size = desc.size;
		created.usage = desc.usage;
		created.access = desc.access;
		if (!impl->lost && !impl->CreateBufferObject(created, desc.debugName) && !impl->lost) {
			return {};
		}

		auto [index, generation] = impl->buffers.Acquire();
		impl->buffers.slots[index].resource = std::move(created);
		return BufferHandle{index, generation};
	}

	void Device::DestroyResource(BufferHandle handle) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		BufferResource* resource = impl->buffers.Resolve(handle);
		if (!resource) {
			if (handle.IsValid()) {
				SLT_LOG_WARN("Graphics", "DestroyResource: stale buffer handle ({}, gen {})", handle.index, handle.generation);
			}
			return;
		}
		for (size_t i = impl->pendingUploads.size(); i-- > 0;) {
			if (impl->pendingUploads[i].target == resource->buffer) {
				impl->pendingUploads.erase(impl->pendingUploads.begin() + static_cast<std::ptrdiff_t>(i));
			}
		}
		if (resource->buffer) {
			impl->DeletionQueueForDestroy().buffers.push_back(resource->buffer);
		}
		if (resource->resident) {
			impl->residentListDirty = true;
			++impl->residentRemovalEpoch;
		}
		*resource = BufferResource{};
		impl->buffers.Release(handle.index);
	}

	u64 Device::GetBufferDeviceAddress(BufferHandle buffer) const {
		BufferResource* resource = _impl->buffers.Resolve(buffer);
		if (!resource || resource->deviceAddress == 0) {
			if (!_impl->lost) {
				SLT_LOG_WARN("Graphics", "GetBufferDeviceAddress: invalid handle or missing DeviceAddress usage");
			}
			return 0;
		}
		return resource->deviceAddress;
	}

	void* Device::GetMappedPointer(BufferHandle buffer) const {
		BufferResource* resource = _impl->buffers.Resolve(buffer);
		return resource ? resource->mapped : nullptr;
	}

	bool DeviceImpl::CreateTextureObjects(TextureResource& resource, const char* debugName) {
		@autoreleasepool {
			const MTLPixelFormat pixelFormat = ToMetalPixelFormat(resource.format);
			if (pixelFormat == MTLPixelFormatInvalid) {
				SLT_LOG_ERROR("Graphics", "CreateTextureResource: unsupported format {}", static_cast<u32>(resource.format));
				return false;
			}

			MTLTextureDescriptor* desc = [[MTLTextureDescriptor alloc] init];
			desc.textureType = ToMetalTextureType(resource.dimension, resource.samples);
			desc.pixelFormat = pixelFormat;
			desc.width = static_cast<NSUInteger>(resource.size.x);
			desc.height = static_cast<NSUInteger>(resource.size.y);
			desc.depth = resource.dimension == TextureDimension::Texture3D ? static_cast<NSUInteger>(resource.depth) : 1;
			desc.mipmapLevelCount = static_cast<NSUInteger>(resource.mipLevels);
			desc.sampleCount = static_cast<NSUInteger>(resource.samples);
			if (resource.dimension == TextureDimension::CubeArray) {
				desc.arrayLength = static_cast<NSUInteger>(resource.arrayLayers / 6);
			} else if (resource.dimension == TextureDimension::Texture2DArray) {
				desc.arrayLength = static_cast<NSUInteger>(resource.arrayLayers);
			} else {
				desc.arrayLength = 1;
			}
			const bool renderTargetOnly =
				HasAnyFlag(resource.usage, TextureUsage::RenderTarget | TextureUsage::DepthStencil) &&
				resource.mipLevels == 1 && resource.dimension != TextureDimension::Texture3D &&
				resource.swizzle == TextureSwizzle::Identity;
			const bool useMemoryless = resource.memoryless && supportsMemoryless && renderTargetOnly;
			resource.memoryless = useMemoryless;
			desc.storageMode = useMemoryless ? MTLStorageModeMemoryless : MTLStorageModePrivate;
			desc.usage = useMemoryless ? MTLTextureUsageRenderTarget : ToMetalTextureUsage(resource);

			id<MTLTexture> tex = [device newTextureWithDescriptor:desc];
			if (!tex) {
				SLT_LOG_ERROR("Graphics", "CreateTextureResource failed ({})", DebugNameOf(debugName));
				return false;
			}
			SetLabel(tex, debugName);

			id<MTLTexture> view = tex;
			if (resource.swizzle == TextureSwizzle::GreenFromAlpha) {
				const MTLTextureSwizzleChannels swizzle =
					MTLTextureSwizzleChannelsMake(MTLTextureSwizzleRed, MTLTextureSwizzleAlpha, MTLTextureSwizzleZero, MTLTextureSwizzleOne);
				const NSRange levels = NSMakeRange(0, resource.mipLevels);
				const NSRange slices = NSMakeRange(0, resource.arrayLayers);
				view = [tex newTextureViewWithPixelFormat:pixelFormat textureType:desc.textureType levels:levels slices:slices swizzle:swizzle];
				if (!view) {
					SLT_LOG_ERROR("Graphics", "CreateTextureResource: swizzled view failed ({})", DebugNameOf(debugName));
					return false;
				}
			}

			resource.texture = tex;
			resource.view = view;
			return true;
		}
	}

	TextureHandle Device::CreateTextureResource(const TextureDesc& desc) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		TextureFeatures features;
		features.cubeArray = impl->supportsCubeArray;
		features.compressionBC = impl->supportsBC;
		features.compressionASTC = impl->supportsASTC;
		features.cubeArrayName = "imageCubeArray";
		features.compressionBCName = "textureCompressionBC";
		features.compressionASTCName = "textureCompressionASTC_LDR";
		TextureShape shape;
		if (!ResolveTextureShape(desc, features, shape)) {
			return {};
		}

		TextureResource created;
		created.size = desc.size;
		created.format = desc.format;
		created.usage = desc.usage;
		created.mipLevels = desc.mipLevels;
		created.samples = shape.samples;
		created.arrayLayers = shape.arrayLayers;
		created.depth = shape.depth;
		created.dimension = shape.dimension;
		created.swizzle = desc.swizzle;
		created.memoryless = desc.memoryless;
		if (!impl->lost && !impl->CreateTextureObjects(created, desc.debugName) && !impl->lost) {
			return {};
		}

		auto [index, generation] = impl->textures.Acquire();
		impl->textures.slots[index].resource = std::move(created);
		return TextureHandle{index, generation};
	}

	void Device::DestroyResource(TextureHandle handle) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		TextureResource* resource = impl->textures.Resolve(handle);
		if (!resource) {
			if (handle.IsValid()) {
				SLT_LOG_WARN("Graphics", "DestroyResource: stale texture handle ({}, gen {})", handle.index, handle.generation);
			}
			return;
		}
		DeletionQueue& queue = impl->DeletionQueueForDestroy();
		if (resource->tableIndex != TABLE_NONE) {
			queue.tableReleases.push_back({TableBindingOf(resource->dimension), resource->tableIndex});
			impl->residentListDirty = true;
			++impl->residentRemovalEpoch;
		}
		if (resource->view && resource->view != resource->texture) {
			queue.textures.push_back(resource->view);
		}
		if (!resource->external && resource->texture) {
			queue.textures.push_back(resource->texture);
		}
		*resource = TextureResource{};
		impl->textures.Release(handle.index);
	}

	bool Device::IsAlive(TextureHandle texture) const {
		return _impl->textures.Resolve(texture) != nullptr;
	}

	Vec2I Device::GetTextureSize(TextureHandle texture) const {
		TextureResource* resource = _impl->textures.Resolve(texture);
		return resource ? resource->size : Vec2I{};
	}

	Format Device::GetTextureFormat(TextureHandle texture) const {
		TextureResource* resource = _impl->textures.Resolve(texture);
		return resource ? resource->format : Format::Unknown;
	}

	TextureUsage Device::GetTextureUsage(TextureHandle texture) const {
		TextureResource* resource = _impl->textures.Resolve(texture);
		return resource ? resource->usage : TextureUsage::None;
	}

	ResourceState Device::GetTextureState(TextureHandle texture) const {
		TextureResource* resource = _impl->textures.Resolve(texture);
		return resource ? resource->state : ResourceState::Undefined;
	}

	u32 Device::GetContentVersion(BufferHandle buffer) const {
		BufferResource* resource = _impl->buffers.Resolve(buffer);
		return resource && !resource->mapped ? resource->contentVersion : 0;
	}

	u32 Device::GetContentVersion(TextureHandle texture) const {
		TextureResource* resource = _impl->textures.Resolve(texture);
		return resource ? resource->contentVersion : 0;
	}

	bool DeviceImpl::CreateSamplerObject(SamplerResource& resource) {
		@autoreleasepool {
			const SamplerDesc& desc = resource.desc;
			MTLSamplerDescriptor* mtlDesc = [[MTLSamplerDescriptor alloc] init];
			const MTLSamplerMinMagFilter filter = desc.filter == FilterMode::Linear ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
			mtlDesc.minFilter = filter;
			mtlDesc.magFilter = filter;
			mtlDesc.mipFilter = desc.mipFilter == FilterMode::Linear ? MTLSamplerMipFilterLinear : MTLSamplerMipFilterNearest;
			const MTLSamplerAddressMode address = ToMetalAddressMode(desc.addressMode);
			mtlDesc.sAddressMode = address;
			mtlDesc.tAddressMode = address;
			mtlDesc.rAddressMode = address;
			mtlDesc.maxAnisotropy = std::clamp<NSUInteger>(desc.maxAnisotropy, 1, 16);
			mtlDesc.supportArgumentBuffers = YES;
			if (desc.comparison) {
				mtlDesc.compareFunction = MTLCompareFunctionGreaterEqual;
			}
			id<MTLSamplerState> sampler = [device newSamplerStateWithDescriptor:mtlDesc];
			if (!sampler) {
				SLT_LOG_ERROR("Graphics", "CreateSamplerResource failed");
				return false;
			}
			resource.sampler = sampler;
			return true;
		}
	}

	SamplerHandle Device::CreateSamplerResource(const SamplerDesc& desc) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);

		SamplerResource created;
		created.desc = desc;
		created.desc.debugName = nullptr;
		if (!impl->lost && !impl->CreateSamplerObject(created) && !impl->lost) {
			return {};
		}

		auto [index, generation] = impl->samplers.Acquire();
		impl->samplers.slots[index].resource = std::move(created);
		return SamplerHandle{index, generation};
	}

	void Device::DestroyResource(SamplerHandle handle) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		SamplerResource* resource = impl->samplers.Resolve(handle);
		if (!resource) {
			if (handle.IsValid()) {
				SLT_LOG_WARN("Graphics", "DestroyResource: stale sampler handle ({}, gen {})", handle.index, handle.generation);
			}
			return;
		}
		DeletionQueue& queue = impl->DeletionQueueForDestroy();
		if (resource->tableIndex != TABLE_NONE) {
			queue.tableReleases.push_back({TABLE_SAMPLERS_BINDING, resource->tableIndex});
		}
		if (resource->sampler) {
			queue.samplers.push_back(resource->sampler);
		}
		*resource = SamplerResource{};
		impl->samplers.Release(handle.index);
	}

	void Device::DestroyResource(PipelineHandle handle) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		PipelineResource* resource = impl->pipelines.Resolve(handle);
		if (!resource) {
			if (handle.IsValid()) {
				SLT_LOG_WARN("Graphics", "DestroyResource: stale pipeline handle ({}, gen {})", handle.index, handle.generation);
			}
			return;
		}
		DeletionQueue& queue = impl->DeletionQueueForDestroy();
		if (resource->renderState) {
			queue.renderPipelines.push_back(resource->renderState);
		}
		if (resource->computeState) {
			queue.computePipelines.push_back(resource->computeState);
		}
		if (resource->depthStencilState) {
			queue.depthStates.push_back(resource->depthStencilState);
		}
		*resource = PipelineResource{};
		impl->pipelines.Release(handle.index);
	}

	void DeviceImpl::RecordPendingUploads(id<MTLCommandBuffer> cmdBuf, DeletionQueue& staging) {
		if (!HasPendingUploads()) {
			return;
		}
		id<MTLBlitCommandEncoder> blit = [cmdBuf blitCommandEncoder];
		for (const PendingBufferUpload& upload : pendingUploads) {
			[blit copyFromBuffer:upload.staging
					 sourceOffset:static_cast<NSUInteger>(upload.sourceOffset)
						 toBuffer:upload.target
				destinationOffset:static_cast<NSUInteger>(upload.targetOffset)
							 size:static_cast<NSUInteger>(upload.size)];
			if (upload.ownedStaging) {
				staging.buffers.push_back(upload.staging);
			}
		}
		pendingUploads.clear();

		for (PendingTextureUpload& upload : pendingTextureUploads) {
			if (upload.ownedStaging) {
				staging.buffers.push_back(upload.staging);
			}
			TextureResource* resource = textures.Resolve(upload.target);
			if (!resource || !resource->texture) {
				continue;
			}
			const u32 bytesPerRow = FormatBytesPerRow(resource->format, static_cast<u32>(upload.region.size.x));
			const u32 bytesPerImage = bytesPerRow * static_cast<u32>(upload.region.size.y);
			[blit copyFromBuffer:upload.staging
					   sourceOffset:static_cast<NSUInteger>(upload.sourceOffset)
				  sourceBytesPerRow:bytesPerRow
				sourceBytesPerImage:bytesPerImage
						 sourceSize:MTLSizeMake(static_cast<NSUInteger>(upload.region.size.x), static_cast<NSUInteger>(upload.region.size.y), 1)
						  toTexture:resource->texture
				   destinationSlice:upload.layer
				   destinationLevel:upload.mipLevel
				  destinationOrigin:MTLOriginMake(static_cast<NSUInteger>(upload.region.position.x), static_cast<NSUInteger>(upload.region.position.y), 0)];
		}
		pendingTextureUploads.clear();
		[blit endEncoding];
	}

	void DeviceImpl::FlushPendingUploads() {
		if (!HasPendingUploads() || lost || !queue) {
			return;
		}
		@autoreleasepool {
			SLT_PROFILE_ZONE("RHI.ImmediateSubmit");
			DeletionQueue temp;
			id<MTLCommandBuffer> cmdBuf = [queue commandBuffer];
			RecordPendingUploads(cmdBuf, temp);
			[cmdBuf commit];
			[cmdBuf waitUntilCompleted];
			FlushDeletionQueue(temp);
		}
	}

	void DeviceImpl::DiscardPendingUploads() {
		pendingUploads.clear();
		pendingTextureUploads.clear();
	}

	void Device::UploadBuffer(BufferHandle target, std::span<const u8> data, u64 offset) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		BufferResource* resource = impl->buffers.Resolve(target);
		if (!resource || data.empty()) {
			SLT_LOG_WARN("Graphics", "UploadBuffer: invalid handle or empty data");
			return;
		}
		if (!CheckUploadBuffer(resource->size, resource->access, data, offset)) {
			return;
		}
		++resource->contentVersion;
		if (impl->lost) {
			return;
		}
		if (resource->mapped) {
			std::memcpy(static_cast<u8*>(resource->mapped) + offset, data.data(), data.size());
			return;
		}
		// capture before EnsureUploadSpace may grow buffers.slots and invalidate resource
		id<MTLBuffer> targetBuffer = resource->buffer;
		if (impl->inFrame && data.size() <= UPLOAD_RING_BLOCK_SIZE / 2) {
			UploadRingBlock& block = impl->EnsureUploadSpace(data.size(), 16);
			const u64 srcOffset = (block.used + 15) & ~u64(15);
			block.used = srcOffset + data.size();
			std::memcpy(block.mapped + srcOffset, data.data(), data.size());
			impl->pendingUploads.push_back({block.buffer, srcOffset, targetBuffer, offset, data.size(), false});
			return;
		}
		@autoreleasepool {
			id<MTLBuffer> staging = [impl->device newBufferWithBytes:data.data()
															  length:data.size()
															 options:MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined];
			if (!staging) {
				SLT_LOG_ERROR("Graphics", "UploadBuffer: staging allocation failed");
				return;
			}
			impl->pendingUploads.push_back({staging, 0, targetBuffer, offset, data.size(), true});
		}
	}

	void Device::UploadTexture(TextureHandle target, std::span<const u8> data, u32 mipLevel, u32 layer) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		TextureResource* resource = impl->textures.Resolve(target);
		if (!resource || data.empty()) {
			SLT_LOG_WARN("Graphics", "UploadTexture: invalid handle or empty data");
			return;
		}
		if (!CheckUploadTexture({resource->size, resource->format, resource->mipLevels, resource->arrayLayers, resource->depth}, data, mipLevel, layer)) {
			return;
		}
		++resource->contentVersion;
		if (impl->lost) {
			resource->state = ResourceState::ShaderResource;
			return;
		}

		@autoreleasepool {
			SLT_PROFILE_ZONE("RHI.ImmediateSubmit");
			const u32 mipWidth = static_cast<u32>(std::max(1, resource->size.x >> mipLevel));
			const u32 mipHeight = static_cast<u32>(std::max(1, resource->size.y >> mipLevel));
			const u32 mipDepth = resource->depth;
			const u32 bytesPerRow = FormatBytesPerRow(resource->format, mipWidth);
			const u32 bytesPerImage = static_cast<u32>(FormatLevelBytes(resource->format, {static_cast<i32>(mipWidth), static_cast<i32>(mipHeight)}));

			id<MTLBuffer> staging = [impl->device newBufferWithBytes:data.data()
															  length:data.size()
															 options:MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined];
			if (!staging) {
				SLT_LOG_ERROR("Graphics", "UploadTexture: staging allocation failed");
				return;
			}
			DeletionQueue temp;
			id<MTLCommandBuffer> cmdBuf = [impl->queue commandBuffer];
			impl->RecordPendingUploads(cmdBuf, temp);
			id<MTLBlitCommandEncoder> blit = [cmdBuf blitCommandEncoder];
			[blit copyFromBuffer:staging
					   sourceOffset:0
				  sourceBytesPerRow:bytesPerRow
				sourceBytesPerImage:bytesPerImage
						 sourceSize:MTLSizeMake(mipWidth, mipHeight, mipDepth)
						  toTexture:resource->texture
				   destinationSlice:layer
				   destinationLevel:mipLevel
				  destinationOrigin:MTLOriginMake(0, 0, 0)];
			[blit endEncoding];
			[cmdBuf commit];
			[cmdBuf waitUntilCompleted];
			impl->FlushDeletionQueue(temp);
		}
		resource->state = ResourceState::ShaderResource;
	}

	void Device::UploadTextureRegion(TextureHandle target, std::span<const u8> data, RectI region, u32 mipLevel, u32 layer) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		TextureResource* resource = impl->textures.Resolve(target);
		if (!resource || data.empty()) {
			SLT_LOG_WARN("Graphics", "UploadTextureRegion: invalid handle or empty data");
			return;
		}
		if (!CheckUploadTextureRegion({resource->size, resource->format, resource->mipLevels, resource->arrayLayers, resource->depth}, data, region,
									  mipLevel, layer)) {
			return;
		}
		++resource->contentVersion;
		if (impl->lost) {
			resource->state = ResourceState::ShaderResource;
			return;
		}
		if (impl->inFrame && data.size() <= UPLOAD_RING_BLOCK_SIZE / 2) {
			UploadRingBlock& block = impl->EnsureUploadSpace(data.size(), 16);
			const u64 srcOffset = (block.used + 15) & ~u64(15);
			block.used = srcOffset + data.size();
			std::memcpy(block.mapped + srcOffset, data.data(), data.size());
			impl->pendingTextureUploads.push_back({block.buffer, srcOffset, target, region, mipLevel, layer, false});
			resource->state = ResourceState::ShaderResource;
			return;
		}
		@autoreleasepool {
			id<MTLBuffer> staging = [impl->device newBufferWithBytes:data.data()
															  length:data.size()
															 options:MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined];
			if (!staging) {
				SLT_LOG_ERROR("Graphics", "UploadTextureRegion: staging allocation failed");
				return;
			}
			impl->pendingTextureUploads.push_back({staging, 0, target, region, mipLevel, layer, true});
		}
		resource->state = ResourceState::ShaderResource;
	}

	void Device::GenerateMips(TextureHandle target) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		TextureResource* resource = impl->textures.Resolve(target);
		if (!resource) {
			SLT_LOG_WARN("Graphics", "GenerateMips: invalid handle");
			return;
		}
		if (resource->mipLevels <= 1) {
			return;
		}
		SLT_CORE_ASSERT_MSG(!IsDepthFormat(resource->format), "GenerateMips on a depth texture");
		if (IsBlockCompressed(resource->format)) {
			SLT_LOG_ERROR("Graphics", "GenerateMips: a block-compressed texture has its chain");
			return;
		}
		if (impl->lost) {
			resource->state = ResourceState::ShaderResource;
			++resource->contentVersion;
			return;
		}
		@autoreleasepool {
			SLT_PROFILE_ZONE("RHI.ImmediateSubmit");
			DeletionQueue temp;
			id<MTLCommandBuffer> cmdBuf = [impl->queue commandBuffer];
			impl->RecordPendingUploads(cmdBuf, temp);
			id<MTLBlitCommandEncoder> blit = [cmdBuf blitCommandEncoder];
			[blit generateMipmapsForTexture:resource->texture];
			[blit endEncoding];
			[cmdBuf commit];
			[cmdBuf waitUntilCompleted];
			impl->FlushDeletionQueue(temp);
		}
		resource->state = ResourceState::ShaderResource;
		++resource->contentVersion;
	}

	void Device::ReadbackTexture(TextureHandle source, std::span<u8> out, u32 mipLevel, u32 layer) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		TextureResource* resource = impl->textures.Resolve(source);
		if (!resource) {
			SLT_LOG_WARN("Graphics", "ReadbackTexture: invalid handle");
			return;
		}
		const TextureFacts facts{resource->size, resource->format, resource->mipLevels, resource->arrayLayers, resource->depth};
		if (!CheckReadbackTexture(facts, out, mipLevel, layer)) {
			return;
		}

		const u32 mipWidth = static_cast<u32>(std::max(1, resource->size.x >> mipLevel));
		const u32 mipHeight = static_cast<u32>(std::max(1, resource->size.y >> mipLevel));
		const u32 mipDepth = resource->depth;
		const u64 expected = TextureLevelBytes(facts, mipLevel);
		const ResourceState after = HasFlag(resource->usage, TextureUsage::Sampled) ? ResourceState::ShaderResource : ResourceState::TransferSrc;
		if (impl->lost) {
			std::memset(out.data(), 0, expected);
			resource->state = after;
			return;
		}

		@autoreleasepool {
			SLT_PROFILE_ZONE("RHI.ImmediateSubmit");
			const u32 bytesPerRow = FormatBytesPerRow(resource->format, mipWidth);
			const u32 bytesPerImage = static_cast<u32>(FormatLevelBytes(resource->format, {static_cast<i32>(mipWidth), static_cast<i32>(mipHeight)}));
			id<MTLBuffer> staging = [impl->device newBufferWithLength:static_cast<NSUInteger>(expected) options:MTLResourceStorageModeShared];
			if (!staging) {
				std::memset(out.data(), 0, expected);
				resource->state = after;
				return;
			}
			DeletionQueue temp;
			id<MTLCommandBuffer> cmdBuf = [impl->queue commandBuffer];
			impl->RecordPendingUploads(cmdBuf, temp);
			id<MTLBlitCommandEncoder> blit = [cmdBuf blitCommandEncoder];
			[blit copyFromTexture:resource->texture
							 sourceSlice:layer
							 sourceLevel:mipLevel
							sourceOrigin:MTLOriginMake(0, 0, 0)
							  sourceSize:MTLSizeMake(mipWidth, mipHeight, mipDepth)
								toBuffer:staging
					   destinationOffset:0
				  destinationBytesPerRow:bytesPerRow
				destinationBytesPerImage:bytesPerImage];
			[blit endEncoding];
			[cmdBuf commit];
			[cmdBuf waitUntilCompleted];
			std::memcpy(out.data(), [staging contents], static_cast<size_t>(expected));
			impl->FlushDeletionQueue(temp);
		}
		resource->state = after;
	}

	void Device::ReadbackBuffer(BufferHandle source, std::span<u8> out, u64 offset) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		BufferResource* resource = impl->buffers.Resolve(source);
		if (!resource) {
			SLT_LOG_WARN("Graphics", "ReadbackBuffer: invalid handle");
			return;
		}
		if (!CheckReadbackBuffer(resource->size, resource->usage, out, offset)) {
			return;
		}
		if (impl->lost) {
			std::memset(out.data(), 0, out.size());
			resource->state = ResourceState::TransferSrc;
			return;
		}

		@autoreleasepool {
			SLT_PROFILE_ZONE("RHI.ImmediateSubmit");
			id<MTLBuffer> staging = [impl->device newBufferWithLength:out.size() options:MTLResourceStorageModeShared];
			if (!staging) {
				std::memset(out.data(), 0, out.size());
				resource->state = ResourceState::TransferSrc;
				return;
			}
			DeletionQueue temp;
			id<MTLCommandBuffer> cmdBuf = [impl->queue commandBuffer];
			impl->RecordPendingUploads(cmdBuf, temp);
			id<MTLBlitCommandEncoder> blit = [cmdBuf blitCommandEncoder];
			[blit copyFromBuffer:resource->buffer
					 sourceOffset:static_cast<NSUInteger>(offset)
						 toBuffer:staging
				destinationOffset:0
							 size:out.size()];
			[blit endEncoding];
			[cmdBuf commit];
			[cmdBuf waitUntilCompleted];
			std::memcpy(out.data(), [staging contents], out.size());
			impl->FlushDeletionQueue(temp);
		}
		resource->state = ResourceState::TransferSrc;
	}

} // namespace Shalltear::RHI
