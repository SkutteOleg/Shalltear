#include "Inflate.h"

#include <algorithm>
#include <array>
#include <vector>

namespace Shalltear::Inflate {

	namespace {

		constexpr u32 MAX_CODE_BITS = 15;
		constexpr u16 LENGTH_BASE[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
		constexpr u8 LENGTH_EXTRA[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
		constexpr u16 DISTANCE_BASE[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
		constexpr u8 DISTANCE_EXTRA[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
		constexpr u8 CODE_LENGTH_ORDER[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

		class BitReader {
		public:
			explicit BitReader(std::span<const u8> input)
				: _input(input) {}

			u32 Peek(u32 count) {
				Refill();
				return static_cast<u32>(_buffer & ((1ull << count) - 1));
			}

			void Drop(u32 count) {
				_buffer >>= count;
				_count -= count;
			}

			u32 Take(u32 count) {
				const u32 value = Peek(count);
				Drop(count);
				return value;
			}

			void AlignToByte() { Drop(_count % 8); }

			bool Overran() const { return _at * 8 - _count > _input.size() * 8; }
		private:
			void Refill() {
				while (_count <= 56) {
					const u64 byte = _at < _input.size() ? _input[_at] : 0;
					_buffer |= byte << _count;
					_count += 8;
					++_at;
				}
			}

			std::span<const u8> _input;
			size_t _at = 0;
			u64 _buffer = 0;
			u32 _count = 0;
		};

		class Table {
		public:
			bool Build(const u8* lengths, u32 count) {
				u32 counts[MAX_CODE_BITS + 1] = {};
				u32 longest = 0;
				for (u32 symbol = 0; symbol < count; ++symbol) {
					++counts[lengths[symbol]];
					longest = std::max<u32>(longest, lengths[symbol]);
				}
				counts[0] = 0;
				i32 left = 1;
				for (u32 length = 1; length <= MAX_CODE_BITS; ++length) {
					left = left * 2 - static_cast<i32>(counts[length]);
					if (left < 0) {
						return false;
					}
				}
				u32 next[MAX_CODE_BITS + 2] = {};
				u32 code = 0;
				for (u32 length = 1; length <= MAX_CODE_BITS; ++length) {
					code = (code + counts[length - 1]) << 1;
					next[length] = code;
				}
				_bits = std::max<u32>(longest, 1);
				_entries.assign(static_cast<size_t>(1) << _bits, 0);
				for (u32 symbol = 0; symbol < count; ++symbol) {
					const u32 length = lengths[symbol];
					if (length == 0) {
						continue;
					}
					const u32 assigned = next[length]++;
					u32 reversed = 0;
					for (u32 bit = 0; bit < length; ++bit) {
						reversed |= ((assigned >> bit) & 1u) << (length - 1 - bit);
					}
					for (u32 slot = reversed; slot < _entries.size(); slot += 1u << length) {
						_entries[slot] = (symbol << 4) | length;
					}
				}
				return true;
			}

			bool Decode(BitReader& bits, u32& symbol) const {
				const u32 entry = _entries[bits.Peek(_bits)];
				if (entry == 0) {
					return false;
				}
				bits.Drop(entry & 15u);
				symbol = entry >> 4;
				return true;
			}
		private:
			std::vector<u32> _entries;
			u32 _bits = 0;
		};

		bool Fail(str& error, const char* what) {
			error = what;
			return false;
		}

		bool ReadDynamicTables(BitReader& bits, Table& literals, Table& distances, str& error) {
			const u32 literalCount = bits.Take(5) + 257;
			const u32 distanceCount = bits.Take(5) + 1;
			const u32 lengthCount = bits.Take(4) + 4;
			if (literalCount > 286 || distanceCount > 30) {
				return Fail(error, "deflate stream has too many codes");
			}
			u8 codeLengths[19] = {};
			for (u32 index = 0; index < lengthCount; ++index) {
				codeLengths[CODE_LENGTH_ORDER[index]] = static_cast<u8>(bits.Take(3));
			}
			Table lengthTable;
			if (!lengthTable.Build(codeLengths, 19)) {
				return Fail(error, "deflate stream has a broken code length table");
			}
			u8 lengths[286 + 30] = {};
			u32 filled = 0;
			while (filled < literalCount + distanceCount) {
				u32 symbol = 0;
				if (!lengthTable.Decode(bits, symbol)) {
					return Fail(error, "deflate stream has a bad code length");
				}
				if (symbol < 16) {
					lengths[filled++] = static_cast<u8>(symbol);
					continue;
				}
				u8 repeated = 0;
				u32 times = 0;
				if (symbol == 16) {
					if (filled == 0) {
						return Fail(error, "deflate stream repeats a length before the 1st");
					}
					repeated = lengths[filled - 1];
					times = 3 + bits.Take(2);
				} else if (symbol == 17) {
					times = 3 + bits.Take(3);
				} else {
					times = 11 + bits.Take(7);
				}
				if (filled + times > literalCount + distanceCount) {
					return Fail(error, "deflate stream repeats lengths past its tables");
				}
				for (u32 index = 0; index < times; ++index) {
					lengths[filled++] = repeated;
				}
			}
			if (lengths[256] == 0) {
				return Fail(error, "deflate stream has no end of block code");
			}
			if (!literals.Build(lengths, literalCount) || !distances.Build(lengths + literalCount, distanceCount)) {
				return Fail(error, "deflate stream has a broken Huffman table");
			}
			return true;
		}

		const Table& FixedLiterals() {
			static const Table table = [] {
				u8 lengths[288];
				std::fill(lengths, lengths + 144, static_cast<u8>(8));
				std::fill(lengths + 144, lengths + 256, static_cast<u8>(9));
				std::fill(lengths + 256, lengths + 280, static_cast<u8>(7));
				std::fill(lengths + 280, lengths + 288, static_cast<u8>(8));
				Table built;
				built.Build(lengths, 288);
				return built;
			}();
			return table;
		}

		const Table& FixedDistances() {
			static const Table table = [] {
				u8 lengths[30];
				for (u8& length : lengths) {
					length = 5;
				}
				Table built;
				built.Build(lengths, 30);
				return built;
			}();
			return table;
		}

	} // anonymous namespace

	bool Raw(std::span<const u8> input, std::span<u8> output, str& error) {
		BitReader bits(input);
		size_t written = 0;
		Table literals;
		Table distances;
		bool last = false;
		while (!last) {
			last = bits.Take(1) != 0;
			const u32 type = bits.Take(2);
			if (type == 0) {
				bits.AlignToByte();
				const u32 length = bits.Take(16);
				const u32 complement = bits.Take(16);
				if (length != (~complement & 0xFFFFu)) {
					return Fail(error, "deflate stream has a broken stored block");
				}
				if (written + length > output.size()) {
					return Fail(error, "deflate stream is longer than its entry");
				}
				for (u32 index = 0; index < length; ++index) {
					output[written++] = static_cast<u8>(bits.Take(8));
				}
			} else if (type == 1 || type == 2) {
				if (type == 2 && !ReadDynamicTables(bits, literals, distances, error)) {
					return false;
				}
				const Table& literalTable = type == 1 ? FixedLiterals() : literals;
				const Table& distanceTable = type == 1 ? FixedDistances() : distances;
				while (true) {
					u32 symbol = 0;
					if (!literalTable.Decode(bits, symbol)) {
						return Fail(error, "deflate stream has a bad literal code");
					}
					if (symbol < 256) {
						if (written >= output.size()) {
							return Fail(error, "deflate stream is longer than its entry");
						}
						output[written++] = static_cast<u8>(symbol);
						continue;
					}
					if (symbol == 256) {
						break;
					}
					if (symbol > 285) {
						return Fail(error, "deflate stream has a bad length code");
					}
					const u32 length = LENGTH_BASE[symbol - 257] + bits.Take(LENGTH_EXTRA[symbol - 257]);
					u32 code = 0;
					if (!distanceTable.Decode(bits, code) || code >= 30) {
						return Fail(error, "deflate stream has a bad distance code");
					}
					const u32 distance = DISTANCE_BASE[code] + bits.Take(DISTANCE_EXTRA[code]);
					if (distance > written) {
						return Fail(error, "deflate stream reaches before its start");
					}
					if (written + length > output.size()) {
						return Fail(error, "deflate stream is longer than its entry");
					}
					for (u32 index = 0; index < length; ++index) {
						output[written] = output[written - distance];
						++written;
					}
				}
			} else {
				return Fail(error, "deflate stream has a reserved block type");
			}
			if (bits.Overran()) {
				return Fail(error, "deflate stream is truncated");
			}
		}
		if (written != output.size()) {
			return Fail(error, "deflate stream is shorter than its entry");
		}
		return true;
	}

} // namespace Shalltear::Inflate
