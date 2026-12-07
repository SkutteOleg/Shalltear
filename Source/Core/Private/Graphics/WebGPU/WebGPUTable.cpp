#include "Graphics/WebGPU/WebGPUInternal.h"

#include <algorithm>

namespace Shalltear::RHI {

	namespace {

		WGPUSampler MakeTableSampler(WGPUDevice device, WGPUAddressMode address) {
			WGPUSamplerDescriptor desc = WGPU_SAMPLER_DESCRIPTOR_INIT;
			desc.addressModeU = address;
			desc.addressModeV = address;
			desc.addressModeW = address;
			desc.magFilter = WGPUFilterMode_Linear;
			desc.minFilter = WGPUFilterMode_Linear;
			desc.mipmapFilter = WGPUMipmapFilterMode_Linear;
			return wgpuDeviceCreateSampler(device, &desc);
		}

		WGPUTextureFormat TableFormat(u32 array) {
			return array == TABLE_DATA ? WGPUTextureFormat_RGBA8Unorm : WGPUTextureFormat_RGBA8UnormSrgb;
		}

		const char* TableName(u32 array) {
			switch (array) {
			case TABLE_COLOR:
				return "color";
			case TABLE_DATA:
				return "data";
			default:
				return "cube";
			}
		}

		u32 FacesOf(u32 array) {
			return array == TABLE_CUBE ? CUBE_FACES : 1;
		}

		u32 NextCapacity(u32 capacity) {
			if (capacity == 0) {
				return 1;
			}
			return capacity < 16 ? capacity * 2 : capacity + 16;
		}

		void DestroyArray(WGPUTexture& texture, WGPUTextureView& view) {
			if (view) {
				wgpuTextureViewRelease(view);
			}
			if (texture) {
				wgpuTextureDestroy(texture);
				wgpuTextureRelease(texture);
			}
			view = nullptr;
			texture = nullptr;
		}

	} // anonymous namespace

	bool DeviceImpl::CreateTableArray(u32 array, u32 capacity, WGPUTexture& outTexture, WGPUTextureView& outView) {
		const bool standIn = capacity == 0;
		WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
		desc.label = ToStringView(array == TABLE_COLOR ? "TableColor" : (array == TABLE_DATA ? "TableData" : "TableCube"));
		desc.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
		if (!standIn) {
			desc.usage |= WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc;
		}
		const u32 size = standIn ? 1 : TABLE_LAYER_SIZE;
		desc.size = {size, size, std::max(capacity, 1u) * FacesOf(array)};
		desc.format = TableFormat(array);
		desc.mipLevelCount = standIn ? 1 : TABLE_LAYER_MIPS;
		const bool scoped = !standIn && !lost;
		if (scoped) {
			wgpuDevicePushErrorScope(device, WGPUErrorFilter_OutOfMemory);
		}
		outTexture = wgpuDeviceCreateTexture(device, &desc);
		if (scoped) {
			str message;
			if (PopScope(message) != WGPUErrorType_NoError) {
				SLT_LOG_ERROR("Graphics", "the texture table's {} array couldn't take {} layer(s): {}", TableName(array), desc.size.depthOrArrayLayers,
							  message);
				DestroyArray(outTexture, outView);
				return false;
			}
		}
		if (!outTexture) {
			return false;
		}
		WGPUTextureViewDescriptor viewDesc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
		viewDesc.dimension = array == TABLE_CUBE ? WGPUTextureViewDimension_CubeArray : WGPUTextureViewDimension_2DArray;
		viewDesc.mipLevelCount = desc.mipLevelCount;
		viewDesc.arrayLayerCount = desc.size.depthOrArrayLayers;
		outView = wgpuTextureCreateView(outTexture, &viewDesc);
		return outView != nullptr;
	}

	bool DeviceImpl::CreateTableObjects() {
		for (u32 array = 0; array < TABLE_ARRAYS; ++array) {
			TableArray& table = tableArrays[array];
			if (!CreateTableArray(array, table.capacity, table.texture, table.view)) {
				return false;
			}
		}
		tableRepeat = MakeTableSampler(device, WGPUAddressMode_Repeat);
		tableClamp = MakeTableSampler(device, WGPUAddressMode_ClampToEdge);
		return tableRepeat && tableClamp;
	}

	void DeviceImpl::ReleaseTableObjects() {
		for (TableArray& table : tableArrays) {
			DestroyArray(table.texture, table.view);
		}
		for (WGPUSampler* sampler : {&tableRepeat, &tableClamp}) {
			if (*sampler) {
				wgpuSamplerRelease(*sampler);
			}
			*sampler = nullptr;
		}
	}

	bool DeviceImpl::GrowTableArray(u32 array) {
		TableArray& table = tableArrays[array];
		const u32 faces = FacesOf(array);
		const u32 capacity = std::min(NextCapacity(table.capacity), limits.maxTextureArrayLayers / faces);
		if (capacity <= table.capacity) {
			if (!table.fullWarned) {
				table.fullWarned = true;
				SLT_LOG_WARN("Graphics", "the texture table's {} array is full at {} entries (the device's limit)", TableName(array), table.capacity);
			}
			return false;
		}
		WGPUTexture texture = nullptr;
		WGPUTextureView view = nullptr;
		if (!CreateTableArray(array, capacity, texture, view)) {
			DestroyArray(texture, view);
			return false;
		}
		if (table.capacity > 0) {
			if (inFrame && !frames[frameIndex].commandListImpl.inRenderPass) {
				SplitFrameEncoder();
			}
			WGPUCommandEncoder encoder = BeginImmediate();
			for (u32 mip = 0; mip < TABLE_LAYER_MIPS; ++mip) {
				WGPUTexelCopyTextureInfo source = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
				source.texture = table.texture;
				source.mipLevel = mip;
				WGPUTexelCopyTextureInfo target = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
				target.texture = texture;
				target.mipLevel = mip;
				const u32 size = std::max(1u, TABLE_LAYER_SIZE >> mip);
				const WGPUExtent3D extent{size, size, table.capacity * faces};
				wgpuCommandEncoderCopyTextureToTexture(encoder, &source, &target, &extent);
			}
			SubmitImmediate(encoder, false);
		}
		DeletionQueue& queue = DeletionQueueForDestroy();
		queue.views.push_back(table.view);
		queue.textures.push_back(table.texture);
		table.texture = texture;
		table.view = view;
		table.capacity = capacity;
		ReleaseSet3Groups();
		return true;
	}

	bool DeviceImpl::AcquireTableLayer(u32 array, u32& outLayer) {
		TableArray& table = tableArrays[array];
		if (!table.freeLayers.empty()) {
			outLayer = table.freeLayers.back();
			table.freeLayers.pop_back();
			return true;
		}
		if (table.used >= table.capacity && !GrowTableArray(array)) {
			return false;
		}
		outLayer = table.used++;
		return true;
	}

	u32 DeviceImpl::TableIndexOf(TextureResource& resource) {
		if (resource.tableIndex == TABLE_NONE) {
			const bool flat = resource.dimension == TextureDimension::Texture2D;
			const bool cube = resource.dimension == TextureDimension::Cube;
			if ((!flat && !cube) || !HasFlag(resource.usage, TextureUsage::Sampled) || resource.samples > 1 || IsDepthFormat(resource.format) ||
				resource.format == Format::R32Uint) {
				return TABLE_NONE;
			}
			const u32 array = cube ? TABLE_CUBE : (IsSRGB(resource.format) ? TABLE_COLOR : TABLE_DATA);
			u32 layer = 0;
			if (lost || !AcquireTableLayer(array, layer)) {
				return TABLE_NONE;
			}
			resource.tableArray = array;
			resource.tableLayer = layer;
			resource.tableIndex = array == TABLE_DATA ? (layer | TABLE_DATA_BIT) : layer;
			resource.tableFilled = false;
		}
		if (!lost && resource.texture && (!resource.tableFilled || resource.tableVersion != resource.contentVersion)) {
			// inside a pass, this frame's recorded writes invisible to a fill
			const bool inPass = inFrame && frames[frameIndex].commandListImpl.inRenderPass;
			if (!resource.tableFilled || !inPass) {
				FillTableLayer(resource);
				resource.tableFilled = true;
			}
			if (!inPass) {
				resource.tableVersion = resource.contentVersion;
			}
		}
		return resource.tableIndex;
	}

	void DeviceImpl::FillTableLayer(TextureResource& resource) {
		const TableArray& table = tableArrays[resource.tableArray];
		const WGPUTextureFormat format = TableFormat(resource.tableArray);
		const BlitKind kind = resource.swizzle == TextureSwizzle::GreenFromAlpha ? BlitKind::TableGreenFromAlpha : BlitKind::Table;
		WGPURenderPipeline fill = BlitPipeline(format, kind);
		WGPURenderPipeline mips = BlitPipeline(format, BlitKind::Mip);
		if (!fill || !mips || !table.texture) {
			return;
		}
		if (inFrame && !frames[frameIndex].commandListImpl.inRenderPass) {
			SplitFrameEncoder();
		}
		WGPUCommandEncoder encoder = BeginImmediate();
		Vector<WGPUTextureView> views{GetMemoryResource(MemTag::Graphics)};
		auto makeView = [&views](WGPUTexture texture, u32 baseMip, u32 mipCount, u32 layer) {
			WGPUTextureViewDescriptor desc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
			desc.dimension = WGPUTextureViewDimension_2D;
			desc.baseMipLevel = baseMip;
			desc.mipLevelCount = mipCount;
			desc.baseArrayLayer = layer;
			desc.arrayLayerCount = 1;
			WGPUTextureView view = wgpuTextureCreateView(texture, &desc);
			views.push_back(view);
			return view;
		};
		const u32 faces = FacesOf(resource.tableArray);
		for (u32 face = 0; face < faces; ++face) {
			const u32 slice = resource.tableLayer * faces + face;
			WGPUTextureView above = makeView(table.texture, 0, 1, slice);
			EncodeBlit(encoder, fill, makeView(resource.texture, 0, resource.mipLevels, face), above);
			for (u32 mip = 1; mip < TABLE_LAYER_MIPS; ++mip) {
				WGPUTextureView level = makeView(table.texture, mip, 1, slice);
				EncodeBlit(encoder, mips, above, level);
				above = level;
			}
		}
		SubmitImmediate(encoder, false);
		for (WGPUTextureView view : views) {
			wgpuTextureViewRelease(view);
		}
	}

	bool DeviceImpl::IsTableBinding(const ShaderBinding& binding) const {
		const bool floatTexture = binding.kind == BindingKind::Texture && !binding.multisampled &&
								  (binding.sampleType == WGPUTextureSampleType_Float || binding.sampleType == WGPUTextureSampleType_UnfilterableFloat);
		switch (binding.binding) {
		case SET3_TABLE_REPEAT_BINDING:
		case SET3_TABLE_CLAMP_BINDING:
			return binding.kind == BindingKind::Sampler && binding.samplerType == WGPUSamplerBindingType_Filtering;
		case SET3_TABLE_COLOR_BINDING:
		case SET3_TABLE_DATA_BINDING:
			return floatTexture && binding.viewDimension == WGPUTextureViewDimension_2DArray;
		case SET3_TABLE_CUBE_BINDING:
			return floatTexture && binding.viewDimension == WGPUTextureViewDimension_CubeArray;
		default:
			return false;
		}
	}

	bool DeviceImpl::TableEntry(u32 binding, WGPUBindGroupEntry& entry) const {
		switch (binding) {
		case SET3_TABLE_REPEAT_BINDING:
			entry.sampler = tableRepeat;
			return tableRepeat != nullptr;
		case SET3_TABLE_CLAMP_BINDING:
			entry.sampler = tableClamp;
			return tableClamp != nullptr;
		case SET3_TABLE_COLOR_BINDING:
			entry.textureView = tableArrays[TABLE_COLOR].view;
			break;
		case SET3_TABLE_DATA_BINDING:
			entry.textureView = tableArrays[TABLE_DATA].view;
			break;
		case SET3_TABLE_CUBE_BINDING:
			entry.textureView = tableArrays[TABLE_CUBE].view;
			break;
		default:
			return false;
		}
		return entry.textureView != nullptr;
	}

	u32 Device::GetTableIndex(TextureHandle texture) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		TextureResource* resource = impl->textures.Resolve(texture);
		return resource ? impl->TableIndexOf(*resource) : TABLE_NONE;
	}

	u32 Device::GetTableIndex(SamplerHandle sampler) {
		SLT_RHI_ASSERT_MAIN_THREAD(_impl);
		const SamplerResource* resource = _impl->samplers.Resolve(sampler);
		if (!resource) {
			return TABLE_NONE;
		}
		return resource->desc.addressMode == AddressMode::ClampToEdge ? 1u : 0u;
	}

	u32 WebGPUInternal::GetTableCapacity(const Device& device, u32 array) {
		const DeviceImpl* impl = ImplOf(device);
		return array < TABLE_ARRAYS ? impl->tableArrays[array].capacity : 0;
	}

} // namespace Shalltear::RHI
