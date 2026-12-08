#include "Graphics/WebGPU/WebGPUInternal.h"

#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Profiler.h"

#include <algorithm>
#include <cstring>

namespace Shalltear::RHI {

	namespace {

		constexpr WGPUBufferUsage HEAP_USAGE = WGPUBufferUsage_Storage | WGPUBufferUsage_Uniform | WGPUBufferUsage_Index | WGPUBufferUsage_Indirect |
											   WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst;

		WGPUBuffer MakeBuffer(WGPUDevice device, u64 size, WGPUBufferUsage usage, const char* label) {
			WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
			desc.label = ToStringView(label ? label : "");
			desc.usage = usage;
			desc.size = size;
			return wgpuDeviceCreateBuffer(device, &desc);
		}

		void DropBuffer(WGPUBuffer buffer) {
			if (buffer) {
				wgpuBufferDestroy(buffer);
				wgpuBufferRelease(buffer);
			}
		}

	} // anonymous namespace

	bool DeviceImpl::CreateHeap(u64 capacity) {
		capacity = std::max(AlignUp(capacity, HEAP_ALIGNMENT), HEAP_FIRST_OFFSET + HEAP_ALIGNMENT);
		WGPUBuffer created = MakeBuffer(device, capacity, HEAP_USAGE, "Heap");
		if (!created) {
			return false;
		}
		heap = created;
		if (heapCapacity == 0) {
			heapFree.clear();
			heapFree.push_back({HEAP_FIRST_OFFSET, capacity - HEAP_FIRST_OFFSET});
		} else if (capacity > heapCapacity) {
			FreeHeapRange({heapCapacity, capacity - heapCapacity});
		}
		heapCapacity = capacity;
		return true;
	}

	bool DeviceImpl::AllocateHeapRange(u64 size, HeapRange& out) {
		const u64 wanted = AlignUp(std::max<u64>(size, 1), HEAP_ALIGNMENT);
		for (int attempt = 0; attempt < 2; ++attempt) {
			for (size_t i = 0; i < heapFree.size(); ++i) {
				HeapRange& range = heapFree[i];
				if (range.size < wanted) {
					continue;
				}
				out = {range.offset, wanted};
				range.offset += wanted;
				range.size -= wanted;
				if (range.size == 0) {
					heapFree.erase(heapFree.begin() + static_cast<std::ptrdiff_t>(i));
				}
				if (inFrame) {
					frameHeapGrowth += wanted;
				}
				return true;
			}
			if (attempt == 0 && !GrowHeap(wanted)) {
				break;
			}
		}
		return false;
	}

	void DeviceImpl::FreeHeapRange(HeapRange range) {
		if (range.size == 0) {
			return;
		}
		auto at = std::lower_bound(heapFree.begin(), heapFree.end(), range.offset,
								   [](const HeapRange& free, u64 offset) { return free.offset < offset; });
		at = heapFree.insert(at, range);
		if (at + 1 != heapFree.end() && at->offset + at->size == (at + 1)->offset) {
			at->size += (at + 1)->size;
			heapFree.erase(at + 1);
		}
		if (at != heapFree.begin() && (at - 1)->offset + (at - 1)->size == at->offset) {
			(at - 1)->size += at->size;
			heapFree.erase(at);
		}
	}

	bool DeviceImpl::GrowHeap(u64 needed) {
		if (lost || !device) {
			return false;
		}
		const CommandListImpl* list = inFrame ? &frames[frameIndex].commandListImpl : nullptr;
		if (list && list->inRenderPass) {
			return false;
		}
		u64 capacity = std::max(heapCapacity * 2, heapCapacity + needed);
		capacity = std::min(AlignUp(capacity, HEAP_ALIGNMENT), heapLimit);
		if (capacity < heapCapacity + needed) {
			if (!heapFullWarned) {
				heapFullWarned = true;
				SLT_LOG_ERROR("Graphics", "the GPU heap is full at {} MiB (the device's largest storage binding)", heapCapacity >> 20);
			}
			return false;
		}
		WGPUBuffer grown = MakeBuffer(device, capacity, HEAP_USAGE, "Heap");
		if (!grown) {
			return false;
		}

		FlushCPUWrites();
		WGPUBuffer old = heap;
		const u64 oldCapacity = heapCapacity;
		if (inFrame) {
			SplitFrameEncoder();
		}
		WGPUCommandEncoder encoder = BeginImmediate();
		wgpuCommandEncoderCopyBufferToBuffer(encoder, old, 0, grown, 0, oldCapacity);
		SubmitImmediate(encoder, false);
		DropBuffer(old);
		DropCachedGroupsReferencing(reinterpret_cast<u64>(old));
		ReleaseSet3Groups();

		heap = grown;
		++heapGeneration;
		FreeHeapRange({oldCapacity, capacity - oldCapacity});
		heapCapacity = capacity;
		return true;
	}

	void DeviceImpl::EnsureHeapReserve() {
		const u64 reserve = std::max(HEAP_MIN_RESERVE, heapPeak + heapPeak / 2);
		u64 largest = 0;
		for (const HeapRange& range : heapFree) {
			largest = std::max(largest, range.size);
		}
		if (largest < reserve && heapCapacity < heapLimit) {
			GrowHeap(reserve);
		}
	}

	WGPUBuffer DeviceImpl::GPUBufferOf(const BufferResource& resource, u64& outBase) const {
		if (resource.inHeap) {
			outBase = resource.range.offset;
			return heap;
		}
		outBase = 0;
		return resource.buffer;
	}

	void DeviceImpl::MarkDirty(u32 bufferIndex, BufferResource& resource, u64 begin, u64 end) {
		if (!resource.cpu || resource.access != MemoryAccess::CPUToGPU || begin >= end) {
			return;
		}
		if (resource.dirtyBegin >= resource.dirtyEnd) {
			resource.dirtyBegin = begin;
			resource.dirtyEnd = end;
		} else {
			resource.dirtyBegin = std::min(resource.dirtyBegin, begin);
			resource.dirtyEnd = std::max(resource.dirtyEnd, end);
		}
		if (!resource.dirtyListed) {
			resource.dirtyListed = true;
			dirtyBuffers.push_back(bufferIndex);
		}
	}

	void DeviceImpl::FlushCPUWrites() {
		if (lost || !queue) {
			for (u32 index : dirtyBuffers) {
				buffers.slots[index].resource.dirtyListed = false;
			}
			dirtyBuffers.clear();
			return;
		}
		for (u32 index : dirtyBuffers) {
			auto& slot = buffers.slots[index];
			BufferResource& resource = slot.resource;
			resource.dirtyListed = false;
			if (!slot.alive || resource.dirtyBegin >= resource.dirtyEnd) {
				continue;
			}
			u64 base = 0;
			WGPUBuffer target = GPUBufferOf(resource, base);
			const u64 begin = resource.dirtyBegin & ~3ull;
			const u64 end = std::min(AlignUp(resource.dirtyEnd, 4), resource.cpuSize);
			if (target && end > begin) {
				wgpuQueueWriteBuffer(queue, target, base + begin, resource.cpu + begin, static_cast<size_t>(end - begin));
			}
			resource.dirtyBegin = 0;
			resource.dirtyEnd = 0;
		}
		dirtyBuffers.clear();
		for (SlotPage& page : slotPages) {
			if (page.used > page.flushed) {
				wgpuQueueWriteBuffer(queue, page.buffer, page.flushed, page.cpu + page.flushed, static_cast<size_t>(page.used - page.flushed));
				page.flushed = page.used;
			}
		}
	}

	SlotRef DeviceImpl::AllocateSlot(u8*& outCPU) {
		outCPU = nullptr;
		if (lost || !device) {
			return {};
		}
		while (slotPage < slotPages.size() && slotPages[slotPage].used + SLOT_SIZE > SLOT_PAGE_SIZE) {
			++slotPage;
		}
		if (slotPage == slotPages.size()) {
			SlotPage page;
			page.buffer = MakeBuffer(device, SLOT_PAGE_SIZE, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, "PushBlocks");
			page.cpu = static_cast<u8*>(Allocate(SLOT_PAGE_SIZE, MemTag::Graphics, 16));
			if (!page.buffer || !page.cpu) {
				DropBuffer(page.buffer);
				Free(page.cpu);
				return {};
			}
			slotPages.push_back(page);
		}
		SlotPage& page = slotPages[slotPage];
		const SlotRef slot{slotPage, static_cast<u32>(page.used)};
		outCPU = page.cpu + page.used;
		std::memset(outCPU, 0, SLOT_SIZE);
		page.used += SLOT_SIZE;
		return slot;
	}

	WGPUBuffer DeviceImpl::SlotBuffer(SlotRef slot) const {
		return slot.page < slotPages.size() ? slotPages[slot.page].buffer : nullptr;
	}

	void DeviceImpl::ResetSlots() {
		for (SlotPage& page : slotPages) {
			page.used = 0;
			page.flushed = 0;
		}
		slotPage = 0;
		zeroPush = {};
	}

	bool DeviceImpl::EnsureIndirectSpace(u64& outOffset) {
		if (indirectUsed + INDIRECT_ARGUMENT_STRIDE > indirectCapacity) {
			const u64 capacity = std::max<u64>(indirectCapacity * 2, 4096 * INDIRECT_ARGUMENT_STRIDE);
			WGPUBuffer grown = MakeBuffer(device, capacity, WGPUBufferUsage_Indirect | WGPUBufferUsage_CopyDst, "DispatchArguments");
			if (!grown) {
				return false;
			}
			if (indirectArguments) {
				DeletionQueueForDestroy().buffers.push_back(indirectArguments);
			}
			indirectArguments = grown;
			indirectCapacity = capacity;
			indirectUsed = 0;
		}
		outOffset = indirectUsed;
		indirectUsed += INDIRECT_ARGUMENT_STRIDE;
		return true;
	}

	bool DeviceImpl::EnsureCopyScratch(u64 size) {
		if (size <= copyScratchCapacity) {
			return true;
		}
		const u64 capacity = AlignUp(std::max(size, copyScratchCapacity * 2), HEAP_ALIGNMENT);
		WGPUBuffer grown = MakeBuffer(device, capacity, WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst, "CopyScratch");
		if (!grown) {
			return false;
		}
		if (copyScratch) {
			DeletionQueueForDestroy().buffers.push_back(copyScratch);
		}
		copyScratch = grown;
		copyScratchCapacity = capacity;
		return true;
	}

	StagingPage* DeviceImpl::AllocateStaging(FrameContext& frame, u64 size, u32& outPage, u64& outOffset) {
		const u64 wanted = AlignUp(size, HEAP_ALIGNMENT);
		for (u32 i = 0; i < frame.staging.size(); ++i) {
			StagingPage& page = frame.staging[i];
			if (page.used + wanted <= page.capacity) {
				outPage = i;
				outOffset = page.used;
				page.used += wanted;
				return &page;
			}
		}
		StagingPage page;
		page.capacity = std::max(STAGING_PAGE_SIZE, wanted);
		page.buffer = MakeBuffer(device, page.capacity, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, "ReadbackStaging");
		if (!page.buffer) {
			return nullptr;
		}
		page.used = wanted;
		frame.staging.push_back(page);
		outPage = static_cast<u32>(frame.staging.size() - 1);
		outOffset = 0;
		return &frame.staging.back();
	}

	void DeviceImpl::RequestReadbackMaps(FrameContext& frame) {
		if (frame.readbacks.empty() || lost || !device) {
			return;
		}
		for (StagingPage& page : frame.staging) {
			if (page.used == 0) {
				continue;
			}
			WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
			callback.mode = WGPUCallbackMode_WaitAnyOnly;
			callback.callback = [](WGPUMapAsyncStatus, WGPUStringView, void*, void*) {};
			page.map = wgpuBufferMapAsync(page.buffer, WGPUMapMode_Read, 0, static_cast<size_t>(page.used), callback);
		}
	}

	void DeviceImpl::CollectReadbacks(FrameContext& frame) {
		if (frame.readbacks.empty()) {
			for (StagingPage& page : frame.staging) {
				page.used = 0;
			}
			return;
		}
		Vector<const u8*> mapped{GetMemoryResource(MemTag::Graphics)};
		mapped.resize(frame.staging.size(), nullptr);
		for (u32 i = 0; i < frame.staging.size(); ++i) {
			StagingPage& page = frame.staging[i];
			if (page.map.id == 0) {
				continue;
			}
			if (!IsDone(page.map)) {
				Wait(page.map);
			}
			page.map = {};
			// fetch range once per mapping (overlapping 2nd fetch refused)
			if (wgpuBufferGetMapState(page.buffer) == WGPUBufferMapState_Mapped) {
				mapped[i] = static_cast<const u8*>(wgpuBufferGetConstMappedRange(page.buffer, 0, static_cast<size_t>(page.used)));
			}
		}
		for (const ReadbackCopy& copy : frame.readbacks) {
			BufferResource* target = buffers.Resolve(copy.target);
			if (!target || !target->cpu || copy.page >= frame.staging.size() || !mapped[copy.page]) {
				continue;
			}
			const u8* source = mapped[copy.page] + copy.stagingOffset;
			if (copy.rows == 0) {
				const u64 bytes = std::min(copy.bytes, target->size > copy.targetOffset ? target->size - copy.targetOffset : 0);
				std::memcpy(target->cpu + copy.targetOffset, source, static_cast<size_t>(bytes));
				continue;
			}
			for (u32 row = 0; row < copy.rows; ++row) {
				const u64 at = copy.targetOffset + static_cast<u64>(row) * copy.rowBytes;
				if (at + copy.rowBytes > target->size) {
					break;
				}
				std::memcpy(target->cpu + at, source + static_cast<u64>(row) * copy.paddedRowBytes, copy.rowBytes);
			}
		}
		for (StagingPage& page : frame.staging) {
			if (page.buffer && wgpuBufferGetMapState(page.buffer) == WGPUBufferMapState_Mapped) {
				wgpuBufferUnmap(page.buffer);
			}
			page.used = 0;
		}
		frame.readbacks.clear();
	}

	RingBlock& DeviceImpl::EnsureRingSpace(u64 size, u64 alignment) {
		FrameContext& frame = frames[frameIndex];
		for (u32 i = frame.ringActive; i < frame.ring.size(); ++i) {
			RingBlock& block = frame.ring[i];
			if (AlignUp(block.used, alignment) + size <= block.capacity) {
				frame.ringActive = i;
				return block;
			}
		}

		const u64 capacity = std::max(RING_BLOCK_SIZE, AlignUp(size + alignment, HEAP_ALIGNMENT));
		BufferResource created;
		created.size = capacity;
		created.usage = BufferUsage::Uniform | BufferUsage::Storage | BufferUsage::TransferSrc | BufferUsage::DeviceAddress;
		created.access = MemoryAccess::CPUToGPU;
		created.ring = true;
		created.cpuSize = capacity;
		created.cpu = static_cast<u8*>(Allocate(static_cast<size_t>(capacity), MemTag::Graphics, 16));
		if (!lost && AllocateHeapRange(capacity, created.range)) {
			created.inHeap = true;
		} else if (!lost) {
			SLT_LOG_ERROR("Graphics", "a transient block of {} KiB found no room in the GPU heap (its draws read nothing)", capacity >> 10);
		}
		auto [index, generation] = buffers.Acquire();
		buffers.slots[index].resource = created;

		RingBlock block;
		block.handle = BufferHandle{index, generation};
		block.capacity = capacity;
		frame.ring.push_back(block);
		frame.ringActive = static_cast<u32>(frame.ring.size() - 1);
		return frame.ring.back();
	}

	WGPUCommandEncoder DeviceImpl::BeginImmediate() {
		WGPUCommandEncoderDescriptor desc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
		return wgpuDeviceCreateCommandEncoder(device, &desc);
	}

	void DeviceImpl::SubmitImmediate(WGPUCommandEncoder encoder, bool wait) {
		SLT_PROFILE_ZONE("RHI.ImmediateSubmit");
		FlushCPUWrites();
		WGPUCommandBufferDescriptor desc = WGPU_COMMAND_BUFFER_DESCRIPTOR_INIT;
		WGPUCommandBuffer commands = wgpuCommandEncoderFinish(encoder, &desc);
		wgpuCommandEncoderRelease(encoder);
		wgpuQueueSubmit(queue, 1, &commands);
		wgpuCommandBufferRelease(commands);
		if (!wait) {
			return;
		}
		WGPUQueueWorkDoneCallbackInfo callback = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
		callback.mode = WGPUCallbackMode_WaitAnyOnly;
		callback.callback = [](WGPUQueueWorkDoneStatus, WGPUStringView, void*, void*) {};
		Wait(wgpuQueueOnSubmittedWorkDone(queue, callback));
	}

	void DeviceImpl::SplitFrameEncoder() {
		CommandListImpl& list = frames[frameIndex].commandListImpl;
		EndComputePass(list);
		if (!list.encoder) {
			return;
		}
		FlushCPUWrites();
		WGPUCommandBufferDescriptor desc = WGPU_COMMAND_BUFFER_DESCRIPTOR_INIT;
		WGPUCommandBuffer commands = wgpuCommandEncoderFinish(list.encoder, &desc);
		wgpuCommandEncoderRelease(list.encoder);
		wgpuQueueSubmit(queue, 1, &commands);
		wgpuCommandBufferRelease(commands);
		WGPUCommandEncoderDescriptor encoderDesc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
		list.encoder = wgpuDeviceCreateCommandEncoder(device, &encoderDesc);
	}

} // namespace Shalltear::RHI
