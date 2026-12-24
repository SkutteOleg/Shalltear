#include "Graphics/SpirvCasterInputs.h"

#include "Shalltear/Core/Containers.h"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace Shalltear {

	namespace {

		constexpr u32 SPIRV_MAGIC = 0x07230203;
		constexpr u32 HEADER_WORDS = 5;
		constexpr u32 MAX_BOUND = 0x3FFFFF;
		constexpr u32 NO_SET = ~0u;
		// must match CasterInputs.hlsli
		constexpr u32 MOVED_VERTICES_SET = 3;
		constexpr u32 VIEW_SET = 0;
		constexpr u32 VIEW_BINDING = 0;
		// sltViewProjection/sltCameraClipPosition, must match ShalltearView in ShalltearCommon.hlsli
		constexpr u32 VIEW_TRANSFORM_MEMBERS[] = {0, 28};
		constexpr u32 STORAGE_INPUT = 1;
		constexpr u32 STORAGE_PUSH_CONSTANT = 9;
		constexpr u32 STORAGE_PHYSICAL_BUFFER = 5349;
		constexpr u32 DECORATION_BINDING = 33;
		constexpr u32 DECORATION_DESCRIPTOR_SET = 34;

		enum SpvOp : u16 {
			OpTypePointer = 32,
			OpConstant = 43,
			OpConstantComposite = 44,
			OpFunctionCall = 57,
			OpVariable = 59,
			OpImageTexelPointer = 60,
			OpLoad = 61,
			OpAccessChain = 65,
			OpInBoundsAccessChain = 66,
			OpDecorate = 71,
			OpCompositeConstruct = 80,
			OpCompositeExtract = 81,
			OpCopyObject = 83,
			OpUConvert = 113,
			OpSConvert = 114,
			OpConvertUToPtr = 120,
			OpBitcast = 124,
			OpIAdd = 128,
			OpISub = 130,
			OpIMul = 132,
			OpSelect = 169,
			OpShiftRightLogical = 194,
			OpShiftLeftLogical = 196,
			OpBitwiseOr = 197,
			OpBitwiseAnd = 199,
			OpPhi = 245,
			OpKill = 252,
			OpCopyLogical = 400,
			OpTerminateInvocation = 4416,
			OpDemoteToHelperInvocation = 5380,
		};

		class CasterReads {
		public:
			explicit CasterReads(bool raw) : _raw(raw) {}

			bool Scan(std::span<const u8> spirv) {
				if (spirv.size() % 4 != 0 || spirv.size() / 4 <= HEADER_WORDS) {
					return false;
				}
				_words.resize(spirv.size() / 4);
				std::memcpy(_words.data(), spirv.data(), spirv.size());
				const u32 bound = _words[3];
				if (_words[0] != SPIRV_MAGIC || bound == 0 || bound > MAX_BOUND) {
					return false;
				}
				_sets.assign(bound, NO_SET);
				_bindings.assign(bound, 0);
				_definitions.assign(bound, 0);
				_bufferPointers.assign(bound, 0);
				for (size_t at = HEADER_WORDS; at < _words.size();) {
					const u32 length = _words[at] >> 16;
					if (length == 0 || at + length > _words.size() || !Record(static_cast<u32>(at), length)) {
						return false;
					}
					at += length;
				}
				return true;
			}

			ShaderCasterInputs Inputs() {
				if (HasFlag(_inputs, ShaderCasterInputs::Material)) {
					for (u32 address : _addresses) {
						if (ComesFromMaterial(address)) {
							return _inputs | ShaderCasterInputs::Frame;
						}
					}
				}
				return _inputs;
			}
			bool Discards() const { return _discards; }
		private:
			u32 OpAt(u32 at) const { return _words[at] & 0xFFFFu; }
			bool ValidId(u32 id) const { return id < _definitions.size(); }

			bool ReadsViewTransform(u32 at, u32 length) const {
				const u32 op = OpAt(at);
				const u32 variable = _words[at + 3];
				if (!_raw || (op != OpAccessChain && op != OpInBoundsAccessChain) || length < 5 || _sets[variable] != VIEW_SET ||
					_bindings[variable] != VIEW_BINDING || !ValidId(_words[at + 4])) {
					return false;
				}
				const u32 index = _definitions[_words[at + 4]];
				return index != 0 && OpAt(index) == OpConstant &&
					   std::find(std::begin(VIEW_TRANSFORM_MEMBERS), std::end(VIEW_TRANSFORM_MEMBERS), _words[index + 3]) != std::end(VIEW_TRANSFORM_MEMBERS);
			}

			bool Record(u32 at, u32 length) {
				const u32 op = OpAt(at);
				switch (op) {
				case OpKill:
				case OpTerminateInvocation:
				case OpDemoteToHelperInvocation:
					_discards = true;
					return true;
				case OpDecorate:
					if (length >= 4 && ValidId(_words[at + 1])) {
						const u32 decoration = _words[at + 2];
						if (decoration == DECORATION_DESCRIPTOR_SET) {
							_sets[_words[at + 1]] = _words[at + 3];
						} else if (decoration == DECORATION_BINDING) {
							_bindings[_words[at + 1]] = _words[at + 3];
						}
					}
					return true;
				case OpTypePointer:
					if (length < 4 || !ValidId(_words[at + 1])) {
						return false;
					}
					_bufferPointers[_words[at + 1]] = _words[at + 2] == STORAGE_PHYSICAL_BUFFER ? 1 : 0;
					return true;
				case OpFunctionCall:
					// callee's reads aren't followed
					_inputs |= ShaderCasterInputs::Frame;
					return true;
				case OpLoad:
				case OpAccessChain:
				case OpInBoundsAccessChain:
				case OpImageTexelPointer:
				case OpCopyObject:
					if (length < 4 || !ValidId(_words[at + 2]) || !ValidId(_words[at + 3])) {
						return false;
					}
					_definitions[_words[at + 2]] = at;
					if (const u32 set = _sets[_words[at + 3]]; set != NO_SET && !ReadsViewTransform(at, length)) {
						_inputs |= set == MATERIAL_DESCRIPTOR_SET ? ShaderCasterInputs::Material
								   : set == MOVED_VERTICES_SET	  ? ShaderCasterInputs::MovedVertices
																  : ShaderCasterInputs::Frame;
					}
					return true;
				case OpBitcast:
				case OpConvertUToPtr:
					if (length < 4 || !ValidId(_words[at + 1]) || !ValidId(_words[at + 2])) {
						return false;
					}
					_definitions[_words[at + 2]] = at;
					if (_bufferPointers[_words[at + 1]]) {
						_addresses.push_back(_words[at + 3]);
					}
					return true;
				case OpConstant:
					if (length < 4) {
						return false;
					}
					[[fallthrough]];
				case OpConstantComposite:
				case OpVariable:
				case OpCompositeConstruct:
				case OpCompositeExtract:
				case OpUConvert:
				case OpSConvert:
				case OpIAdd:
				case OpISub:
				case OpIMul:
				case OpSelect:
				case OpShiftRightLogical:
				case OpShiftLeftLogical:
				case OpBitwiseOr:
				case OpBitwiseAnd:
				case OpPhi:
				case OpCopyLogical:
					if (length < 3 || !ValidId(_words[at + 2])) {
						return false;
					}
					_definitions[_words[at + 2]] = at;
					return true;
				default:
					return true;
				}
			}

			bool ComesFromMaterial(u32 id) {
				_pending.assign(1, id);
				_visited.assign(_definitions.size(), 0);
				while (!_pending.empty()) {
					const u32 next = _pending.back();
					_pending.pop_back();
					if (!ValidId(next) || _definitions[next] == 0) {
						return true;
					}
					if (_visited[next]) {
						continue;
					}
					_visited[next] = 1;
					const u32 at = _definitions[next];
					const u32 length = _words[at] >> 16;
					switch (OpAt(at)) {
					case OpConstant:
					case OpConstantComposite:
						break;
					case OpVariable:
						if (length < 4 || (_words[at + 3] != STORAGE_INPUT && _words[at + 3] != STORAGE_PUSH_CONSTANT)) {
							return true;
						}
						break;
					case OpLoad:
					case OpAccessChain:
					case OpInBoundsAccessChain:
					case OpCopyObject:
					case OpCompositeExtract:
					case OpUConvert:
					case OpSConvert:
					case OpBitcast:
					case OpConvertUToPtr:
					case OpCopyLogical:
						_pending.push_back(_words[at + 3]);
						break;
					case OpPhi:
						for (u32 word = 3; word < length; word += 2) {
							_pending.push_back(_words[at + word]);
						}
						break;
					default:
						for (u32 word = 3; word < length; ++word) {
							_pending.push_back(_words[at + word]);
						}
						break;
					}
				}
				return false;
			}

			Vector<u32> _words{GetMemoryResource(MemTag::Asset)};
			Vector<u32> _sets{GetMemoryResource(MemTag::Asset)};
			Vector<u32> _bindings{GetMemoryResource(MemTag::Asset)};
			Vector<u32> _definitions{GetMemoryResource(MemTag::Asset)};
			Vector<u8> _bufferPointers{GetMemoryResource(MemTag::Asset)};
			Vector<u8> _visited{GetMemoryResource(MemTag::Asset)};
			Vector<u32> _addresses{GetMemoryResource(MemTag::Asset)};
			Vector<u32> _pending{GetMemoryResource(MemTag::Asset)};
			bool _raw = false;
			bool _discards = false;
			ShaderCasterInputs _inputs = ShaderCasterInputs::None;
		};

		ShaderCasterInputs ReadStages(std::span<const u8> vertex, std::span<const u8> pixel, bool clips, bool raw) {
			CasterReads vertexReads(raw);
			CasterReads pixelReads(raw);
			if (!vertexReads.Scan(vertex) || !pixelReads.Scan(pixel)) {
				return UNKNOWN_CASTER_INPUTS;
			}
			if (clips) {
				return vertexReads.Inputs() | pixelReads.Inputs();
			}
			return vertexReads.Inputs() | (pixelReads.Discards() ? ShaderCasterInputs::DiscardedPixels : ShaderCasterInputs::None);
		}

	} // anonymous namespace

	ShaderCasterInputs ReadCasterInputs(std::span<const u8> vertex, std::span<const u8> pixel, bool clips) {
		return ReadStages(vertex, pixel, clips, false);
	}

	ShaderCasterInputs ReadRawCasterInputs(std::span<const u8> vertex, std::span<const u8> pixel, bool clips) {
		return ReadStages(vertex, pixel, clips, true) | ShaderCasterInputs::MovedVertices;
	}

} // namespace Shalltear
