#include "Metal/MetalShaderTranslator.h"

#include "Shalltear/Core/Graphics/RHITypes.h"
#include "Shalltear/Core/Graphics/ShaderTranslators.h"
#include "Shalltear/Core/StringHash.h"

#if defined(SHALLTEAR_WITH_SPIRV_CROSS)
#include <spirv_msl.hpp>
#endif

#include <algorithm>
#include <cstring>
#include <exception>
#include <format>
#include <string>
#include <unordered_map>
#include <vector>

namespace Shalltear::MetalShaderTranslator {

	namespace {

		char _owner = 0;

		constexpr u32 MAX_TRANSIENT_BINDING_INDEX = 256;
		constexpr u32 PUSH_CONSTANT_BUFFER_INDEX = 4;
		constexpr u32 BUFFER_SIZE_BUFFER_INDEX = 5;

		// matches MetalDevice.mm persistent bindless table layout
		constexpr u32 TABLE_SAMPLERS_COUNT = 256;
		constexpr u32 TABLE_TEXTURES_2D_COUNT = 4096;
		constexpr u32 TABLE_TEXTURES_CUBE_COUNT = 256;
		constexpr u32 TABLE_TEXTURES_3D_COUNT = 256;

		constexpr u32 TABLE_SAMPLERS_OFFSET = 0;
		constexpr u32 TABLE_TEXTURES_2D_OFFSET = TABLE_SAMPLERS_OFFSET + TABLE_SAMPLERS_COUNT;
		constexpr u32 TABLE_TEXTURES_CUBE_OFFSET = TABLE_TEXTURES_2D_OFFSET + TABLE_TEXTURES_2D_COUNT;
		constexpr u32 TABLE_TEXTURES_3D_OFFSET = TABLE_TEXTURES_CUBE_OFFSET + TABLE_TEXTURES_CUBE_COUNT;

		// bump whenever MSL codegen options or ABI layout change
		constexpr std::string_view TranslatorIdentity = "spirv-cross msl3.1 tier2-argbuf v2";

#if defined(SHALLTEAR_WITH_SPIRV_CROSS)
		struct ActiveRead {
			u32 set = 0;
			u32 binding = 0;
			char dim = 0;
			bool integer = false;
			bool multisampled = false;
		};

		u64 BindingKey(u32 set, u32 binding) {
			return (static_cast<u64>(set) << 32) | binding;
		}

		char SpecConstantTypeCode(spirv_cross::SPIRType::BaseType baseType) {
			switch (baseType) {
			case spirv_cross::SPIRType::Boolean:
				return 'b';
			case spirv_cross::SPIRType::Int:
				return 'i';
			case spirv_cross::SPIRType::Float:
				return 'f';
			default:
				return 'u';
			}
		}

		char ImageDimCode(const spirv_cross::SPIRType& type) {
			if (type.image.dim == spv::Dim3D) {
				return '3';
			}
			if (type.image.dim == spv::DimCube) {
				return type.image.arrayed ? 'C' : 'c';
			}
			return type.image.arrayed ? 'a' : '2';
		}
#endif

	} // anonymous namespace

	bool Translate(std::span<const u8> spirv, Vector<u8>& outMSL, str& outError) {
		outMSL.clear();
		outError.clear();
#if !defined(SHALLTEAR_WITH_SPIRV_CROSS)
		(void)spirv;
		outError = "SPIRV-Cross MSL translator is not enabled in this build";
		return false;
#else
		if (spirv.size() < 20 || spirv.size() % 4 != 0) {
			outError = "invalid SPIR-V byte size";
			return false;
		}

		try {
			std::vector<u32> words(spirv.size() / 4);
			std::memcpy(words.data(), spirv.data(), spirv.size());

			spirv_cross::CompilerMSL compiler(std::move(words));
			const auto entryPoints = compiler.get_entry_points_and_stages();
			if (entryPoints.empty()) {
				outError = "SPIR-V module has no entry point";
				return false;
			}
			const spv::ExecutionModel stage = entryPoints[0].execution_model;
			const std::string originalEntry = entryPoints[0].name;
			compiler.set_entry_point(originalEntry, stage);

			spirv_cross::CompilerGLSL::Options common;
			common.vertex.flip_vert_y = false;
			common.vertex.fixup_clipspace = false;
			compiler.set_common_options(common);

			spirv_cross::CompilerMSL::Options msl;
			msl.set_msl_version(3, 1);
			msl.platform = spirv_cross::CompilerMSL::Options::macOS;
			msl.argument_buffers = true;
			msl.argument_buffers_tier = spirv_cross::CompilerMSL::Options::ArgumentBuffersTier::Tier2;
			msl.force_active_argument_buffer_resources = false;
			msl.pad_argument_buffer_resources = true;
			msl.pad_fragment_output_components = true;
			msl.enable_base_index_zero = false;
			msl.ios_support_base_vertex_instance = true;
			msl.ios_use_simdgroup_functions = true;
			msl.buffer_size_buffer_index = BUFFER_SIZE_BUFFER_INDEX;
			compiler.set_msl_options(msl);

			std::unordered_map<u64, spirv_cross::SPIRType::BaseType> activeTypes;
			std::vector<ActiveRead> activeReads;
			u32 maxActiveBinding[RHI::TABLE_SET] = {};
			bool hasActiveSet[RHI::TABLE_SET] = {};
			const spirv_cross::ShaderResources activeResources = compiler.get_shader_resources(compiler.get_active_interface_variables());
			auto collectReads = [&](const spirv_cross::SmallVector<spirv_cross::Resource>& list, spirv_cross::SPIRType::BaseType baseType, bool isImage) {
				for (const spirv_cross::Resource& resource : list) {
					const u32 set = compiler.get_decoration(resource.id, spv::DecorationDescriptorSet);
					const u32 binding = compiler.get_decoration(resource.id, spv::DecorationBinding);
					if (set < RHI::TABLE_SET) {
						if (binding >= MAX_TRANSIENT_BINDING_INDEX) {
							outError = std::format("set {} binding {} exceeds Metal transient set limit ({})", set, binding, MAX_TRANSIENT_BINDING_INDEX);
							return false;
						}
						activeTypes[BindingKey(set, binding)] = baseType;
						hasActiveSet[set] = true;
						maxActiveBinding[set] = std::max(maxActiveBinding[set], binding);
					}
					ActiveRead read{set, binding};
					if (isImage) {
						const spirv_cross::SPIRType& type = compiler.get_type(resource.base_type_id);
						read.dim = ImageDimCode(type);
						const spirv_cross::SPIRType& sampled = compiler.get_type(type.image.type);
						read.integer = sampled.basetype == spirv_cross::SPIRType::Int || sampled.basetype == spirv_cross::SPIRType::UInt;
						read.multisampled = type.image.ms;
					}
					activeReads.push_back(read);
				}
				return true;
			};
			if (!collectReads(activeResources.uniform_buffers, spirv_cross::SPIRType::UInt, false) ||
				!collectReads(activeResources.storage_buffers, spirv_cross::SPIRType::UInt, false) ||
				!collectReads(activeResources.separate_images, spirv_cross::SPIRType::Image, true) ||
				!collectReads(activeResources.storage_images, spirv_cross::SPIRType::Image, true) ||
				!collectReads(activeResources.separate_samplers, spirv_cross::SPIRType::Sampler, false) ||
				!collectReads(activeResources.sampled_images, spirv_cross::SPIRType::SampledImage, true)) {
				return false;
			}
			std::sort(activeReads.begin(), activeReads.end(), [](const ActiveRead& a, const ActiveRead& b) {
				return a.set != b.set ? a.set < b.set : a.binding < b.binding;
			});
			activeReads.erase(std::unique(activeReads.begin(), activeReads.end(),
										  [](const ActiveRead& a, const ActiveRead& b) { return a.set == b.set && a.binding == b.binding; }),
							  activeReads.end());

			// map argument buffers for sets 0..3 to [[buffer(0..3)]], push constants to [[buffer(4)]]
			for (u32 set = 0; set < RHI::MAX_DESCRIPTOR_SETS; ++set) {
				spirv_cross::MSLResourceBinding argBuf;
				argBuf.stage = stage;
				argBuf.basetype = spirv_cross::SPIRType::UInt;
				argBuf.desc_set = set;
				argBuf.binding = spirv_cross::kArgumentBufferBinding;
				argBuf.count = 1;
				argBuf.msl_buffer = set;
				compiler.add_msl_resource_binding(argBuf);
			}
			compiler.set_argument_buffer_device_address_space(RHI::TABLE_SET, true);

			{
				spirv_cross::MSLResourceBinding push;
				push.stage = stage;
				push.basetype = spirv_cross::SPIRType::UInt;
				push.desc_set = spirv_cross::kPushConstDescSet;
				push.binding = spirv_cross::kPushConstBinding;
				push.count = 1;
				push.msl_buffer = PUSH_CONSTANT_BUFFER_INDEX;
				compiler.add_msl_resource_binding(push);
			}

			for (u32 set = 0; set < RHI::TABLE_SET; ++set) {
				if (!hasActiveSet[set]) {
					continue;
				}
				for (u32 binding = 0; binding <= maxActiveBinding[set]; ++binding) {
					spirv_cross::MSLResourceBinding rb;
					rb.stage = stage;
					auto found = activeTypes.find(BindingKey(set, binding));
					rb.basetype = found != activeTypes.end() ? found->second : spirv_cross::SPIRType::UInt;
					rb.desc_set = set;
					rb.binding = binding;
					rb.count = 1;
					rb.msl_buffer = binding;
					rb.msl_texture = binding;
					rb.msl_sampler = binding;
					compiler.add_msl_resource_binding(rb);
				}
			}

			auto addTableBinding = [&](u32 binding, spirv_cross::SPIRType::BaseType baseType, u32 offset, u32 count) {
				spirv_cross::MSLResourceBinding rb;
				rb.stage = stage;
				rb.basetype = baseType;
				rb.desc_set = RHI::TABLE_SET;
				rb.binding = binding;
				rb.count = count;
				rb.msl_buffer = offset;
				rb.msl_texture = offset;
				rb.msl_sampler = offset;
				compiler.add_msl_resource_binding(rb);
			};
			addTableBinding(RHI::TABLE_SAMPLERS_BINDING, spirv_cross::SPIRType::Sampler, TABLE_SAMPLERS_OFFSET, TABLE_SAMPLERS_COUNT);
			addTableBinding(RHI::TABLE_TEXTURES_2D_BINDING, spirv_cross::SPIRType::Image, TABLE_TEXTURES_2D_OFFSET, TABLE_TEXTURES_2D_COUNT);
			addTableBinding(RHI::TABLE_TEXTURES_CUBE_BINDING, spirv_cross::SPIRType::Image, TABLE_TEXTURES_CUBE_OFFSET, TABLE_TEXTURES_CUBE_COUNT);
			addTableBinding(RHI::TABLE_TEXTURES_3D_BINDING, spirv_cross::SPIRType::Image, TABLE_TEXTURES_3D_OFFSET, TABLE_TEXTURES_3D_COUNT);

			const std::string compiled = compiler.compile();
			const std::string entry = compiler.get_cleansed_entry_point_name(originalEntry, stage);

			u32 tgX = 1;
			u32 tgY = 1;
			u32 tgZ = 1;
			if (stage == spv::ExecutionModelGLCompute) {
				tgX = std::max(1u, compiler.get_execution_mode_argument(spv::ExecutionModeLocalSize, 0));
				tgY = std::max(1u, compiler.get_execution_mode_argument(spv::ExecutionModeLocalSize, 1));
				tgZ = std::max(1u, compiler.get_execution_mode_argument(spv::ExecutionModeLocalSize, 2));
			}

			str specList;
			const auto specConstants = compiler.get_specialization_constants();
			for (const spirv_cross::SpecializationConstant& sc : specConstants) {
				const spirv_cross::SPIRConstant& constant = compiler.get_constant(sc.id);
				const spirv_cross::SPIRType& type = compiler.get_type(constant.constant_type);
				if (!specList.empty()) {
					specList += ',';
				}
				specList += std::format("{}:{}", sc.constant_id, SpecConstantTypeCode(type.basetype));
			}

			str readsList;
			for (const ActiveRead& read : activeReads) {
				if (!readsList.empty()) {
					readsList += ',';
				}
				readsList += std::format("{}:{}", read.set, read.binding);
				if (read.dim != 0) {
					readsList += ':';
					readsList += read.dim;
					if (read.integer) {
						readsList += 'i';
					}
					if (read.multisampled) {
						readsList += 'm';
					}
				}
			}

			str header = std::format("// slt-msl entry={} tg={},{},{}", entry, tgX, tgY, tgZ);
			if (!specList.empty()) {
				header += " spec=";
				header += specList;
			}
			header += " reads=";
			header += readsList;
			header += '\n';

			outMSL.reserve(header.size() + compiled.size());
			outMSL.insert(outMSL.end(), reinterpret_cast<const u8*>(header.data()),
						  reinterpret_cast<const u8*>(header.data() + header.size()));
			outMSL.insert(outMSL.end(), reinterpret_cast<const u8*>(compiled.data()),
						  reinterpret_cast<const u8*>(compiled.data() + compiled.size()));
			return true;
		} catch (const std::exception& e) {
			outMSL.clear();
			outError = e.what() ? e.what() : "SPIRV-Cross MSL translation failed";
			return false;
		}
#endif
	}

	bool Install() {
#if !defined(SHALLTEAR_WITH_SPIRV_CROSS)
		return false;
#else
		ShaderTranslators::UnregisterOwnedBy(&_owner);
		return ShaderTranslators::Register(ShaderTarget::MSL, &Translate, StringHash(TranslatorIdentity).GetValue(), &_owner);
#endif
	}

	void Uninstall() {
		ShaderTranslators::UnregisterOwnedBy(&_owner);
	}

} // namespace Shalltear::MetalShaderTranslator
