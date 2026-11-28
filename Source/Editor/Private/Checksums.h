#pragma once

#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <array>
#include <span>

namespace Shalltear::Checksums {

	class SHALLTEAR_EDITOR_API SHA256 {
	public:
		SHA256();

		void Update(std::span<const u8> bytes);

		// lowercase hex, Update must not follow
		str Finish();
	private:
		void Compress(const u8* block);

		std::array<u32, 8> _state;
		std::array<u8, 64> _block{};
		u64 _length = 0;
		size_t _buffered = 0;
	};

	class SHALLTEAR_EDITOR_API SHA1 {
	public:
		SHA1();

		void Update(std::span<const u8> bytes);

		// lowercase hex, Update must not follow
		str Finish();
	private:
		void Compress(const u8* block);

		std::array<u32, 5> _state;
		std::array<u8, 64> _block{};
		u64 _length = 0;
		size_t _buffered = 0;
	};

	SHALLTEAR_EDITOR_API str HashFileSHA256(const str& path);

} // namespace Shalltear::Checksums
