#include "Graphics/WebGPU/WebGPUInternal.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <format>

namespace Shalltear::RHI {

	namespace {

		enum class TokenKind : u8 {
			Identifier,
			Number,
			Attribute,
			Symbol,
		};

		struct Token {
			TokenKind kind = TokenKind::Symbol;
			std::string_view text;
		};

		bool IsIdentifierStart(char c) {
			return std::isalpha(static_cast<unsigned char>(c)) || c == '_';
		}

		bool IsIdentifierPart(char c) {
			return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
		}

		Vector<Token> Tokenize(std::string_view text) {
			Vector<Token> tokens{GetMemoryResource(MemTag::Graphics)};
			size_t at = 0;
			while (at < text.size()) {
				const char c = text[at];
				if (std::isspace(static_cast<unsigned char>(c))) {
					++at;
				} else if (c == '/' && at + 1 < text.size() && text[at + 1] == '/') {
					while (at < text.size() && text[at] != '\n') {
						++at;
					}
				} else if (c == '/' && at + 1 < text.size() && text[at + 1] == '*') {
					u32 depth = 0;
					do {
						if (text.compare(at, 2, "/*") == 0) {
							++depth;
							at += 2;
						} else if (text.compare(at, 2, "*/") == 0) {
							--depth;
							at += 2;
						} else {
							++at;
						}
					} while (at < text.size() && depth > 0);
				} else if (c == '@') {
					const size_t start = ++at;
					while (at < text.size() && IsIdentifierPart(text[at])) {
						++at;
					}
					tokens.push_back({TokenKind::Attribute, text.substr(start, at - start)});
				} else if (IsIdentifierStart(c)) {
					const size_t start = at;
					while (at < text.size() && IsIdentifierPart(text[at])) {
						++at;
					}
					tokens.push_back({TokenKind::Identifier, text.substr(start, at - start)});
				} else if (std::isdigit(static_cast<unsigned char>(c))) {
					const size_t start = at;
					while (at < text.size() && (IsIdentifierPart(text[at]) || text[at] == '.')) {
						++at;
					}
					tokens.push_back({TokenKind::Number, text.substr(start, at - start)});
				} else {
					tokens.push_back({TokenKind::Symbol, text.substr(at, 1)});
					++at;
				}
			}
			return tokens;
		}

		bool IsSymbol(const Token& token, char symbol) {
			return token.kind == TokenKind::Symbol && token.text.size() == 1 && token.text[0] == symbol;
		}

		bool ParseNumber(std::string_view text, u32& out) {
			u32 value = 0;
			size_t digits = 0;
			for (char c : text) {
				if (!std::isdigit(static_cast<unsigned char>(c))) {
					break;
				}
				value = value * 10 + static_cast<u32>(c - '0');
				++digits;
			}
			out = value;
			return digits > 0;
		}

		bool ParseAttributeNumber(const Vector<Token>& tokens, size_t& at, u32& out) {
			if (at + 2 >= tokens.size() || !IsSymbol(tokens[at], '(') || tokens[at + 1].kind != TokenKind::Number || !IsSymbol(tokens[at + 2], ')')) {
				return false;
			}
			const bool parsed = ParseNumber(tokens[at + 1].text, out);
			at += 3;
			return parsed;
		}

		struct Declared {
			std::string_view name;
			bool floatTexture = false;
			bool depthTexture = false;
			bool gathers = false;
			bool filters = false;
		};

		bool Classify(std::string_view space, std::string_view access, std::string_view type, ShaderBinding& out, str& outError) {
			if (space == "uniform") {
				out.kind = BindingKind::UniformBuffer;
				return true;
			}
			if (space == "storage") {
				out.kind = access == "read_write" ? BindingKind::StorageBuffer : BindingKind::ReadOnlyStorageBuffer;
				return true;
			}
			if (!space.empty()) {
				outError = std::format("a var<{}> resource at group {} binding {}", space, out.group, out.binding);
				return false;
			}
			if (type == "sampler") {
				out.kind = BindingKind::Sampler;
				out.samplerType = WGPUSamplerBindingType_Filtering;
				return true;
			}
			if (type == "sampler_comparison") {
				out.kind = BindingKind::Sampler;
				out.samplerType = WGPUSamplerBindingType_Comparison;
				return true;
			}
			out.kind = BindingKind::Texture;
			struct Shape {
				std::string_view prefix;
				WGPUTextureViewDimension dimension;
				bool depth;
				bool multisampled;
			};
			static constexpr Shape SHAPES[] = {
				{"texture_depth_multisampled_2d", WGPUTextureViewDimension_2D, true, true},
				{"texture_depth_cube_array", WGPUTextureViewDimension_CubeArray, true, false},
				{"texture_depth_2d_array", WGPUTextureViewDimension_2DArray, true, false},
				{"texture_depth_cube", WGPUTextureViewDimension_Cube, true, false},
				{"texture_depth_2d", WGPUTextureViewDimension_2D, true, false},
				{"texture_multisampled_2d", WGPUTextureViewDimension_2D, false, true},
				{"texture_cube_array", WGPUTextureViewDimension_CubeArray, false, false},
				{"texture_2d_array", WGPUTextureViewDimension_2DArray, false, false},
				{"texture_cube", WGPUTextureViewDimension_Cube, false, false},
				{"texture_2d", WGPUTextureViewDimension_2D, false, false},
				{"texture_3d", WGPUTextureViewDimension_3D, false, false},
				{"texture_1d", WGPUTextureViewDimension_1D, false, false},
			};
			for (const Shape& shape : SHAPES) {
				if (type.substr(0, shape.prefix.size()) != shape.prefix) {
					continue;
				}
				const std::string_view rest = type.substr(shape.prefix.size());
				if (shape.depth ? !rest.empty() : (!rest.empty() && rest.front() != '<')) {
					continue;
				}
				out.viewDimension = shape.dimension;
				out.multisampled = shape.multisampled;
				if (shape.depth) {
					out.sampleType = WGPUTextureSampleType_Depth;
				} else if (rest == "<f32>") {
					out.sampleType = shape.multisampled ? WGPUTextureSampleType_UnfilterableFloat : WGPUTextureSampleType_Float;
				} else if (rest == "<i32>") {
					out.sampleType = WGPUTextureSampleType_Sint;
				} else if (rest == "<u32>") {
					out.sampleType = WGPUTextureSampleType_Uint;
				} else {
					break;
				}
				return true;
			}
			outError = std::format("a {} resource at group {} binding {}", type, out.group, out.binding);
			return false;
		}

		PipelineBinding ReadOf(const ShaderBinding& binding) {
			PipelineBinding read;
			read.set = binding.group;
			read.binding = binding.binding;
			switch (binding.kind) {
			case BindingKind::UniformBuffer:
				read.type = DescriptorType::UniformBuffer;
				break;
			case BindingKind::StorageBuffer:
			case BindingKind::ReadOnlyStorageBuffer:
				read.type = DescriptorType::StorageBuffer;
				break;
			case BindingKind::Texture:
				read.type = DescriptorType::SampledTexture;
				break;
			case BindingKind::Sampler:
				read.type = DescriptorType::Sampler;
				break;
			}
			read.stages |= (binding.visibility & WGPUShaderStage_Vertex) != 0 ? ShaderStage::Vertex : ShaderStage::None;
			read.stages |= (binding.visibility & WGPUShaderStage_Fragment) != 0 ? ShaderStage::Pixel : ShaderStage::None;
			read.stages |= (binding.visibility & WGPUShaderStage_Compute) != 0 ? ShaderStage::Compute : ShaderStage::None;
			return read;
		}

	} // anonymous namespace

	bool ScanWGSL(std::string_view text, WGPUShaderStage stage, ShaderInterface& out, str& outError) {
		const Vector<Token> tokens = Tokenize(text);
		Vector<Declared> declared{GetMemoryResource(MemTag::Graphics)};
		const size_t firstBinding = out.bindings.size();

		bool haveGroup = false;
		bool haveBinding = false;
		u32 group = 0;
		u32 binding = 0;
		for (size_t at = 0; at < tokens.size();) {
			const Token& token = tokens[at];
			if (token.kind == TokenKind::Attribute) {
				++at;
				if (token.text == "group") {
					haveGroup = ParseAttributeNumber(tokens, at, group);
				} else if (token.text == "binding") {
					haveBinding = ParseAttributeNumber(tokens, at, binding);
				} else if (token.text == "id") {
					u32 id = 0;
					if (ParseAttributeNumber(tokens, at, id) && at < tokens.size() && tokens[at].text == "override") {
						out.overrides.push_back(id);
					}
				} else if (at < tokens.size() && IsSymbol(tokens[at], '(')) {
					for (u32 depth = 0; at < tokens.size(); ++at) {
						depth += IsSymbol(tokens[at], '(') ? 1 : 0;
						depth -= IsSymbol(tokens[at], ')') ? 1 : 0;
						if (depth == 0) {
							++at;
							break;
						}
					}
				}
				continue;
			}
			if (token.kind == TokenKind::Identifier && token.text == "var" && haveGroup && haveBinding) {
				++at;
				std::string_view space;
				std::string_view access;
				if (at < tokens.size() && IsSymbol(tokens[at], '<')) {
					space = at + 1 < tokens.size() ? tokens[at + 1].text : std::string_view{};
					at += 2;
					if (at + 1 < tokens.size() && IsSymbol(tokens[at], ',')) {
						access = tokens[at + 1].text;
						at += 2;
					}
					while (at < tokens.size() && !IsSymbol(tokens[at], '>')) {
						++at;
					}
					++at;
				}
				if (at + 1 >= tokens.size() || tokens[at].kind != TokenKind::Identifier || !IsSymbol(tokens[at + 1], ':')) {
					outError = std::format("an unreadable declaration at group {} binding {}", group, binding);
					return false;
				}
				const std::string_view name = tokens[at].text;
				at += 2;
				str type;
				for (; at < tokens.size() && !IsSymbol(tokens[at], ';'); ++at) {
					type += tokens[at].text;
				}
				ShaderBinding found;
				found.group = group;
				found.binding = binding;
				found.visibility = stage;
				if (!Classify(space, access, type, found, outError)) {
					return false;
				}
				const bool floatTexture = found.kind == BindingKind::Texture && found.sampleType == WGPUTextureSampleType_Float;
				if (floatTexture) {
					found.sampleType = WGPUTextureSampleType_UnfilterableFloat;
				}
				declared.push_back({name, floatTexture, found.sampleType == WGPUTextureSampleType_Depth});
				out.bindings.push_back(found);
				haveGroup = false;
				haveBinding = false;
				continue;
			}
			if (token.kind == TokenKind::Symbol || (token.kind == TokenKind::Identifier && (token.text == "fn" || token.text == "struct"))) {
				haveGroup = false;
				haveBinding = false;
			}
			++at;
		}

		auto findDeclared = [&declared](std::string_view name) -> i32 {
			for (size_t i = 0; i < declared.size(); ++i) {
				if (declared[i].name == name) {
					return static_cast<i32>(i);
				}
			}
			return -1;
		};
		for (size_t at = 0; at + 1 < tokens.size(); ++at) {
			const std::string_view callee = tokens[at].text;
			if (tokens[at].kind != TokenKind::Identifier || !IsSymbol(tokens[at + 1], '(') ||
				(callee.substr(0, 13) != "textureSample" && callee.substr(0, 13) != "textureGather")) {
				continue;
			}
			std::string_view args[3];
			u32 argCount = 0;
			u32 tokensInArg = 0;
			u32 depth = 0;
			for (size_t scan = at + 2; scan < tokens.size() && argCount < 3; ++scan) {
				const Token& arg = tokens[scan];
				if (IsSymbol(arg, '(') || IsSymbol(arg, '[')) {
					++depth;
				} else if ((IsSymbol(arg, ')') || IsSymbol(arg, ']')) && depth > 0) {
					--depth;
				} else if (depth == 0 && (IsSymbol(arg, ',') || IsSymbol(arg, ')'))) {
					if (tokensInArg != 1) {
						args[argCount] = {};
					}
					++argCount;
					tokensInArg = 0;
					if (IsSymbol(arg, ')')) {
						break;
					}
					continue;
				}
				if (depth == 0 && tokensInArg++ == 0 && arg.kind == TokenKind::Identifier) {
					args[argCount] = arg.text;
				}
			}
			const bool compare = callee.find("Compare") != std::string_view::npos;
			const bool gather = callee.substr(0, 13) == "textureGather";
			const bool component = callee == "textureGather" && findDeclared(args[0]) < 0;
			const i32 texture = findDeclared(component ? args[1] : args[0]);
			const i32 sampler = findDeclared(component ? args[2] : args[1]);
			if (texture < 0 || compare) {
				continue;
			}
			// no filtering in a gather (depth texture allowed as its source)
			if (gather) {
				if (sampler >= 0) {
					declared[static_cast<size_t>(sampler)].gathers = true;
				}
				continue;
			}
			ShaderBinding& textureBinding = out.bindings[firstBinding + static_cast<size_t>(texture)];
			if (declared[static_cast<size_t>(texture)].floatTexture) {
				textureBinding.sampleType = WGPUTextureSampleType_Float;
			}
			if (sampler >= 0 && declared[static_cast<size_t>(texture)].depthTexture) {
				ShaderBinding& samplerBinding = out.bindings[firstBinding + static_cast<size_t>(sampler)];
				if (samplerBinding.samplerType == WGPUSamplerBindingType_Filtering) {
					samplerBinding.samplerType = WGPUSamplerBindingType_NonFiltering;
				}
			} else if (sampler >= 0) {
				declared[static_cast<size_t>(sampler)].filters = true;
			}
		}
		for (size_t i = 0; i < declared.size(); ++i) {
			ShaderBinding& binding = out.bindings[firstBinding + i];
			if (declared[i].gathers && !declared[i].filters && binding.samplerType == WGPUSamplerBindingType_Filtering) {
				binding.samplerType = WGPUSamplerBindingType_NonFiltering;
			}
		}

		// referenced declarations only (Tint output has whole module's resources)
		Vector<u32> mentions{GetMemoryResource(MemTag::Graphics)};
		mentions.resize(declared.size(), 0);
		for (const Token& token : tokens) {
			const i32 index = token.kind == TokenKind::Identifier ? findDeclared(token.text) : -1;
			if (index >= 0) {
				++mentions[static_cast<size_t>(index)];
			}
		}
		for (size_t i = declared.size(); i-- > 0;) {
			if (mentions[i] <= 1) {
				out.bindings.erase(out.bindings.begin() + static_cast<std::ptrdiff_t>(firstBinding + i));
			}
		}
		return true;
	}

	bool MergeInterface(const ShaderInterface& stage, ShaderInterface& merged, str& outError) {
		for (const ShaderBinding& binding : stage.bindings) {
			auto existing = std::find_if(merged.bindings.begin(), merged.bindings.end(), [&binding](const ShaderBinding& other) {
				return other.group == binding.group && other.binding == binding.binding;
			});
			if (existing == merged.bindings.end()) {
				merged.bindings.push_back(binding);
				continue;
			}
			if (existing->kind != binding.kind || existing->viewDimension != binding.viewDimension || existing->multisampled != binding.multisampled) {
				outError = std::format("2 stages declare group {} binding {} as different resources", binding.group, binding.binding);
				return false;
			}
			existing->visibility = existing->visibility | binding.visibility;
			if (binding.sampleType == WGPUTextureSampleType_Float && existing->sampleType == WGPUTextureSampleType_UnfilterableFloat) {
				existing->sampleType = WGPUTextureSampleType_Float;
			}
			if (binding.samplerType == WGPUSamplerBindingType_NonFiltering && existing->samplerType == WGPUSamplerBindingType_Filtering) {
				existing->samplerType = WGPUSamplerBindingType_NonFiltering;
			}
		}
		for (u32 id : stage.overrides) {
			if (std::find(merged.overrides.begin(), merged.overrides.end(), id) == merged.overrides.end()) {
				merged.overrides.push_back(id);
			}
		}
		return true;
	}

	u32 DeviceImpl::FindOrCreateGroupLayout(Vector<ShaderBinding>& entries) {
		std::sort(entries.begin(), entries.end(), [](const ShaderBinding& a, const ShaderBinding& b) { return a.binding < b.binding; });
		u64 hash = 1469598103934665603ull;
		auto mix = [&hash](u64 value) {
			hash ^= value;
			hash *= 1099511628211ull;
		};
		for (const ShaderBinding& entry : entries) {
			mix(entry.binding);
			mix(static_cast<u64>(entry.kind) | (static_cast<u64>(entry.visibility) << 8) | (static_cast<u64>(entry.viewDimension) << 16) |
				(static_cast<u64>(entry.sampleType) << 24) | (static_cast<u64>(entry.samplerType) << 32) | (static_cast<u64>(entry.multisampled) << 40) |
				(static_cast<u64>(entry.dynamicOffset) << 41));
		}
		if (auto found = groupLayoutByHash.find(hash); found != groupLayoutByHash.end()) {
			return found->second;
		}

		Vector<WGPUBindGroupLayoutEntry> layoutEntries{GetMemoryResource(MemTag::Graphics)};
		u32 dynamicCount = 0;
		for (const ShaderBinding& entry : entries) {
			WGPUBindGroupLayoutEntry layoutEntry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
			layoutEntry.binding = entry.binding;
			layoutEntry.visibility = entry.visibility;
			switch (entry.kind) {
			case BindingKind::UniformBuffer:
				layoutEntry.buffer.type = WGPUBufferBindingType_Uniform;
				layoutEntry.buffer.hasDynamicOffset = entry.dynamicOffset;
				dynamicCount += entry.dynamicOffset ? 1 : 0;
				break;
			case BindingKind::StorageBuffer:
				layoutEntry.buffer.type = WGPUBufferBindingType_Storage;
				break;
			case BindingKind::ReadOnlyStorageBuffer:
				layoutEntry.buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
				break;
			case BindingKind::Texture:
				layoutEntry.texture.sampleType = entry.sampleType;
				layoutEntry.texture.viewDimension = entry.viewDimension;
				layoutEntry.texture.multisampled = entry.multisampled;
				break;
			case BindingKind::Sampler:
				layoutEntry.sampler.type = entry.samplerType;
				break;
			}
			layoutEntries.push_back(layoutEntry);
		}
		WGPUBindGroupLayoutDescriptor desc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
		desc.entryCount = layoutEntries.size();
		desc.entries = layoutEntries.data();
		GroupLayout created;
		created.layout = wgpuDeviceCreateBindGroupLayout(device, &desc);
		created.entries = entries;
		created.dynamicCount = dynamicCount;
		created.hash = hash;
		groupLayouts.push_back(std::move(created));
		const u32 index = static_cast<u32>(groupLayouts.size() - 1);
		groupLayoutByHash.emplace(hash, index);
		return index;
	}

	bool DeviceImpl::BuildPipelineLayout(const ShaderInterface& shader, bool compute, PipelineResource& out, const char* name) {
		const char* call = compute ? "CreateComputePipeline" : "CreateGraphicsPipeline";
		Vector<ShaderBinding> groups[MAX_DESCRIPTOR_SETS] = {
			Vector<ShaderBinding>{GetMemoryResource(MemTag::Graphics)}, Vector<ShaderBinding>{GetMemoryResource(MemTag::Graphics)},
			Vector<ShaderBinding>{GetMemoryResource(MemTag::Graphics)}, Vector<ShaderBinding>{GetMemoryResource(MemTag::Graphics)}};
		u32 dynamicUniforms = 0;
		for (ShaderBinding binding : shader.bindings) {
			if (binding.group >= MAX_DESCRIPTOR_SETS) {
				SLT_LOG_ERROR("Graphics", "{}: set idx exceeds the set-{} convention ('{}')", call, MAX_DESCRIPTOR_SETS - 1, name);
				return false;
			}
			const bool storage = binding.kind == BindingKind::StorageBuffer || binding.kind == BindingKind::ReadOnlyStorageBuffer;
			if (binding.group == TABLE_SET) {
				const bool heap = binding.binding == SET3_HEAP_BINDING && storage;
				const bool block = (binding.binding == SET3_PUSH_BINDING || binding.binding == SET3_BASES_BINDING) && binding.kind == BindingKind::UniformBuffer;
				if (!heap && !block && !IsTableBinding(binding)) {
					SLT_LOG_ERROR("Graphics", "{}: '{}' binds set 3 binding {} in a form not declared by TextureTable.hlsli", call, name, binding.binding);
					return false;
				}
				binding.dynamicOffset = block;
				out.pushBlock = out.pushBlock || binding.binding == SET3_PUSH_BINDING;
				out.basesBlock = out.basesBlock || binding.binding == SET3_BASES_BINDING;
			} else if (storage && compute) {
				SLT_LOG_ERROR("Graphics",
							  "{}: '{}' binds a storage buffer at set {} binding {}. Fix: use "
							  "SHALLTEAR_LOAD/SHALLTEAR_PUSH_BLOCK/SHALLTEAR_RW_BUFFER from ShalltearAddress.hlsli.",
							  call, name, binding.group, binding.binding);
				return false;
			} else if (binding.kind == BindingKind::StorageBuffer) {
				SLT_LOG_ERROR("Graphics", "{}: '{}' writes a storage buffer at set {} binding {} in a render stage", call, name, binding.group, binding.binding);
				return false;
			} else {
				binding.dynamicOffset = binding.kind == BindingKind::UniformBuffer;
			}
			dynamicUniforms += binding.dynamicOffset ? 1 : 0;
			groups[binding.group].push_back(binding);
			out.bindings.Add(ReadOf(binding));
		}
		const u32 maxUniforms = std::min(limits.maxDynamicUniformBuffersPerPipelineLayout, MAX_DYNAMIC_OFFSETS);
		if (dynamicUniforms > maxUniforms) {
			SLT_LOG_ERROR("Graphics", "{}: '{}' binds {} uniform blocks (the device takes {} per pipeline)", call, name, dynamicUniforms, maxUniforms);
			return false;
		}
		StageLimits stageLimits;
		stageLimits.uniformBuffers = limits.maxUniformBuffersPerShaderStage;
		// kernel buffers are heap ranges
		stageLimits.storageBuffers = compute ? ~0u : limits.maxStorageBuffersPerShaderStage;
		stageLimits.textures = limits.maxSampledTexturesPerShaderStage;
		stageLimits.samplers = limits.maxSamplersPerShaderStage;
		if (!out.bindings.Index(call, name) || !CheckStageLimits(out.bindings, stageLimits, call, name)) {
			return false;
		}

		out.groupCount = 0;
		for (u32 group = 0; group < MAX_DESCRIPTOR_SETS; ++group) {
			out.groupLayouts[group] = NO_LAYOUT;
			if (!groups[group].empty()) {
				out.groupCount = group + 1;
			}
		}
		WGPUBindGroupLayout layouts[MAX_DESCRIPTOR_SETS] = {};
		for (u32 group = 0; group < out.groupCount; ++group) {
			if (groups[group].empty()) {
				layouts[group] = emptyLayout;
				continue;
			}
			out.groupLayouts[group] = FindOrCreateGroupLayout(groups[group]);
			layouts[group] = groupLayouts[out.groupLayouts[group]].layout;
		}
		WGPUPipelineLayoutDescriptor desc = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
		desc.label = ToStringView(name);
		desc.bindGroupLayoutCount = out.groupCount;
		desc.bindGroupLayouts = layouts;
		out.layout = wgpuDeviceCreatePipelineLayout(device, &desc);
		return out.layout != nullptr;
	}

	WGPUBindGroup DeviceImpl::Set3Group(const PipelineResource& pipeline, SlotRef push, SlotRef bases) {
		if (pipeline.groupCount <= TABLE_SET) {
			return nullptr;
		}
		const u32 layoutIndex = pipeline.groupLayouts[TABLE_SET];
		if (layoutIndex == NO_LAYOUT) {
			return emptyGroup;
		}
		const u64 key = (static_cast<u64>(layoutIndex) << 40) ^ (static_cast<u64>(push.page) << 20) ^ static_cast<u64>(bases.page) ^
						(reinterpret_cast<u64>(heap) * 0x9E3779B97F4A7C15ull);
		if (auto found = set3Groups.find(key); found != set3Groups.end()) {
			return found->second;
		}
		const GroupLayout& layout = groupLayouts[layoutIndex];
		Vector<WGPUBindGroupEntry> entries{GetMemoryResource(MemTag::Graphics)};
		for (const ShaderBinding& binding : layout.entries) {
			WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
			entry.binding = binding.binding;
			if (binding.binding == SET3_HEAP_BINDING) {
				entry.buffer = heap;
				entry.size = heapCapacity;
			} else if (binding.binding == SET3_PUSH_BINDING || binding.binding == SET3_BASES_BINDING) {
				entry.buffer = SlotBuffer(binding.binding == SET3_PUSH_BINDING ? push : bases);
				entry.size = SLOT_SIZE;
			} else if (!TableEntry(binding.binding, entry)) {
				return nullptr;
			}
			if (binding.kind != BindingKind::Texture && binding.kind != BindingKind::Sampler && !entry.buffer) {
				return nullptr;
			}
			entries.push_back(entry);
		}
		WGPUBindGroupDescriptor desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
		desc.layout = layout.layout;
		desc.entryCount = entries.size();
		desc.entries = entries.data();
		PushErrorScope();
		WGPUBindGroup group = wgpuDeviceCreateBindGroup(device, &desc);
		if (!PopErrorScope("the set 3 group", pipeline.debugName)) {
			wgpuBindGroupRelease(group);
			return nullptr;
		}
		set3Groups.emplace(key, group);
		return group;
	}

	void DeviceImpl::DropCachedGroupsReferencing(u64 object) {
		for (auto it = groupCache.begin(); it != groupCache.end();) {
			const bool references = std::any_of(it->second.entries.begin(), it->second.entries.end(),
												[object](const GroupKeyEntry& entry) { return entry.object == object; });
			if (references) {
				wgpuBindGroupRelease(it->second.group);
				it = groupCache.erase(it);
			} else {
				++it;
			}
		}
	}

	void DeviceImpl::ReleaseSet3Groups() {
		for (auto& [key, group] : set3Groups) {
			wgpuBindGroupRelease(group);
		}
		set3Groups.clear();
		// freed group's address may be reused
		for (FrameContext& frame : frames) {
			frame.commandListImpl.appliedGroups[TABLE_SET] = nullptr;
		}
	}

	void DeviceImpl::ClearGroupCaches() {
		for (auto& [key, cached] : groupCache) {
			wgpuBindGroupRelease(cached.group);
		}
		groupCache.clear();
		ReleaseSet3Groups();
	}

	bool DeviceImpl::UnwrittenEntry(const ShaderBinding& binding, WGPUBindGroupEntry& entry) {
		switch (binding.kind) {
		case BindingKind::UniformBuffer: {
			constexpr u64 UNWRITTEN_BUFFER_SIZE = 64ull << 10;
			if (!unwrittenBuffer) {
				WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
				desc.label = ToStringView("UnwrittenBinding");
				desc.size = UNWRITTEN_BUFFER_SIZE;
				desc.usage = WGPUBufferUsage_Uniform;
				unwrittenBuffer = wgpuDeviceCreateBuffer(device, &desc);
			}
			entry.buffer = unwrittenBuffer;
			entry.offset = 0;
			entry.size = std::min<u64>(UNWRITTEN_BUFFER_SIZE, limits.maxUniformBufferBindingSize);
			return unwrittenBuffer != nullptr;
		}
		case BindingKind::StorageBuffer:
		case BindingKind::ReadOnlyStorageBuffer:
			return false;
		case BindingKind::Sampler: {
			u32 index = 0;
			if (binding.samplerType == WGPUSamplerBindingType_Comparison) {
				index = 2;
			} else if (binding.samplerType == WGPUSamplerBindingType_NonFiltering) {
				index = 1;
			}
			if (!unwrittenSamplers[index]) {
				WGPUSamplerDescriptor desc = WGPU_SAMPLER_DESCRIPTOR_INIT;
				if (index != 1) {
					desc.magFilter = WGPUFilterMode_Linear;
					desc.minFilter = WGPUFilterMode_Linear;
				}
				if (index == 2) {
					desc.compare = WGPUCompareFunction_Less;
				}
				unwrittenSamplers[index] = wgpuDeviceCreateSampler(device, &desc);
			}
			entry.sampler = unwrittenSamplers[index];
			return entry.sampler != nullptr;
		}
		case BindingKind::Texture:
			break;
		}
		const u32 key = static_cast<u32>(binding.viewDimension) | (static_cast<u32>(binding.sampleType) << 8) | (binding.multisampled ? 1u << 16 : 0u);
		if (auto found = unwrittenTextures.find(key); found != unwrittenTextures.end()) {
			entry.textureView = found->second.view;
			return entry.textureView != nullptr;
		}
		const bool cube = binding.viewDimension == WGPUTextureViewDimension_Cube || binding.viewDimension == WGPUTextureViewDimension_CubeArray;
		WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
		desc.label = ToStringView("UnwrittenBinding");
		desc.usage = WGPUTextureUsage_TextureBinding | (binding.multisampled ? WGPUTextureUsage_RenderAttachment : WGPUTextureUsage_None);
		desc.dimension = binding.viewDimension == WGPUTextureViewDimension_3D ? WGPUTextureDimension_3D : WGPUTextureDimension_2D;
		desc.size = {1, 1, cube ? CUBE_FACES : 1};
		desc.sampleCount = binding.multisampled ? 4 : 1;
		switch (binding.sampleType) {
		case WGPUTextureSampleType_Depth:
			desc.format = WGPUTextureFormat_Depth32Float;
			break;
		case WGPUTextureSampleType_Uint:
			desc.format = WGPUTextureFormat_R32Uint;
			break;
		case WGPUTextureSampleType_Sint:
			desc.format = WGPUTextureFormat_R32Sint;
			break;
		default:
			desc.format = WGPUTextureFormat_RGBA8Unorm;
			break;
		}
		UnwrittenTexture made;
		made.texture = wgpuDeviceCreateTexture(device, &desc);
		if (made.texture) {
			WGPUTextureViewDescriptor viewDesc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
			viewDesc.dimension = binding.viewDimension == WGPUTextureViewDimension_Undefined ? WGPUTextureViewDimension_2D : binding.viewDimension;
			viewDesc.arrayLayerCount = desc.size.depthOrArrayLayers;
			made.view = wgpuTextureCreateView(made.texture, &viewDesc);
		}
		unwrittenTextures.emplace(key, made);
		entry.textureView = made.view;
		return entry.textureView != nullptr;
	}

	void DeviceImpl::ReleaseUnwrittenObjects() {
		for (auto& [key, made] : unwrittenTextures) {
			if (made.view) {
				wgpuTextureViewRelease(made.view);
			}
			if (made.texture) {
				wgpuTextureDestroy(made.texture);
				wgpuTextureRelease(made.texture);
			}
		}
		unwrittenTextures.clear();
		for (WGPUSampler& sampler : unwrittenSamplers) {
			if (sampler) {
				wgpuSamplerRelease(sampler);
			}
			sampler = nullptr;
		}
		if (unwrittenBuffer) {
			wgpuBufferDestroy(unwrittenBuffer);
			wgpuBufferRelease(unwrittenBuffer);
		}
		unwrittenBuffer = nullptr;
	}

	void DeviceImpl::TrimGroupCache() {
		constexpr u64 IDLE_FRAMES = 600;
		if (frameNumber % 64 != 0) {
			return;
		}
		for (auto it = groupCache.begin(); it != groupCache.end();) {
			if (frameNumber - it->second.lastUsedFrame > IDLE_FRAMES) {
				wgpuBindGroupRelease(it->second.group);
				it = groupCache.erase(it);
			} else {
				++it;
			}
		}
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
		if (impl->lost || !resource->IsLive()) {
			return writer;
		}
		writer._device = impl;
		writer._pipelineIndex = pipeline.index;
		writer._setIndex = setIndex;
		static_assert(sizeof(writer._slots) == SLOT_TABLE_SIZE);
		std::memcpy(writer._slots, resource->bindings.SlotsOf(setIndex), SLOT_TABLE_SIZE);
		return writer;
	}

	u32 TransientSetWriter::SearchSlot(u32 binding) const {
		return _device->pipelines.slots[_pipelineIndex].resource.bindings.SlotOf(_setIndex, binding);
	}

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

		u64 ObjectOf(const WGPUBindGroupEntry& entry) {
			if (entry.buffer) {
				return reinterpret_cast<u64>(entry.buffer);
			}
			return entry.sampler ? reinterpret_cast<u64>(entry.sampler) : reinterpret_cast<u64>(entry.textureView);
		}

	} // anonymous namespace

	WGPUBindGroup DeviceImpl::FindOrCreateGroup(u32 layoutIndex, std::span<const WGPUBindGroupEntry> entries, std::string_view name) {
		u64 hash = 1469598103934665603ull ^ (static_cast<u64>(layoutIndex) << 1);
		auto mix = [&hash](u64 value) {
			hash ^= value;
			hash *= 1099511628211ull;
		};
		GroupKeyEntry key[TransientSetWriter::MAX_WRITES];
		const size_t count = entries.size();
		SLT_CORE_ASSERT(count <= std::size(key));
		for (size_t at = 0; at < count; ++at) {
			const WGPUBindGroupEntry& entry = entries[at];
			key[at] = GroupKeyEntry{entry.binding, ObjectOf(entry), entry.offset, entry.size};
			mix(key[at].binding);
			mix(key[at].object);
			mix(key[at].offset);
			mix(key[at].size);
		}
		auto cached = groupCache.find(hash);
		if (cached != groupCache.end() && cached->second.layoutIndex == layoutIndex && cached->second.entries.size() == count &&
			std::equal(key, key + count, cached->second.entries.begin(), [](const GroupKeyEntry& a, const GroupKeyEntry& b) {
				return a.binding == b.binding && a.object == b.object && a.offset == b.offset && a.size == b.size;
			})) {
			cached->second.lastUsedFrame = frameNumber;
			return cached->second.group;
		}
		WGPUBindGroupDescriptor desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
		desc.layout = groupLayouts[layoutIndex].layout;
		desc.entryCount = entries.size();
		desc.entries = entries.data();
		PushErrorScope();
		WGPUBindGroup group = wgpuDeviceCreateBindGroup(device, &desc);
		if (!PopErrorScope("a transient set", name) || !group) {
			if (group) {
				wgpuBindGroupRelease(group);
			}
			return nullptr;
		}
		if (cached != groupCache.end()) {
			wgpuBindGroupRelease(cached->second.group);
			groupCache.erase(cached);
		}
		CachedGroup entry;
		entry.layoutIndex = layoutIndex;
		entry.entries.assign(key, key + count);
		entry.group = group;
		entry.lastUsedFrame = frameNumber;
		groupCache.emplace(hash, std::move(entry));
		return group;
	}

	bool DeviceImpl::RefreshRecord(FrameContext& frame, TransientRecord& record, std::string_view name) {
		if (record.heapEntries == 0 || record.heapGeneration == heapGeneration || record.layoutIndex == NO_LAYOUT) {
			return record.group != nullptr;
		}
		const std::span<WGPUBindGroupEntry> entries{frame.entries.data() + record.firstEntry, record.entryCount};
		for (u32 i = 0; i < record.entryCount; ++i) {
			if (record.heapEntries & (1u << i)) {
				entries[i].buffer = heap;
			}
		}
		WGPUBindGroup group = FindOrCreateGroup(record.layoutIndex, entries, name);
		if (!group) {
			return false;
		}
		wgpuBindGroupAddRef(group);
		if (record.group) {
			wgpuBindGroupRelease(record.group);
		}
		record.group = group;
		record.heapGeneration = heapGeneration;
		return true;
	}

	void DeviceImpl::ReleaseRecords(FrameContext& frame) {
		for (TransientRecord& record : frame.records) {
			if (record.group) {
				wgpuBindGroupRelease(record.group);
			}
		}
		frame.records.clear();
		frame.bases.clear();
		frame.entries.clear();
		frame.recordKeys.clear();
		std::fill(std::begin(frame.recordSlots), std::end(frame.recordSlots), 0u);
	}

	TransientSet TransientSetWriter::Commit() {
		if (!_device || _device->lost) {
			return {};
		}
		DeviceImpl& impl = *_device;
		PipelineResource& pipeline = impl.pipelines.slots[_pipelineIndex].resource;
		if (_setIndex >= std::max(pipeline.setCount, pipeline.groupCount)) {
			SLT_LOG_WARN("Graphics", "TransientSetWriter: set {} not present on the pipeline", _setIndex);
			return {};
		}
		FrameContext& frame = impl.frames[impl.frameIndex];
		TransientRecord record;
		record.setIndex = _setIndex;
		record.layoutIndex = _setIndex < pipeline.groupCount ? pipeline.groupLayouts[_setIndex] : NO_LAYOUT;
		record.heapGeneration = impl.heapGeneration;
		const GroupLayout* layout = record.layoutIndex != NO_LAYOUT ? &impl.groupLayouts[record.layoutIndex] : nullptr;

		auto resolveBuffer = [&](const StagedWrite& staged, u32 binding) -> BufferResource* {
			BufferResource* buffer = impl.buffers.Resolve(BufferHandle{staged.resourceIndex, staged.resourceGeneration});
			if (!buffer) {
				SLT_LOG_WARN("Graphics", "TransientSetWriter: stale buffer at binding {}", binding);
				return nullptr;
			}
			if (staged.type == DescriptorType::StorageBuffer && !HasFlag(buffer->usage, BufferUsage::Storage) &&
				!HasFlag(buffer->usage, BufferUsage::Vertex)) {
				SLT_LOG_ERROR("Graphics", "TransientSetWriter: the buffer at binding {} wasn't created with Storage usage", binding);
				return nullptr;
			}
			if (staged.offset % BINDING_OFFSET_ALIGNMENT != 0) {
				SLT_LOG_ERROR("Graphics", "TransientSetWriter: buffer offset {} at binding {} isn't a multiple of {} (allocate with default alignment)",
							  staged.offset, binding, BINDING_OFFSET_ALIGNMENT);
				return nullptr;
			}
			return buffer;
		};

		struct ResolvedEntry {
			WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
			u32 dynamicOffset = 0;
			bool heap = false;
		};
		auto resolve = [&](const StagedWrite& staged, const ShaderBinding& declared, ResolvedEntry& out) {
			switch (staged.type) {
			case DescriptorType::UniformBuffer:
			case DescriptorType::StorageBuffer: {
				BufferResource* buffer = resolveBuffer(staged, declared.binding);
				if (!buffer) {
					return false;
				}
				if (pipeline.compute) {
					SLT_LOG_ERROR("Graphics", "TransientSetWriter: a kernel's set {} binds a uniform buffer at binding {} (a WebGPU kernel takes none)",
								  _setIndex, declared.binding);
					return false;
				}
				u64 base = 0;
				WGPUBuffer gpu = impl.GPUBufferOf(*buffer, base);
				if (!gpu) {
					return false;
				}
				u64 size = staged.range == WHOLE_BUFFER ? buffer->size - std::min(buffer->size, staged.offset) : staged.range;
				if (declared.kind == BindingKind::UniformBuffer) {
					// binding must cover WGSL's uniform struct, rounded up to 16 B
					size = std::min<u64>(AlignUp(size, 16), impl.limits.maxUniformBufferBindingSize);
					out.entry.offset = 0;
					out.dynamicOffset = static_cast<u32>(base + staged.offset);
				} else {
					out.entry.offset = base + staged.offset;
				}
				out.entry.buffer = gpu;
				out.entry.size = AlignUp(size, 4);
				out.heap = buffer->inHeap;
				return true;
			}
			case DescriptorType::SampledTexture: {
				TextureResource* texture = impl.textures.Resolve(TextureHandle{staged.resourceIndex, staged.resourceGeneration});
				if (!texture) {
					SLT_LOG_WARN("Graphics", "TransientSetWriter: stale texture at binding {}", declared.binding);
					return false;
				}
				if (texture->state != ResourceState::ShaderResource) {
					SLT_LOG_ERROR("Graphics", "TransientSetWriter: texture at binding {} is in state {}, not ShaderResource (missing TransitionTexture)",
								  declared.binding, ResourceStateName(texture->state));
				}
				out.entry.textureView = texture->view;
				return texture->view != nullptr;
			}
			case DescriptorType::Sampler: {
				SamplerResource* sampler = impl.samplers.Resolve(SamplerHandle{staged.resourceIndex, staged.resourceGeneration});
				if (!sampler) {
					SLT_LOG_WARN("Graphics", "TransientSetWriter: stale sampler at binding {}", declared.binding);
					return false;
				}
				out.entry.sampler = sampler->sampler;
				return sampler->sampler != nullptr;
			}
			case DescriptorType::Count:
				break;
			}
			return false;
		};

		HeapBase bases[MAX_WRITES];
		WGPUBindGroupEntry entries[MAX_WRITES];
		const std::span<const PipelineBinding> bindings = pipeline.bindings.OfSet(_setIndex);
		for (u32 slot = 0; slot < bindings.size(); ++slot) {
			const PipelineBinding& binding = bindings[slot];
			const u32 bit = 1u << slot;
			const bool written = (_written & bit) != 0;
			const bool usable = written && _writes[slot].type == binding.type;
			if (!usable && (pipeline.unwrittenReported[_setIndex] & bit) == 0) {
				pipeline.unwrittenReported[_setIndex] |= bit;
				SLT_LOG_ERROR("Graphics", "TransientSetWriter: binding {} of set {} {} ('{}')", binding.binding, _setIndex,
							  written ? "is written as another type" : "isn't written", pipeline.debugName);
			}
			if (pipeline.compute && binding.type == DescriptorType::StorageBuffer) {
				const BufferResource* buffer = usable ? resolveBuffer(_writes[slot], binding.binding) : nullptr;
				if (!buffer) {
					return {};
				}
				if (!buffer->inHeap) {
					SLT_LOG_ERROR("Graphics", "TransientSetWriter: binding {} of set {} has no heap base (needs a heap buffer)", binding.binding, _setIndex);
					return {};
				}
				bases[record.baseCount++] = {_setIndex * BASES_PER_SET + binding.binding, static_cast<u32>(buffer->range.offset + _writes[slot].offset)};
				continue;
			}
			const ShaderBinding* declared = nullptr;
			for (const ShaderBinding& entry : layout->entries) {
				declared = entry.binding == binding.binding ? &entry : declared;
			}
			ResolvedEntry resolved;
			if (!usable || !resolve(_writes[slot], *declared, resolved)) {
				resolved = ResolvedEntry{};
				if (!impl.UnwrittenEntry(*declared, resolved.entry)) {
					return {};
				}
			}
			resolved.entry.binding = binding.binding;
			if (declared->dynamicOffset) {
				record.dynamicOffsets[record.dynamicCount++] = resolved.dynamicOffset;
			}
			if (resolved.heap) {
				record.heapEntries |= 1u << record.entryCount;
			}
			entries[record.entryCount++] = resolved.entry;
		}

		if (!layout) {
			record.group = _setIndex < pipeline.groupCount ? impl.emptyGroup : nullptr;
		} else {
			record.group = impl.FindOrCreateGroup(record.layoutIndex, {entries, record.entryCount}, pipeline.debugName);
			if (!record.group) {
				return {};
			}
		}
		for (u32 i = 1; i < record.baseCount; ++i) {
			const TransientRecord::Base item = record.bases[i];
			u32 j = i;
			while (j > 0 && record.bases[j - 1].word > item.word) {
				record.bases[j] = record.bases[j - 1];
				--j;
			}
			record.bases[j] = item;
		}
		u64 key = 1469598103934665603ull;
		auto mix = [&key](u64 value) {
			key ^= value;
			key *= 1099511628211ull;
		};
		mix(record.setIndex);
		mix(record.layoutIndex);
		mix(reinterpret_cast<u64>(record.group));
		for (u32 i = 0; i < record.dynamicCount; ++i) {
			mix(record.dynamicOffsets[i]);
		}
		for (u32 i = 0; i < record.baseCount; ++i) {
			mix((static_cast<u64>(bases[i].word) << 32) | bases[i].offset);
		}
		u32 free = FrameContext::RECORD_SLOTS;
		for (u32 probe = 0; probe < FrameContext::RECORD_PROBES; ++probe) {
			const u32 slot = (static_cast<u32>(key) + probe) & (FrameContext::RECORD_SLOTS - 1);
			if (frame.recordSlots[slot] == 0) {
				free = slot;
				break;
			}
			const u32 index = frame.recordSlots[slot] - 1;
			if (frame.recordKeys[index] != key) {
				continue;
			}
			const TransientRecord& earlier = frame.records[index];
			const bool same = earlier.setIndex == record.setIndex && earlier.layoutIndex == record.layoutIndex && earlier.group == record.group &&
							  earlier.dynamicCount == record.dynamicCount && earlier.baseCount == record.baseCount &&
							  std::equal(record.dynamicOffsets, record.dynamicOffsets + record.dynamicCount, earlier.dynamicOffsets) &&
							  std::equal(bases, bases + record.baseCount, frame.bases.begin() + earlier.firstBase,
										 [](const HeapBase& a, const HeapBase& b) { return a.word == b.word && a.offset == b.offset; });
			if (same) {
				return TransientSet{static_cast<u64>(index) + 1};
			}
		}
		if (record.group) {
			wgpuBindGroupAddRef(record.group);
		}
		record.firstBase = static_cast<u32>(frame.bases.size());
		record.firstEntry = static_cast<u32>(frame.entries.size());
		frame.bases.insert(frame.bases.end(), bases, bases + record.baseCount);
		frame.entries.insert(frame.entries.end(), entries, entries + record.entryCount);
		frame.records.push_back(record);
		frame.recordKeys.push_back(key);
		if (free != FrameContext::RECORD_SLOTS) {
			frame.recordSlots[free] = static_cast<u32>(frame.records.size());
		}
		return TransientSet{static_cast<u64>(frame.records.size())};
	}

} // namespace Shalltear::RHI
