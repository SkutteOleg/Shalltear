#include "Graphics/RHIValidation.h"
#include "Graphics/SpirvReads.h"
#include "Graphics/Vulkan/VulkanInternal.h"

#include "Shalltear/Core/StringHash.h"

#include <algorithm>
#include <cstring>

namespace Shalltear::RHI {

	namespace {

		VkDescriptorType ToVkDescriptorType(DescriptorType type) {
			switch (type) {
			case DescriptorType::UniformBuffer:
				return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
			case DescriptorType::StorageBuffer:
				return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			case DescriptorType::SampledTexture:
				return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
			case DescriptorType::Sampler:
				return VK_DESCRIPTOR_TYPE_SAMPLER;
			default:
				return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
			}
		}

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

		VkShaderStageFlags ToVkStages(ShaderStage stages) {
			VkShaderStageFlags flags = 0;
			if (HasFlag(stages, ShaderStage::Vertex)) {
				flags |= VK_SHADER_STAGE_VERTEX_BIT;
			}
			if (HasFlag(stages, ShaderStage::Pixel)) {
				flags |= VK_SHADER_STAGE_FRAGMENT_BIT;
			}
			if (HasFlag(stages, ShaderStage::Compute)) {
				flags |= VK_SHADER_STAGE_COMPUTE_BIT;
			}
			return flags ? flags : VK_SHADER_STAGE_ALL_GRAPHICS;
		}

		struct StageCode {
			ShaderStage stage = ShaderStage::None;
			std::span<const u8> code;
		};

		bool CollectBindings(const DeviceImpl& impl, std::span<const DescriptorBindingDesc> declared, std::span<const StageCode> stages,
							 const char* call, const char* name, PipelineBindings& out) {
			Vector<SpirvRead> reads{GetMemoryResource(MemTag::Graphics)};
			for (const StageCode& stage : stages) {
				if (!FindSpirvReads(stage.code, reads)) {
					SLT_LOG_ERROR("Graphics", "{}: '{}' has a stage that isn't SPIR-V", call, name);
					return false;
				}
				for (const SpirvRead& read : reads) {
					const auto desc = std::find_if(declared.begin(), declared.end(), [&read](const DescriptorBindingDesc& candidate) {
						return candidate.set == read.set && candidate.binding == read.binding;
					});
					if (desc == declared.end()) {
						SLT_LOG_ERROR("Graphics", "{}: '{}' reads set {} binding {} (not in its bindings)", call, name, read.set, read.binding);
						return false;
					}
					out.Add({read.set, read.binding, desc->type, stage.stage, read.dimension, read.integer, read.multisampled});
				}
			}
			return out.Index(call, name) && CheckStageLimits(out, impl.stageLimits, call, name);
		}

		bool BuildPipelineLayout(DeviceImpl& impl, const PipelineBindings& bindings, u32 pushConstantSize, VkShaderStageFlags pushStages,
								 VkDescriptorSetLayout (&setLayouts)[MAX_DESCRIPTOR_SETS], VkPipelineLayout& layout) {
			const u32 setCount = bindings.CountSets();
			for (u32 set = 0; set < setCount; ++set) {
				if (set == TABLE_SET) {
					if (!impl.table.layout) {
						return false;
					}
					setLayouts[set] = impl.table.layout;
					continue;
				}
				setLayouts[set] = impl.GetOrCreateSetLayout(bindings.OfSet(set));
			}

			VkPushConstantRange pushRange{};
			pushRange.stageFlags = pushStages;
			pushRange.size = pushConstantSize;

			VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
			layoutInfo.setLayoutCount = setCount;
			layoutInfo.pSetLayouts = setLayouts;
			if (pushConstantSize > 0) {
				layoutInfo.pushConstantRangeCount = 1;
				layoutInfo.pPushConstantRanges = &pushRange;
			}
			SLT_VK_CHECK(impl, impl.fd.vkCreatePipelineLayout(impl.device, &layoutInfo, nullptr, &layout));
			return true;
		}

		void AdoptBindings(PipelineResource& pipeline, std::span<const DescriptorBindingDesc> declared, PipelineBindings&& bindings,
						   const VkDescriptorSetLayout (&setLayouts)[MAX_DESCRIPTOR_SETS], const char* name) {
			pipeline.setCount = bindings.CountSets();
			pipeline.declaredSets = CountDeclaredSets(declared);
			pipeline.bindsTable = pipeline.setCount > TABLE_SET;
			std::copy(std::begin(setLayouts), std::end(setLayouts), pipeline.setLayouts);
			pipeline.bindings = std::move(bindings);
			pipeline.debugName = name;
		}

		VkDescriptorPool CreateGrowablePool(DeviceImpl& impl, u32 sets) {
			VkDescriptorPoolSize sizes[] = {
				{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, sets * 2},
				{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, sets},
				{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, sets * 4},
				{VK_DESCRIPTOR_TYPE_SAMPLER, sets * 2},
			};
			VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
			info.maxSets = sets;
			info.poolSizeCount = static_cast<u32>(std::size(sizes));
			info.pPoolSizes = sizes;
			VkDescriptorPool pool = VK_NULL_HANDLE;
			SLT_VK_CHECK(impl, impl.fd.vkCreateDescriptorPool(impl.device, &info, nullptr, &pool));
			return pool;
		}

	} // anonymous namespace

	VkDescriptorSetLayout DeviceImpl::GetOrCreateSetLayout(std::span<const PipelineBinding> setBindings) {
		u64 hash = 1469598103934665603ull;
		auto mix = [&hash](u64 value) {
			hash ^= value;
			hash *= 1099511628211ull;
		};
		for (const PipelineBinding& binding : setBindings) {
			mix(binding.binding);
			mix(static_cast<u64>(binding.type) << 8);
			mix(static_cast<u64>(binding.stages) << 16);
		}

		auto it = setLayoutCache.find(hash);
		if (it != setLayoutCache.end()) {
			return it->second;
		}

		Vector<VkDescriptorSetLayoutBinding> vkBindings{GetMemoryResource(MemTag::Graphics)};
		for (const PipelineBinding& binding : setBindings) {
			VkDescriptorSetLayoutBinding vkBinding{};
			vkBinding.binding = binding.binding;
			vkBinding.descriptorType = ToVkDescriptorType(binding.type);
			vkBinding.descriptorCount = 1;
			vkBinding.stageFlags = ToVkStages(binding.stages);
			vkBindings.push_back(vkBinding);
		}

		VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
		info.bindingCount = static_cast<u32>(vkBindings.size());
		info.pBindings = vkBindings.data();
		VkDescriptorSetLayout layout = VK_NULL_HANDLE;
		SLT_VK_CHECK(*this, fd.vkCreateDescriptorSetLayout(device, &info, nullptr, &layout));

		setLayoutCache.emplace(hash, layout);
		return layout;
	}

	bool DeviceImpl::CreateTable() {
		VkPhysicalDeviceVulkan12Properties limits{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES};
		VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
		properties.pNext = &limits;
		fi.vkGetPhysicalDeviceProperties2(physicalDevice, &properties);

		constexpr u32 RESERVED_SAMPLERS = 16;
		constexpr u32 RESERVED_IMAGES = 64;
		const u32 samplers = std::min(limits.maxPerStageDescriptorUpdateAfterBindSamplers, limits.maxDescriptorSetUpdateAfterBindSamplers);
		const u32 images = std::min({limits.maxPerStageDescriptorUpdateAfterBindSampledImages, limits.maxDescriptorSetUpdateAfterBindSampledImages,
									 limits.maxPerStageUpdateAfterBindResources});
		const u32 imageBudget = images > RESERVED_IMAGES ? images - RESERVED_IMAGES : 0;
		table.capacity[TABLE_SAMPLERS_BINDING] = std::min(256u, samplers > RESERVED_SAMPLERS ? samplers - RESERVED_SAMPLERS : 0);
		table.capacity[TABLE_TEXTURES_CUBE_BINDING] = std::min(256u, imageBudget / 8);
		table.capacity[TABLE_TEXTURES_3D_BINDING] = std::min(256u, imageBudget / 8);
		table.capacity[TABLE_TEXTURES_2D_BINDING] =
			std::min(4096u, imageBudget - table.capacity[TABLE_TEXTURES_CUBE_BINDING] - table.capacity[TABLE_TEXTURES_3D_BINDING]);
		for (u32 binding = 0; binding < TABLE_BINDING_COUNT; ++binding) {
			if (table.capacity[binding] == 0) {
				SLT_LOG_WARN("Graphics", "Device limits too low for texture table ({} sampler(s), {} image(s))", samplers, images);
				return false;
			}
		}

		VkDescriptorSetLayoutBinding bindings[TABLE_BINDING_COUNT]{};
		VkDescriptorBindingFlags flags[TABLE_BINDING_COUNT]{};
		for (u32 binding = 0; binding < TABLE_BINDING_COUNT; ++binding) {
			bindings[binding].binding = binding;
			bindings[binding].descriptorType = binding == TABLE_SAMPLERS_BINDING ? VK_DESCRIPTOR_TYPE_SAMPLER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
			bindings[binding].descriptorCount = table.capacity[binding];
			bindings[binding].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
			flags[binding] = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
							 VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;
		}
		VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
		flagsInfo.bindingCount = TABLE_BINDING_COUNT;
		flagsInfo.pBindingFlags = flags;
		VkDescriptorSetLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
		layoutInfo.pNext = &flagsInfo;
		layoutInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
		layoutInfo.bindingCount = TABLE_BINDING_COUNT;
		layoutInfo.pBindings = bindings;
		SLT_VK_CHECK(*this, fd.vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &table.layout));

		const VkDescriptorPoolSize sizes[] = {
			{VK_DESCRIPTOR_TYPE_SAMPLER, table.capacity[TABLE_SAMPLERS_BINDING]},
			{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, table.capacity[TABLE_TEXTURES_2D_BINDING] + table.capacity[TABLE_TEXTURES_CUBE_BINDING] +
												   table.capacity[TABLE_TEXTURES_3D_BINDING]},
		};
		VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
		poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
		poolInfo.maxSets = 1;
		poolInfo.poolSizeCount = static_cast<u32>(std::size(sizes));
		poolInfo.pPoolSizes = sizes;
		SLT_VK_CHECK(*this, fd.vkCreateDescriptorPool(device, &poolInfo, nullptr, &table.pool));

		VkDescriptorSetAllocateInfo allocateInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
		allocateInfo.descriptorPool = table.pool;
		allocateInfo.descriptorSetCount = 1;
		allocateInfo.pSetLayouts = &table.layout;
		SLT_VK_CHECK(*this, fd.vkAllocateDescriptorSets(device, &allocateInfo, &table.set));
		return true;
	}

	void DeviceImpl::DestroyTable() {
		if (table.pool) {
			fd.vkDestroyDescriptorPool(device, table.pool, nullptr);
		}
		if (table.layout) {
			fd.vkDestroyDescriptorSetLayout(device, table.layout, nullptr);
		}
		table.pool = VK_NULL_HANDLE;
		table.layout = VK_NULL_HANDLE;
		table.set = VK_NULL_HANDLE;
	}

	u32 DeviceImpl::AcquireTableIndex(u32 binding) {
		Vector<u32>& freeIndices = table.freeIndices[binding];
		if (!freeIndices.empty()) {
			const u32 index = freeIndices.back();
			freeIndices.pop_back();
			return index;
		}
		if (!tableSupported || table.used[binding] >= table.capacity[binding]) {
			return TABLE_NONE;
		}
		return table.used[binding]++;
	}

	void DeviceImpl::WriteTableEntry(u32 binding, u32 index, VkImageView view, VkSampler sampler) {
		if (lost) {
			return;
		}
		VkDescriptorImageInfo image{};
		image.imageView = view;
		image.sampler = sampler;
		image.imageLayout = view ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
		VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
		write.dstSet = table.set;
		write.dstBinding = binding;
		write.dstArrayElement = index;
		write.descriptorCount = 1;
		write.descriptorType = binding == TABLE_SAMPLERS_BINDING ? VK_DESCRIPTOR_TYPE_SAMPLER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
		write.pImageInfo = &image;
		fd.vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
	}

	u32 Device::GetTableIndex(TextureHandle texture) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		TextureResource* resource = impl->textures.Resolve(texture);
		if (!resource || !impl->tableSupported) {
			return TABLE_NONE;
		}
		if (resource->tableIndex != TABLE_NONE) {
			return resource->tableIndex;
		}
		const u32 binding = TableBindingOf(resource->dimension);
		if (binding == TABLE_NONE || !HasFlag(resource->usage, TextureUsage::Sampled) || resource->samples > 1 || IsDepthFormat(resource->format)) {
			return TABLE_NONE;
		}
		const u32 index = impl->AcquireTableIndex(binding);
		if (index != TABLE_NONE) {
			impl->WriteTableEntry(binding, index, resource->view, VK_NULL_HANDLE);
			resource->tableIndex = index;
		}
		return index;
	}

	u32 Device::GetTableIndex(SamplerHandle sampler) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		SamplerResource* resource = impl->samplers.Resolve(sampler);
		if (!resource || !impl->tableSupported) {
			return TABLE_NONE;
		}
		if (resource->tableIndex == TABLE_NONE) {
			const u32 index = impl->AcquireTableIndex(TABLE_SAMPLERS_BINDING);
			if (index != TABLE_NONE) {
				impl->WriteTableEntry(TABLE_SAMPLERS_BINDING, index, VK_NULL_HANDLE, resource->sampler);
				resource->tableIndex = index;
			}
		}
		return resource->tableIndex;
	}

	VkDescriptorSet DeviceImpl::AllocateTransientDescriptorSet(VkDescriptorSetLayout layout) {
		FrameContext& frame = frames[frameIndex];
		DescriptorAllocatorGrowable& allocator = frame.descriptors;

		auto tryAllocate = [&](VkDescriptorPool pool) -> VkDescriptorSet {
			VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
			info.descriptorPool = pool;
			info.descriptorSetCount = 1;
			info.pSetLayouts = &layout;
			VkDescriptorSet set = VK_NULL_HANDLE;
			VkResult result = fd.vkAllocateDescriptorSets(device, &info, &set);
			return result == VK_SUCCESS ? set : VK_NULL_HANDLE;
		};

		while (!allocator.readyPools.empty()) {
			VkDescriptorSet set = tryAllocate(allocator.readyPools.back());
			if (set) {
				return set;
			}
			allocator.fullPools.push_back(allocator.readyPools.back());
			allocator.readyPools.pop_back();
		}

		VkDescriptorPool fresh = CreateGrowablePool(*this, allocator.setsPerPool);
		allocator.readyPools.push_back(fresh);
		VkDescriptorSet set = tryAllocate(fresh);
		SLT_CORE_ASSERT_MSG(set != VK_NULL_HANDLE, "descriptor allocation failed from a fresh pool");
		return set;
	}

	namespace {

		bool SameContent(const ResolvedWrite* a, const ResolvedWrite* b, u32 count) {
			for (u32 i = 0; i < count; ++i) {
				if (a[i].object != b[i].object || a[i].offset != b[i].offset || a[i].range != b[i].range || a[i].binding != b[i].binding || a[i].type != b[i].type) {
					return false;
				}
			}
			return true;
		}

	} // anonymous namespace

	VkDescriptorSet DeviceImpl::FindTransientSetWithContent(VkDescriptorSetLayout layout, u64 hash, const ResolvedWrite* writes, u32 writeCount) {
		DescriptorAllocatorGrowable& allocator = frames[frameIndex].descriptors;
		if (allocator.cacheSlots.empty()) {
			return VK_NULL_HANDLE;
		}
		const size_t mask = allocator.cacheSlots.size() - 1;
		size_t slot = static_cast<size_t>(hash) & mask;
		for (size_t probe = 0; probe < allocator.cacheSlots.size(); ++probe) {
			const u32 entryIndex = allocator.cacheSlots[slot];
			if (entryIndex == DescriptorAllocatorGrowable::CACHE_EMPTY) {
				return VK_NULL_HANDLE;
			}
			const DescriptorAllocatorGrowable::CachedSet& entry = allocator.cachedSets[entryIndex];
			if (entry.hash == hash && entry.layout == layout && entry.writeCount == writeCount &&
				SameContent(allocator.cachedWrites.data() + entry.firstWrite, writes, writeCount)) {
				return entry.set;
			}
			slot = (slot + 1) & mask;
		}
		return VK_NULL_HANDLE;
	}

	void DeviceImpl::RememberTransientSetContent(VkDescriptorSetLayout layout, u64 hash, const ResolvedWrite* writes, u32 writeCount, VkDescriptorSet set) {
		DescriptorAllocatorGrowable& allocator = frames[frameIndex].descriptors;
		if (allocator.cacheSlots.empty()) {
			allocator.cacheSlots.assign(DescriptorAllocatorGrowable::INITIAL_CACHE_SLOTS, DescriptorAllocatorGrowable::CACHE_EMPTY);
		} else if ((allocator.cachedSets.size() + 1) * 2 > allocator.cacheSlots.size()) {
			const size_t newSize = allocator.cacheSlots.size() * 2;
			allocator.cacheSlots.assign(newSize, DescriptorAllocatorGrowable::CACHE_EMPTY);
			const size_t newMask = newSize - 1;
			for (size_t i = 0; i < allocator.cachedSets.size(); ++i) {
				size_t rehashSlot = static_cast<size_t>(allocator.cachedSets[i].hash) & newMask;
				while (allocator.cacheSlots[rehashSlot] != DescriptorAllocatorGrowable::CACHE_EMPTY) {
					rehashSlot = (rehashSlot + 1) & newMask;
				}
				allocator.cacheSlots[rehashSlot] = static_cast<u32>(i);
			}
		}

		const size_t mask = allocator.cacheSlots.size() - 1;
		size_t slot = static_cast<size_t>(hash) & mask;
		while (allocator.cacheSlots[slot] != DescriptorAllocatorGrowable::CACHE_EMPTY) {
			slot = (slot + 1) & mask;
		}
		DescriptorAllocatorGrowable::CachedSet entry;
		entry.hash = hash;
		entry.layout = layout;
		entry.set = set;
		entry.firstWrite = static_cast<u32>(allocator.cachedWrites.size());
		entry.writeCount = writeCount;
		for (u32 i = 0; i < writeCount; ++i) {
			allocator.cachedWrites.push_back(writes[i]);
		}
		allocator.cacheSlots[slot] = static_cast<u32>(allocator.cachedSets.size());
		allocator.cachedSets.push_back(entry);
	}

	void DeviceImpl::ResetFrameDescriptors(FrameContext& frame) {
		frame.descriptors.ClearContentCache();

		for (VkDescriptorPool pool : frame.descriptors.fullPools) {
			fd.vkResetDescriptorPool(device, pool, 0);
			frame.descriptors.readyPools.push_back(pool);
		}
		frame.descriptors.fullPools.clear();
		for (VkDescriptorPool pool : frame.descriptors.readyPools) {
			fd.vkResetDescriptorPool(device, pool, 0);
		}
	}

	void DeviceImpl::DestroyFrameDescriptors(FrameContext& frame) {
		frame.descriptors.ClearContentCache();
		for (VkDescriptorPool pool : frame.descriptors.readyPools) {
			fd.vkDestroyDescriptorPool(device, pool, nullptr);
		}
		for (VkDescriptorPool pool : frame.descriptors.fullPools) {
			fd.vkDestroyDescriptorPool(device, pool, nullptr);
		}
		frame.descriptors.readyPools.clear();
		frame.descriptors.fullPools.clear();
	}

	TransientSetWriter Device::CreateTransientSet(PipelineHandle pipeline, u32 setIndex) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		SLT_CORE_ASSERT_MSG(impl->inFrame, "CreateTransientSet outside a frame");
		SLT_CORE_ASSERT(setIndex < MAX_DESCRIPTOR_SETS && setIndex != TABLE_SET);

		TransientSetWriter writer;
		PipelineResource* resource = impl->pipelines.Resolve(pipeline);
		if (!resource) {
			SLT_LOG_WARN("Graphics", "CreateTransientSet: invalid pipeline handle");
			return writer;
		}
		if (impl->lost || !resource->pipeline) {
			return writer;
		}
		writer._device = impl;
		writer._pipelineIndex = pipeline.index;
		writer._setIndex = setIndex;
		static_assert(sizeof(writer._slots) == SLOT_TABLE_SIZE);
		std::memcpy(writer._slots, resource->bindings.SlotsOf(setIndex), SLOT_TABLE_SIZE);
		return writer;
	}

	VkImageView DeviceImpl::GetUnwrittenView(const PipelineBinding& binding) {
		const u32 key = static_cast<u32>(binding.dimension) << 2 | (binding.integer ? 2u : 0u) | (binding.multisampled ? 1u : 0u);
		for (const UnwrittenTexture& made : unwrittenTextures) {
			if (made.key == key) {
				return made.resource.view;
			}
		}
		const bool cube = binding.dimension == TextureDimension::Cube || binding.dimension == TextureDimension::CubeArray;
		UnwrittenTexture made;
		made.key = key;
		TextureResource& texture = made.resource;
		texture.size = {1, 1};
		texture.format = binding.integer ? Format::R32Uint : Format::RGBA8Unorm;
		texture.usage = TextureUsage::Sampled | TextureUsage::TransferDst;
		texture.samples = binding.multisampled ? 4 : 1;
		texture.arrayLayers = cube ? 6 : 1;
		texture.dimension = binding.dimension;
		if (CreateTextureObjects(texture, "UnwrittenBinding")) {
			ImmediateSubmit([&](VkCommandBuffer cmd) {
				CmdTransitionImage(*this, cmd, texture.image, ResourceState::Undefined, ResourceState::TransferDst, false);
				const VkClearColorValue zero{};
				const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, texture.arrayLayers};
				fd.vkCmdClearColorImage(cmd, texture.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
				CmdTransitionImage(*this, cmd, texture.image, ResourceState::TransferDst, ResourceState::ShaderResource, false);
			});
		}
		unwrittenTextures.push_back(std::move(made));
		return unwrittenTextures.back().resource.view;
	}

	bool DeviceImpl::ResolveUnwritten(const PipelineBinding& binding, ResolvedWrite& out) {
		constexpr u64 UNWRITTEN_BUFFER_SIZE = 64ull << 10;
		switch (binding.type) {
		case DescriptorType::UniformBuffer:
			if (!unwrittenBuffer.buffer) {
				unwrittenBuffer.size = UNWRITTEN_BUFFER_SIZE;
				unwrittenBuffer.usage = BufferUsage::Uniform;
				unwrittenBuffer.access = MemoryAccess::CPUToGPU;
				if (!CreateBufferObject(unwrittenBuffer, "UnwrittenBinding")) {
					return false;
				}
				std::memset(unwrittenBuffer.mapped, 0, UNWRITTEN_BUFFER_SIZE);
				vmaFlushAllocation(allocator, unwrittenBuffer.allocation, 0, VK_WHOLE_SIZE);
			}
			out.object = reinterpret_cast<u64>(unwrittenBuffer.buffer);
			out.range = std::min(UNWRITTEN_BUFFER_SIZE, maxUniformRange);
			return true;
		case DescriptorType::SampledTexture:
			out.object = reinterpret_cast<u64>(GetUnwrittenView(binding));
			out.imageLayout = ToStateMasks(ResourceState::ShaderResource, false).layout;
			return out.object != 0;
		case DescriptorType::Sampler:
			if (!unwrittenSampler.sampler && !CreateSamplerObject(unwrittenSampler)) {
				return false;
			}
			out.object = reinterpret_cast<u64>(unwrittenSampler.sampler);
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

		VkDescriptorSetLayout layout = pipeline.setLayouts[_setIndex];

		auto resolve = [&](const StagedWrite& staged, ResolvedWrite& out) {
			switch (staged.type) {
			case DescriptorType::UniformBuffer:
			case DescriptorType::StorageBuffer: {
				BufferResource* buffer = impl.buffers.Resolve(BufferHandle{staged.resourceIndex, staged.resourceGeneration});
				if (!buffer) {
					SLT_LOG_WARN("Graphics", "TransientSetWriter: stale buffer at binding {}", out.binding);
					return false;
				}
				if (staged.type == DescriptorType::StorageBuffer &&
					!HasFlag(buffer->usage, BufferUsage::Storage) && !HasFlag(buffer->usage, BufferUsage::Vertex)) {
					SLT_LOG_ERROR("Graphics", "TransientSetWriter: the buffer at binding {} wasn't created with Storage usage", out.binding);
					return false;
				}
				if (staged.offset % BINDING_OFFSET_ALIGNMENT != 0) {
					SLT_LOG_ERROR("Graphics", "TransientSetWriter: buffer offset {} at binding {} isn't a multiple of {} (allocate with default alignment)",
								  staged.offset, out.binding, BINDING_OFFSET_ALIGNMENT);
					return false;
				}
				out.object = reinterpret_cast<u64>(buffer->buffer);
				out.offset = staged.offset;
				out.range = staged.range;
				return true;
			}
			case DescriptorType::SampledTexture: {
				TextureResource* texture = impl.textures.Resolve(TextureHandle{staged.resourceIndex, staged.resourceGeneration});
				if (!texture) {
					SLT_LOG_WARN("Graphics", "TransientSetWriter: stale texture at binding {}", out.binding);
					return false;
				}
				if (texture->state != ResourceState::ShaderResource) {
					SLT_LOG_ERROR("Graphics", "TransientSetWriter: texture at binding {} is in state {}, not ShaderResource (missing TransitionTexture)",
								  out.binding, ResourceStateName(texture->state));
				}
				out.object = reinterpret_cast<u64>(texture->view);
				out.imageLayout = ToStateMasks(ResourceState::ShaderResource, IsDepthFormat(texture->format)).layout;
				return true;
			}
			case DescriptorType::Sampler: {
				SamplerResource* sampler = impl.samplers.Resolve(SamplerHandle{staged.resourceIndex, staged.resourceGeneration});
				if (!sampler) {
					SLT_LOG_WARN("Graphics", "TransientSetWriter: stale sampler at binding {}", out.binding);
					return false;
				}
				out.object = reinterpret_cast<u64>(sampler->sampler);
				return true;
			}
			case DescriptorType::Count:
				break;
			}
			return false;
		};

		ResolvedWrite resolved[MAX_WRITES];
		const u32 count = static_cast<u32>(bindings.size());
		u64 hash = 1469598103934665603ull;
		auto mix = [&hash](u64 value) {
			hash ^= value;
			hash *= 1099511628211ull;
		};
		mix(reinterpret_cast<u64>(layout));
		for (u32 slot = 0; slot < count; ++slot) {
			const PipelineBinding& binding = bindings[slot];
			ResolvedWrite& out = resolved[slot];
			out = ResolvedWrite{};
			out.binding = binding.binding;
			out.type = binding.type;

			const u32 bit = 1u << slot;
			const bool written = (_written & bit) != 0;
			const bool usable = written && _writes[slot].type == binding.type;
			if (!usable && (pipeline.unwrittenReported[_setIndex] & bit) == 0) {
				pipeline.unwrittenReported[_setIndex] |= bit;
				SLT_LOG_ERROR("Graphics", "TransientSetWriter: binding {} of set {} {} ('{}')", binding.binding, _setIndex,
							  written ? "is written as another type" : "isn't written", pipeline.debugName);
			}
			if ((!usable || !resolve(_writes[slot], out)) && !impl.ResolveUnwritten(binding, out)) {
				return {};
			}
			mix(out.object);
			mix(out.offset ^ (out.range << 1));
			mix(static_cast<u64>(out.binding) | (static_cast<u64>(out.type) << 32));
		}
		mix(count);

		VkDescriptorSet set = impl.FindTransientSetWithContent(layout, hash, resolved, count);
		if (!set) {
			set = impl.AllocateTransientDescriptorSet(layout);

			VkWriteDescriptorSet writes[MAX_WRITES];
			VkDescriptorBufferInfo bufferInfos[MAX_WRITES];
			VkDescriptorImageInfo imageInfos[MAX_WRITES];
			for (u32 i = 0; i < count; ++i) {
				const ResolvedWrite& item = resolved[i];
				VkWriteDescriptorSet& write = writes[i];
				write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
				write.dstSet = set;
				write.dstBinding = item.binding;
				write.descriptorCount = 1;
				write.descriptorType = ToVkDescriptorType(item.type);
				switch (item.type) {
				case DescriptorType::SampledTexture:
					imageInfos[i] = {VK_NULL_HANDLE, reinterpret_cast<VkImageView>(item.object), item.imageLayout};
					write.pImageInfo = &imageInfos[i];
					break;
				case DescriptorType::Sampler:
					imageInfos[i] = {reinterpret_cast<VkSampler>(item.object), VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
					write.pImageInfo = &imageInfos[i];
					break;
				default:
					bufferInfos[i] = {reinterpret_cast<VkBuffer>(item.object), item.offset, item.range};
					write.pBufferInfo = &bufferInfos[i];
					break;
				}
			}
			impl.fd.vkUpdateDescriptorSets(impl.device, count, writes, 0, nullptr);
			if (set) {
				impl.RememberTransientSetContent(layout, hash, resolved, count, set);
			}
		}

		TransientSet result;
		result.opaque = reinterpret_cast<u64>(set);
		return result;
	}

	PipelineHandle Device::CreateGraphicsPipeline(const GraphicsPipelineDesc& desc) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		if (!CheckGraphicsPipelineDesc(desc)) {
			return {};
		}
		const bool depthOnly = desc.pixelCode.empty();
		if (impl->lost) {
			return {};
		}
		const char* name = DebugNameOf(desc.debugName);
		const StageCode codes[] = {{ShaderStage::Vertex, desc.vertexCode}, {ShaderStage::Pixel, desc.pixelCode}};
		PipelineBindings bindings;
		if (!CollectBindings(*impl, desc.bindings, {codes, depthOnly ? 1u : 2u}, "CreateGraphicsPipeline", name, bindings)) {
			return {};
		}

		auto createModule = [&](std::span<const u8> spirv) -> VkShaderModule {
			VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
			info.codeSize = spirv.size();
			info.pCode = reinterpret_cast<const u32*>(spirv.data());
			VkShaderModule module = VK_NULL_HANDLE;
			if (impl->fd.vkCreateShaderModule(impl->device, &info, nullptr, &module) != VK_SUCCESS) {
				return VK_NULL_HANDLE;
			}
			return module;
		};
		VkShaderModule vertexModule = createModule(desc.vertexCode);
		VkShaderModule pixelModule = depthOnly ? VK_NULL_HANDLE : createModule(desc.pixelCode);
		if (!vertexModule || (!depthOnly && !pixelModule)) {
			if (vertexModule) {
				impl->fd.vkDestroyShaderModule(impl->device, vertexModule, nullptr);
			}
			if (pixelModule) {
				impl->fd.vkDestroyShaderModule(impl->device, pixelModule, nullptr);
			}
			SLT_LOG_ERROR("Graphics", "CreateGraphicsPipeline: shader module creation failed ('{}')", name);
			return {};
		}

		VkDescriptorSetLayout setLayouts[MAX_DESCRIPTOR_SETS]{};
		VkPipelineLayout layout = VK_NULL_HANDLE;
		if (!BuildPipelineLayout(*impl, bindings, desc.pushConstantSize, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, setLayouts,
								 layout)) {
			impl->fd.vkDestroyShaderModule(impl->device, vertexModule, nullptr);
			impl->fd.vkDestroyShaderModule(impl->device, pixelModule, nullptr);
			SLT_LOG_ERROR("Graphics", "CreateGraphicsPipeline: '{}' reads the texture table (the device has none)", name);
			return {};
		}

		VkPipelineShaderStageCreateInfo stages[2]{};
		stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
		stages[0].module = vertexModule;
		stages[0].pName = "VSMain";
		stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		stages[1].module = pixelModule;
		stages[1].pName = "PSMain";
		const u32 stageCount = depthOnly ? 1u : 2u;
		VkSpecializationMapEntry pixelEntries[MAX_SPECIALIZATION_CONSTANTS]{};
		u32 pixelValues[MAX_SPECIALIZATION_CONSTANTS]{};
		VkSpecializationInfo pixelSpecialization{};
		if (!desc.pixelConstants.empty()) {
			const u32 count = static_cast<u32>(desc.pixelConstants.size());
			for (u32 i = 0; i < count; ++i) {
				pixelEntries[i].constantID = desc.pixelConstants[i].id;
				pixelEntries[i].offset = i * static_cast<u32>(sizeof(u32));
				pixelEntries[i].size = sizeof(u32);
				pixelValues[i] = desc.pixelConstants[i].value;
			}
			pixelSpecialization.mapEntryCount = count;
			pixelSpecialization.pMapEntries = pixelEntries;
			pixelSpecialization.dataSize = count * sizeof(u32);
			pixelSpecialization.pData = pixelValues;
			stages[1].pSpecializationInfo = &pixelSpecialization;
		}

		VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};

		VkPipelineInputAssemblyStateCreateInfo inputAssembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
		inputAssembly.topology = desc.topology == PrimitiveTopology::LineList	 ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST
								 : desc.topology == PrimitiveTopology::PointList ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST
																				 : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

		VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
		viewport.viewportCount = 1;
		viewport.scissorCount = 1;

		VkPipelineRasterizationStateCreateInfo rasterization{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
		rasterization.polygonMode = VK_POLYGON_MODE_FILL;
		if (desc.fill == FillMode::Wireframe) {
			if (impl->fillModeNonSolid) {
				rasterization.polygonMode = VK_POLYGON_MODE_LINE;
			} else if (!impl->warnedNoFillModeNonSolid) {
				impl->warnedNoFillModeNonSolid = true;
				SLT_LOG_WARN("Graphics", "the selected adapter has no fillModeNonSolid (wireframe pipelines draw solid)");
			}
		}
		rasterization.lineWidth = 1.0f;
		if (desc.dynamicDepthBias) {
			rasterization.depthBiasEnable = VK_TRUE;
		} else if (desc.depthBiasConstant != 0.0f || desc.depthBiasSlope != 0.0f) {
			rasterization.depthBiasEnable = VK_TRUE;
			rasterization.depthBiasConstantFactor = desc.depthBiasConstant;
			rasterization.depthBiasSlopeFactor = desc.depthBiasSlope;
		}
		switch (desc.cull) {
		case CullMode::Back:
		case CullMode::Count:
			rasterization.cullMode = VK_CULL_MODE_BACK_BIT;
			break;
		case CullMode::Front:
			rasterization.cullMode = VK_CULL_MODE_FRONT_BIT;
			break;
		case CullMode::Off:
			rasterization.cullMode = VK_CULL_MODE_NONE;
			break;
		}

		VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
		multisample.rasterizationSamples = ToVkSampleCount(desc.samples);

		VkPipelineDepthStencilStateCreateInfo depthStencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
		switch (desc.depth) {
		case DepthMode::TestWrite:
			depthStencil.depthTestEnable = VK_TRUE;
			depthStencil.depthWriteEnable = VK_TRUE;
			break;
		case DepthMode::TestOnly:
			depthStencil.depthTestEnable = VK_TRUE;
			break;
		case DepthMode::Off:
			break;
		}
		switch (desc.depthCompare) {
		case DepthCompare::Nearer:
			depthStencil.depthCompareOp = VK_COMPARE_OP_GREATER;
			break;
		case DepthCompare::Farther:
			depthStencil.depthCompareOp = VK_COMPARE_OP_LESS;
			break;
		case DepthCompare::FartherOrEqual:
			depthStencil.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
			break;
		case DepthCompare::Equal:
			depthStencil.depthCompareOp = VK_COMPARE_OP_EQUAL;
			break;
		case DepthCompare::NotEqual:
			depthStencil.depthCompareOp = VK_COMPARE_OP_NOT_EQUAL;
			break;
		case DepthCompare::Always:
			depthStencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;
			break;
		case DepthCompare::NearerOrEqual:
		case DepthCompare::Count:
			depthStencil.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
			break;
		}

		VkPipelineColorBlendAttachmentState blendAttachments[MAX_COLOR_ATTACHMENTS]{};
		for (u32 i = 0; i < desc.colorFormatCount; ++i) {
			VkPipelineColorBlendAttachmentState& attachment = blendAttachments[i];
			attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
			switch (desc.blend) {
			case BlendMode::Opaque:
			case BlendMode::Count:
				break;
			case BlendMode::Alpha:
				attachment.blendEnable = VK_TRUE;
				attachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
				attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
				attachment.colorBlendOp = VK_BLEND_OP_ADD;
				attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
				attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
				attachment.alphaBlendOp = VK_BLEND_OP_ADD;
				break;
			case BlendMode::Additive:
				attachment.blendEnable = VK_TRUE;
				attachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
				attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
				attachment.colorBlendOp = VK_BLEND_OP_ADD;
				attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
				attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
				attachment.alphaBlendOp = VK_BLEND_OP_ADD;
				break;
			case BlendMode::Premultiplied:
				attachment.blendEnable = VK_TRUE;
				attachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
				attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
				attachment.colorBlendOp = VK_BLEND_OP_ADD;
				attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
				attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
				attachment.alphaBlendOp = VK_BLEND_OP_ADD;
				break;
			case BlendMode::Multiply:
				attachment.blendEnable = VK_TRUE;
				attachment.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
				attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
				attachment.colorBlendOp = VK_BLEND_OP_ADD;
				attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_DST_ALPHA;
				attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
				attachment.alphaBlendOp = VK_BLEND_OP_ADD;
				break;
			}
		}
		VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
		blend.attachmentCount = desc.colorFormatCount;
		blend.pAttachments = blendAttachments;

		VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_FRONT_FACE,
										  VK_DYNAMIC_STATE_DEPTH_BIAS};
		VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
		dynamic.dynamicStateCount = static_cast<u32>(std::size(dynamicStates)) - (desc.dynamicDepthBias ? 0u : 1u);
		dynamic.pDynamicStates = dynamicStates;

		VkFormat colorFormats[MAX_COLOR_ATTACHMENTS]{};
		for (u32 i = 0; i < desc.colorFormatCount; ++i) {
			colorFormats[i] = ToVkFormat(desc.colorFormats[i]);
		}
		VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
		rendering.colorAttachmentCount = desc.colorFormatCount;
		rendering.pColorAttachmentFormats = colorFormats;
		rendering.depthAttachmentFormat = ToVkFormat(desc.depthFormat);

		VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
		pipelineInfo.pNext = &rendering;
		pipelineInfo.stageCount = stageCount;
		pipelineInfo.pStages = stages;
		pipelineInfo.pVertexInputState = &vertexInput;
		pipelineInfo.pInputAssemblyState = &inputAssembly;
		pipelineInfo.pViewportState = &viewport;
		pipelineInfo.pRasterizationState = &rasterization;
		pipelineInfo.pMultisampleState = &multisample;
		pipelineInfo.pDepthStencilState = &depthStencil;
		pipelineInfo.pColorBlendState = &blend;
		pipelineInfo.pDynamicState = &dynamic;
		pipelineInfo.layout = layout;

		VkPipeline pipeline = VK_NULL_HANDLE;
		VkResult result = impl->fd.vkCreateGraphicsPipelines(impl->device, impl->pipelineCache, 1, &pipelineInfo, nullptr, &pipeline);

		impl->fd.vkDestroyShaderModule(impl->device, vertexModule, nullptr);
		impl->fd.vkDestroyShaderModule(impl->device, pixelModule, nullptr);

		if (result != VK_SUCCESS) {
			impl->fd.vkDestroyPipelineLayout(impl->device, layout, nullptr);
			SLT_LOG_ERROR("Graphics", "CreateGraphicsPipeline failed ({}): {}", name, VkResultName(result));
			return {};
		}

		auto [index, generation] = impl->pipelines.Acquire();
		PipelineResource& resource = impl->pipelines.slots[index].resource;
		resource.pipeline = pipeline;
		resource.layout = layout;
		AdoptBindings(resource, desc.bindings, std::move(bindings), setLayouts, name);
		resource.pushConstantSize = desc.pushConstantSize;
		for (u32 i = 0; i < desc.colorFormatCount; ++i) {
			resource.colorFormats[i] = desc.colorFormats[i];
		}
		resource.colorFormatCount = desc.colorFormatCount;
		resource.depthFormat = desc.depthFormat;
		resource.samples = std::max(1u, desc.samples);
		resource.dynamicDepthBias = desc.dynamicDepthBias;

		impl->SetDebugName(reinterpret_cast<u64>(pipeline), VK_OBJECT_TYPE_PIPELINE, desc.debugName);
		return PipelineHandle{index, generation};
	}

	PipelineHandle Device::CreateComputePipeline(const ComputePipelineDesc& desc) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		const char* name = DebugNameOf(desc.debugName);
		if (!CheckComputePipelineDesc(desc)) {
			return {};
		}
		if (impl->lost) {
			return {};
		}
		const StageCode code{ShaderStage::Compute, desc.code};
		PipelineBindings bindings;
		if (!CollectBindings(*impl, desc.bindings, {&code, 1}, "CreateComputePipeline", name, bindings)) {
			return {};
		}

		VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
		moduleInfo.codeSize = desc.code.size();
		moduleInfo.pCode = reinterpret_cast<const u32*>(desc.code.data());
		VkShaderModule module = VK_NULL_HANDLE;
		if (impl->fd.vkCreateShaderModule(impl->device, &moduleInfo, nullptr, &module) != VK_SUCCESS) {
			SLT_LOG_ERROR("Graphics", "CreateComputePipeline: shader module creation failed ('{}')", name);
			return {};
		}

		VkDescriptorSetLayout setLayouts[MAX_DESCRIPTOR_SETS]{};
		VkPipelineLayout layout = VK_NULL_HANDLE;
		if (!BuildPipelineLayout(*impl, bindings, desc.pushConstantSize, VK_SHADER_STAGE_COMPUTE_BIT, setLayouts, layout)) {
			impl->fd.vkDestroyShaderModule(impl->device, module, nullptr);
			SLT_LOG_ERROR("Graphics", "CreateComputePipeline: '{}' reads the texture table (the device has none)", name);
			return {};
		}

		VkComputePipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
		pipelineInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		pipelineInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
		pipelineInfo.stage.module = module;
		pipelineInfo.stage.pName = "CSMain";
		pipelineInfo.layout = layout;
		VkPipeline pipeline = VK_NULL_HANDLE;
		VkResult result = impl->fd.vkCreateComputePipelines(impl->device, impl->pipelineCache, 1, &pipelineInfo, nullptr, &pipeline);
		impl->fd.vkDestroyShaderModule(impl->device, module, nullptr);
		if (result != VK_SUCCESS) {
			impl->fd.vkDestroyPipelineLayout(impl->device, layout, nullptr);
			SLT_LOG_ERROR("Graphics", "CreateComputePipeline failed ({}): {}", name, VkResultName(result));
			return {};
		}

		auto [index, generation] = impl->pipelines.Acquire();
		PipelineResource& resource = impl->pipelines.slots[index].resource;
		resource.pipeline = pipeline;
		resource.layout = layout;
		resource.bindPoint = VK_PIPELINE_BIND_POINT_COMPUTE;
		resource.pushStages = VK_SHADER_STAGE_COMPUTE_BIT;
		AdoptBindings(resource, desc.bindings, std::move(bindings), setLayouts, name);
		resource.pushConstantSize = desc.pushConstantSize;

		impl->SetDebugName(reinterpret_cast<u64>(pipeline), VK_OBJECT_TYPE_PIPELINE, desc.debugName);
		return PipelineHandle{index, generation};
	}

} // namespace Shalltear::RHI
