#include "Graphics/RHIValidation.h"
#include "Graphics/WebGPU/WebGPUInternal.h"

#include "Shalltear/Core/Memory.h"

#include <algorithm>
#include <cstring>

namespace Shalltear::RHI {

	namespace {

		constexpr std::string_view BlitShader = R"(@group(0) @binding(0) var source : texture_2d<f32>;
@group(0) @binding(1) var linearClamp : sampler;
struct Varyings {
	@builtin(position) position : vec4f,
	@location(0) uv : vec2f,
}
@vertex fn VSMain(@builtin(vertex_index) index : u32) -> Varyings {
	let uv = vec2f(f32((index << 1u) & 2u), f32(index & 2u));
	var out : Varyings;
	out.position = vec4f(uv * vec2f(2.0, -2.0) + vec2f(-1.0, 1.0), 0.0, 1.0);
	out.uv = uv;
	return out;
}
@fragment fn PSMip(input : Varyings) -> @location(0) vec4f {
	return textureSampleLevel(source, linearClamp, input.uv, 0.0);
}
@fragment fn PSTable(input : Varyings) -> @location(0) vec4f {
	return textureSample(source, linearClamp, input.uv);
}
@fragment fn PSTableGreenFromAlpha(input : Varyings) -> @location(0) vec4f {
	let texel = textureSample(source, linearClamp, input.uv);
	return vec4f(texel.r, texel.a, 0.0, 1.0);
}
)";

		const char* BlitEntry(BlitKind kind) {
			switch (kind) {
			case BlitKind::Table:
				return "PSTable";
			case BlitKind::TableGreenFromAlpha:
				return "PSTableGreenFromAlpha";
			case BlitKind::DepthClear:
			case BlitKind::Mip:
				break;
			}
			return "PSMip";
		}

		WGPUTextureViewDimension ToViewDimension(TextureDimension dimension) {
			switch (dimension) {
			case TextureDimension::Texture2DArray:
				return WGPUTextureViewDimension_2DArray;
			case TextureDimension::Texture3D:
				return WGPUTextureViewDimension_3D;
			case TextureDimension::Cube:
				return WGPUTextureViewDimension_Cube;
			case TextureDimension::CubeArray:
				return WGPUTextureViewDimension_CubeArray;
			case TextureDimension::Texture2D:
			case TextureDimension::Count:
				break;
			}
			return WGPUTextureViewDimension_2D;
		}

		WGPUAddressMode ToAddressMode(AddressMode mode) {
			switch (mode) {
			case AddressMode::ClampToEdge:
				return WGPUAddressMode_ClampToEdge;
			case AddressMode::MirroredRepeat:
				return WGPUAddressMode_MirrorRepeat;
			case AddressMode::Repeat:
				break;
			}
			return WGPUAddressMode_Repeat;
		}

		struct TexelCopy {
			u32 blocksX = 0;
			u32 blocksY = 0;
			u32 rowBytes = 0;
			u32 width = 0;
			u32 height = 0;
		};

		TexelCopy CopyShape(Format format, i32 width, i32 height) {
			const u32 block = FormatBlockSize(format);
			TexelCopy copy;
			copy.blocksX = (static_cast<u32>(width) + block - 1) / block;
			copy.blocksY = (static_cast<u32>(height) + block - 1) / block;
			copy.rowBytes = copy.blocksX * FormatBlockBytes(format);
			copy.width = copy.blocksX * block;
			copy.height = copy.blocksY * block;
			return copy;
		}

		TextureFacts FactsOf(const TextureResource& resource) {
			return {resource.size, resource.format, resource.mipLevels, resource.arrayLayers, resource.depth};
		}

		bool MapForRead(DeviceImpl& impl, WGPUBuffer buffer, u64 size) {
			struct Mapping {
				bool mapped = false;
			} mapping;
			WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
			callback.mode = WGPUCallbackMode_WaitAnyOnly;
			callback.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void* userdata1, void*) {
				static_cast<Mapping*>(userdata1)->mapped = status == WGPUMapAsyncStatus_Success;
			};
			callback.userdata1 = &mapping;
			impl.Wait(wgpuBufferMapAsync(buffer, WGPUMapMode_Read, 0, static_cast<size_t>(size), callback));
			return mapping.mapped;
		}

		WGPUBuffer MakeStaging(DeviceImpl& impl, u64 size) {
			WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
			desc.label = ToStringView("ReadbackStaging");
			desc.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst;
			desc.size = AlignUp(size, 4);
			return wgpuDeviceCreateBuffer(impl.device, &desc);
		}

	} // anonymous namespace

	WGPUTextureFormat ToWebGPUFormat(Format format) {
		switch (format) {
		case Format::R8Unorm:
			return WGPUTextureFormat_R8Unorm;
		case Format::RGBA8Unorm:
			return WGPUTextureFormat_RGBA8Unorm;
		case Format::RGBA8SRGB:
			return WGPUTextureFormat_RGBA8UnormSrgb;
		case Format::BGRA8Unorm:
			return WGPUTextureFormat_BGRA8Unorm;
		case Format::BGRA8SRGB:
			return WGPUTextureFormat_BGRA8UnormSrgb;
		case Format::RGBA16Float:
			return WGPUTextureFormat_RGBA16Float;
		case Format::RG16Float:
			return WGPUTextureFormat_RG16Float;
		case Format::R32Uint:
			return WGPUTextureFormat_R32Uint;
		case Format::D32Float:
			return WGPUTextureFormat_Depth32Float;
		case Format::BC5Unorm:
			return WGPUTextureFormat_BC5RGUnorm;
		case Format::BC7Unorm:
			return WGPUTextureFormat_BC7RGBAUnorm;
		case Format::BC7SRGB:
			return WGPUTextureFormat_BC7RGBAUnormSrgb;
		case Format::BC6HUFloat:
			return WGPUTextureFormat_BC6HRGBUfloat;
		case Format::RGBA32Float:
			return WGPUTextureFormat_RGBA32Float;
		case Format::ASTC4x4Unorm:
			return WGPUTextureFormat_ASTC4x4Unorm;
		case Format::ASTC4x4SRGB:
			return WGPUTextureFormat_ASTC4x4UnormSrgb;
		case Format::E5B9G9R9UFloat:
			return WGPUTextureFormat_RGB9E5Ufloat;
		default:
			return WGPUTextureFormat_Undefined;
		}
	}

	bool IsDepthFormat(Format format) {
		return format == Format::D32Float;
	}

	bool IsColorRenderable(Format format) {
		switch (format) {
		case Format::R8Unorm:
		case Format::RGBA8Unorm:
		case Format::RGBA8SRGB:
		case Format::BGRA8Unorm:
		case Format::BGRA8SRGB:
		case Format::RGBA16Float:
		case Format::RG16Float:
		case Format::R32Uint:
		case Format::RGBA32Float:
			return true;
		default:
			return false;
		}
	}

	u32 FormatBlockBytes(Format format) {
		if (IsBlockCompressed(format)) {
			return 16;
		}
		switch (format) {
		case Format::R8Unorm:
			return 1;
		case Format::RGBA16Float:
			return 8;
		case Format::RGBA32Float:
			return 16;
		default:
			return 4;
		}
	}

	u32 FormatBlockSize(Format format) {
		return IsBlockCompressed(format) ? 4 : 1;
	}

	BufferHandle Device::CreateBufferResource(const BufferDesc& desc) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		if (!CheckBufferDesc(desc)) {
			return {};
		}

		BufferResource created;
		created.size = desc.size;
		created.usage = desc.usage;
		created.access = desc.access;
		created.inHeap = desc.access != MemoryAccess::Readback &&
						 HasAnyFlag(desc.usage, BufferUsage::Storage | BufferUsage::DeviceAddress | BufferUsage::Vertex);
		if (desc.access != MemoryAccess::GPUOnly) {
			created.cpuSize = AlignUp(desc.size, 4);
			created.cpu = static_cast<u8*>(Allocate(static_cast<size_t>(created.cpuSize), MemTag::Graphics, 16));
			std::memset(created.cpu, 0, static_cast<size_t>(created.cpuSize));
		}
		if (!impl->lost && !impl->CreateBufferObject(created, desc.debugName) && !impl->lost) {
			Free(created.cpu);
			return {};
		}

		auto [index, generation] = impl->buffers.Acquire();
		impl->buffers.slots[index].resource = created;
		return BufferHandle{index, generation};
	}

	bool DeviceImpl::CreateBufferObject(BufferResource& resource, const char* debugName) {
		if (resource.inHeap) {
			if (resource.range.size == 0 && !AllocateHeapRange(resource.size, resource.range)) {
				SLT_LOG_ERROR("Graphics", "CreateBufferResource failed ({}): no room in the GPU heap", DebugNameOf(debugName));
				return false;
			}
			return true;
		}
		if (resource.access == MemoryAccess::Readback) {
			return true;
		}
		WGPUBufferUsage usage = WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst;
		if (HasFlag(resource.usage, BufferUsage::Index)) {
			usage |= WGPUBufferUsage_Index;
		}
		if (HasFlag(resource.usage, BufferUsage::Uniform)) {
			usage |= WGPUBufferUsage_Uniform;
		}
		if (HasFlag(resource.usage, BufferUsage::Indirect)) {
			usage |= WGPUBufferUsage_Indirect;
		}
		WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
		desc.label = ToStringView(debugName ? debugName : "");
		desc.usage = usage;
		desc.size = AlignUp(resource.size, 4);
		resource.buffer = wgpuDeviceCreateBuffer(device, &desc);
		resource.gpuSize = desc.size;
		if (!resource.buffer) {
			SLT_LOG_ERROR("Graphics", "CreateBufferResource failed ({}): the device made no buffer", DebugNameOf(debugName));
			return false;
		}
		return true;
	}

	void Device::DestroyResource(BufferHandle handle) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		BufferResource* resource = impl->buffers.Resolve(handle);
		if (!resource) {
			if (handle.IsValid()) {
				SLT_LOG_WARN("Graphics", "DestroyResource: stale buffer handle ({}, gen {})", handle.index, handle.generation);
			}
			return;
		}
		DeletionQueue& queue = impl->DeletionQueueForDestroy();
		if (resource->inHeap && resource->range.size > 0) {
			queue.ranges.push_back(resource->range);
		}
		if (resource->buffer) {
			queue.buffers.push_back(resource->buffer);
		}
		if (resource->cpu) {
			queue.memory.push_back(resource->cpu);
		}
		*resource = BufferResource{};
		impl->buffers.Release(handle.index);
	}

	u64 Device::GetBufferDeviceAddress(BufferHandle buffer) const {
		BufferResource* resource = _impl->buffers.Resolve(buffer);
		if (!resource || !resource->inHeap || (!HasFlag(resource->usage, BufferUsage::DeviceAddress) && !resource->ring)) {
			if (!_impl->lost) {
				SLT_LOG_WARN("Graphics", "GetBufferDeviceAddress: invalid handle or missing DeviceAddress usage");
			}
			return 0;
		}
		return resource->range.offset;
	}

	void* Device::GetMappedPointer(BufferHandle buffer) const {
		BufferResource* resource = _impl->buffers.Resolve(buffer);
		if (!resource || !resource->cpu) {
			return nullptr;
		}
		_impl->MarkDirty(buffer.index, *resource, 0, resource->size);
		return resource->cpu;
	}

	TextureHandle Device::CreateTextureResource(const TextureDesc& desc) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		TextureFeatures features;
		features.compressionBC = impl->compressionBC;
		features.compressionASTC = impl->compressionASTC;
		features.compressionBCName = FeatureName(WGPUFeatureName_TextureCompressionBC);
		features.compressionASTCName = FeatureName(WGPUFeatureName_TextureCompressionASTC);
		TextureShape shape;
		if (!ResolveTextureShape(desc, features, shape)) {
			return {};
		}
		if (shape.samples != 1 && shape.samples != 4) {
			SLT_LOG_ERROR("Graphics", "CreateTextureResource: {}x multisampling (a WebGPU device takes 1 or 4) ('{}')", shape.samples,
						  DebugNameOf(desc.debugName));
			return {};
		}

		TextureResource created;
		created.size = desc.size;
		created.format = desc.format;
		created.usage = desc.usage;
		created.mipLevels = std::max(1u, desc.mipLevels);
		created.samples = shape.samples;
		created.arrayLayers = shape.arrayLayers;
		created.depth = shape.depth;
		created.dimension = shape.dimension;
		created.swizzle = desc.swizzle;
		if (!impl->lost && !impl->CreateTextureObjects(created, desc.debugName) && !impl->lost) {
			return {};
		}

		auto [index, generation] = impl->textures.Acquire();
		impl->textures.slots[index].resource = std::move(created);
		return TextureHandle{index, generation};
	}

	bool DeviceImpl::CreateTextureObjects(TextureResource& resource, const char* debugName) {
		WGPUTextureUsage usage = WGPUTextureUsage_None;
		if (HasFlag(resource.usage, TextureUsage::Sampled)) {
			usage |= WGPUTextureUsage_TextureBinding;
		}
		if (HasFlag(resource.usage, TextureUsage::RenderTarget) || HasFlag(resource.usage, TextureUsage::DepthStencil) || resource.samples > 1) {
			usage |= WGPUTextureUsage_RenderAttachment;
		}
		if (resource.samples == 1) {
			usage |= WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst;
			// level drawing for mip chains/resolves
			if (IsColorRenderable(resource.format) &&
				(resource.mipLevels > 1 || HasFlag(resource.usage, TextureUsage::TransferDst))) {
				usage |= WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
			}
		}

		WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
		desc.label = ToStringView(debugName ? debugName : "");
		desc.usage = usage;
		desc.dimension = resource.dimension == TextureDimension::Texture3D ? WGPUTextureDimension_3D : WGPUTextureDimension_2D;
		desc.size = {static_cast<u32>(resource.size.x), static_cast<u32>(resource.size.y),
					 resource.dimension == TextureDimension::Texture3D ? resource.depth : resource.arrayLayers};
		desc.format = ToWebGPUFormat(resource.format);
		desc.mipLevelCount = resource.mipLevels;
		desc.sampleCount = resource.samples;
		if (desc.format == WGPUTextureFormat_Undefined) {
			SLT_LOG_ERROR("Graphics", "CreateTextureResource: format {} has no WebGPU form ('{}')", static_cast<u32>(resource.format), DebugNameOf(debugName));
			return false;
		}
		WGPUTexture texture = wgpuDeviceCreateTexture(device, &desc);
		if (!texture) {
			SLT_LOG_ERROR("Graphics", "CreateTextureResource failed ({}): the device made no texture", DebugNameOf(debugName));
			return false;
		}

		WGPUTextureViewDescriptor viewDesc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
		viewDesc.dimension = ToViewDimension(resource.dimension);
		viewDesc.aspect = WGPUTextureAspect_All;
		WGPUTextureComponentSwizzleDescriptor swizzle = WGPU_TEXTURE_COMPONENT_SWIZZLE_DESCRIPTOR_INIT;
		if (resource.swizzle == TextureSwizzle::GreenFromAlpha) {
			if (componentSwizzle) {
				swizzle.swizzle = {WGPUComponentSwizzle_R, WGPUComponentSwizzle_A, WGPUComponentSwizzle_Zero, WGPUComponentSwizzle_One};
				viewDesc.nextInChain = &swizzle.chain;
			} else if (!swizzleWarned) {
				swizzleWarned = true;
				SLT_LOG_WARN("Graphics", "the adapter has no texture-component-swizzle (mobile normal maps sampled unswizzled)");
			}
		}
		resource.texture = texture;
		resource.view = wgpuTextureCreateView(texture, &viewDesc);
		resource.levelViews.assign(static_cast<size_t>(resource.mipLevels) * resource.arrayLayers, nullptr);
		return resource.view != nullptr;
	}

	WGPUTextureView DeviceImpl::LevelView(TextureResource& resource, u32 mip, u32 layer) {
		if (resource.dimension == TextureDimension::Texture2D && resource.mipLevels == 1 && resource.arrayLayers == 1 &&
			resource.swizzle == TextureSwizzle::Identity) {
			return resource.view;
		}
		const size_t index = static_cast<size_t>(mip) * resource.arrayLayers + layer;
		if (!resource.texture || index >= resource.levelViews.size()) {
			return nullptr;
		}
		if (!resource.levelViews[index]) {
			WGPUTextureViewDescriptor desc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
			desc.dimension = WGPUTextureViewDimension_2D;
			desc.baseMipLevel = mip;
			desc.mipLevelCount = 1;
			desc.baseArrayLayer = layer;
			desc.arrayLayerCount = 1;
			desc.aspect = WGPUTextureAspect_All;
			resource.levelViews[index] = wgpuTextureCreateView(resource.texture, &desc);
		}
		return resource.levelViews[index];
	}

	void DeviceImpl::ReleaseTextureViews(TextureResource& resource, DeletionQueue& queue) {
		for (WGPUTextureView view : resource.levelViews) {
			if (view) {
				queue.views.push_back(view);
			}
		}
		if (resource.view) {
			queue.views.push_back(resource.view);
		}
		resource.levelViews.clear();
		resource.view = nullptr;
	}

	void Device::DestroyResource(TextureHandle handle) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		TextureResource* resource = impl->textures.Resolve(handle);
		if (!resource) {
			if (handle.IsValid()) {
				SLT_LOG_WARN("Graphics", "DestroyResource: stale texture handle ({}, gen {})", handle.index, handle.generation);
			}
			return;
		}
		DeletionQueue& queue = impl->DeletionQueueForDestroy();
		impl->ReleaseTextureViews(*resource, queue);
		if (resource->texture) {
			queue.textures.push_back(resource->texture);
		}
		if (resource->tableIndex != TABLE_NONE) {
			queue.tableLayers.push_back({resource->tableArray, resource->tableLayer});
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
		return resource && !resource->cpu ? resource->contentVersion : 0;
	}

	u32 Device::GetContentVersion(TextureHandle texture) const {
		TextureResource* resource = _impl->textures.Resolve(texture);
		return resource ? resource->contentVersion : 0;
	}

	SamplerHandle Device::CreateSamplerResource(const SamplerDesc& desc) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		SamplerResource created;
		created.desc = desc;
		created.desc.debugName = nullptr;
		if (!impl->lost && !impl->CreateSamplerObject(created) && !impl->lost) {
			return {};
		}
		auto [index, generation] = impl->samplers.Acquire();
		impl->samplers.slots[index].resource = created;
		return SamplerHandle{index, generation};
	}

	bool DeviceImpl::CreateSamplerObject(SamplerResource& resource) {
		const SamplerDesc& desc = resource.desc;
		const WGPUFilterMode filter = desc.filter == FilterMode::Linear ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest;
		const WGPUMipmapFilterMode mipFilter = desc.mipFilter == FilterMode::Linear ? WGPUMipmapFilterMode_Linear : WGPUMipmapFilterMode_Nearest;
		WGPUSamplerDescriptor samplerDesc = WGPU_SAMPLER_DESCRIPTOR_INIT;
		samplerDesc.addressModeU = ToAddressMode(desc.addressMode);
		samplerDesc.addressModeV = samplerDesc.addressModeU;
		samplerDesc.addressModeW = samplerDesc.addressModeU;
		samplerDesc.magFilter = filter;
		samplerDesc.minFilter = filter;
		samplerDesc.mipmapFilter = mipFilter;
		samplerDesc.lodMinClamp = 0.0f;
		samplerDesc.lodMaxClamp = 32.0f;
		const bool linear = filter == WGPUFilterMode_Linear && mipFilter == WGPUMipmapFilterMode_Linear;
		samplerDesc.maxAnisotropy = linear ? static_cast<u16>(std::clamp<u32>(desc.maxAnisotropy, 1, 16)) : 1;
		if (desc.comparison) {
			samplerDesc.compare = WGPUCompareFunction_GreaterEqual;
		}
		resource.sampler = wgpuDeviceCreateSampler(device, &samplerDesc);
		if (!resource.sampler) {
			SLT_LOG_ERROR("Graphics", "CreateSamplerResource failed: the device made no sampler");
			return false;
		}
		return true;
	}

	void Device::DestroyResource(SamplerHandle handle) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		SamplerResource* resource = impl->samplers.Resolve(handle);
		if (!resource) {
			if (handle.IsValid()) {
				SLT_LOG_WARN("Graphics", "DestroyResource: stale sampler handle ({}, gen {})", handle.index, handle.generation);
			}
			return;
		}
		if (resource->sampler) {
			impl->DeletionQueueForDestroy().samplers.push_back(resource->sampler);
		}
		*resource = SamplerResource{};
		impl->samplers.Release(handle.index);
	}

	DeletionQueue& DeviceImpl::DeletionQueueForDestroy() {
		if (inFrame) {
			return frames[frameIndex].deletionQueue;
		}
		return frames[(frameIndex + FRAMES_IN_FLIGHT - 1) % FRAMES_IN_FLIGHT].deletionQueue;
	}

	void DeviceImpl::FlushDeletionQueue(DeletionQueue& queue) {
		if (queue.IsEmpty()) {
			return;
		}
		for (WGPUTextureView view : queue.views) {
			DropCachedGroupsReferencing(reinterpret_cast<u64>(view));
		}
		for (WGPUSampler sampler : queue.samplers) {
			DropCachedGroupsReferencing(reinterpret_cast<u64>(sampler));
		}
		for (WGPUBuffer buffer : queue.buffers) {
			DropCachedGroupsReferencing(reinterpret_cast<u64>(buffer));
		}
		for (WGPUTextureView view : queue.views) {
			wgpuTextureViewRelease(view);
		}
		for (WGPUTexture texture : queue.textures) {
			wgpuTextureDestroy(texture);
			wgpuTextureRelease(texture);
		}
		for (WGPUSampler sampler : queue.samplers) {
			wgpuSamplerRelease(sampler);
		}
		for (WGPUBuffer buffer : queue.buffers) {
			wgpuBufferDestroy(buffer);
			wgpuBufferRelease(buffer);
		}
		for (const HeapRange& range : queue.ranges) {
			FreeHeapRange(range);
		}
		for (u8* memory : queue.memory) {
			Free(memory);
		}
		for (WGPURenderPipeline pipeline : queue.renderPipelines) {
			wgpuRenderPipelineRelease(pipeline);
		}
		for (WGPUComputePipeline pipeline : queue.computePipelines) {
			wgpuComputePipelineRelease(pipeline);
		}
		for (WGPUPipelineLayout layout : queue.layouts) {
			wgpuPipelineLayoutRelease(layout);
		}
		for (WGPUShaderModule module : queue.modules) {
			wgpuShaderModuleRelease(module);
		}
		for (const TableLayer& freed : queue.tableLayers) {
			tableArrays[freed.array].freeLayers.push_back(freed.layer);
		}
		queue = DeletionQueue{};
	}

	void Device::UploadBuffer(BufferHandle target, std::span<const u8> data, u64 offset) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		BufferResource* resource = impl->buffers.Resolve(target);
		if (!resource || data.empty()) {
			SLT_LOG_WARN("Graphics", "UploadBuffer: invalid handle or empty data");
			return;
		}
		if (!CheckUploadBuffer(resource->size, resource->access, data, offset) || impl->lost) {
			return;
		}
		++resource->contentVersion;
		if (resource->cpu) {
			std::memcpy(resource->cpu + offset, data.data(), data.size());
			impl->MarkDirty(target.index, *resource, offset, offset + data.size());
			return;
		}
		const bool tail = data.size() % 4 != 0;
		u64 base = 0;
		WGPUBuffer buffer = impl->GPUBufferOf(*resource, base);
		if (!buffer) {
			return;
		}
		if (!tail) {
			wgpuQueueWriteBuffer(impl->queue, buffer, base + offset, data.data(), data.size());
			return;
		}
		Vector<u8> padded{GetMemoryResource(MemTag::Graphics)};
		padded.assign(data.begin(), data.end());
		padded.resize(static_cast<size_t>(AlignUp(data.size(), 4)), 0);
		wgpuQueueWriteBuffer(impl->queue, buffer, base + offset, padded.data(), padded.size());
	}

	void Device::UploadTexture(TextureHandle target, std::span<const u8> data, u32 mipLevel, u32 layer) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		TextureResource* resource = impl->textures.Resolve(target);
		if (!resource || data.empty()) {
			SLT_LOG_WARN("Graphics", "UploadTexture: invalid handle or empty data");
			return;
		}
		if (!CheckUploadTexture(FactsOf(*resource), data, mipLevel, layer)) {
			return;
		}
		if (IsDepthFormat(resource->format)) {
			SLT_LOG_ERROR("Graphics", "UploadTexture: a WebGPU device can't copy into a depth texture");
			return;
		}
		if (impl->lost) {
			resource->state = ResourceState::ShaderResource;
			return;
		}
		const TexelCopy copy = CopyShape(resource->format, std::max(1, resource->size.x >> mipLevel), std::max(1, resource->size.y >> mipLevel));
		const bool volume = resource->dimension == TextureDimension::Texture3D;
		WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
		destination.texture = resource->texture;
		destination.mipLevel = mipLevel;
		destination.origin = {0, 0, volume ? 0 : layer};
		WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
		layout.bytesPerRow = copy.rowBytes;
		layout.rowsPerImage = copy.blocksY;
		const WGPUExtent3D extent{copy.width, copy.height, volume ? resource->depth : 1};
		wgpuQueueWriteTexture(impl->queue, &destination, data.data(), data.size(), &layout, &extent);
		resource->state = ResourceState::ShaderResource;
		++resource->contentVersion;
	}

	void Device::UploadTextureRegion(TextureHandle target, std::span<const u8> data, RectI region, u32 mipLevel, u32 layer) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		TextureResource* resource = impl->textures.Resolve(target);
		if (!resource || data.empty()) {
			SLT_LOG_WARN("Graphics", "UploadTextureRegion: invalid handle or empty data");
			return;
		}
		if (!CheckUploadTextureRegion(FactsOf(*resource), data, region, mipLevel, layer)) {
			return;
		}
		if (impl->lost) {
			resource->state = ResourceState::ShaderResource;
			return;
		}
		WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
		destination.texture = resource->texture;
		destination.mipLevel = mipLevel;
		destination.origin = {static_cast<u32>(region.position.x), static_cast<u32>(region.position.y), layer};
		WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
		layout.bytesPerRow = static_cast<u32>(region.size.x) * FormatBlockBytes(resource->format);
		layout.rowsPerImage = static_cast<u32>(region.size.y);
		const WGPUExtent3D extent{static_cast<u32>(region.size.x), static_cast<u32>(region.size.y), 1};
		wgpuQueueWriteTexture(impl->queue, &destination, data.data(), data.size(), &layout, &extent);
		resource->state = ResourceState::ShaderResource;
		++resource->contentVersion;
	}

	bool DeviceImpl::EnsureBlitObjects() {
		if (blitModule) {
			return blitLayout && blitPipelineLayout && blitSampler;
		}
		WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
		source.code = ToStringView(BlitShader);
		WGPUShaderModuleDescriptor moduleDesc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
		moduleDesc.nextInChain = &source.chain;
		moduleDesc.label = ToStringView("Blit");
		blitModule = wgpuDeviceCreateShaderModule(device, &moduleDesc);

		WGPUBindGroupLayoutEntry entries[2] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
		entries[0].binding = 0;
		entries[0].visibility = WGPUShaderStage_Fragment;
		entries[0].texture.sampleType = WGPUTextureSampleType_Float;
		entries[0].texture.viewDimension = WGPUTextureViewDimension_2D;
		entries[1].binding = 1;
		entries[1].visibility = WGPUShaderStage_Fragment;
		entries[1].sampler.type = WGPUSamplerBindingType_Filtering;
		WGPUBindGroupLayoutDescriptor layoutDesc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
		layoutDesc.entryCount = 2;
		layoutDesc.entries = entries;
		blitLayout = wgpuDeviceCreateBindGroupLayout(device, &layoutDesc);
		WGPUPipelineLayoutDescriptor pipelineLayoutDesc = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
		pipelineLayoutDesc.bindGroupLayoutCount = 1;
		pipelineLayoutDesc.bindGroupLayouts = &blitLayout;
		blitPipelineLayout = wgpuDeviceCreatePipelineLayout(device, &pipelineLayoutDesc);

		WGPUSamplerDescriptor samplerDesc = WGPU_SAMPLER_DESCRIPTOR_INIT;
		samplerDesc.magFilter = WGPUFilterMode_Linear;
		samplerDesc.minFilter = WGPUFilterMode_Linear;
		samplerDesc.mipmapFilter = WGPUMipmapFilterMode_Linear;
		blitSampler = wgpuDeviceCreateSampler(device, &samplerDesc);
		return blitModule && blitLayout && blitPipelineLayout && blitSampler;
	}

	WGPURenderPipeline DeviceImpl::BlitPipeline(WGPUTextureFormat format, BlitKind kind) {
		const u32 key = static_cast<u32>(format) | (static_cast<u32>(kind) << 24);
		if (auto found = blitPipelines.find(key); found != blitPipelines.end()) {
			return found->second;
		}
		if (!EnsureBlitObjects()) {
			return nullptr;
		}
		WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
		target.format = format;
		WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
		fragment.module = blitModule;
		fragment.entryPoint = ToStringView(BlitEntry(kind));
		fragment.targetCount = 1;
		fragment.targets = &target;
		WGPURenderPipelineDescriptor desc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
		desc.label = ToStringView("Blit");
		desc.layout = blitPipelineLayout;
		desc.vertex.module = blitModule;
		desc.vertex.entryPoint = ToStringView("VSMain");
		desc.primitive.topology = WGPUPrimitiveTopology_TriangleList;
		desc.primitive.cullMode = WGPUCullMode_None;
		desc.multisample.count = 1;
		desc.fragment = &fragment;
		WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device, &desc);
		blitPipelines.emplace(key, pipeline);
		return pipeline;
	}

	WGPURenderPipeline DeviceImpl::DepthClearPipeline(u32 samples) {
		const u32 key = samples | (static_cast<u32>(BlitKind::DepthClear) << 24);
		if (auto found = blitPipelines.find(key); found != blitPipelines.end()) {
			return found->second;
		}
		if (!EnsureBlitObjects()) {
			return nullptr;
		}
		WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
		depth.format = WGPUTextureFormat_Depth32Float;
		depth.depthWriteEnabled = WGPUOptionalBool_True;
		depth.depthCompare = WGPUCompareFunction_Always;
		WGPURenderPipelineDescriptor desc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
		desc.label = ToStringView("DepthClear");
		desc.vertex.module = blitModule;
		desc.vertex.entryPoint = ToStringView("VSMain");
		desc.primitive.topology = WGPUPrimitiveTopology_TriangleList;
		desc.primitive.cullMode = WGPUCullMode_None;
		desc.depthStencil = &depth;
		desc.multisample.count = samples;
		WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device, &desc);
		blitPipelines.emplace(key, pipeline);
		return pipeline;
	}

	void DeviceImpl::EncodeBlit(WGPUCommandEncoder encoder, WGPURenderPipeline pipeline, WGPUTextureView source, WGPUTextureView target) {
		WGPUBindGroupEntry entries[2] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
		entries[0].binding = 0;
		entries[0].textureView = source;
		entries[1].binding = 1;
		entries[1].sampler = blitSampler;
		WGPUBindGroupDescriptor groupDesc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
		groupDesc.layout = blitLayout;
		groupDesc.entryCount = 2;
		groupDesc.entries = entries;
		WGPUBindGroup group = wgpuDeviceCreateBindGroup(device, &groupDesc);

		WGPURenderPassColorAttachment attachment = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
		attachment.view = target;
		attachment.loadOp = WGPULoadOp_Clear;
		attachment.storeOp = WGPUStoreOp_Store;
		WGPURenderPassDescriptor passDesc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
		passDesc.colorAttachmentCount = 1;
		passDesc.colorAttachments = &attachment;
		WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &passDesc);
		wgpuRenderPassEncoderSetPipeline(pass, pipeline);
		wgpuRenderPassEncoderSetBindGroup(pass, 0, group, 0, nullptr);
		wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
		wgpuRenderPassEncoderEnd(pass);
		wgpuRenderPassEncoderRelease(pass);
		wgpuBindGroupRelease(group);
	}

	void DeviceImpl::EncodeMips(WGPUCommandEncoder encoder, TextureResource& resource) {
		WGPURenderPipeline pipeline = BlitPipeline(ToWebGPUFormat(resource.format), BlitKind::Mip);
		if (!pipeline) {
			return;
		}
		for (u32 layer = 0; layer < resource.arrayLayers; ++layer) {
			for (u32 level = 1; level < resource.mipLevels; ++level) {
				EncodeBlit(encoder, pipeline, LevelView(resource, level - 1, layer), LevelView(resource, level, layer));
			}
		}
		resource.state = ResourceState::ShaderResource;
	}

	void Device::GenerateMips(TextureHandle target) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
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
		if (!IsColorRenderable(resource->format) || resource->format == Format::R32Uint) {
			SLT_LOG_ERROR("Graphics", "GenerateMips: format {} can't be filtered into levels on a WebGPU device", static_cast<u32>(resource->format));
			return;
		}
		if (!impl->lost) {
			WGPUCommandEncoder encoder = impl->BeginImmediate();
			impl->EncodeMips(encoder, *resource);
			impl->SubmitImmediate(encoder, false);
		}
		resource->state = ResourceState::ShaderResource;
		++resource->contentVersion;
	}

	void Device::ReadbackTexture(TextureHandle source, std::span<u8> out, u32 mipLevel, u32 layer) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		TextureResource* resource = impl->textures.Resolve(source);
		if (!resource) {
			SLT_LOG_WARN("Graphics", "ReadbackTexture: invalid handle");
			return;
		}
		if (!CheckReadbackTexture(FactsOf(*resource), out, mipLevel, layer)) {
			return;
		}
		const ResourceState after = HasFlag(resource->usage, TextureUsage::Sampled) ? ResourceState::ShaderResource : ResourceState::TransferSrc;
		const TexelCopy copy = CopyShape(resource->format, std::max(1, resource->size.x >> mipLevel), std::max(1, resource->size.y >> mipLevel));
		const bool volume = resource->dimension == TextureDimension::Texture3D;
		const u32 slices = volume ? resource->depth : 1;
		const u64 expected = static_cast<u64>(copy.rowBytes) * copy.blocksY * slices;
		if (resource->samples > 1) {
			SLT_LOG_ERROR("Graphics", "ReadbackTexture: a multisampled texture can't be copied (resolve it)");
			return;
		}
		if (impl->lost) {
			std::memset(out.data(), 0, static_cast<size_t>(expected));
			resource->state = after;
			return;
		}
		const u32 padded = static_cast<u32>(AlignUp(copy.rowBytes, 256));
		const u64 stagingSize = static_cast<u64>(padded) * copy.blocksY * slices;
		WGPUBuffer staging = MakeStaging(*impl, stagingSize);

		WGPUCommandEncoder encoder = impl->BeginImmediate();
		WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
		from.texture = resource->texture;
		from.mipLevel = mipLevel;
		from.origin = {0, 0, volume ? 0 : layer};
		from.aspect = IsDepthFormat(resource->format) ? WGPUTextureAspect_DepthOnly : WGPUTextureAspect_All;
		WGPUTexelCopyBufferInfo to = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
		to.buffer = staging;
		to.layout.bytesPerRow = padded;
		to.layout.rowsPerImage = copy.blocksY;
		const WGPUExtent3D extent{copy.width, copy.height, slices};
		wgpuCommandEncoderCopyTextureToBuffer(encoder, &from, &to, &extent);
		impl->SubmitImmediate(encoder, true);
		resource->state = after;

		if (MapForRead(*impl, staging, stagingSize)) {
			const u8* mapped = static_cast<const u8*>(wgpuBufferGetConstMappedRange(staging, 0, static_cast<size_t>(stagingSize)));
			for (u32 row = 0; mapped && row < copy.blocksY * slices; ++row) {
				std::memcpy(out.data() + static_cast<size_t>(row) * copy.rowBytes, mapped + static_cast<size_t>(row) * padded, copy.rowBytes);
			}
			wgpuBufferUnmap(staging);
		} else {
			std::memset(out.data(), 0, static_cast<size_t>(expected));
		}
		wgpuBufferDestroy(staging);
		wgpuBufferRelease(staging);
	}

	void Device::ReadbackBuffer(BufferHandle source, std::span<u8> out, u64 offset) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		BufferResource* resource = impl->buffers.Resolve(source);
		if (!resource) {
			SLT_LOG_WARN("Graphics", "ReadbackBuffer: invalid handle");
			return;
		}
		if (!CheckReadbackBuffer(resource->size, resource->usage, out, offset)) {
			return;
		}
		u64 base = 0;
		WGPUBuffer buffer = impl->lost ? nullptr : impl->GPUBufferOf(*resource, base);
		if (!buffer) {
			std::memset(out.data(), 0, out.size());
			resource->state = ResourceState::TransferSrc;
			return;
		}
		const u64 begin = offset & ~3ull;
		const u64 end = AlignUp(offset + out.size(), 4);
		WGPUBuffer staging = MakeStaging(*impl, end - begin);
		WGPUCommandEncoder encoder = impl->BeginImmediate();
		wgpuCommandEncoderCopyBufferToBuffer(encoder, buffer, base + begin, staging, 0, end - begin);
		impl->SubmitImmediate(encoder, true);
		resource->state = ResourceState::TransferSrc;
		if (MapForRead(*impl, staging, end - begin)) {
			const u8* mapped = static_cast<const u8*>(wgpuBufferGetConstMappedRange(staging, 0, static_cast<size_t>(end - begin)));
			if (mapped) {
				std::memcpy(out.data(), mapped + (offset - begin), out.size());
			}
			wgpuBufferUnmap(staging);
		} else {
			std::memset(out.data(), 0, out.size());
		}
		wgpuBufferDestroy(staging);
		wgpuBufferRelease(staging);
	}

} // namespace Shalltear::RHI
