#include "Graphics/Metal/MetalInternal.h"

#include <algorithm>
#include <cstring>

namespace Shalltear::RHI {

	namespace {

		const char* ResourceStateName(ResourceState state) {
			switch (state) {
			case ResourceState::Undefined:
				return "Undefined";
			case ResourceState::RenderTarget:
				return "RenderTarget";
			case ResourceState::DepthWrite:
				return "DepthWrite";
			case ResourceState::DepthRead:
				return "DepthRead";
			case ResourceState::ShaderResource:
				return "ShaderResource";
			case ResourceState::TransferSrc:
				return "TransferSrc";
			case ResourceState::TransferDst:
				return "TransferDst";
			case ResourceState::Present:
				return "Present";
			case ResourceState::UnorderedAccess:
				return "UnorderedAccess";
			case ResourceState::IndirectArgument:
				return "IndirectArgument";
			default:
				return "?";
			}
		}

		bool SameWrites(const ResolvedWrite* a, const ResolvedWrite* b, u32 count) {
			for (u32 i = 0; i < count; ++i) {
				if (a[i].binding != b[i].binding || a[i].type != b[i].type || a[i].slotValue != b[i].slotValue ||
					a[i].bufferOffset != b[i].bufferOffset || a[i].resource != b[i].resource || a[i].sampler != b[i].sampler ||
					a[i].usage != b[i].usage) {
					return false;
				}
			}
			return true;
		}

#if TARGET_OS_SIMULATOR
		void EncodeTier1ArgumentBuffer(DeviceImpl& impl, id<MTLArgumentEncoder> encoder, const ResolvedWrite* writes, u32 count,
									   __unsafe_unretained id<MTLBuffer>& outBuffer, u64& outOffset) {
			if (!encoder) {
				return;
			}
			const u64 length = std::max<u64>(16, static_cast<u64>(encoder.encodedLength));
			const u64 align = std::max<u64>(16, static_cast<u64>(encoder.alignment));
			UploadRingBlock& block = impl.EnsureUploadSpace(length, align);
			const u64 offset = (block.used + align - 1) & ~(align - 1);
			block.used = offset + length;
			std::memset(block.mapped + offset, 0, static_cast<size_t>(length));

			[encoder setArgumentBuffer:block.buffer offset:static_cast<NSUInteger>(offset)];
			for (u32 i = 0; i < count; ++i) {
				const ResolvedWrite& w = writes[i];
				switch (w.type) {
				case DescriptorType::UniformBuffer:
				case DescriptorType::StorageBuffer:
					if (w.resource) {
						[encoder setBuffer:static_cast<id<MTLBuffer>>(w.resource)
									offset:static_cast<NSUInteger>(w.bufferOffset)
								   atIndex:w.binding];
					}
					break;
				case DescriptorType::SampledTexture:
					if (w.resource) {
						[encoder setTexture:static_cast<id<MTLTexture>>(w.resource) atIndex:w.binding];
					}
					break;
				case DescriptorType::Sampler:
					if (w.sampler) {
						[encoder setSamplerState:w.sampler atIndex:w.binding];
					}
					break;
				default:
					break;
				}
			}
			outBuffer = block.buffer;
			outOffset = offset;
		}
#endif

	} // anonymous namespace

	bool DeviceImpl::CreateTable() {
		@autoreleasepool {
			table.buffer = [device newBufferWithLength:static_cast<NSUInteger>(TABLE_BUFFER_BYTES) options:MTLResourceStorageModeShared];
			if (!table.buffer) {
				return false;
			}
			SetLabel(table.buffer, "BindlessDescriptorTable");
			table.slots = static_cast<u64*>([table.buffer contents]);
			std::memset(table.slots, 0, static_cast<size_t>(TABLE_BUFFER_BYTES));
			for (u32 b = 0; b < TABLE_BINDING_COUNT; ++b) {
				table.nextSlot[b] = 0;
				table.freeSlots[b].clear();
			}
			return true;
		}
	}

	void DeviceImpl::DestroyTable() {
		table.buffer = nil;
		table.slots = nullptr;
		for (u32 b = 0; b < TABLE_BINDING_COUNT; ++b) {
			table.nextSlot[b] = 0;
			table.freeSlots[b].clear();
		}
	}

	u32 DeviceImpl::AllocateTableSlot(u32 binding) {
		if (binding >= TABLE_BINDING_COUNT) {
			return TABLE_NONE;
		}
		if (!table.freeSlots[binding].empty()) {
			const u32 slot = table.freeSlots[binding].back();
			table.freeSlots[binding].pop_back();
			return slot;
		}
		if (table.nextSlot[binding] >= TABLE_CAPACITIES[binding]) {
			SLT_LOG_ERROR("Graphics", "Metal descriptor table binding {} exhausted (capacity {})", binding, TABLE_CAPACITIES[binding]);
			return TABLE_NONE;
		}
		return table.nextSlot[binding]++;
	}

	void DeviceImpl::WriteTableSlot(u32 binding, u32 slot, u64 resourceId) {
		if (!table.slots || binding >= TABLE_BINDING_COUNT || slot >= TABLE_CAPACITIES[binding]) {
			return;
		}
		table.slots[TABLE_OFFSETS[binding] + slot] = resourceId;
	}

	void DeviceImpl::ClearTableSlot(u32 binding, u32 slot) {
		WriteTableSlot(binding, slot, 0);
	}

	void DeviceImpl::RefreshResidentLists() {
		if (!residentListDirty) {
			return;
		}
		residentListDirty = false;
		++residentEpoch;
		residentBuffers.clear();
		residentTableTextures.clear();
		for (u32 i = 1; i < buffers.slots.size(); ++i) {
			if (buffers.slots[i].alive && buffers.slots[i].resource.resident && buffers.slots[i].resource.buffer) {
				buffers.slots[i].resource.residentSinceEpoch = residentEpoch;
				residentBuffers.push_back(buffers.slots[i].resource.buffer);
			}
		}
		for (u32 i = 1; i < textures.slots.size(); ++i) {
			if (textures.slots[i].alive && textures.slots[i].resource.tableIndex != TABLE_NONE && textures.slots[i].resource.view) {
				textures.slots[i].resource.residentSinceEpoch = residentEpoch;
				residentTableTextures.push_back(textures.slots[i].resource.view);
			}
		}
	}

	void DeviceImpl::MakeGlobalResourcesResident(id<MTLRenderCommandEncoder> encoder) {
		RefreshResidentLists();
		const MTLRenderStages stages = MTLRenderStageVertex | MTLRenderStageFragment;
		if (!residentBuffers.empty()) {
			[encoder useResources:residentBuffers.data()
							count:residentBuffers.size()
							usage:MTLResourceUsageRead | MTLResourceUsageWrite
						   stages:stages];
		}
		if (!residentTableTextures.empty()) {
			[encoder useResources:residentTableTextures.data()
							count:residentTableTextures.size()
							usage:MTLResourceUsageRead
						   stages:stages];
		}
	}

	void DeviceImpl::MakeGlobalResourcesResident(id<MTLComputeCommandEncoder> encoder) {
		RefreshResidentLists();
		if (!residentBuffers.empty()) {
			[encoder useResources:residentBuffers.data()
							count:residentBuffers.size()
							usage:MTLResourceUsageRead | MTLResourceUsageWrite];
		}
		if (!residentTableTextures.empty()) {
			[encoder useResources:residentTableTextures.data()
							count:residentTableTextures.size()
							usage:MTLResourceUsageRead];
		}
	}

	u32 Device::GetTableIndex(TextureHandle texture) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		TextureResource* resource = impl->textures.Resolve(texture);
		if (!resource) {
			SLT_LOG_WARN("Graphics", "GetTableIndex: stale texture handle");
			return TABLE_NONE;
		}
		if (!HasFlag(resource->usage, TextureUsage::Sampled)) {
			SLT_LOG_ERROR("Graphics", "GetTableIndex: texture isn't Sampled");
			return TABLE_NONE;
		}
		if (IsDepthFormat(resource->format)) {
			SLT_LOG_ERROR("Graphics", "GetTableIndex: depth textures aren't in the bindless table");
			return TABLE_NONE;
		}
		if (resource->dimension == TextureDimension::Texture2DArray || resource->dimension == TextureDimension::CubeArray) {
			SLT_LOG_ERROR("Graphics", "GetTableIndex: array textures aren't in the bindless table");
			return TABLE_NONE;
		}
		if (resource->tableIndex != TABLE_NONE) {
			return resource->tableIndex;
		}
		const u32 binding = TableBindingOf(resource->dimension);
		const u32 slot = impl->AllocateTableSlot(binding);
		if (slot == TABLE_NONE) {
			return TABLE_NONE;
		}
		resource->tableIndex = slot;
		if (!impl->lost && resource->view) {
			impl->WriteTableSlot(binding, slot, resource->view.gpuResourceID._impl);
			impl->residentListDirty = true;
		}
		return slot;
	}

	u32 Device::GetTableIndex(SamplerHandle sampler) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		SamplerResource* resource = impl->samplers.Resolve(sampler);
		if (!resource) {
			SLT_LOG_WARN("Graphics", "GetTableIndex: stale sampler handle");
			return TABLE_NONE;
		}
		if (resource->tableIndex != TABLE_NONE) {
			return resource->tableIndex;
		}
		const u32 slot = impl->AllocateTableSlot(TABLE_SAMPLERS_BINDING);
		if (slot == TABLE_NONE) {
			return TABLE_NONE;
		}
		resource->tableIndex = slot;
		if (!impl->lost && resource->sampler) {
			impl->WriteTableSlot(TABLE_SAMPLERS_BINDING, slot, resource->sampler.gpuResourceID._impl);
		}
		return slot;
	}

	TransientSetWriter Device::CreateTransientSet(PipelineHandle pipeline, u32 setIndex) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		SLT_CORE_ASSERT_MSG(impl->inFrame, "CreateTransientSet outside a frame");
		SLT_CORE_ASSERT_MSG(setIndex < TABLE_SET, "set 3 is the device's persistent table");

		TransientSetWriter writer;
		PipelineResource* resource = impl->pipelines.Resolve(pipeline);
		if (!resource) {
			SLT_LOG_WARN("Graphics", "CreateTransientSet: stale pipeline handle");
			return writer;
		}
		writer._device = impl;
		writer._pipelineIndex = pipeline.index;
		writer._setIndex = setIndex;
		static_assert(sizeof(writer._slots) == SLOT_TABLE_SIZE);
		std::memcpy(writer._slots, resource->bindings.SlotsOf(setIndex), SLOT_TABLE_SIZE);
		return writer;
	}

	id<MTLTexture> DeviceImpl::GetUnwrittenTexture(const PipelineBinding& binding) {
		const u32 key = (static_cast<u32>(binding.dimension) << 2) | (binding.integer ? 2u : 0u) | (binding.multisampled ? 1u : 0u);
		for (const UnwrittenTexture& made : unwrittenTextures) {
			if (made.key == key) {
				return made.texture;
			}
		}
		if (lost || !device) {
			return nil;
		}
		@autoreleasepool {
			MTLTextureDescriptor* desc = [[MTLTextureDescriptor alloc] init];
			desc.pixelFormat = binding.integer ? MTLPixelFormatR32Uint : MTLPixelFormatRGBA8Unorm;
			desc.width = 1;
			desc.height = 1;
			desc.depth = 1;
			desc.mipmapLevelCount = 1;
			desc.arrayLength = 1;
			desc.sampleCount = binding.multisampled ? 4 : 1;
			desc.usage = MTLTextureUsageShaderRead | (binding.multisampled ? MTLTextureUsageRenderTarget : 0);
			desc.storageMode = binding.multisampled ? MTLStorageModePrivate : MTLStorageModeShared;

			u32 sliceCount = 1;
			switch (binding.dimension) {
			case TextureDimension::Texture2D:
				desc.textureType = binding.multisampled ? MTLTextureType2DMultisample : MTLTextureType2D;
				break;
			case TextureDimension::Texture2DArray:
				desc.textureType = MTLTextureType2DArray;
				break;
			case TextureDimension::Cube:
				desc.textureType = MTLTextureTypeCube;
				sliceCount = 6;
				break;
			case TextureDimension::CubeArray:
				desc.textureType = supportsCubeArray ? MTLTextureTypeCubeArray : MTLTextureTypeCube;
				sliceCount = 6;
				break;
			case TextureDimension::Texture3D:
				desc.textureType = MTLTextureType3D;
				break;
			default:
				desc.textureType = MTLTextureType2D;
				break;
			}

			id<MTLTexture> tex = [device newTextureWithDescriptor:desc];
			if (!tex) {
				return nil;
			}
			SetLabel(tex, "UnwrittenBinding");
			if (binding.multisampled) {
				MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
				pass.colorAttachments[0].texture = tex;
				pass.colorAttachments[0].loadAction = MTLLoadActionClear;
				pass.colorAttachments[0].storeAction = MTLStoreActionStore;
				pass.colorAttachments[0].clearColor = MTLClearColorMake(0.0, 0.0, 0.0, 0.0);
				id<MTLCommandBuffer> cmd = [queue commandBuffer];
				id<MTLRenderCommandEncoder> enc = [cmd renderCommandEncoderWithDescriptor:pass];
				[enc endEncoding];
				[cmd commit];
				[cmd waitUntilCompleted];
			} else {
				const u8 zero[4] = {};
				const MTLRegion region = MTLRegionMake3D(0, 0, 0, 1, 1, 1);
				for (u32 slice = 0; slice < sliceCount; ++slice) {
					[tex replaceRegion:region mipmapLevel:0 slice:slice withBytes:zero bytesPerRow:4 bytesPerImage:4];
				}
			}
			unwrittenTextures.push_back({key, tex});
			return tex;
		}
	}

	bool DeviceImpl::ResolveUnwritten(const PipelineBinding& binding, ResolvedWrite& out) {
		constexpr u64 UNWRITTEN_BUFFER_SIZE = 64ull << 10;
		switch (binding.type) {
		case DescriptorType::UniformBuffer:
			if (!unwrittenBuffer) {
				unwrittenBuffer = [device newBufferWithLength:static_cast<NSUInteger>(UNWRITTEN_BUFFER_SIZE) options:MTLResourceStorageModeShared];
				if (!unwrittenBuffer) {
					return false;
				}
				SetLabel(unwrittenBuffer, "UnwrittenBinding");
				std::memset([unwrittenBuffer contents], 0, static_cast<size_t>(UNWRITTEN_BUFFER_SIZE));
			}
			out.slotValue = static_cast<u64>([unwrittenBuffer gpuAddress]);
			out.bufferOffset = 0;
			out.resource = unwrittenBuffer;
			out.usage = MTLResourceUsageRead;
			return true;
		case DescriptorType::SampledTexture: {
			id<MTLTexture> tex = GetUnwrittenTexture(binding);
			if (!tex) {
				return false;
			}
			out.slotValue = tex.gpuResourceID._impl;
			out.resource = tex;
			out.usage = MTLResourceUsageRead;
			return true;
		}
		case DescriptorType::Sampler:
			if (!unwrittenSampler) {
				MTLSamplerDescriptor* desc = [[MTLSamplerDescriptor alloc] init];
				desc.supportArgumentBuffers = YES;
				unwrittenSampler = [device newSamplerStateWithDescriptor:desc];
				if (!unwrittenSampler) {
					return false;
				}
			}
			out.slotValue = unwrittenSampler.gpuResourceID._impl;
			out.resource = nil;
			out.sampler = unwrittenSampler;
			out.usage = MTLResourceUsageRead;
			return true;
		// no stand-in for storage buffers (idx may run past it)
		case DescriptorType::StorageBuffer:
		case DescriptorType::Count:
			break;
		}
		return false;
	}

	u32 TransientSetWriter::SearchSlot(u32 binding) const {
		return _device->pipelines.slots[_pipelineIndex].resource.bindings.SlotOf(_setIndex, binding);
	}

	TransientSet TransientSetWriter::Commit() {
		if (!_device || _device->lost) {
			return {};
		}
		DeviceImpl& impl = *_device;
		PipelineResource& pipeline = impl.pipelines.slots[_pipelineIndex].resource;
		if (_setIndex >= pipeline.declaredSets) {
			SLT_LOG_WARN("Graphics", "TransientSetWriter: set {} not present on the pipeline", _setIndex);
			return {};
		}
		const std::span<const PipelineBinding> bindings = pipeline.bindings.OfSet(_setIndex);
		if (bindings.empty()) {
			return {};
		}

		const u64 removalEpoch = impl.residentRemovalEpoch;
		auto resolve = [&](const PipelineBinding& binding, const StagedWrite& staged, ResolvedWrite& item) {
			switch (binding.type) {
			case DescriptorType::UniformBuffer:
			case DescriptorType::StorageBuffer: {
				BufferResource* buf = impl.buffers.Resolve(BufferHandle{staged.resourceIndex, staged.resourceGeneration});
				if (!buf || !buf->buffer) {
					SLT_LOG_WARN("Graphics", "TransientSetWriter: stale buffer at binding {}", binding.binding);
					return false;
				}
				if (binding.type == DescriptorType::StorageBuffer && !HasFlag(buf->usage, BufferUsage::Storage) &&
					!HasFlag(buf->usage, BufferUsage::Vertex)) {
					SLT_LOG_ERROR("Graphics", "TransientSetWriter: the buffer at binding {} wasn't created with Storage usage", binding.binding);
					return false;
				}
				if (staged.offset % BINDING_OFFSET_ALIGNMENT != 0) {
					SLT_LOG_ERROR("Graphics", "TransientSetWriter: buffer offset {} at binding {} isn't a multiple of {}", staged.offset,
								  binding.binding, BINDING_OFFSET_ALIGNMENT);
					return false;
				}
				item.slotValue = (buf->deviceAddress != 0 ? buf->deviceAddress : static_cast<u64>([buf->buffer gpuAddress])) + staged.offset;
				item.bufferOffset = staged.offset;
				item.resource = buf->buffer;
				item.usage = binding.type == DescriptorType::StorageBuffer ? (MTLResourceUsageRead | MTLResourceUsageWrite) : MTLResourceUsageRead;
				item.residentSinceEpoch = buf->resident ? buf->residentSinceEpoch : 0;
				item.residentRemovalEpoch = removalEpoch;
				return true;
			}
			case DescriptorType::SampledTexture: {
				TextureResource* tex = impl.textures.Resolve(TextureHandle{staged.resourceIndex, staged.resourceGeneration});
				if (!tex || !tex->view) {
					SLT_LOG_WARN("Graphics", "TransientSetWriter: stale texture at binding {}", binding.binding);
					return false;
				}
				if (tex->state != ResourceState::ShaderResource && tex->state != ResourceState::DepthRead) {
					SLT_LOG_ERROR("Graphics", "TransientSetWriter: texture at binding {} is in {} state, not ShaderResource (missing TransitionTexture?)",
								  binding.binding, ResourceStateName(tex->state));
				}
				item.slotValue = tex->view.gpuResourceID._impl;
				item.resource = tex->view;
				item.usage = MTLResourceUsageRead;
				item.residentSinceEpoch = tex->tableIndex != TABLE_NONE ? tex->residentSinceEpoch : 0;
				item.residentRemovalEpoch = removalEpoch;
				return true;
			}
			case DescriptorType::Sampler: {
				SamplerResource* samp = impl.samplers.Resolve(SamplerHandle{staged.resourceIndex, staged.resourceGeneration});
				if (!samp || !samp->sampler) {
					SLT_LOG_WARN("Graphics", "TransientSetWriter: stale sampler at binding {}", binding.binding);
					return false;
				}
				item.slotValue = samp->sampler.gpuResourceID._impl;
				item.resource = nil;
				item.sampler = samp->sampler;
				item.usage = MTLResourceUsageRead;
				return true;
			}
			case DescriptorType::Count:
				break;
			}
			return false;
		};

		ResolvedWrite resolved[MAX_WRITES]{};
		const u32 count = static_cast<u32>(bindings.size());
		u32 maxSlot = 0;
		u64 hash = 1469598103934665603ull;
		auto mix = [&hash](u64 value) {
			hash ^= value;
			hash *= 1099511628211ull;
		};
#if TARGET_OS_SIMULATOR
		if (!impl.supportsTier2ArgumentBuffers) {
			mix(_pipelineIndex);
		}
#endif
		mix(_setIndex);

		for (u32 slot = 0; slot < count; ++slot) {
			const PipelineBinding& binding = bindings[slot];
			if (binding.binding >= MAX_TRANSIENT_BINDING_INDEX) {
				SLT_LOG_ERROR("Graphics", "TransientSetWriter: binding {} exceeds limit {}", binding.binding, MAX_TRANSIENT_BINDING_INDEX);
				return {};
			}
			ResolvedWrite& item = resolved[slot];
			item = ResolvedWrite{};
			item.binding = binding.binding;
			item.type = binding.type;

			const u32 bit = 1u << slot;
			const bool written = (_written & bit) != 0;
			const bool usable = written && _writes[slot].type == binding.type;
			if (!usable && (pipeline.unwrittenReported[_setIndex] & bit) == 0) {
				pipeline.unwrittenReported[_setIndex] |= bit;
				SLT_LOG_ERROR("Graphics", "TransientSetWriter: binding {} of set {} {} ('{}')", binding.binding, _setIndex,
							  written ? "is written as another type" : "isn't written", pipeline.debugName);
			}
			if ((!usable || !resolve(binding, _writes[slot], item)) && !impl.ResolveUnwritten(binding, item)) {
				return {};
			}
			maxSlot = std::max(maxSlot, item.binding + 1);
			mix(item.binding);
			mix(static_cast<u64>(item.type));
			mix(item.slotValue);
		}
		mix(count);

		FrameContext& frame = impl.frames[impl.frameIndex];
		constexpr size_t INITIAL_BUCKETS = 1024;
		if (frame.transientSetBuckets.empty()) {
			frame.transientSetBuckets.assign(INITIAL_BUCKETS, 0u);
		} else if ((frame.transientSets.size() + 1) * 2 > frame.transientSetBuckets.size()) {
			const size_t newSize = frame.transientSetBuckets.size() * 2;
			frame.transientSetBuckets.assign(newSize, 0u);
			const size_t newMask = newSize - 1;
			for (size_t i = 0; i < frame.transientSets.size(); ++i) {
				size_t rehashSlot = static_cast<size_t>(frame.transientSets[i].hash) & newMask;
				while (frame.transientSetBuckets[rehashSlot] != 0) {
					rehashSlot = (rehashSlot + 1) & newMask;
				}
				frame.transientSetBuckets[rehashSlot] = static_cast<u32>(i + 1);
			}
		}

		const size_t mask = frame.transientSetBuckets.size() - 1;
		size_t bucket = static_cast<size_t>(hash) & mask;
		while (const u32 stored = frame.transientSetBuckets[bucket]) {
			const TransientSetEntry& existing = frame.transientSets[stored - 1];
#if TARGET_OS_SIMULATOR
			const bool pipelineMatch = impl.supportsTier2ArgumentBuffers || existing.pipelineIndex == _pipelineIndex;
#else
			const bool pipelineMatch = true;
#endif
			if (pipelineMatch && existing.setIndex == _setIndex && existing.hash == hash && existing.writeCount == count &&
				SameWrites(existing.writes, resolved, count)) {
				TransientSet result;
				result.opaque = static_cast<u64>(stored);
				return result;
			}
			bucket = (bucket + 1) & mask;
		}

		TransientSetEntry entry;
#if TARGET_OS_SIMULATOR
		entry.pipelineIndex = _pipelineIndex;
#endif
		entry.setIndex = _setIndex;
		entry.hash = hash;
		entry.writeCount = count;
		for (u32 i = 0; i < count; ++i) {
			entry.writes[i] = resolved[i];
		}

#if TARGET_OS_SIMULATOR
		if (!impl.supportsTier2ArgumentBuffers) {
			if (_pipelineIndex < impl.pipelines.slots.size() && impl.pipelines.slots[_pipelineIndex].alive &&
				_setIndex < TABLE_SET) {
				PipelineResource& pipe = impl.pipelines.slots[_pipelineIndex].resource;
				if (pipe.isCompute) {
					EncodeTier1ArgumentBuffer(impl, pipe.computeArgEncoders[_setIndex], resolved, count, entry.argBuffer, entry.argOffset);
				} else {
					EncodeTier1ArgumentBuffer(impl, pipe.vertexArgEncoders[_setIndex], resolved, count, entry.argBuffer, entry.argOffset);
					EncodeTier1ArgumentBuffer(impl, pipe.fragmentArgEncoders[_setIndex], resolved, count, entry.fragArgBuffer, entry.fragArgOffset);
				}
			}
		} else
#endif
		{
			const u64 argBytes = ((std::max<u64>(maxSlot, 1u) * sizeof(u64)) + 15u) & ~u64(15u);
			UploadRingBlock& block = impl.EnsureUploadSpace(argBytes, 16);
			const u64 offset = (block.used + 15) & ~u64(15);
			block.used = offset + argBytes;

			u64* slots = reinterpret_cast<u64*>(block.mapped + offset);
			std::memset(slots, 0, static_cast<size_t>(argBytes));
			for (u32 i = 0; i < count; ++i) {
				slots[resolved[i].binding] = resolved[i].slotValue;
			}
			entry.argBuffer = block.buffer;
			entry.argOffset = offset;
		}
		frame.transientSets.push_back(entry);
		const u32 storedIndex = static_cast<u32>(frame.transientSets.size());
		frame.transientSetBuckets[bucket] = storedIndex;

		TransientSet result;
		result.opaque = static_cast<u64>(storedIndex);
		return result;
	}

} // namespace Shalltear::RHI
