#include "Graphics/Metal/MetalInternal.h"
#include "Graphics/RHIValidation.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string_view>

namespace Shalltear::RHI {

	namespace {

		constexpr u32 PIPELINE_CACHE_MAGIC = 0x434D4C53u; // "SLMC"
		constexpr u32 PIPELINE_CACHE_VERSION = 4;

		struct PipelineCacheHeader {
			u32 magic = PIPELINE_CACHE_MAGIC;
			u32 version = PIPELINE_CACHE_VERSION;
			u64 registryId = 0;
		};

		str MakeTempArchivePath() {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			const auto path = std::filesystem::temp_directory_path() /
							  ("shalltear_mtl_cache_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)) + ".metallib");
			return path.generic_string();
		}

		struct SpecTypeEntry {
			u32 id = 0;
			char type = 'u';
		};

		struct ReadBindingEntry {
			u32 set = 0;
			u32 binding = 0;
			TextureDimension dimension = TextureDimension::Texture2D;
			bool integer = false;
			bool multisampled = false;
		};

		struct ParsedMSLHeader {
			str entry;
			MTLSize threadGroupSize = MTLSizeMake(1, 1, 1);
			SpecTypeEntry specTypes[MAX_SPECIALIZATION_CONSTANTS]{};
			u32 specTypeCount = 0;
			bool hasReads = false;
			Vector<ReadBindingEntry> reads{GetMemoryResource(MemTag::Graphics)};
		};

		bool ParseU32(std::string_view token, u32& out) {
			if (token.empty()) {
				return false;
			}
			const auto [ptr, ec] = std::from_chars(token.data(), token.data() + token.size(), out);
			return ec == std::errc{} && ptr == token.data() + token.size();
		}

		ParsedMSLHeader ParseMSLHeader(std::span<const u8> code, const char* defaultEntry) {
			ParsedMSLHeader info;
			info.entry = defaultEntry;
			const std::string_view text(reinterpret_cast<const char*>(code.data()), code.size());
			constexpr std::string_view PREFIX = "// slt-msl ";
			if (!text.starts_with(PREFIX)) {
				return info;
			}
			const size_t eol = text.find('\n');
			std::string_view line = text.substr(PREFIX.size(), eol == std::string_view::npos ? text.size() - PREFIX.size() : eol - PREFIX.size());
			if (!line.empty() && line.back() == '\r') {
				line.remove_suffix(1);
			}

			size_t pos = 0;
			while (pos < line.size()) {
				while (pos < line.size() && line[pos] == ' ') {
					++pos;
				}
				const size_t next = line.find(' ', pos);
				const std::string_view field = line.substr(pos, next == std::string_view::npos ? line.size() - pos : next - pos);
				pos = next == std::string_view::npos ? line.size() : next + 1;

				if (field.starts_with("entry=")) {
					info.entry = str(field.substr(6));
				} else if (field.starts_with("tg=")) {
					const std::string_view dims = field.substr(3);
					const size_t c1 = dims.find(',');
					const size_t c2 = c1 == std::string_view::npos ? std::string_view::npos : dims.find(',', c1 + 1);
					u32 x = 1;
					u32 y = 1;
					u32 z = 1;
					if (c1 != std::string_view::npos && c2 != std::string_view::npos &&
						ParseU32(dims.substr(0, c1), x) && ParseU32(dims.substr(c1 + 1, c2 - c1 - 1), y) &&
						ParseU32(dims.substr(c2 + 1), z)) {
						info.threadGroupSize = MTLSizeMake(std::max(1u, x), std::max(1u, y), std::max(1u, z));
					}
				} else if (field.starts_with("spec=")) {
					std::string_view list = field.substr(5);
					while (!list.empty() && info.specTypeCount < MAX_SPECIALIZATION_CONSTANTS) {
						const size_t comma = list.find(',');
						const std::string_view item = comma == std::string_view::npos ? list : list.substr(0, comma);
						const size_t colon = item.find(':');
						u32 id = 0;
						if (colon != std::string_view::npos && colon + 1 < item.size() && ParseU32(item.substr(0, colon), id)) {
							info.specTypes[info.specTypeCount++] = {id, item[colon + 1]};
						}
						if (comma == std::string_view::npos) {
							break;
						}
						list.remove_prefix(comma + 1);
					}
				} else if (field.starts_with("reads=")) {
					info.hasReads = true;
					std::string_view list = field.substr(6);
					while (!list.empty()) {
						const size_t comma = list.find(',');
						const std::string_view item = comma == std::string_view::npos ? list : list.substr(0, comma);
						const size_t colon = item.find(':');
						const size_t flagsColon = colon == std::string_view::npos ? std::string_view::npos : item.find(':', colon + 1);
						const std::string_view bindingPart = colon == std::string_view::npos
																 ? std::string_view{}
																 : item.substr(colon + 1, flagsColon == std::string_view::npos ? item.size() - colon - 1
																															   : flagsColon - colon - 1);
						u32 set = 0;
						u32 binding = 0;
						if (colon != std::string_view::npos && ParseU32(item.substr(0, colon), set) && ParseU32(bindingPart, binding)) {
							ReadBindingEntry entry{set, binding};
							if (flagsColon != std::string_view::npos) {
								for (char ch : item.substr(flagsColon + 1)) {
									switch (ch) {
									case '2':
										entry.dimension = TextureDimension::Texture2D;
										break;
									case 'a':
										entry.dimension = TextureDimension::Texture2DArray;
										break;
									case 'c':
										entry.dimension = TextureDimension::Cube;
										break;
									case 'C':
										entry.dimension = TextureDimension::CubeArray;
										break;
									case '3':
										entry.dimension = TextureDimension::Texture3D;
										break;
									case 'i':
										entry.integer = true;
										break;
									case 'm':
										entry.multisampled = true;
										break;
									default:
										break;
									}
								}
							}
							info.reads.push_back(entry);
						}
						if (comma == std::string_view::npos) {
							break;
						}
						list.remove_prefix(comma + 1);
					}
				}
			}
			return info;
		}

		id<MTLFunction> CompileMetalFunction(id<MTLDevice> device, std::span<const u8> code, const ParsedMSLHeader& header,
											 std::span<const SpecializationConstant> constants, const char* debugName) {
			if (code.empty()) {
				return nil;
			}
			NSString* source = [[NSString alloc] initWithBytes:code.data() length:code.size() encoding:NSUTF8StringEncoding];
			if (!source) {
				SLT_LOG_ERROR("Graphics", "Metal shader source isn't valid UTF-8 ('{}')", DebugNameOf(debugName));
				return nil;
			}
			MTLCompileOptions* options = [[MTLCompileOptions alloc] init];
			options.languageVersion = MTLLanguageVersion3_1;
			if (@available(macOS 15.0, iOS 18.0, *)) {
				// relaxed keeps NaN/Inf semantics intact while enabling FMA and algebraic fusion
				options.mathMode = MTLMathModeRelaxed;
				options.mathFloatingPointFunctions = MTLMathFloatingPointFunctionsFast;
			} else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
				options.fastMathEnabled = YES;
#pragma clang diagnostic pop
			}

			NSError* error = nil;
			id<MTLLibrary> library = [device newLibraryWithSource:source options:options error:&error];
			if (!library) {
				SLT_LOG_ERROR("Graphics", "Metal shader compile failed ('{}'): {}", DebugNameOf(debugName),
							  error ? error.localizedDescription.UTF8String : "unknown error");
				return nil;
			}

			NSString* entryName = [NSString stringWithUTF8String:header.entry.c_str()];
			if (header.specTypeCount == 0) {
				id<MTLFunction> fn = [library newFunctionWithName:entryName];
				if (!fn) {
					SLT_LOG_ERROR("Graphics", "Metal entry point '{}' not found ('{}')", header.entry, DebugNameOf(debugName));
				}
				return fn;
			}

			MTLFunctionConstantValues* values = [[MTLFunctionConstantValues alloc] init];
			for (const SpecializationConstant& sc : constants) {
				char type = 0;
				for (u32 i = 0; i < header.specTypeCount; ++i) {
					if (header.specTypes[i].id == sc.id) {
						type = header.specTypes[i].type;
						break;
					}
				}
				if (type == 0) {
					continue;
				}
				if (type == 'b') {
					const bool bval = sc.value != 0;
					[values setConstantValue:&bval type:MTLDataTypeBool atIndex:sc.id];
				} else if (type == 'i') {
					const i32 ival = static_cast<i32>(sc.value);
					[values setConstantValue:&ival type:MTLDataTypeInt atIndex:sc.id];
				} else if (type == 'f') {
					f32 fval = 0.0f;
					std::memcpy(&fval, &sc.value, sizeof(fval));
					[values setConstantValue:&fval type:MTLDataTypeFloat atIndex:sc.id];
				} else {
					[values setConstantValue:&sc.value type:MTLDataTypeUInt atIndex:sc.id];
				}
			}

			id<MTLFunction> fn = [library newFunctionWithName:entryName constantValues:values error:&error];
			if (!fn) {
				SLT_LOG_ERROR("Graphics", "Metal specialized entry '{}' failed ('{}'): {}", header.entry, DebugNameOf(debugName),
							  error ? error.localizedDescription.UTF8String : "unknown error");
			}
			return fn;
		}

		MTLCompareFunction ToMetalCompare(DepthCompare compare) {
			switch (compare) {
			case DepthCompare::Nearer:
				return MTLCompareFunctionGreater;
			case DepthCompare::Farther:
				return MTLCompareFunctionLess;
			case DepthCompare::FartherOrEqual:
				return MTLCompareFunctionLessEqual;
			case DepthCompare::Equal:
				return MTLCompareFunctionEqual;
			case DepthCompare::NotEqual:
				return MTLCompareFunctionNotEqual;
			case DepthCompare::Always:
				return MTLCompareFunctionAlways;
			case DepthCompare::NearerOrEqual:
			case DepthCompare::Count:
				break;
			}
			return MTLCompareFunctionGreaterEqual;
		}

		void ConfigureBlend(MTLRenderPipelineColorAttachmentDescriptor* attachment, BlendMode blend) {
			attachment.writeMask = MTLColorWriteMaskAll;
			switch (blend) {
			case BlendMode::Opaque:
			case BlendMode::Count:
				attachment.blendingEnabled = NO;
				break;
			case BlendMode::Alpha:
				attachment.blendingEnabled = YES;
				attachment.sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
				attachment.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
				attachment.rgbBlendOperation = MTLBlendOperationAdd;
				attachment.sourceAlphaBlendFactor = MTLBlendFactorOne;
				attachment.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
				attachment.alphaBlendOperation = MTLBlendOperationAdd;
				break;
			case BlendMode::Additive:
				attachment.blendingEnabled = YES;
				attachment.sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
				attachment.destinationRGBBlendFactor = MTLBlendFactorOne;
				attachment.rgbBlendOperation = MTLBlendOperationAdd;
				attachment.sourceAlphaBlendFactor = MTLBlendFactorZero;
				attachment.destinationAlphaBlendFactor = MTLBlendFactorOne;
				attachment.alphaBlendOperation = MTLBlendOperationAdd;
				break;
			case BlendMode::Premultiplied:
				attachment.blendingEnabled = YES;
				attachment.sourceRGBBlendFactor = MTLBlendFactorOne;
				attachment.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
				attachment.rgbBlendOperation = MTLBlendOperationAdd;
				attachment.sourceAlphaBlendFactor = MTLBlendFactorOne;
				attachment.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
				attachment.alphaBlendOperation = MTLBlendOperationAdd;
				break;
			case BlendMode::Multiply:
				attachment.blendingEnabled = YES;
				attachment.sourceRGBBlendFactor = MTLBlendFactorDestinationColor;
				attachment.destinationRGBBlendFactor = MTLBlendFactorZero;
				attachment.rgbBlendOperation = MTLBlendOperationAdd;
				attachment.sourceAlphaBlendFactor = MTLBlendFactorDestinationAlpha;
				attachment.destinationAlphaBlendFactor = MTLBlendFactorZero;
				attachment.alphaBlendOperation = MTLBlendOperationAdd;
				break;
			}
		}

		MTLPrimitiveType ToMetalPrimitive(PrimitiveTopology topology) {
			switch (topology) {
			case PrimitiveTopology::LineList:
				return MTLPrimitiveTypeLine;
			case PrimitiveTopology::PointList:
				return MTLPrimitiveTypePoint;
			case PrimitiveTopology::TriangleList:
				break;
			}
			return MTLPrimitiveTypeTriangle;
		}

		MTLCullMode ToMetalCull(CullMode cull) {
			switch (cull) {
			case CullMode::Front:
				return MTLCullModeFront;
			case CullMode::Off:
				return MTLCullModeNone;
			case CullMode::Back:
			case CullMode::Count:
				break;
			}
			return MTLCullModeBack;
		}

		bool CollectMetalBindings(std::span<const DescriptorBindingDesc> declared, const ParsedMSLHeader& first, const ParsedMSLHeader* second,
								  const char* call, const char* name, PipelineBindings& out) {
			const bool hasAnyReads = first.hasReads || (second && second->hasReads);
			auto addFromHeader = [&](const ParsedMSLHeader& header, ShaderStage stage) {
				if (!header.hasReads) {
					for (const DescriptorBindingDesc& binding : declared) {
						out.Add({binding.set, binding.binding, binding.type, binding.stages, TextureDimension::Texture2D, false, false});
					}
					return true;
				}
				for (const ReadBindingEntry& read : header.reads) {
					const auto desc = std::find_if(declared.begin(), declared.end(), [&read](const DescriptorBindingDesc& candidate) {
						return candidate.set == read.set && candidate.binding == read.binding;
					});
					if (desc == declared.end()) {
						SLT_LOG_ERROR("Graphics", "{}: '{}' reads set {} binding {} (not in its bindings)", call, name, read.set, read.binding);
						return false;
					}
					out.Add({read.set, read.binding, desc->type, stage, read.dimension, read.integer, read.multisampled});
				}
				return true;
			};
			if (!hasAnyReads) {
				for (const DescriptorBindingDesc& binding : declared) {
					out.Add({binding.set, binding.binding, binding.type, binding.stages, TextureDimension::Texture2D, false, false});
				}
			} else {
				if (!addFromHeader(first, second ? ShaderStage::Vertex : ShaderStage::Compute)) {
					return false;
				}
				if (second && !addFromHeader(*second, ShaderStage::Pixel)) {
					return false;
				}
			}
			return out.Index(call, name);
		}

		u64 HashSetLayout(std::span<const PipelineBinding> setBindings) {
			if (setBindings.empty()) {
				return 0;
			}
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
			return hash;
		}

		void AdoptMetalBindings(PipelineResource& resource, std::span<const DescriptorBindingDesc> declared, PipelineBindings&& bindings,
								const char* name) {
			resource.setCount = bindings.CountSets();
			resource.declaredSets = CountDeclaredSets(declared);
			resource.bindsTable = resource.setCount > TABLE_SET;
			for (u32 s = 0; s < TABLE_SET; ++s) {
				resource.setLayoutHash[s] = HashSetLayout(bindings.OfSet(s));
			}
			resource.bindings = std::move(bindings);
			resource.skipWarned = false;
			resource.debugName = name;
		}

		bool ValidateBindingSets(std::span<const DescriptorBindingDesc> bindings) {
			for (const DescriptorBindingDesc& binding : bindings) {
				if (binding.set >= MAX_DESCRIPTOR_SETS) {
					return false;
				}
			}
			return true;
		}

#if TARGET_OS_SIMULATOR
		void PopulateTier1Encoders(id<MTLFunction> fn, NSArray<id<MTLBinding>>* bindings, __strong id<MTLArgumentEncoder>* out) {
			if (!fn || !bindings) {
				return;
			}
			for (id<MTLBinding> binding in bindings) {
				if (binding.type != MTLBindingTypeBuffer || binding.index >= TABLE_SET) {
					continue;
				}
				if ([binding conformsToProtocol:@protocol(MTLBufferBinding)]) {
					id<MTLBufferBinding> bufBinding = static_cast<id<MTLBufferBinding>>(binding);
					if (bufBinding.bufferStructType != nil) {
						out[binding.index] = [fn newArgumentEncoderWithBufferIndex:binding.index];
					}
				}
			}
		}
#endif

	} // anonymous namespace

	id<MTLRenderPipelineState> DeviceImpl::DepthClearPipeline(Format depthFormat, u32 samples) {
		if (lost || !device || depthFormat == Format::Unknown) {
			return nil;
		}
		for (const DepthClearEntry& entry : depthClearPipelines) {
			if (entry.format == depthFormat && entry.samples == samples) {
				return entry.pipeline;
			}
		}
		@autoreleasepool {
			if (!depthClearState) {
				MTLDepthStencilDescriptor* dsDesc = [[MTLDepthStencilDescriptor alloc] init];
				dsDesc.depthCompareFunction = MTLCompareFunctionAlways;
				dsDesc.depthWriteEnabled = YES;
				depthClearState = [device newDepthStencilStateWithDescriptor:dsDesc];
			}
			static NSString* const ClearSource = @R"(
#include <metal_stdlib>
using namespace metal;
vertex float4 ShalltearDepthClearVS(uint id [[vertex_id]]) {
	float2 uv = float2((id << 1) & 2, id & 2);
	return float4(uv * 2.0 - 1.0, 0.0, 1.0);
}
)";
			MTLCompileOptions* options = [[MTLCompileOptions alloc] init];
			options.languageVersion = MTLLanguageVersion3_1;
			NSError* error = nil;
			id<MTLLibrary> library = [device newLibraryWithSource:ClearSource options:options error:&error];
			if (!library) {
				SLT_LOG_ERROR("Graphics", "Metal ClearDepth shader compile failed: {}",
							  error ? error.localizedDescription.UTF8String : "unknown error");
				return nil;
			}
			id<MTLFunction> vertexFn = [library newFunctionWithName:@"ShalltearDepthClearVS"];
			if (!vertexFn) {
				return nil;
			}
			MTLRenderPipelineDescriptor* psoDesc = [[MTLRenderPipelineDescriptor alloc] init];
			psoDesc.label = @"ShalltearDepthClear";
			psoDesc.vertexFunction = vertexFn;
			psoDesc.fragmentFunction = nil;
			psoDesc.rasterSampleCount = static_cast<NSUInteger>(samples);
			psoDesc.depthAttachmentPixelFormat = ToMetalPixelFormat(depthFormat);
			id<MTLRenderPipelineState> pipeline = [device newRenderPipelineStateWithDescriptor:psoDesc error:&error];
			if (!pipeline) {
				SLT_LOG_ERROR("Graphics", "Metal ClearDepth pipeline creation failed: {}",
							  error ? error.localizedDescription.UTF8String : "unknown error");
				return nil;
			}
			depthClearPipelines.push_back({depthFormat, samples, pipeline});
			return pipeline;
		}
	}

	PipelineHandle Device::CreateGraphicsPipeline(const GraphicsPipelineDesc& desc) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		if (!CheckGraphicsPipelineDesc(desc)) {
			return {};
		}
		if (!ValidateBindingSets(desc.bindings)) {
			SLT_LOG_ERROR("Graphics", "CreateGraphicsPipeline: set idx exceeds the set-{} convention", MAX_DESCRIPTOR_SETS - 1);
			return {};
		}
		if (impl->lost) {
			return {};
		}

		@autoreleasepool {
			const bool depthOnly = desc.pixelCode.empty();
			const ParsedMSLHeader vertexHeader = ParseMSLHeader(desc.vertexCode, "VSMain");
			ParsedMSLHeader pixelHeader;
			if (!depthOnly) {
				pixelHeader = ParseMSLHeader(desc.pixelCode, "PSMain");
			}
			PipelineBindings bindings;
			if (!CollectMetalBindings(desc.bindings, vertexHeader, depthOnly ? nullptr : &pixelHeader, "CreateGraphicsPipeline",
									  DebugNameOf(desc.debugName), bindings)) {
				return {};
			}
			id<MTLFunction> vertexFn = CompileMetalFunction(impl->device, desc.vertexCode, vertexHeader, {}, desc.debugName);
			if (!vertexFn) {
				return {};
			}

			id<MTLFunction> fragmentFn = nil;
			if (!depthOnly) {
				fragmentFn = CompileMetalFunction(impl->device, desc.pixelCode, pixelHeader, desc.pixelConstants, desc.debugName);
				if (!fragmentFn) {
					return {};
				}
			}

			MTLRenderPipelineDescriptor* psoDesc = [[MTLRenderPipelineDescriptor alloc] init];
			if (desc.debugName) {
				psoDesc.label = [NSString stringWithUTF8String:desc.debugName];
			}
			psoDesc.vertexFunction = vertexFn;
			psoDesc.fragmentFunction = fragmentFn;
			psoDesc.rasterSampleCount = static_cast<NSUInteger>(desc.samples);
			for (u32 i = 0; i < desc.colorFormatCount; ++i) {
				const MTLPixelFormat fmt = ToMetalPixelFormat(desc.colorFormats[i]);
				if (fmt == MTLPixelFormatInvalid) {
					SLT_LOG_ERROR("Graphics", "CreateGraphicsPipeline: invalid color format ({})", DebugNameOf(desc.debugName));
					return {};
				}
				psoDesc.colorAttachments[i].pixelFormat = fmt;
				ConfigureBlend(psoDesc.colorAttachments[i], desc.blend);
			}
			if (desc.depthFormat != Format::Unknown) {
				psoDesc.depthAttachmentPixelFormat = ToMetalPixelFormat(desc.depthFormat);
			}
			if (impl->binaryArchive) {
				psoDesc.binaryArchives = @[ impl->binaryArchive ];
			}

			NSError* error = nil;
			id<MTLRenderPipelineState> renderState = nil;
#if TARGET_OS_SIMULATOR
			MTLRenderPipelineReflection* reflection = nil;
			if (!impl->supportsTier2ArgumentBuffers) {
				renderState = [impl->device newRenderPipelineStateWithDescriptor:psoDesc
																		 options:MTLPipelineOptionBindingInfo
																	  reflection:&reflection
																		   error:&error];
			} else
#endif
			{
				renderState = [impl->device newRenderPipelineStateWithDescriptor:psoDesc error:&error];
			}
			if (!renderState) {
				SLT_LOG_ERROR("Graphics", "CreateGraphicsPipeline failed ({}): {}", DebugNameOf(desc.debugName),
							  error ? error.localizedDescription.UTF8String : "unknown error");
				return {};
			}
			if (impl->binaryArchive) {
				if ([impl->binaryArchive addRenderPipelineFunctionsWithDescriptor:psoDesc error:nil]) {
					impl->binaryArchiveHasEntries = true;
					impl->binaryArchiveDirty = true;
				}
			}

			MTLDepthStencilDescriptor* dsDesc = [[MTLDepthStencilDescriptor alloc] init];
			if (desc.depth == DepthMode::Off || desc.depthFormat == Format::Unknown) {
				dsDesc.depthCompareFunction = MTLCompareFunctionAlways;
				dsDesc.depthWriteEnabled = NO;
			} else {
				dsDesc.depthCompareFunction = ToMetalCompare(desc.depthCompare);
				dsDesc.depthWriteEnabled = desc.depth == DepthMode::TestWrite ? YES : NO;
			}
			id<MTLDepthStencilState> depthStencilState = [impl->device newDepthStencilStateWithDescriptor:dsDesc];

			auto [index, generation] = impl->pipelines.Acquire();
			PipelineResource& resource = impl->pipelines.slots[index].resource;
			resource.renderState = renderState;
			resource.depthStencilState = depthStencilState;
			resource.primitiveType = ToMetalPrimitive(desc.topology);
			resource.cullMode = ToMetalCull(desc.cull);
			resource.fillMode = desc.fill == FillMode::Wireframe ? MTLTriangleFillModeLines : MTLTriangleFillModeFill;
			resource.depthBiasConstant = desc.depthBiasConstant;
			resource.depthBiasSlope = desc.depthBiasSlope;
			resource.dynamicDepthBias = desc.dynamicDepthBias;
			resource.isCompute = false;
			resource.pushConstantSize = desc.pushConstantSize;
			resource.colorFormatCount = desc.colorFormatCount;
			for (u32 i = 0; i < desc.colorFormatCount; ++i) {
				resource.colorFormats[i] = desc.colorFormats[i];
			}
			resource.depthFormat = desc.depthFormat;
			resource.samples = desc.samples;
#if TARGET_OS_SIMULATOR
			if (!impl->supportsTier2ArgumentBuffers && reflection) {
				PopulateTier1Encoders(vertexFn, reflection.vertexBindings, resource.vertexArgEncoders);
				PopulateTier1Encoders(fragmentFn, reflection.fragmentBindings, resource.fragmentArgEncoders);
			}
#endif
			AdoptMetalBindings(resource, desc.bindings, std::move(bindings), DebugNameOf(desc.debugName));
			return PipelineHandle{index, generation};
		}
	}

	PipelineHandle Device::CreateComputePipeline(const ComputePipelineDesc& desc) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		if (!CheckComputePipelineDesc(desc)) {
			return {};
		}
		if (!ValidateBindingSets(desc.bindings)) {
			SLT_LOG_ERROR("Graphics", "CreateComputePipeline: set idx exceeds the set-{} convention", MAX_DESCRIPTOR_SETS - 1);
			return {};
		}
		if (impl->lost) {
			return {};
		}

		@autoreleasepool {
			const ParsedMSLHeader header = ParseMSLHeader(desc.code, "CSMain");
			PipelineBindings bindings;
			if (!CollectMetalBindings(desc.bindings, header, nullptr, "CreateComputePipeline", DebugNameOf(desc.debugName), bindings)) {
				return {};
			}
			id<MTLFunction> computeFn = CompileMetalFunction(impl->device, desc.code, header, {}, desc.debugName);
			if (!computeFn) {
				return {};
			}

			MTLComputePipelineDescriptor* psoDesc = [[MTLComputePipelineDescriptor alloc] init];
			if (desc.debugName) {
				psoDesc.label = [NSString stringWithUTF8String:desc.debugName];
			}
			psoDesc.computeFunction = computeFn;
			if (impl->binaryArchive) {
				psoDesc.binaryArchives = @[ impl->binaryArchive ];
			}

			NSError* error = nil;
#if TARGET_OS_SIMULATOR
			MTLComputePipelineReflection* reflection = nil;
			const MTLPipelineOption options = impl->supportsTier2ArgumentBuffers ? MTLPipelineOptionNone : MTLPipelineOptionBindingInfo;
			id<MTLComputePipelineState> computeState = [impl->device newComputePipelineStateWithDescriptor:psoDesc
																								   options:options
																								reflection:impl->supportsTier2ArgumentBuffers ? nil : &reflection
																									 error:&error];
#else
			id<MTLComputePipelineState> computeState = [impl->device newComputePipelineStateWithDescriptor:psoDesc
																								   options:MTLPipelineOptionNone
																								reflection:nil
																									 error:&error];
#endif
			if (!computeState) {
				SLT_LOG_ERROR("Graphics", "CreateComputePipeline failed ({}): {}", DebugNameOf(desc.debugName),
							  error ? error.localizedDescription.UTF8String : "unknown error");
				return {};
			}
			if (impl->binaryArchive) {
				if ([impl->binaryArchive addComputePipelineFunctionsWithDescriptor:psoDesc error:nil]) {
					impl->binaryArchiveHasEntries = true;
					impl->binaryArchiveDirty = true;
				}
			}

			auto [index, generation] = impl->pipelines.Acquire();
			PipelineResource& resource = impl->pipelines.slots[index].resource;
			resource.computeState = computeState;
			resource.threadsPerThreadgroup = header.threadGroupSize;
			resource.isCompute = true;
			resource.pushConstantSize = desc.pushConstantSize;
#if TARGET_OS_SIMULATOR
			if (!impl->supportsTier2ArgumentBuffers && reflection) {
				PopulateTier1Encoders(computeFn, reflection.bindings, resource.computeArgEncoders);
			}
#endif
			AdoptMetalBindings(resource, desc.bindings, std::move(bindings), DebugNameOf(desc.debugName));
			return PipelineHandle{index, generation};
		}
	}

	void Device::LoadPipelineCache(std::span<const u8> blob) {
		SLT_MTL_ASSERT_MAIN_THREAD(_impl);
#if TARGET_OS_SIMULATOR
		(void)blob;
		return;
#else
		if (blob.empty() || _impl->lost || !_impl->device) {
			return;
		}
		PipelineCacheHeader header{};
		if (blob.size() < sizeof(header)) {
			SLT_LOG_INFO("Graphics", "pipeline cache of {} B is malformed. Starting with an empty one", blob.size());
			return;
		}
		std::memcpy(&header, blob.data(), sizeof(header));
		if (header.magic != PIPELINE_CACHE_MAGIC || header.version != PIPELINE_CACHE_VERSION ||
			header.registryId != static_cast<u64>(_impl->device.registryID)) {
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
#endif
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

} // namespace Shalltear::RHI
