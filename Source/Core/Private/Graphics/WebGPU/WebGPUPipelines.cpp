#include "Graphics/RHIValidation.h"
#include "Graphics/WebGPU/WebGPUInternal.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace Shalltear::RHI {

	namespace {

		bool IsSpirv(std::span<const u8> code) {
			return code.size() >= 4 && code[0] == 0x03 && code[1] == 0x02 && code[2] == 0x23 && code[3] == 0x07;
		}

		std::string_view TextOf(std::span<const u8> code) {
			size_t size = code.size();
			while (size > 0 && code[size - 1] == 0) {
				--size;
			}
			return {reinterpret_cast<const char*>(code.data()), size};
		}

		WGPUCompareFunction ToCompare(DepthCompare compare) {
			switch (compare) {
			case DepthCompare::Nearer:
				return WGPUCompareFunction_Greater;
			case DepthCompare::Farther:
				return WGPUCompareFunction_Less;
			case DepthCompare::FartherOrEqual:
				return WGPUCompareFunction_LessEqual;
			case DepthCompare::Equal:
				return WGPUCompareFunction_Equal;
			case DepthCompare::NotEqual:
				return WGPUCompareFunction_NotEqual;
			case DepthCompare::Always:
				return WGPUCompareFunction_Always;
			case DepthCompare::NearerOrEqual:
			case DepthCompare::Count:
				break;
			}
			return WGPUCompareFunction_GreaterEqual;
		}

		WGPUCullMode ToCullMode(CullMode cull) {
			switch (cull) {
			case CullMode::Front:
				return WGPUCullMode_Front;
			case CullMode::Off:
				return WGPUCullMode_None;
			case CullMode::Back:
			case CullMode::Count:
				break;
			}
			return WGPUCullMode_Back;
		}

		bool ToBlend(BlendMode mode, WGPUBlendState& out) {
			auto component = [](WGPUBlendFactor source, WGPUBlendFactor destination) {
				WGPUBlendComponent result = WGPU_BLEND_COMPONENT_INIT;
				result.operation = WGPUBlendOperation_Add;
				result.srcFactor = source;
				result.dstFactor = destination;
				return result;
			};
			switch (mode) {
			case BlendMode::Alpha:
				out.color = component(WGPUBlendFactor_SrcAlpha, WGPUBlendFactor_OneMinusSrcAlpha);
				out.alpha = component(WGPUBlendFactor_One, WGPUBlendFactor_OneMinusSrcAlpha);
				return true;
			case BlendMode::Additive:
				out.color = component(WGPUBlendFactor_SrcAlpha, WGPUBlendFactor_One);
				out.alpha = component(WGPUBlendFactor_Zero, WGPUBlendFactor_One);
				return true;
			case BlendMode::Premultiplied:
				out.color = component(WGPUBlendFactor_One, WGPUBlendFactor_OneMinusSrcAlpha);
				out.alpha = component(WGPUBlendFactor_One, WGPUBlendFactor_OneMinusSrcAlpha);
				return true;
			case BlendMode::Multiply:
				out.color = component(WGPUBlendFactor_Dst, WGPUBlendFactor_Zero);
				out.alpha = component(WGPUBlendFactor_DstAlpha, WGPUBlendFactor_Zero);
				return true;
			case BlendMode::Opaque:
			case BlendMode::Count:
				break;
			}
			return false;
		}

		WGPUShaderModule MakeModule(DeviceImpl& impl, std::string_view code, const char* name) {
			WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
			source.code = ToStringView(code);
			WGPUShaderModuleDescriptor desc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
			desc.nextInChain = &source.chain;
			desc.label = ToStringView(name);
			return wgpuDeviceCreateShaderModule(impl.device, &desc);
		}

		void ReleasePipelineObjects(PipelineResource& resource) {
			for (PipelineVariant& variant : resource.variants) {
				wgpuRenderPipelineRelease(variant.pipeline);
			}
			resource.variants.clear();
			if (resource.computePipeline) {
				wgpuComputePipelineRelease(resource.computePipeline);
			}
			for (WGPUShaderModule module : {resource.vertexModule, resource.pixelModule, resource.computeModule}) {
				if (module) {
					wgpuShaderModuleRelease(module);
				}
			}
			if (resource.layout) {
				wgpuPipelineLayoutRelease(resource.layout);
			}
			resource.computePipeline = nullptr;
			resource.vertexModule = nullptr;
			resource.pixelModule = nullptr;
			resource.computeModule = nullptr;
			resource.layout = nullptr;
		}

	} // anonymous namespace

	WGPURenderPipeline DeviceImpl::RenderVariant(PipelineResource& pipeline, FrontFace face, f32 biasConstant, f32 biasSlope) {
		for (const PipelineVariant& variant : pipeline.variants) {
			if (variant.face == face && variant.biasConstant == biasConstant && variant.biasSlope == biasSlope) {
				return variant.pipeline;
			}
		}
		if (lost || !pipeline.vertexModule || !pipeline.layout) {
			return nullptr;
		}
		const bool triangles = pipeline.topology == PrimitiveTopology::TriangleList;

		Vector<WGPUConstantEntry> constants{GetMemoryResource(MemTag::Graphics)};
		for (size_t i = 0; i < pipeline.constantKeys.size(); ++i) {
			WGPUConstantEntry constant = WGPU_CONSTANT_ENTRY_INIT;
			constant.key = ToStringView(pipeline.constantKeys[i]);
			constant.value = static_cast<double>(pipeline.constantValues[i]);
			constants.push_back(constant);
		}

		WGPUBlendState blends[MAX_COLOR_ATTACHMENTS] = {};
		WGPUColorTargetState targets[MAX_COLOR_ATTACHMENTS] = {};
		for (u32 i = 0; i < pipeline.colorFormatCount; ++i) {
			targets[i] = WGPU_COLOR_TARGET_STATE_INIT;
			targets[i].format = ToWebGPUFormat(pipeline.colorFormats[i]);
			targets[i].writeMask = WGPUColorWriteMask_All;
			if (ToBlend(pipeline.blend, blends[i])) {
				targets[i].blend = &blends[i];
			}
		}
		WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
		fragment.module = pipeline.pixelModule;
		fragment.entryPoint = ToStringView("PSMain");
		fragment.constantCount = constants.size();
		fragment.constants = constants.data();
		fragment.targetCount = pipeline.colorFormatCount;
		fragment.targets = targets;

		WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
		depth.format = WGPUTextureFormat_Depth32Float;
		depth.depthWriteEnabled = pipeline.depth == DepthMode::TestWrite ? WGPUOptionalBool_True : WGPUOptionalBool_False;
		depth.depthCompare = pipeline.depth == DepthMode::Off ? WGPUCompareFunction_Always : ToCompare(pipeline.depthCompare);
		depth.depthBias = triangles ? static_cast<i32>(std::lround(biasConstant)) : 0;
		depth.depthBiasSlopeScale = triangles ? biasSlope : 0.0f;

		WGPURenderPipelineDescriptor desc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
		desc.label = ToStringView(pipeline.debugName);
		desc.layout = pipeline.layout;
		desc.vertex.module = pipeline.vertexModule;
		desc.vertex.entryPoint = ToStringView("VSMain");
		desc.primitive.topology = pipeline.topology == PrimitiveTopology::LineList	  ? WGPUPrimitiveTopology_LineList
								  : pipeline.topology == PrimitiveTopology::PointList ? WGPUPrimitiveTopology_PointList
																					  : WGPUPrimitiveTopology_TriangleList;
		desc.primitive.frontFace = face == FrontFace::CounterClockwise ? WGPUFrontFace_CCW : WGPUFrontFace_CW;
		desc.primitive.cullMode = ToCullMode(pipeline.cull);
		desc.depthStencil = pipeline.depthFormat != Format::Unknown ? &depth : nullptr;
		desc.multisample.count = pipeline.samples;
		desc.fragment = pipeline.pixelModule ? &fragment : nullptr;

		PushErrorScope(true);
		WGPURenderPipeline created = wgpuDeviceCreateRenderPipeline(device, &desc);
		if (!PopErrorScope("CreateGraphicsPipeline", pipeline.debugName, true) || !created) {
			if (created) {
				wgpuRenderPipelineRelease(created);
			}
			return nullptr;
		}
		pipeline.variants.push_back({face, biasConstant, biasSlope, created});
		return created;
	}

	PipelineHandle Device::CreateGraphicsPipeline(const GraphicsPipelineDesc& desc) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		if (!CheckGraphicsPipelineDesc(desc)) {
			return {};
		}
		const char* name = DebugNameOf(desc.debugName);
		if (desc.fill == FillMode::Wireframe) {
			SLT_LOG_ERROR("Graphics", "CreateGraphicsPipeline: '{}' asks for a wireframe fill (a WebGPU device has none)", name);
			return {};
		}
		const u32 samples = std::max(1u, desc.samples);
		if (samples != 1 && samples != 4) {
			SLT_LOG_ERROR("Graphics", "CreateGraphicsPipeline: '{}' asks for {}x multisampling (a WebGPU device takes 1 or 4)", name, samples);
			return {};
		}
		if (impl->lost) {
			return {};
		}
		const bool depthOnly = desc.pixelCode.empty();
		if (IsSpirv(desc.vertexCode) || (!depthOnly && IsSpirv(desc.pixelCode))) {
			SLT_LOG_ERROR("Graphics", "CreateGraphicsPipeline: '{}' has SPIR-V stages (a WebGPU device takes WGSL)", name);
			return {};
		}

		ShaderInterface merged;
		Vector<u32> pixelOverrides{GetMemoryResource(MemTag::Graphics)};
		str error;
		for (const auto& [code, stage] : {std::pair{desc.vertexCode, WGPUShaderStage_Vertex}, std::pair{desc.pixelCode, WGPUShaderStage_Fragment}}) {
			if (code.empty()) {
				continue;
			}
			ShaderInterface scanned;
			if (!ScanWGSL(TextOf(code), stage, scanned, error) || !MergeInterface(scanned, merged, error)) {
				SLT_LOG_ERROR("Graphics", "CreateGraphicsPipeline: '{}' declares {}", name, error);
				return {};
			}
			if (stage == WGPUShaderStage_Fragment) {
				pixelOverrides = scanned.overrides;
			}
		}

		PipelineResource created;
		created.debugName = name;
		created.setCount = CountDeclaredSets(desc.bindings);
		created.pushConstantSize = desc.pushConstantSize;
		created.blend = desc.blend;
		created.depth = desc.depth;
		created.depthCompare = desc.depthCompare;
		created.cull = desc.cull;
		created.topology = desc.topology;
		for (u32 i = 0; i < desc.colorFormatCount; ++i) {
			created.colorFormats[i] = desc.colorFormats[i];
		}
		created.colorFormatCount = desc.colorFormatCount;
		created.depthFormat = desc.depthFormat;
		created.samples = samples;
		created.dynamicDepthBias = desc.dynamicDepthBias;
		created.depthBiasConstant = desc.dynamicDepthBias ? 0.0f : desc.depthBiasConstant;
		created.depthBiasSlope = desc.dynamicDepthBias ? 0.0f : desc.depthBiasSlope;
		for (const SpecializationConstant& constant : desc.pixelConstants) {
			if (std::find(pixelOverrides.begin(), pixelOverrides.end(), constant.id) != pixelOverrides.end()) {
				created.constantKeys.push_back(std::format("{}", constant.id));
				created.constantValues.push_back(constant.value);
			}
		}
		if (!impl->BuildPipelineLayout(merged, false, created, name)) {
			ReleasePipelineObjects(created);
			return {};
		}
		impl->PushErrorScope(true);
		created.vertexModule = MakeModule(*impl, TextOf(desc.vertexCode), name);
		created.pixelModule = depthOnly ? nullptr : MakeModule(*impl, TextOf(desc.pixelCode), name);
		const bool modules = impl->PopErrorScope("CreateGraphicsPipeline", name, true);
		if (!modules || !created.vertexModule || (!depthOnly && !created.pixelModule)) {
			if (modules) {
				SLT_LOG_ERROR("Graphics", "CreateGraphicsPipeline: shader module creation failed ('{}')", name);
			}
			ReleasePipelineObjects(created);
			return {};
		}
		if (!impl->RenderVariant(created, FrontFace::Clockwise, created.depthBiasConstant, created.depthBiasSlope)) {
			ReleasePipelineObjects(created);
			return {};
		}

		auto [index, generation] = impl->pipelines.Acquire();
		impl->pipelines.slots[index].resource = std::move(created);
		return PipelineHandle{index, generation};
	}

	PipelineHandle Device::CreateComputePipeline(const ComputePipelineDesc& desc) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		if (!CheckComputePipelineDesc(desc)) {
			return {};
		}
		const char* name = DebugNameOf(desc.debugName);
		if (impl->lost) {
			return {};
		}
		if (IsSpirv(desc.code)) {
			SLT_LOG_ERROR("Graphics", "CreateComputePipeline: '{}' is SPIR-V (a WebGPU device takes WGSL)", name);
			return {};
		}
		ShaderInterface scanned;
		str error;
		if (!ScanWGSL(TextOf(desc.code), WGPUShaderStage_Compute, scanned, error)) {
			SLT_LOG_ERROR("Graphics", "CreateComputePipeline: '{}' declares {}", name, error);
			return {};
		}

		PipelineResource created;
		created.compute = true;
		created.debugName = name;
		created.setCount = CountDeclaredSets(desc.bindings);
		created.pushConstantSize = desc.pushConstantSize;
		for (const DescriptorBindingDesc& binding : desc.bindings) {
			if (binding.type != DescriptorType::StorageBuffer || binding.set == TABLE_SET) {
				continue;
			}
			if (binding.set >= BASES_SETS || binding.binding >= BASES_PER_SET) {
				SLT_LOG_ERROR("Graphics", "CreateComputePipeline: '{}' declares a buffer at set {} binding {} (a WebGPU kernel takes sets 0-{}, bindings 0-{})",
							  name, binding.set, binding.binding, BASES_SETS - 1, BASES_PER_SET - 1);
				return {};
			}
			created.bindings.Add({binding.set, binding.binding, binding.type, ShaderStage::Compute});
		}
		if (!impl->BuildPipelineLayout(scanned, true, created, name)) {
			ReleasePipelineObjects(created);
			return {};
		}
		impl->PushErrorScope(true);
		created.computeModule = MakeModule(*impl, TextOf(desc.code), name);
		WGPUComputePipelineDescriptor pipelineDesc = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
		pipelineDesc.label = ToStringView(name);
		pipelineDesc.layout = created.layout;
		pipelineDesc.compute.module = created.computeModule;
		pipelineDesc.compute.entryPoint = ToStringView("CSMain");
		created.computePipeline = created.computeModule ? wgpuDeviceCreateComputePipeline(impl->device, &pipelineDesc) : nullptr;
		if (!impl->PopErrorScope("CreateComputePipeline", name, true) || !created.computePipeline) {
			ReleasePipelineObjects(created);
			return {};
		}

		auto [index, generation] = impl->pipelines.Acquire();
		impl->pipelines.slots[index].resource = std::move(created);
		return PipelineHandle{index, generation};
	}

	void Device::DestroyResource(PipelineHandle handle) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		PipelineResource* resource = impl->pipelines.Resolve(handle);
		if (!resource) {
			if (handle.IsValid()) {
				SLT_LOG_WARN("Graphics", "DestroyResource: stale pipeline handle ({}, gen {})", handle.index, handle.generation);
			}
			return;
		}
		DeletionQueue& queue = impl->DeletionQueueForDestroy();
		for (PipelineVariant& variant : resource->variants) {
			queue.renderPipelines.push_back(variant.pipeline);
		}
		if (resource->computePipeline) {
			queue.computePipelines.push_back(resource->computePipeline);
		}
		for (WGPUShaderModule module : {resource->vertexModule, resource->pixelModule, resource->computeModule}) {
			if (module) {
				queue.modules.push_back(module);
			}
		}
		if (resource->layout) {
			queue.layouts.push_back(resource->layout);
		}
		*resource = PipelineResource{};
		impl->pipelines.Release(handle.index);
	}

} // namespace Shalltear::RHI
