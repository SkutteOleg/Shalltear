#include "Graphics/SpirvFloatChecks.h"

#include <cstring>
#include <span>

namespace Shalltear {

	namespace {

		constexpr u32 SPIRV_MAGIC = 0x07230203;
		constexpr u32 HEADER_WORDS = 5;
		constexpr u32 MAX_BOUND = 0x3FFFFF;
		constexpr u32 MAX_COMPONENTS = 4;
		constexpr u32 MAGNITUDE_BITS = 0x7FFFFFFFu;
		constexpr u32 INFINITY_BITS = 0x7F800000u;

		enum SpvOp : u16 {
			OpTypeBool = 20,
			OpTypeInt = 21,
			OpTypeFloat = 22,
			OpTypeVector = 23,
			OpConstant = 43,
			OpConstantComposite = 44,
			OpFunction = 54,
			OpBitcast = 124,
			OpIsNan = 156,
			OpIsInf = 157,
			OpIEqual = 170,
			OpUGreaterThan = 172,
			OpBitwiseAnd = 199,
		};

		struct TypeInfo {
			u16 op = 0;
			u32 element = 0;
			u32 count = 0;
		};

		struct Constant {
			u32 type = 0;
			u32 id = 0;
			u32 value = 0;
		};

		struct Check {
			u32 at = 0;
			u16 op = 0;
			u32 count = 0;
			u32 bits = 0;
			u32 masked = 0;
		};

		struct Uints {
			u32 type = 0;
			u32 magnitude = 0;
			u32 infinity = 0;
		};

		class FloatChecks {
		public:
			FloatChecks(const u32* words, size_t wordCount) : _words(words), _wordCount(wordCount), _bound(words[3]) {}

			bool Scan() {
				_types.assign(_bound, TypeInfo{});
				for (size_t at = HEADER_WORDS; at < _wordCount;) {
					const u16 op = static_cast<u16>(_words[at] & 0xFFFF);
					const u32 length = _words[at] >> 16;
					if (length == 0 || at + length > _wordCount || !Record(op, static_cast<u32>(at), length)) {
						return false;
					}
					at += length;
				}
				return true;
			}

			bool Plan() {
				if (_checks.empty() || _otherWidths) {
					return false;
				}
				for (Check& check : _checks) {
					const TypeInfo& result = _types[Operand(check.at, 0)];
					if (result.op == OpTypeBool) {
						check.count = 1;
					} else if (result.op == OpTypeVector && ValidId(result.element) && _types[result.element].op == OpTypeBool && result.count >= 2 &&
							   result.count <= MAX_COMPONENTS) {
						check.count = result.count;
					} else {
						return false;
					}
				}
				if (_uint == 0) {
					_uint = _bound++;
					_globals.insert(_globals.end(), {(4u << 16) | OpTypeInt, _uint, 32, 0});
				}
				for (const Check& check : _checks) {
					MakeUints(check.count);
				}
				for (Check& check : _checks) {
					check.bits = _bound++;
					check.masked = _bound++;
				}
				return _bound <= MAX_BOUND;
			}

			void Write(Vector<u8>& spirv) const {
				Vector<u32> out{GetMemoryResource(MemTag::Asset)};
				out.reserve(_wordCount + _globals.size() + _checks.size() * 10);
				out.insert(out.end(), _words, _words + HEADER_WORDS);
				out[3] = _bound;
				size_t next = 0;
				for (size_t at = HEADER_WORDS; at < _wordCount;) {
					const u32 length = _words[at] >> 16;
					if (at == _functionsAt) {
						out.insert(out.end(), _globals.begin(), _globals.end());
					}
					if (next < _checks.size() && _checks[next].at == at) {
						Replace(_checks[next++], out);
					} else {
						out.insert(out.end(), _words + at, _words + at + length);
					}
					at += length;
				}
				spirv.resize(out.size() * 4);
				std::memcpy(spirv.data(), out.data(), spirv.size());
			}

			u32 Count() const { return static_cast<u32>(_checks.size()); }
		private:
			const u32* _words;
			size_t _wordCount;
			u32 _bound;
			size_t _functionsAt = 0;
			u32 _uint = 0;
			bool _otherWidths = false;

			Vector<TypeInfo> _types{GetMemoryResource(MemTag::Asset)};
			Vector<Constant> _constants{GetMemoryResource(MemTag::Asset)};
			Vector<Constant> _splats{GetMemoryResource(MemTag::Asset)};
			Vector<Check> _checks{GetMemoryResource(MemTag::Asset)};
			Vector<u32> _globals{GetMemoryResource(MemTag::Asset)};
			Uints _uints[MAX_COMPONENTS + 1] = {};

			u32 Operand(u32 at, u32 index) const { return _words[at + 1 + index]; }

			bool ValidId(u32 id) const { return id != 0 && id < _types.size(); }

			bool Define(u32 id, const TypeInfo& type) {
				if (!ValidId(id)) {
					return false;
				}
				_types[id] = type;
				return true;
			}

			bool Record(u16 op, u32 at, u32 length) {
				switch (op) {
				case OpTypeBool:
					return length >= 2 && Define(Operand(at, 0), TypeInfo{op, 0, 1});
				case OpTypeInt:
					if (length < 4 || !Define(Operand(at, 0), TypeInfo{op, Operand(at, 1), Operand(at, 2)})) {
						return false;
					}
					if (Operand(at, 1) == 32 && Operand(at, 2) == 0 && _uint == 0) {
						_uint = Operand(at, 0);
					}
					return true;
				case OpTypeFloat:
					if (length < 3) {
						return false;
					}
					_otherWidths = _otherWidths || Operand(at, 1) != 32;
					return Define(Operand(at, 0), TypeInfo{op, Operand(at, 1), 1});
				case OpTypeVector:
					return length >= 4 && Define(Operand(at, 0), TypeInfo{op, Operand(at, 1), Operand(at, 2)});
				case OpConstant:
					if (length == 4) {
						_constants.push_back({Operand(at, 0), Operand(at, 1), Operand(at, 2)});
					}
					return true;
				case OpConstantComposite:
					if (length >= 5) {
						bool splat = true;
						for (u32 index = 3; index + 1 < length; ++index) {
							splat = splat && Operand(at, index) == Operand(at, 2);
						}
						if (splat) {
							_splats.push_back({Operand(at, 0), Operand(at, 1), Operand(at, 2)});
						}
					}
					return true;
				case OpFunction:
					_functionsAt = _functionsAt == 0 ? at : _functionsAt;
					return true;
				case OpIsNan:
				case OpIsInf:
					if (_functionsAt == 0 || length != 4 || !ValidId(Operand(at, 0)) || !ValidId(Operand(at, 1))) {
						return false;
					}
					_checks.push_back({at, op});
					return true;
				default:
					return true;
				}
			}

			u32 DeclareConstant(SpvOp op, u32 type, std::span<const u32> operands) {
				const u32 id = _bound++;
				_globals.insert(_globals.end(), {(static_cast<u32>(operands.size() + 3) << 16) | op, type, id});
				_globals.insert(_globals.end(), operands.begin(), operands.end());
				return id;
			}

			u32 FindVector(u32 element, u32 count) const {
				for (u32 id = 1; id < _types.size(); ++id) {
					if (_types[id].op == OpTypeVector && _types[id].element == element && _types[id].count == count) {
						return id;
					}
				}
				return 0;
			}

			u32 Find(const Vector<Constant>& constants, u32 type, u32 value) const {
				for (const Constant& constant : constants) {
					if (constant.type == type && constant.value == value) {
						return constant.id;
					}
				}
				return 0;
			}

			u32 ScalarConstant(u32 value) {
				const u32 found = Find(_constants, _uint, value);
				if (found != 0) {
					return found;
				}
				const u32 id = DeclareConstant(OpConstant, _uint, {&value, 1});
				_constants.push_back({_uint, id, value});
				return id;
			}

			u32 SplatConstant(u32 type, u32 count, u32 element) {
				const u32 found = Find(_splats, type, element);
				if (found != 0) {
					return found;
				}
				const u32 elements[MAX_COMPONENTS] = {element, element, element, element};
				const u32 id = DeclareConstant(OpConstantComposite, type, {elements, count});
				_splats.push_back({type, id, element});
				return id;
			}

			void MakeUints(u32 count) {
				Uints& uints = _uints[count];
				if (uints.type != 0) {
					return;
				}
				const u32 magnitude = ScalarConstant(MAGNITUDE_BITS);
				const u32 infinity = ScalarConstant(INFINITY_BITS);
				if (count == 1) {
					uints = {_uint, magnitude, infinity};
					return;
				}
				uints.type = FindVector(_uint, count);
				if (uints.type == 0) {
					uints.type = _bound++;
					_globals.insert(_globals.end(), {(4u << 16) | OpTypeVector, uints.type, _uint, count});
				}
				uints.magnitude = SplatConstant(uints.type, count, magnitude);
				uints.infinity = SplatConstant(uints.type, count, infinity);
			}

			void Replace(const Check& check, Vector<u32>& out) const {
				const Uints& uints = _uints[check.count];
				const u32 compare = check.op == OpIsNan ? OpUGreaterThan : OpIEqual;
				out.insert(out.end(), {(4u << 16) | OpBitcast, uints.type, check.bits, Operand(check.at, 2),
									   (5u << 16) | OpBitwiseAnd, uints.type, check.masked, check.bits, uints.magnitude,
									   (5u << 16) | compare, Operand(check.at, 0), Operand(check.at, 1), check.masked, uints.infinity});
			}
		};

	} // anonymous namespace

	u32 CheckFloatsByBits(Vector<u8>& spirv) {
		if (spirv.size() < HEADER_WORDS * 4 || spirv.size() % 4 != 0) {
			return 0;
		}
		Vector<u32> words{GetMemoryResource(MemTag::Asset)};
		words.resize(spirv.size() / 4);
		std::memcpy(words.data(), spirv.data(), spirv.size());
		if (words[0] != SPIRV_MAGIC || words[3] == 0 || words[3] > MAX_BOUND) {
			return 0;
		}
		FloatChecks checks(words.data(), words.size());
		if (!checks.Scan() || !checks.Plan()) {
			return 0;
		}
		checks.Write(spirv);
		return checks.Count();
	}

} // namespace Shalltear
