#include "Graphics/SpirvReads.h"

#include <algorithm>
#include <cstring>

namespace Shalltear::RHI {

	namespace {

		constexpr u32 SPIRV_MAGIC = 0x07230203;
		constexpr size_t HEADER_WORDS = 5;
		constexpr u32 DECORATION_BINDING = 33;
		constexpr u32 DECORATION_DESCRIPTOR_SET = 34;
		constexpr u32 IMAGE_3D = 2;
		constexpr u32 IMAGE_CUBE = 3;

		enum SpvOp : u16 {
			OpLine = 8,
			OpExtInst = 12,
			OpTypeInt = 21,
			OpTypeImage = 25,
			OpTypeArray = 28,
			OpTypeRuntimeArray = 29,
			OpTypePointer = 32,
			OpFunction = 54,
			OpFunctionEnd = 56,
			OpVariable = 59,
			OpLoad = 61,
			OpStore = 62,
			OpCopyMemory = 63,
			OpCopyMemorySized = 64,
			OpArrayLength = 68,
			OpDecorate = 71,
			OpVectorShuffle = 79,
			OpCompositeExtract = 81,
			OpCompositeInsert = 82,
			OpImageSampleImplicitLOD = 87,
			OpImageWrite = 99,
			OpLoopMerge = 246,
			OpSelectionMerge = 247,
			OpBranchConditional = 250,
			OpSwitch = 251,
		};

		struct WordRange {
			u32 first = 0;
			u32 end = 0;
		};

		// a literal may equal a variable's id
		WordRange IdWords(u32 op, u32 length) {
			switch (op) {
			case OpLoad:
			case OpArrayLength:
				return {3, 4};
			case OpStore:
			case OpCopyMemory:
			case OpCopyMemorySized:
				return {1, 3};
			case OpExtInst:
				return {5, length};
			case OpLine:
			case OpVariable:
			case OpVectorShuffle:
			case OpCompositeExtract:
			case OpCompositeInsert:
			case OpLoopMerge:
			case OpSelectionMerge:
			case OpBranchConditional:
			case OpSwitch:
				return {};
			default:
				return op >= OpImageSampleImplicitLOD && op <= OpImageWrite ? WordRange{} : WordRange{1, length};
			}
		}

		struct Resource {
			u32 id = 0;
			u32 set = 0;
			u32 binding = 0;
			u32 pointerType = 0;
			bool read = false;
		};

	} // anonymous namespace

	bool FindSpirvReads(std::span<const u8> spirv, Vector<SpirvRead>& out) {
		out.clear();
		const size_t count = spirv.size() / 4;
		auto word = [&spirv](size_t at) {
			u32 value = 0;
			std::memcpy(&value, spirv.data() + at * 4, 4);
			return value;
		};
		if (spirv.size() % 4 != 0 || count <= HEADER_WORDS || word(0) != SPIRV_MAGIC) {
			return false;
		}

		Vector<Resource> resources{GetMemoryResource(MemTag::Graphics)};
		Vector<size_t> types{GetMemoryResource(MemTag::Graphics)};
		auto find = [&resources](u32 id) {
			return std::find_if(resources.begin(), resources.end(), [id](const Resource& resource) { return resource.id == id; });
		};
		u32 lowest = ~0u;
		u32 highest = 0;
		bool inFunction = false;
		for (size_t at = HEADER_WORDS; at < count;) {
			const u32 op = word(at) & 0xFFFFu;
			const u32 length = word(at) >> 16;
			if (length == 0 || at + length > count) {
				return false;
			}
			if (op == OpFunction || op == OpFunctionEnd) {
				inFunction = op == OpFunction;
			} else if (inFunction) {
				const WordRange ids = IdWords(op, length);
				for (u32 i = ids.first; i < std::min(ids.end, length); ++i) {
					const u32 id = word(at + i);
					if (id < lowest || id > highest) {
						continue;
					}
					if (auto resource = find(id); resource != resources.end()) {
						resource->read = true;
					}
				}
			} else if (op == OpDecorate && length >= 4 && (word(at + 2) == DECORATION_DESCRIPTOR_SET || word(at + 2) == DECORATION_BINDING)) {
				const u32 id = word(at + 1);
				auto resource = find(id);
				if (resource == resources.end()) {
					resource = resources.insert(resources.end(), Resource{id});
				}
				(word(at + 2) == DECORATION_BINDING ? resource->binding : resource->set) = word(at + 3);
				lowest = std::min(lowest, id);
				highest = std::max(highest, id);
			} else if (op == OpVariable && length >= 4) {
				if (auto resource = find(word(at + 2)); resource != resources.end()) {
					resource->pointerType = word(at + 1);
				}
			} else if ((op == OpTypeInt && length >= 4) || (op == OpTypePointer && length >= 4) || (op == OpTypeImage && length >= 9) ||
					   ((op == OpTypeArray || op == OpTypeRuntimeArray) && length >= 3)) {
				types.push_back(at);
			}
			at += length;
		}

		auto typeAt = [&](u32 id) -> size_t {
			auto type = std::find_if(types.begin(), types.end(), [&](size_t at) { return word(at + 1) == id; });
			return type != types.end() ? *type : 0;
		};
		auto opAt = [&](size_t at) { return at != 0 ? word(at) & 0xFFFFu : 0u; };
		for (const Resource& resource : resources) {
			const bool known = std::any_of(out.begin(), out.end(), [&](const SpirvRead& read) {
				return read.set == resource.set && read.binding == resource.binding;
			});
			if (!resource.read || known) {
				continue;
			}
			SpirvRead& read = out.emplace_back();
			read.set = resource.set;
			read.binding = resource.binding;
			const size_t pointer = typeAt(resource.pointerType);
			size_t type = opAt(pointer) == OpTypePointer ? typeAt(word(pointer + 3)) : 0;
			if (opAt(type) == OpTypeArray || opAt(type) == OpTypeRuntimeArray) {
				type = typeAt(word(type + 2));
			}
			if (opAt(type) != OpTypeImage) {
				continue;
			}
			const u32 shape = word(type + 3);
			const bool arrayed = word(type + 5) != 0;
			if (shape == IMAGE_3D) {
				read.dimension = TextureDimension::Texture3D;
			} else if (shape == IMAGE_CUBE) {
				read.dimension = arrayed ? TextureDimension::CubeArray : TextureDimension::Cube;
			} else {
				read.dimension = arrayed ? TextureDimension::Texture2DArray : TextureDimension::Texture2D;
			}
			read.integer = opAt(typeAt(word(type + 2))) == OpTypeInt;
			read.multisampled = word(type + 6) != 0;
		}
		return true;
	}

} // namespace Shalltear::RHI
