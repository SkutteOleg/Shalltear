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
		return writer;
	}

	TransientSetWriter& TransientSetWriter::WriteUniformBuffer(u32 binding, BufferHandle buffer, u64 offset, u64 range) {
		if (_device && _writeCount < MAX_WRITES) {
			_writes[_writeCount++] = {binding, DescriptorType::UniformBuffer, offset, range, buffer.index, buffer.generation};
		}
		return *this;
	}

	TransientSetWriter& TransientSetWriter::WriteStorageBuffer(u32 binding, BufferHandle buffer, u64 offset, u64 range) {
		if (_device && _writeCount < MAX_WRITES) {
			_writes[_writeCount++] = {binding, DescriptorType::StorageBuffer, offset, range, buffer.index, buffer.generation};
		}
		return *this;
	}

	TransientSetWriter& TransientSetWriter::WriteTexture(u32 binding, TextureHandle texture) {
		if (_device && _writeCount < MAX_WRITES) {
			_writes[_writeCount++] = {binding, DescriptorType::SampledTexture, 0, 0, texture.index, texture.generation};
		}
		return *this;
	}

	TransientSetWriter& TransientSetWriter::WriteSampler(u32 binding, SamplerHandle sampler) {
		if (_device && _writeCount < MAX_WRITES) {
			_writes[_writeCount++] = {binding, DescriptorType::Sampler, 0, 0, sampler.index, sampler.generation};
		}
		return *this;
	}

	TransientSet TransientSetWriter::Commit() {
		if (!_device || _device->lost) {
			return {};
		}
		DeviceImpl& impl = *_device;

		ResolvedWrite resolved[MAX_WRITES]{};
		u32 count = 0;
		bool sorted = true;
		const u64 removalEpoch = impl.residentRemovalEpoch;

		for (u32 i = 0; i < _writeCount; ++i) {
			const StagedWrite& staged = _writes[i];
			if (staged.binding >= TRANSIENT_SET_BINDING_COUNT) {
				SLT_LOG_ERROR("Graphics", "TransientSetWriter: binding {} exceeds limit {}", staged.binding, TRANSIENT_SET_BINDING_COUNT);
				continue;
			}
			ResolvedWrite item{};
			item.binding = staged.binding;
			item.type = staged.type;
			switch (staged.type) {
			case DescriptorType::UniformBuffer:
			case DescriptorType::StorageBuffer: {
				BufferResource* buf = impl.buffers.Resolve(BufferHandle{staged.resourceIndex, staged.resourceGeneration});
				if (!buf || !buf->buffer) {
					SLT_LOG_WARN("Graphics", "TransientSetWriter: stale buffer handle at binding {}", staged.binding);
					continue;
				}
				if (staged.a % BINDING_OFFSET_ALIGNMENT != 0) {
					SLT_LOG_ERROR("Graphics", "TransientSetWriter: buffer offset {} at binding {} isn't a multiple of {}", staged.a, staged.binding,
								  BINDING_OFFSET_ALIGNMENT);
					continue;
				}
				item.slotValue = (buf->deviceAddress != 0 ? buf->deviceAddress : static_cast<u64>([buf->buffer gpuAddress])) + staged.a;
				item.bufferOffset = staged.a;
				item.resource = buf->buffer;
				item.usage = staged.type == DescriptorType::StorageBuffer ? (MTLResourceUsageRead | MTLResourceUsageWrite) : MTLResourceUsageRead;
				item.residentSinceEpoch = buf->resident ? buf->residentSinceEpoch : 0;
				item.residentRemovalEpoch = removalEpoch;
				break;
			}
			case DescriptorType::SampledTexture: {
				TextureResource* tex = impl.textures.Resolve(TextureHandle{staged.resourceIndex, staged.resourceGeneration});
				if (!tex || !tex->view) {
					SLT_LOG_WARN("Graphics", "TransientSetWriter: stale texture handle at binding {}", staged.binding);
					continue;
				}
				if (tex->state != ResourceState::ShaderResource && tex->state != ResourceState::DepthRead) {
					SLT_LOG_ERROR("Graphics", "TransientSetWriter: texture at binding {} is in {} state, not ShaderResource (missing TransitionTexture?)",
								  staged.binding, ResourceStateName(tex->state));
				}
				item.slotValue = tex->view.gpuResourceID._impl;
				item.resource = tex->view;
				item.usage = MTLResourceUsageRead;
				item.residentSinceEpoch = tex->tableIndex != TABLE_NONE ? tex->residentSinceEpoch : 0;
				item.residentRemovalEpoch = removalEpoch;
				break;
			}
			case DescriptorType::Sampler: {
				SamplerResource* samp = impl.samplers.Resolve(SamplerHandle{staged.resourceIndex, staged.resourceGeneration});
				if (!samp || !samp->sampler) {
					SLT_LOG_WARN("Graphics", "TransientSetWriter: stale sampler handle at binding {}", staged.binding);
					continue;
				}
				item.slotValue = samp->sampler.gpuResourceID._impl;
				item.resource = nil;
				item.sampler = samp->sampler;
				item.usage = MTLResourceUsageRead;
				break;
			}
			default:
				continue;
			}
			if (count > 0 && item.binding < resolved[count - 1].binding) {
				sorted = false;
			}
			resolved[count++] = item;
		}

		if (!sorted) {
			for (u32 i = 1; i < count; ++i) {
				const ResolvedWrite key = resolved[i];
				u32 j = i;
				while (j > 0 && resolved[j - 1].binding > key.binding) {
					resolved[j] = resolved[j - 1];
					--j;
				}
				resolved[j] = key;
			}
		}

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
		mix(count);
		for (u32 i = 0; i < count; ++i) {
			mix(resolved[i].binding);
			mix(static_cast<u64>(resolved[i].type));
			mix(resolved[i].slotValue);
		}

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
			UploadRingBlock& block = impl.EnsureUploadSpace(TRANSIENT_SET_BYTES, 16);
			const u64 offset = (block.used + 15) & ~u64(15);
			block.used = offset + TRANSIENT_SET_BYTES;

			u64* slots = reinterpret_cast<u64*>(block.mapped + offset);
			std::memset(slots, 0, static_cast<size_t>(TRANSIENT_SET_BYTES));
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
