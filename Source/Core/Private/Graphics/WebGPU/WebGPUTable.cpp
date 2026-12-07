#include "Graphics/WebGPU/WebGPUInternal.h"

namespace Shalltear::RHI {

	namespace {

		constexpr u32 TABLE_COLOR = 0;
		constexpr u32 TABLE_DATA = 1;
		constexpr u32 TABLE_CUBE = 2;
		constexpr u32 CUBE_FACES = 6;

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

	} // anonymous namespace

	bool DeviceImpl::CreateTableObjects() {
		struct Array {
			WGPUTextureFormat format;
			u32 layers;
			WGPUTextureViewDimension dimension;
			const char* label;
		};
		Array arrays[3] = {};
		arrays[TABLE_COLOR] = {WGPUTextureFormat_RGBA8UnormSrgb, 1, WGPUTextureViewDimension_2DArray, "TableColor"};
		arrays[TABLE_DATA] = {WGPUTextureFormat_RGBA8Unorm, 1, WGPUTextureViewDimension_2DArray, "TableData"};
		arrays[TABLE_CUBE] = {WGPUTextureFormat_RGBA8UnormSrgb, CUBE_FACES, WGPUTextureViewDimension_CubeArray, "TableCube"};
		for (u32 index = 0; index < 3; ++index) {
			WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
			desc.label = ToStringView(arrays[index].label);
			desc.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
			desc.size = {1, 1, arrays[index].layers};
			desc.format = arrays[index].format;
			tableTextures[index] = wgpuDeviceCreateTexture(device, &desc);
			if (!tableTextures[index]) {
				return false;
			}
			WGPUTextureViewDescriptor viewDesc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
			viewDesc.dimension = arrays[index].dimension;
			viewDesc.arrayLayerCount = arrays[index].layers;
			tableViews[index] = wgpuTextureCreateView(tableTextures[index], &viewDesc);
		}
		tableRepeat = MakeTableSampler(device, WGPUAddressMode_Repeat);
		tableClamp = MakeTableSampler(device, WGPUAddressMode_ClampToEdge);
		return tableViews[TABLE_COLOR] && tableViews[TABLE_DATA] && tableViews[TABLE_CUBE] && tableRepeat && tableClamp;
	}

	void DeviceImpl::ReleaseTableObjects() {
		for (u32 index = 0; index < 3; ++index) {
			if (tableViews[index]) {
				wgpuTextureViewRelease(tableViews[index]);
			}
			if (tableTextures[index]) {
				wgpuTextureDestroy(tableTextures[index]);
				wgpuTextureRelease(tableTextures[index]);
			}
			tableViews[index] = nullptr;
			tableTextures[index] = nullptr;
		}
		for (WGPUSampler* sampler : {&tableRepeat, &tableClamp}) {
			if (*sampler) {
				wgpuSamplerRelease(*sampler);
			}
			*sampler = nullptr;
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
			entry.textureView = tableViews[TABLE_COLOR];
			break;
		case SET3_TABLE_DATA_BINDING:
			entry.textureView = tableViews[TABLE_DATA];
			break;
		case SET3_TABLE_CUBE_BINDING:
			entry.textureView = tableViews[TABLE_CUBE];
			break;
		default:
			return false;
		}
		return entry.textureView != nullptr;
	}

} // namespace Shalltear::RHI
