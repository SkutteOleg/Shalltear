#pragma once

#include "Shalltear/Core/Types.h"

#include <initializer_list>
#include <span>
#include <utility>
#include <vector>

namespace SpirvProbe {

	using Shalltear::u32;
	using Shalltear::u8;

	using Slot = std::pair<u32, u32>;

	inline constexpr u32 SPIRV_MAGIC = 0x07230203;
	inline constexpr u32 SPIRV_VERSION = 0x00010300;

	inline void Put(std::vector<u32>& words, u32 op, std::initializer_list<u32> operands) {
		words.push_back(static_cast<u32>(operands.size() + 1) << 16 | op);
		words.insert(words.end(), operands);
	}

	inline std::vector<u32> SamplerKernel(std::span<const Slot> slots) {
		constexpr u32 FIRST_VARIABLE = 10;
		const u32 firstLoad = FIRST_VARIABLE + static_cast<u32>(slots.size());
		std::vector<u32> words{SPIRV_MAGIC, SPIRV_VERSION, 0, firstLoad + static_cast<u32>(slots.size()), 0};
		Put(words, 17, {1});
		Put(words, 14, {0, 1});
		Put(words, 15, {5, 1, 0x614D5343, 0x00006E69});
		Put(words, 16, {1, 17, 1, 1, 1});
		for (u32 i = 0; i < slots.size(); ++i) {
			Put(words, 71, {FIRST_VARIABLE + i, 34, slots[i].first});
			Put(words, 71, {FIRST_VARIABLE + i, 33, slots[i].second});
		}
		Put(words, 19, {2});
		Put(words, 33, {3, 2});
		Put(words, 26, {4});
		Put(words, 32, {5, 0, 4});
		for (u32 i = 0; i < slots.size(); ++i) {
			Put(words, 59, {5, FIRST_VARIABLE + i, 0});
		}
		Put(words, 54, {2, 1, 0, 3});
		Put(words, 248, {6});
		for (u32 i = 0; i < slots.size(); ++i) {
			Put(words, 61, {4, firstLoad + i, FIRST_VARIABLE + i});
		}
		Put(words, 253, {});
		Put(words, 56, {});
		return words;
	}

	inline std::span<const u8> BytesOf(const std::vector<u32>& words) {
		return {reinterpret_cast<const u8*>(words.data()), words.size() * sizeof(u32)};
	}

} // namespace SpirvProbe
