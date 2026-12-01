#include "Graphics/SpirvSplitAccess.h"

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <unordered_map>

namespace Shalltear {

	namespace {

		constexpr u32 SPIRV_MAGIC = 0x07230203;
		constexpr u32 HEADER_WORDS = 5;
		constexpr u32 MAX_BOUND = 0x3FFFFF;
		constexpr u32 MAX_LEAVES = 4096;

		enum SpvOp : u16 {
			OpUndef = 1,
			OpTypeInt = 21,
			OpTypeFloat = 22,
			OpTypeVector = 23,
			OpTypeMatrix = 24,
			OpTypeArray = 28,
			OpTypeStruct = 30,
			OpTypePointer = 32,
			OpConstant = 43,
			OpFunction = 54,
			OpFunctionParameter = 55,
			OpFunctionCall = 57,
			OpVariable = 59,
			OpLoad = 61,
			OpStore = 62,
			OpAccessChain = 65,
			OpInBoundsAccessChain = 66,
			OpPtrAccessChain = 67,
			OpInBoundsPtrAccessChain = 70,
			OpDecorate = 71,
			OpMemberDecorate = 72,
			OpCompositeConstruct = 80,
			OpCompositeExtract = 81,
			OpCopyObject = 83,
			OpConvertUToPtr = 120,
			OpBitcast = 124,
			OpSelect = 169,
			OpPhi = 245,
			OpCopyLogical = 400,
		};

		constexpr u32 STORAGE_PHYSICAL_STORAGE_BUFFER = 5349;

		constexpr u32 DECORATION_ROW_MAJOR = 4;
		constexpr u32 DECORATION_COL_MAJOR = 5;
		constexpr u32 DECORATION_ARRAY_STRIDE = 6;
		constexpr u32 DECORATION_MATRIX_STRIDE = 7;
		constexpr u32 DECORATION_OFFSET = 35;

		constexpr u32 MEMORY_ALIGNED = 0x2;
		constexpr u32 MEMORY_WITH_ID = 0x8 | 0x10 | 0x10000 | 0x20000;
		constexpr u32 MEMORY_KNOWN = 0x1 | MEMORY_ALIGNED | 0x4 | 0x20 | MEMORY_WITH_ID;

		struct TypeInfo {
			u16 op = 0;
			u32 first = 0;
			u32 count = 0;
		};

		struct MemberLayout {
			u32 offset = 0;
			u32 matrixStride = 0;
			bool hasOffset = false;
			bool rowMajor = false;
		};

		struct MatrixLayout {
			u32 stride = 0;
			bool rowMajor = false;
		};

		struct Part {
			u32 type = 0;
			u32 offset = 0;
			u32 alignmentCap = 0;
			MatrixLayout matrix;
		};

		u32 AlignmentAt(u32 base, u32 offset, u32 cap) {
			const u32 alignment = offset == 0 ? base : std::min(base, offset & (~offset + 1));
			return cap != 0 ? std::min(alignment, cap) : alignment;
		}

		class Splitter {
		public:
			Splitter(const u32* words, size_t wordCount) : _words(words), _wordCount(wordCount), _bound(words[3]) {}

			bool Scan() {
				_resultType.assign(_bound, 0);
				_types.assign(_bound, TypeInfo{});
				_arrayStride.assign(_bound, 0);
				for (size_t at = HEADER_WORDS; at < _wordCount;) {
					const u16 op = static_cast<u16>(_words[at] & 0xFFFF);
					const u32 length = _words[at] >> 16;
					if (length == 0 || at + length > _wordCount || !Record(op, static_cast<u32>(at), length)) {
						return false;
					}
					at += length;
				}
				return _functionsAt != 0;
			}

			u32 Plan() {
				u32 split = 0;
				for (size_t at = _functionsAt; at < _wordCount;) {
					const u16 op = static_cast<u16>(_words[at] & 0xFFFF);
					const u32 length = _words[at] >> 16;
					if (op == OpLoad || op == OpStore) {
						split += PlanAccess(static_cast<u32>(at), op, length) ? 1u : 0u;
					}
					at += length;
				}
				return split;
			}

			void Write(Vector<u8>& spirv) const {
				Vector<u32> out{GetMemoryResource(MemTag::Asset)};
				out.reserve(_wordCount + _globals.size() + _added);
				out.insert(out.end(), _words, _words + HEADER_WORDS);
				out[3] = _bound;
				for (size_t at = HEADER_WORDS; at < _wordCount;) {
					const u32 length = _words[at] >> 16;
					if (at == _functionsAt) {
						out.insert(out.end(), _globals.begin(), _globals.end());
					}
					const auto replaced = _replacements.find(static_cast<u32>(at));
					if (replaced != _replacements.end()) {
						out.insert(out.end(), replaced->second.begin(), replaced->second.end());
					} else {
						out.insert(out.end(), _words + at, _words + at + length);
					}
					at += length;
				}
				spirv.resize(out.size() * 4);
				std::memcpy(spirv.data(), out.data(), spirv.size());
			}
		private:
			struct Access {
				Vector<u32> memoryOperands{GetMemoryResource(MemTag::Asset)};
				Vector<u32> words{GetMemoryResource(MemTag::Asset)};
				u32 baseAlignment = 0;
				u32 alignedAt = 0;
				u32 leaves = 0;
			};

			const u32* _words;
			size_t _wordCount;
			u32 _bound;
			size_t _functionsAt = 0;
			size_t _added = 0;
			u32 _intType = 0;

			Vector<u32> _resultType{GetMemoryResource(MemTag::Asset)};
			Vector<TypeInfo> _types{GetMemoryResource(MemTag::Asset)};
			Vector<u32> _arrayStride{GetMemoryResource(MemTag::Asset)};
			std::unordered_map<u64, MemberLayout> _members;
			std::unordered_map<u32, u32> _constantValues;
			std::unordered_map<u32, u32> _intConstants;
			std::unordered_map<u32, u32> _addressPointers;

			Vector<u32> _globals{GetMemoryResource(MemTag::Asset)};
			std::unordered_map<u32, Vector<u32>> _replacements;

			static u64 MemberKey(u32 type, u32 member) { return (static_cast<u64>(type) << 32) | member; }

			u32 Operand(u32 at, u32 index) const { return _words[at + 1 + index]; }

			bool ValidId(u32 id) const { return id != 0 && id < _types.size(); }

			bool Record(u16 op, u32 at, u32 length) {
				const u32 operands = length - 1;
				switch (op) {
				case OpTypeInt:
				case OpTypeFloat:
				case OpTypeVector:
				case OpTypeMatrix:
				case OpTypeArray:
				case OpTypeStruct:
				case OpTypePointer: {
					if (operands < 1 || !ValidId(Operand(at, 0))) {
						return false;
					}
					TypeInfo& type = _types[Operand(at, 0)];
					type.op = op;
					type.first = at + 2;
					type.count = operands - 1;
					if (op == OpTypeInt && operands >= 3 && Operand(at, 1) == 32 && _intType == 0) {
						_intType = Operand(at, 0);
					}
					if (op == OpTypePointer && operands >= 3 && Operand(at, 1) == STORAGE_PHYSICAL_STORAGE_BUFFER) {
						_addressPointers.emplace(Operand(at, 2), Operand(at, 0));
					}
					break;
				}
				case OpConstant:
					if (operands >= 3 && ValidId(Operand(at, 1))) {
						_constantValues[Operand(at, 1)] = Operand(at, 2);
						if (Operand(at, 0) == _intType && operands == 3) {
							_intConstants.emplace(Operand(at, 2), Operand(at, 1));
						}
					}
					break;
				case OpDecorate:
					if (operands >= 3 && Operand(at, 1) == DECORATION_ARRAY_STRIDE && ValidId(Operand(at, 0))) {
						_arrayStride[Operand(at, 0)] = Operand(at, 2);
					}
					break;
				case OpMemberDecorate:
					if (operands >= 3) {
						MemberLayout& member = _members[MemberKey(Operand(at, 0), Operand(at, 1))];
						const u32 decoration = Operand(at, 2);
						if (decoration == DECORATION_OFFSET && operands >= 4) {
							member.offset = Operand(at, 3);
							member.hasOffset = true;
						} else if (decoration == DECORATION_MATRIX_STRIDE && operands >= 4) {
							member.matrixStride = Operand(at, 3);
						} else if (decoration == DECORATION_ROW_MAJOR) {
							member.rowMajor = true;
						} else if (decoration == DECORATION_COL_MAJOR) {
							member.rowMajor = false;
						}
					}
					break;
				case OpFunction:
					if (_functionsAt == 0) {
						_functionsAt = at;
					}
					break;
				case OpUndef:
				case OpFunctionParameter:
				case OpFunctionCall:
				case OpVariable:
				case OpLoad:
				case OpAccessChain:
				case OpInBoundsAccessChain:
				case OpPtrAccessChain:
				case OpInBoundsPtrAccessChain:
				case OpCompositeExtract:
				case OpCopyObject:
				case OpConvertUToPtr:
				case OpBitcast:
				case OpSelect:
				case OpPhi:
				case OpCopyLogical:
					if (operands >= 2 && ValidId(Operand(at, 1))) {
						_resultType[Operand(at, 1)] = Operand(at, 0);
					}
					break;
				default:
					break;
				}
				return true;
			}

			const TypeInfo* Type(u32 id) const { return ValidId(id) && _types[id].op != 0 ? &_types[id] : nullptr; }

			u32 TypeWord(const TypeInfo& type, u32 index) const { return index < type.count ? _words[type.first + index] : 0; }

			bool IsSplittable(u32 typeId) const {
				const TypeInfo* type = Type(typeId);
				return type && (type->op == OpTypeStruct || type->op == OpTypeArray || type->op == OpTypeMatrix);
			}

			bool IsRowMajorMatrix(u32 typeId, const MatrixLayout& matrix) const {
				const TypeInfo* type = Type(typeId);
				return type && type->op == OpTypeMatrix && matrix.stride != 0 && matrix.rowMajor;
			}

			u32 AddressPointee(u32 pointerId) const {
				if (!ValidId(pointerId)) {
					return 0;
				}
				const TypeInfo* pointer = Type(_resultType[pointerId]);
				if (!pointer || pointer->op != OpTypePointer || TypeWord(*pointer, 0) != STORAGE_PHYSICAL_STORAGE_BUFFER) {
					return 0;
				}
				return TypeWord(*pointer, 1);
			}

			u32 ScalarBytes(u32 typeId) const {
				const TypeInfo* type = Type(typeId);
				if (!type) {
					return 0;
				}
				if (type->op == OpTypeVector) {
					return ScalarBytes(TypeWord(*type, 0));
				}
				return type->op == OpTypeInt || type->op == OpTypeFloat ? TypeWord(*type, 0) / 8 : 0;
			}

			u32 NewId() { return _bound++; }

			u32 IntConstant(u32 value) {
				const auto found = _intConstants.find(value);
				if (found != _intConstants.end()) {
					return found->second;
				}
				if (_intType == 0) {
					_intType = NewId();
					_globals.insert(_globals.end(), {(4u << 16) | OpTypeInt, _intType, 32u, 0u});
				}
				const u32 id = NewId();
				_globals.insert(_globals.end(), {(4u << 16) | OpConstant, _intType, id, value});
				_intConstants.emplace(value, id);
				return id;
			}

			u32 AddressPointer(u32 pointee) {
				const auto found = _addressPointers.find(pointee);
				if (found != _addressPointers.end()) {
					return found->second;
				}
				const u32 id = NewId();
				_globals.insert(_globals.end(), {(4u << 16) | OpTypePointer, id, STORAGE_PHYSICAL_STORAGE_BUFFER, pointee});
				_addressPointers.emplace(pointee, id);
				return id;
			}

			bool Parts(u32 typeId, const MatrixLayout& matrix, Vector<Part>& parts) const {
				const TypeInfo& type = *Type(typeId);
				parts.clear();
				if (type.op == OpTypeStruct) {
					for (u32 member = 0; member < type.count; ++member) {
						const auto layout = _members.find(MemberKey(typeId, member));
						if (layout == _members.end() || !layout->second.hasOffset) {
							return false;
						}
						parts.push_back({TypeWord(type, member), layout->second.offset, 0, {layout->second.matrixStride, layout->second.rowMajor}});
					}
					return !parts.empty();
				}
				if (type.op == OpTypeArray) {
					const auto length = _constantValues.find(TypeWord(type, 1));
					const u32 stride = _arrayStride[typeId];
					if (length == _constantValues.end() || stride == 0 || length->second == 0 || length->second > MAX_LEAVES) {
						return false;
					}
					for (u32 element = 0; element < length->second; ++element) {
						parts.push_back({TypeWord(type, 0), element * stride, 0, matrix});
					}
					return true;
				}
				const u32 column = TypeWord(type, 0);
				const TypeInfo* columnType = Type(column);
				const u32 scalarBytes = ScalarBytes(column);
				if (!columnType || columnType->op != OpTypeVector || scalarBytes == 0) {
					return false;
				}
				for (u32 index = 0; index < TypeWord(type, 1); ++index) {
					// bare matrix has no MatrixStride (column offsets past 1st unknown)
					const bool strided = matrix.stride != 0 || index == 0;
					parts.push_back({column, strided ? index * matrix.stride : 0, strided ? 0 : scalarBytes, matrix});
				}
				return !parts.empty();
			}

			u32 Chain(Access& access, u32 base, u32 pointee, std::initializer_list<u32> indices) {
				const u32 id = NewId();
				const u32 pointer = AddressPointer(pointee);
				access.words.insert(access.words.end(), {((4u + static_cast<u32>(indices.size())) << 16) | OpAccessChain, pointer, id, base});
				for (u32 index : indices) {
					access.words.push_back(IntConstant(index));
				}
				return id;
			}

			void MemoryOperands(Access& access, u32 offset, u32 cap) {
				const u32 alignment = AlignmentAt(access.baseAlignment, offset, cap);
				for (u32 i = 0; i < access.memoryOperands.size(); ++i) {
					access.words.push_back(i == access.alignedAt ? alignment : access.memoryOperands[i]);
				}
				++access.leaves;
			}

			u32 LoadLeaf(Access& access, u32 pointer, u32 type, u32 offset, u32 cap) {
				const u32 id = NewId();
				access.words.insert(access.words.end(), {((4u + static_cast<u32>(access.memoryOperands.size())) << 16) | OpLoad, type, id, pointer});
				MemoryOperands(access, offset, cap);
				return id;
			}

			void StoreLeaf(Access& access, u32 pointer, u32 value, u32 offset, u32 cap) {
				access.words.insert(access.words.end(), {((3u + static_cast<u32>(access.memoryOperands.size())) << 16) | OpStore, pointer, value});
				MemoryOperands(access, offset, cap);
			}

			u32 Construct(Access& access, u32 type, const Vector<u32>& parts, u32 result) {
				const u32 id = result != 0 ? result : NewId();
				access.words.insert(access.words.end(), {((3u + static_cast<u32>(parts.size())) << 16) | OpCompositeConstruct, type, id});
				access.words.insert(access.words.end(), parts.begin(), parts.end());
				return id;
			}

			u32 Extract(Access& access, u32 type, u32 composite, std::initializer_list<u32> indices) {
				const u32 id = NewId();
				access.words.insert(access.words.end(), {((4u + static_cast<u32>(indices.size())) << 16) | OpCompositeExtract, type, id, composite});
				access.words.insert(access.words.end(), indices.begin(), indices.end());
				return id;
			}

			bool Load(Access& access, u32 pointer, u32 typeId, u32 offset, u32 cap, const MatrixLayout& matrix, u32 result, u32& loaded) {
				if (!IsSplittable(typeId)) {
					loaded = LoadLeaf(access, pointer, typeId, offset, cap);
					return access.leaves <= MAX_LEAVES;
				}
				Vector<Part> parts{GetMemoryResource(MemTag::Asset)};
				if (!Parts(typeId, matrix, parts)) {
					return false;
				}
				Vector<u32> values{GetMemoryResource(MemTag::Asset)};
				for (u32 index = 0; index < parts.size(); ++index) {
					const Part& part = parts[index];
					u32 value = 0;
					if (IsRowMajorMatrix(typeId, matrix)) {
						const TypeInfo& column = *Type(part.type);
						const u32 scalar = TypeWord(column, 0);
						Vector<u32> scalars{GetMemoryResource(MemTag::Asset)};
						for (u32 row = 0; row < TypeWord(column, 1); ++row) {
							const u32 element = Chain(access, pointer, scalar, {index, row});
							scalars.push_back(LoadLeaf(access, element, scalar, offset + row * matrix.stride + index * ScalarBytes(scalar), cap));
						}
						value = Construct(access, part.type, scalars, 0);
					} else if (!Load(access, Chain(access, pointer, part.type, {index}), part.type, offset + part.offset,
									 part.alignmentCap != 0 ? part.alignmentCap : cap, part.matrix, 0, value)) {
						return false;
					}
					values.push_back(value);
				}
				loaded = Construct(access, typeId, values, result);
				return access.leaves <= MAX_LEAVES;
			}

			bool Store(Access& access, u32 pointer, u32 typeId, u32 value, u32 offset, u32 cap, const MatrixLayout& matrix) {
				if (!IsSplittable(typeId)) {
					StoreLeaf(access, pointer, value, offset, cap);
					return access.leaves <= MAX_LEAVES;
				}
				Vector<Part> parts{GetMemoryResource(MemTag::Asset)};
				if (!Parts(typeId, matrix, parts)) {
					return false;
				}
				for (u32 index = 0; index < parts.size(); ++index) {
					const Part& part = parts[index];
					if (IsRowMajorMatrix(typeId, matrix)) {
						const TypeInfo& column = *Type(part.type);
						const u32 scalar = TypeWord(column, 0);
						for (u32 row = 0; row < TypeWord(column, 1); ++row) {
							const u32 element = Chain(access, pointer, scalar, {index, row});
							StoreLeaf(access, element, Extract(access, scalar, value, {index, row}),
									  offset + row * matrix.stride + index * ScalarBytes(scalar), cap);
						}
					} else {
						const u32 child = Chain(access, pointer, part.type, {index});
						const u32 extracted = Extract(access, part.type, value, {index});
						if (!Store(access, child, part.type, extracted, offset + part.offset, part.alignmentCap != 0 ? part.alignmentCap : cap,
								   part.matrix)) {
							return false;
						}
					}
				}
				return access.leaves <= MAX_LEAVES;
			}

			bool ReadMemoryOperands(u32 at, u32 first, u32 length, Access& access) const {
				if (first >= length) {
					return false;
				}
				const u32 mask = _words[at + first];
				if ((mask & MEMORY_ALIGNED) == 0 || (mask & ~MEMORY_KNOWN) != 0) {
					return false;
				}
				access.memoryOperands.push_back(mask);
				u32 next = first + 1;
				for (u32 bit = 1; bit != 0 && bit <= mask; bit <<= 1) {
					if ((mask & bit) == 0 || (bit != MEMORY_ALIGNED && (bit & MEMORY_WITH_ID) == 0)) {
						continue;
					}
					if (next >= length) {
						return false;
					}
					if (bit == MEMORY_ALIGNED) {
						access.baseAlignment = _words[at + next];
						access.alignedAt = static_cast<u32>(access.memoryOperands.size());
					}
					access.memoryOperands.push_back(_words[at + next]);
					++next;
				}
				const u32 alignment = access.baseAlignment;
				return next == length && alignment != 0 && (alignment & (alignment - 1)) == 0;
			}

			bool PlanAccess(u32 at, u16 op, u32 length) {
				const bool load = op == OpLoad;
				if (length < (load ? 4u : 3u)) {
					return false;
				}
				const u32 pointer = Operand(at, load ? 2 : 0);
				const u32 pointee = AddressPointee(pointer);
				if (!IsSplittable(pointee) || (load && Operand(at, 0) != pointee)) {
					return false;
				}
				Access access;
				if (!ReadMemoryOperands(at, load ? 4 : 3, length, access)) {
					return false;
				}
				const u32 bound = _bound;
				const u32 intType = _intType;
				const size_t globals = _globals.size();
				const auto intConstants = _intConstants;
				const auto addressPointers = _addressPointers;
				u32 loaded = 0;
				const bool split = load ? Load(access, pointer, pointee, 0, 0, {}, Operand(at, 1), loaded)
										: Store(access, pointer, pointee, Operand(at, 1), 0, 0, {});
				if (!split) {
					_bound = bound;
					_intType = intType;
					_globals.resize(globals);
					_intConstants = intConstants;
					_addressPointers = addressPointers;
					return false;
				}
				_added += access.words.size();
				_replacements.emplace(at, std::move(access.words));
				return true;
			}
		};

	} // anonymous namespace

	u32 SplitDeviceAddressAccesses(Vector<u8>& spirv) {
		if (spirv.size() < HEADER_WORDS * 4 || spirv.size() % 4 != 0) {
			return 0;
		}
		Vector<u32> words{GetMemoryResource(MemTag::Asset)};
		words.resize(spirv.size() / 4);
		std::memcpy(words.data(), spirv.data(), spirv.size());
		if (words[0] != SPIRV_MAGIC || words[3] == 0 || words[3] > MAX_BOUND) {
			return 0;
		}
		Splitter splitter(words.data(), words.size());
		if (!splitter.Scan()) {
			return 0;
		}
		const u32 split = splitter.Plan();
		if (split > 0) {
			splitter.Write(spirv);
		}
		return split;
	}

} // namespace Shalltear
