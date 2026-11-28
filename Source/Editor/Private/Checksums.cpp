#include "Checksums.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace Shalltear::Checksums {

	namespace {

		constexpr u32 ROUND_CONSTANTS[64] = {
			0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu,
			0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau,
			0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u,
			0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
			0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
			0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

		u32 ReadBigEndian(const u8* bytes) {
			return (static_cast<u32>(bytes[0]) << 24) | (static_cast<u32>(bytes[1]) << 16) | (static_cast<u32>(bytes[2]) << 8) | bytes[3];
		}

		template <typename Hash>
		void Feed(Hash& hash, std::array<u8, 64>& block, size_t& buffered, u64& length, std::span<const u8> bytes) {
			length += bytes.size();
			size_t at = 0;
			if (buffered > 0) {
				const size_t take = std::min(bytes.size(), block.size() - buffered);
				std::memcpy(block.data() + buffered, bytes.data(), take);
				buffered += take;
				at = take;
				if (buffered < block.size()) {
					return;
				}
				hash(block.data());
				buffered = 0;
			}
			for (; at + block.size() <= bytes.size(); at += block.size()) {
				hash(bytes.data() + at);
			}
			buffered = bytes.size() - at;
			std::memcpy(block.data(), bytes.data() + at, buffered);
		}

		template <typename Hash>
		void Pad(Hash& hash, std::array<u8, 64>& block, size_t buffered, u64 length) {
			const u64 bits = length * 8;
			block[buffered++] = 0x80;
			if (buffered > block.size() - 8) {
				std::memset(block.data() + buffered, 0, block.size() - buffered);
				hash(block.data());
				buffered = 0;
			}
			std::memset(block.data() + buffered, 0, block.size() - buffered);
			for (u32 index = 0; index < 8; ++index) {
				block[block.size() - 1 - index] = static_cast<u8>(bits >> (index * 8));
			}
			hash(block.data());
		}

		template <size_t Count>
		str ToHex(const std::array<u32, Count>& state) {
			static constexpr char HEX_DIGITS[] = "0123456789abcdef";
			str text;
			text.reserve(Count * 8);
			for (const u32 word : state) {
				for (int shift = 28; shift >= 0; shift -= 4) {
					text.push_back(HEX_DIGITS[(word >> shift) & 0xf]);
				}
			}
			return text;
		}

	} // anonymous namespace

	SHA256::SHA256()
		: _state{0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u} {}

	void SHA256::Compress(const u8* block) {
		u32 words[64];
		for (u32 index = 0; index < 16; ++index) {
			words[index] = ReadBigEndian(block + index * 4);
		}
		for (u32 index = 16; index < 64; ++index) {
			const u32 low = std::rotr(words[index - 15], 7) ^ std::rotr(words[index - 15], 18) ^ (words[index - 15] >> 3);
			const u32 high = std::rotr(words[index - 2], 17) ^ std::rotr(words[index - 2], 19) ^ (words[index - 2] >> 10);
			words[index] = words[index - 16] + low + words[index - 7] + high;
		}
		std::array<u32, 8> v = _state;
		for (u32 round = 0; round < 64; ++round) {
			const u32 sum1 = std::rotr(v[4], 6) ^ std::rotr(v[4], 11) ^ std::rotr(v[4], 25);
			const u32 choice = (v[4] & v[5]) ^ (~v[4] & v[6]);
			const u32 first = v[7] + sum1 + choice + ROUND_CONSTANTS[round] + words[round];
			const u32 sum0 = std::rotr(v[0], 2) ^ std::rotr(v[0], 13) ^ std::rotr(v[0], 22);
			const u32 majority = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
			v[7] = v[6];
			v[6] = v[5];
			v[5] = v[4];
			v[4] = v[3] + first;
			v[3] = v[2];
			v[2] = v[1];
			v[1] = v[0];
			v[0] = first + sum0 + majority;
		}
		for (u32 index = 0; index < 8; ++index) {
			_state[index] += v[index];
		}
	}

	void SHA256::Update(std::span<const u8> bytes) {
		auto compress = [this](const u8* block) { Compress(block); };
		Feed(compress, _block, _buffered, _length, bytes);
	}

	str SHA256::Finish() {
		auto compress = [this](const u8* block) { Compress(block); };
		Pad(compress, _block, _buffered, _length);
		return ToHex(_state);
	}

	SHA1::SHA1()
		: _state{0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u} {}

	void SHA1::Compress(const u8* block) {
		u32 words[80];
		for (u32 index = 0; index < 16; ++index) {
			words[index] = ReadBigEndian(block + index * 4);
		}
		for (u32 index = 16; index < 80; ++index) {
			words[index] = std::rotl(words[index - 3] ^ words[index - 8] ^ words[index - 14] ^ words[index - 16], 1);
		}
		u32 a = _state[0];
		u32 b = _state[1];
		u32 c = _state[2];
		u32 d = _state[3];
		u32 e = _state[4];
		for (u32 round = 0; round < 80; ++round) {
			u32 mix = 0;
			u32 constant = 0;
			if (round < 20) {
				mix = (b & c) | (~b & d);
				constant = 0x5a827999u;
			} else if (round < 40) {
				mix = b ^ c ^ d;
				constant = 0x6ed9eba1u;
			} else if (round < 60) {
				mix = (b & c) | (b & d) | (c & d);
				constant = 0x8f1bbcdcu;
			} else {
				mix = b ^ c ^ d;
				constant = 0xca62c1d6u;
			}
			const u32 next = std::rotl(a, 5) + mix + e + constant + words[round];
			e = d;
			d = c;
			c = std::rotl(b, 30);
			b = a;
			a = next;
		}
		_state[0] += a;
		_state[1] += b;
		_state[2] += c;
		_state[3] += d;
		_state[4] += e;
	}

	void SHA1::Update(std::span<const u8> bytes) {
		auto compress = [this](const u8* block) { Compress(block); };
		Feed(compress, _block, _buffered, _length, bytes);
	}

	str SHA1::Finish() {
		auto compress = [this](const u8* block) { Compress(block); };
		Pad(compress, _block, _buffered, _length);
		return ToHex(_state);
	}

	str HashFileSHA256(const str& path) {
		std::ifstream file(std::filesystem::path(path), std::ios::binary);
		if (!file) {
			return {};
		}
		SHA256 hash;
		std::vector<char> chunk(1 << 20);
		while (file) {
			file.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
			hash.Update({reinterpret_cast<const u8*>(chunk.data()), static_cast<size_t>(file.gcount())});
		}
		return file.bad() ? str() : hash.Finish();
	}

} // namespace Shalltear::Checksums
