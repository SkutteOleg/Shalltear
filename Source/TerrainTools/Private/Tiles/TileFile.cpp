#include "Tiles/TileFile.h"

#include "Shalltear/Core/Asset/PakFormat.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <thread>

namespace Shalltear::TerrainTools {

	namespace {

		constexpr std::array<char, 4> TileMagic = {'S', 'L', 'T', 'T'};
		constexpr std::array<char, 4> HeightsTag = {'H', 'G', 'H', 'T'};
		constexpr std::array<char, 4> WeightsTag = {'W', 'G', 'H', 'T'};
		constexpr std::array<char, 4> HolesTag = {'H', 'O', 'L', 'E'};
		constexpr std::array<char, 4> DetailsTag = {'D', 'E', 'T', 'L'};
		constexpr std::array<char, 4> TreesTag = {'T', 'R', 'E', 'E'};
		constexpr u16 CHUNK_VERSION = 1;
		constexpr u32 CHUNK_HEADER_BYTES = 16;
		constexpr u32 PLANE_BLOCK_BYTES = TILE_PLANE_BLOCK * TILE_PLANE_BLOCK;

		enum class BlockKind : u8 {
			Absent = 0,
			Constant = 1,
			Raw = 2,
		};

		u16 ReadU16(const u8* at) {
			return static_cast<u16>(at[0] | (at[1] << 8));
		}

		u32 ReadU32(const u8* at) {
			return static_cast<u32>(at[0]) | (static_cast<u32>(at[1]) << 8) | (static_cast<u32>(at[2]) << 16) | (static_cast<u32>(at[3]) << 24);
		}

		void PutU16(Vector<u8>& out, u16 value) {
			out.push_back(static_cast<u8>(value));
			out.push_back(static_cast<u8>(value >> 8));
		}

		void PutU32(Vector<u8>& out, u32 value) {
			for (u32 shift = 0; shift < 32; shift += 8) {
				out.push_back(static_cast<u8>(value >> shift));
			}
		}

		bool IsTilePages(u32 tilePages) {
			return tilePages == 1 || tilePages == 2 || tilePages == TerrainImpl::MAX_TILE_PAGES;
		}

		void EncodeHeights(std::span<const u16> heights, u32 side, Vector<u8>& out) {
			const size_t count = static_cast<size_t>(side) * side;
			const size_t first = out.size();
			out.resize(first + count * 2);
			u8* low = out.data() + first;
			u8* high = low + count;
			for (u32 z = 0; z < side; ++z) {
				const u16* row = heights.data() + static_cast<size_t>(z) * side;
				const u16* above = z > 0 ? row - side : nullptr;
				for (u32 x = 0; x < side; ++x) {
					u32 predicted = 0;
					if (above && x > 0) {
						predicted = static_cast<u32>(row[x - 1]) + above[x] - above[x - 1];
					} else if (x > 0) {
						predicted = row[x - 1];
					} else if (above) {
						predicted = above[x];
					}
					const i16 residual = static_cast<i16>(static_cast<u16>(row[x] - predicted));
					const u16 folded = static_cast<u16>((static_cast<u16>(residual) << 1) ^ static_cast<u16>(residual >> 15));
					const size_t at = static_cast<size_t>(z) * side + x;
					low[at] = static_cast<u8>(folded);
					high[at] = static_cast<u8>(folded >> 8);
				}
			}
		}

		void DecodeHeights(const u8* bytes, u32 side, Vector<u16>& out) {
			const size_t count = static_cast<size_t>(side) * side;
			out.resize(count);
			const u8* low = bytes;
			const u8* high = bytes + count;
			for (u32 z = 0; z < side; ++z) {
				u16* row = out.data() + static_cast<size_t>(z) * side;
				const u16* above = z > 0 ? row - side : nullptr;
				for (u32 x = 0; x < side; ++x) {
					const size_t at = static_cast<size_t>(z) * side + x;
					const u16 folded = static_cast<u16>(low[at] | (high[at] << 8));
					const u16 residual = static_cast<u16>((folded >> 1) ^ static_cast<u16>(0u - (folded & 1u)));
					u32 predicted = 0;
					if (above && x > 0) {
						predicted = static_cast<u32>(row[x - 1]) + above[x] - above[x - 1];
					} else if (x > 0) {
						predicted = row[x - 1];
					} else if (above) {
						predicted = above[x];
					}
					row[x] = static_cast<u16>(predicted + residual);
				}
			}
		}

		u32 PlaneBlocks(u32 side) {
			return (side + TILE_PLANE_BLOCK - 1) / TILE_PLANE_BLOCK;
		}

		void EncodePlane(std::span<const u8> plane, u32 side, Vector<u8>& out) {
			const u32 blocks = PlaneBlocks(side);
			const size_t kinds = out.size();
			out.resize(kinds + static_cast<size_t>(blocks) * blocks);
			Vector<u8> constants{GetMemoryResource(MemTag::Editor)};
			Vector<u8> raws{GetMemoryResource(MemTag::Editor)};
			u8 block[PLANE_BLOCK_BYTES];
			for (u32 bz = 0; bz < blocks; ++bz) {
				for (u32 bx = 0; bx < blocks; ++bx) {
					std::memset(block, 0, sizeof(block));
					const u32 width = std::min(TILE_PLANE_BLOCK, side - bx * TILE_PLANE_BLOCK);
					const u32 height = std::min(TILE_PLANE_BLOCK, side - bz * TILE_PLANE_BLOCK);
					const u8 first = plane[static_cast<size_t>(bz) * TILE_PLANE_BLOCK * side + bx * TILE_PLANE_BLOCK];
					bool constant = true;
					for (u32 z = 0; z < height; ++z) {
						const u8* row = plane.data() + static_cast<size_t>(bz * TILE_PLANE_BLOCK + z) * side + bx * TILE_PLANE_BLOCK;
						std::memcpy(block + z * TILE_PLANE_BLOCK, row, width);
						for (u32 x = 0; x < width && constant; ++x) {
							constant = row[x] == first;
						}
					}
					BlockKind kind = BlockKind::Raw;
					if (constant) {
						kind = first == 0 ? BlockKind::Absent : BlockKind::Constant;
					}
					out[kinds + static_cast<size_t>(bz) * blocks + bx] = static_cast<u8>(kind);
					if (kind == BlockKind::Constant) {
						constants.push_back(first);
					} else if (kind == BlockKind::Raw) {
						raws.insert(raws.end(), block, block + PLANE_BLOCK_BYTES);
					}
				}
			}
			out.insert(out.end(), constants.begin(), constants.end());
			out.insert(out.end(), raws.begin(), raws.end());
		}

		bool DecodePlane(std::span<const u8> bytes, u32 side, Vector<u8>& out) {
			const u32 blocks = PlaneBlocks(side);
			const size_t blockCount = static_cast<size_t>(blocks) * blocks;
			if (bytes.size() < blockCount) {
				return false;
			}
			size_t constants = 0;
			size_t raws = 0;
			for (size_t block = 0; block < blockCount; ++block) {
				if (bytes[block] > static_cast<u8>(BlockKind::Raw)) {
					return false;
				}
				constants += bytes[block] == static_cast<u8>(BlockKind::Constant) ? 1 : 0;
				raws += bytes[block] == static_cast<u8>(BlockKind::Raw) ? 1 : 0;
			}
			if (bytes.size() != blockCount + constants + raws * PLANE_BLOCK_BYTES) {
				return false;
			}
			out.assign(static_cast<size_t>(side) * side, 0);
			const u8* constant = bytes.data() + blockCount;
			const u8* raw = constant + constants;
			for (u32 bz = 0; bz < blocks; ++bz) {
				for (u32 bx = 0; bx < blocks; ++bx) {
					const BlockKind kind = static_cast<BlockKind>(bytes[static_cast<size_t>(bz) * blocks + bx]);
					if (kind == BlockKind::Absent) {
						continue;
					}
					const u32 width = std::min(TILE_PLANE_BLOCK, side - bx * TILE_PLANE_BLOCK);
					const u32 height = std::min(TILE_PLANE_BLOCK, side - bz * TILE_PLANE_BLOCK);
					for (u32 z = 0; z < height; ++z) {
						u8* row = out.data() + static_cast<size_t>(bz * TILE_PLANE_BLOCK + z) * side + bx * TILE_PLANE_BLOCK;
						if (kind == BlockKind::Constant) {
							std::memset(row, *constant, width);
						} else {
							std::memcpy(row, raw + z * TILE_PLANE_BLOCK, width);
						}
					}
					if (kind == BlockKind::Constant) {
						++constant;
					} else {
						raw += PLANE_BLOCK_BYTES;
					}
				}
			}
			return true;
		}

		void PutChunk(Vector<u8>& out, const std::array<char, 4>& tag, u16 version, u16 index, std::span<const u8> bytes) {
			out.insert(out.end(), tag.begin(), tag.end());
			PutU16(out, version);
			PutU16(out, index);
			PutU32(out, static_cast<u32>(bytes.size()));
			PutU32(out, PakCrc32c(bytes.data(), bytes.size()));
			out.insert(out.end(), bytes.begin(), bytes.end());
			while (out.size() % 4 != 0) {
				out.push_back(0);
			}
		}

		str TagText(const std::array<char, 4>& tag) {
			return str(tag.data(), tag.size());
		}

		constexpr auto ReplaceRetryTime = std::chrono::seconds(2);

		std::atomic<u64> _decodes{0};

		std::filesystem::path NativePath(const str& path) {
			return std::filesystem::path(reinterpret_cast<const char8_t*>(path.c_str()));
		}

	} // anonymous namespace

	u64 GetTileDecodeCount() {
		return _decodes.load(std::memory_order_relaxed);
	}

	void MakeFlatTile(TileData& tile, u32 tilePages, i32 x, i32 z, u16 sample) {
		tile = TileData{};
		tile.tilePages = tilePages;
		tile.x = x;
		tile.z = z;
		const u32 side = tile.GetSide();
		tile.heights.assign(static_cast<size_t>(side) * side, sample);
	}

	bool DecodeTileHeader(std::span<const u8> bytes, TileHeader& out) {
		if (bytes.size() < TILE_HEADER_BYTES || std::memcmp(bytes.data(), TileMagic.data(), TileMagic.size()) != 0) {
			return false;
		}
		out.version = ReadU16(bytes.data() + 4);
		out.tilePages = ReadU16(bytes.data() + 6);
		out.x = static_cast<i32>(ReadU32(bytes.data() + 8));
		out.z = static_cast<i32>(ReadU32(bytes.data() + 12));
		out.flags = ReadU32(bytes.data() + 16);
		out.chunkCount = ReadU32(bytes.data() + 20);
		return true;
	}

	bool DecodeTile(std::span<const u8> bytes, TileData& out, str& outError) {
		_decodes.fetch_add(1, std::memory_order_relaxed);
		TileHeader header;
		if (!DecodeTileHeader(bytes, header)) {
			outError = "not a terrain tile file";
			return false;
		}
		if (header.version == 0 || header.version > TILE_FILE_VERSION) {
			outError = std::format("tile file version {} isn't supported (newest known is {})", header.version, TILE_FILE_VERSION);
			return false;
		}
		if (!IsTilePages(header.tilePages)) {
			outError = std::format("tile has {} pages a side (1/2/4 allowed)", header.tilePages);
			return false;
		}
		out = TileData{};
		out.tilePages = header.tilePages;
		out.x = header.x;
		out.z = header.z;
		out.flags = header.flags;
		const u32 side = out.GetSide();
		const size_t samples = static_cast<size_t>(side) * side;

		bool hasHeights = false;
		size_t at = TILE_HEADER_BYTES;
		for (u32 chunk = 0; chunk < header.chunkCount; ++chunk) {
			if (bytes.size() - at < CHUNK_HEADER_BYTES) {
				outError = std::format("chunk {} of {} is cut short", chunk + 1, header.chunkCount);
				return false;
			}
			std::array<char, 4> tag;
			std::memcpy(tag.data(), bytes.data() + at, tag.size());
			const u16 version = ReadU16(bytes.data() + at + 4);
			const u16 index = ReadU16(bytes.data() + at + 6);
			const u32 size = ReadU32(bytes.data() + at + 8);
			const u32 checksum = ReadU32(bytes.data() + at + 12);
			at += CHUNK_HEADER_BYTES;
			if (bytes.size() - at < size) {
				outError = std::format("chunk '{}' is cut short", TagText(tag));
				return false;
			}
			const std::span<const u8> body = bytes.subspan(at, size);
			at = std::min(bytes.size(), at + ((static_cast<size_t>(size) + 3) & ~size_t{3}));
			if (PakCrc32c(body.data(), body.size()) != checksum) {
				outError = std::format("chunk '{}' failed its checksum", TagText(tag));
				return false;
			}

			const bool known = tag == HeightsTag || tag == WeightsTag || tag == HolesTag || tag == DetailsTag || tag == TreesTag;
			if (known && version > CHUNK_VERSION) {
				outError = std::format("chunk '{}' version {} isn't supported (newest known is {})", TagText(tag), version, CHUNK_VERSION);
				return false;
			}
			if (tag == HeightsTag) {
				if (body.size() != samples * 2 || hasHeights) {
					outError = std::format("chunk 'HGHT' has {} B (should be {} B, once)", body.size(), samples * 2);
					return false;
				}
				DecodeHeights(body.data(), side, out.heights);
				hasHeights = true;
			} else if (tag == WeightsTag) {
				TileLayerWeights plane;
				plane.layer = index;
				if (!DecodePlane(body, side, plane.weights)) {
					outError = std::format("chunk 'WGHT' of layer {} is malformed", index);
					return false;
				}
				out.weights.push_back(std::move(plane));
			} else if (tag == HolesTag) {
				if (!DecodePlane(body, side, out.holes)) {
					outError = "chunk 'HOLE' is malformed";
					return false;
				}
			} else if (tag == DetailsTag) {
				TileDetailDensity plane;
				plane.kind = index;
				if (!DecodePlane(body, side, plane.density)) {
					outError = std::format("chunk 'DETL' of detail {} is malformed", index);
					return false;
				}
				out.details.push_back(std::move(plane));
			} else if (tag == TreesTag) {
				if (body.size() % TILE_TREE_BYTES != 0 || !out.trees.empty()) {
					outError = std::format("chunk 'TREE' has {} B (should be a multiple of {} B, once)", body.size(), TILE_TREE_BYTES);
					return false;
				}
				out.trees.resize(body.size() / TILE_TREE_BYTES);
				for (size_t tree = 0; tree < out.trees.size(); ++tree) {
					const u8* record = body.data() + tree * TILE_TREE_BYTES;
					TileTree& placed = out.trees[tree];
					placed.kind = ReadU16(record);
					placed.x = ReadU16(record + 2);
					placed.z = ReadU16(record + 4);
					placed.angle = record[6];
					placed.width = record[7];
					placed.height = record[8];
					std::memcpy(placed.tint, record + 9, 3);
				}
			} else {
				TileChunk kept;
				kept.tag = tag;
				kept.version = version;
				kept.index = index;
				kept.bytes.assign(body.begin(), body.end());
				out.unknown.push_back(std::move(kept));
			}
		}
		if (!hasHeights) {
			outError = "tile has no 'HGHT' chunk";
			return false;
		}
		std::sort(out.weights.begin(), out.weights.end(), [](const TileLayerWeights& a, const TileLayerWeights& b) { return a.layer < b.layer; });
		return true;
	}

	void EncodeTile(const TileData& tile, Vector<u8>& out) {
		const u32 side = tile.GetSide();
		out.clear();
		out.insert(out.end(), TileMagic.begin(), TileMagic.end());
		PutU16(out, TILE_FILE_VERSION);
		PutU16(out, static_cast<u16>(tile.tilePages));
		PutU32(out, static_cast<u32>(tile.x));
		PutU32(out, static_cast<u32>(tile.z));
		PutU32(out, tile.flags);
		const bool hasHoles = !tile.holes.empty();
		PutU32(out, static_cast<u32>(1 + tile.weights.size() + (hasHoles ? 1 : 0) + tile.details.size() + (tile.trees.empty() ? 0 : 1) + tile.unknown.size()));

		Vector<u8> body{GetMemoryResource(MemTag::Editor)};
		EncodeHeights(tile.heights, side, body);
		PutChunk(out, HeightsTag, CHUNK_VERSION, 0, body);
		for (const TileLayerWeights& plane : tile.weights) {
			body.clear();
			EncodePlane(plane.weights, side, body);
			PutChunk(out, WeightsTag, CHUNK_VERSION, plane.layer, body);
		}
		if (hasHoles) {
			body.clear();
			EncodePlane(tile.holes, side, body);
			PutChunk(out, HolesTag, CHUNK_VERSION, 0, body);
		}
		for (const TileDetailDensity& plane : tile.details) {
			body.clear();
			EncodePlane(plane.density, side, body);
			PutChunk(out, DetailsTag, CHUNK_VERSION, plane.kind, body);
		}
		if (!tile.trees.empty()) {
			body.clear();
			for (const TileTree& tree : tile.trees) {
				PutU16(body, tree.kind);
				PutU16(body, tree.x);
				PutU16(body, tree.z);
				body.insert(body.end(), {tree.angle, tree.width, tree.height, tree.tint[0], tree.tint[1], tree.tint[2]});
			}
			PutChunk(out, TreesTag, CHUNK_VERSION, 0, body);
		}
		for (const TileChunk& chunk : tile.unknown) {
			PutChunk(out, chunk.tag, chunk.version, chunk.index, chunk.bytes);
		}
	}

	bool LoadTileHeader(const Path& physicalPath, TileHeader& out) {
		FileReader reader;
		u8 bytes[TILE_HEADER_BYTES];
		return reader.Open(physicalPath) && reader.ReadAt(0, bytes) && DecodeTileHeader(bytes, out);
	}

	bool LoadTile(const Path& physicalPath, TileData& out, str& outError) {
		const Buffer file = FileSystem::ReadFile(physicalPath, MemTag::Editor);
		if (!file) {
			outError = "couldn't read the file";
			return false;
		}
		return DecodeTile(std::span<const u8>(file.data, file.size), out, outError);
	}

	bool SaveTile(const Path& physicalPath, const TileData& tile, str& outError) {
		Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
		EncodeTile(tile, bytes);
		Buffer file(bytes.size(), MemTag::Editor);
		std::memcpy(file.data, bytes.data(), bytes.size());
		const Path temporary(physicalPath.ToString() + ".tmp");
		if (!FileSystem::WriteFile(temporary, file)) {
			outError = "couldn't write the temporary file";
			return false;
		}
		const std::filesystem::path target = NativePath(physicalPath.ToString());
		std::error_code ec;
		std::filesystem::rename(NativePath(temporary.ToString()), target, ec);
		// Windows can't rename over a target open in a reader
		const auto giveUp = std::chrono::steady_clock::now() + ReplaceRetryTime;
		std::error_code kind;
		while (ec && std::filesystem::is_regular_file(target, kind) && std::chrono::steady_clock::now() < giveUp) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
			std::filesystem::rename(NativePath(temporary.ToString()), target, ec);
		}
		if (ec) {
			std::error_code ignored;
			std::filesystem::remove(NativePath(temporary.ToString()), ignored);
			outError = std::format("couldn't replace the file ({})", ec.message());
			return false;
		}
		return true;
	}

	bool FlattenTileFile(const Path& physicalPath, u16 sample, str& outError) {
		TileData tile;
		if (!LoadTile(physicalPath, tile, outError)) {
			return false;
		}
		std::fill(tile.heights.begin(), tile.heights.end(), sample);
		return SaveTile(physicalPath, tile, outError);
	}

	void NormalizeTileLayers(Vector<TileLayerWeights>& weights) {
		std::erase_if(weights, [](const TileLayerWeights& plane) {
			return std::all_of(plane.weights.begin(), plane.weights.end(), [](u8 value) { return value == 0; });
		});
		if (weights.size() == 1 && weights[0].layer == 0 &&
			std::all_of(weights[0].weights.begin(), weights[0].weights.end(), [](u8 value) { return value == 255; })) {
			weights.clear();
		}
	}

	void RemapTileLayers(Vector<TileLayerWeights>& weights, std::span<const i32> map, size_t samples) {
		const auto mapped = [&map](u16 layer) { return layer < map.size() ? map[layer] : -1; };
		if (weights.empty()) {
			const i32 first = mapped(0);
			if (first > 0) {
				TileLayerWeights& plane = weights.emplace_back();
				plane.layer = static_cast<u16>(first);
				plane.weights.assign(samples, u8{255});
			}
			return;
		}
		Vector<u32> kept{GetMemoryResource(MemTag::Editor)};
		Vector<u32> removed{GetMemoryResource(MemTag::Editor)};
		for (u32 at = 0; at < weights.size(); ++at) {
			(mapped(weights[at].layer) < 0 ? removed : kept).push_back(at);
		}
		if (!removed.empty()) {
			for (size_t sample = 0; sample < samples; ++sample) {
				u32 lost = 0;
				for (const u32 at : removed) {
					lost += weights[at].weights[sample];
				}
				if (lost == 0 || kept.empty()) {
					continue;
				}
				u32 sum = 0;
				u32 largest = kept[0];
				for (const u32 at : kept) {
					sum += weights[at].weights[sample];
					largest = weights[at].weights[sample] > weights[largest].weights[sample] ? at : largest;
				}
				const u32 total = std::min(255u, sum + lost);
				if (sum == 0) {
					u32 lowest = kept[0];
					for (const u32 at : kept) {
						lowest = mapped(weights[at].layer) < mapped(weights[lowest].layer) ? at : lowest;
					}
					weights[lowest].weights[sample] = static_cast<u8>(total);
					continue;
				}
				u32 given = 0;
				for (const u32 at : kept) {
					const u32 value = weights[at].weights[sample] * total / sum;
					weights[at].weights[sample] = static_cast<u8>(value);
					given += value;
				}
				weights[largest].weights[sample] = static_cast<u8>(weights[largest].weights[sample] + (total - given));
			}
		}
		Vector<TileLayerWeights> remapped{GetMemoryResource(MemTag::Editor)};
		for (const u32 at : kept) {
			TileLayerWeights& plane = remapped.emplace_back();
			plane.layer = static_cast<u16>(mapped(weights[at].layer));
			plane.weights = std::move(weights[at].weights);
		}
		std::sort(remapped.begin(), remapped.end(), [](const TileLayerWeights& a, const TileLayerWeights& b) { return a.layer < b.layer; });
		weights = std::move(remapped);
		NormalizeTileLayers(weights);
	}

	bool RemapTileFileLayers(const Path& physicalPath, std::span<const i32> map, str& outError) {
		TileData tile;
		if (!LoadTile(physicalPath, tile, outError)) {
			return false;
		}
		RemapTileLayers(tile.weights, map, tile.heights.size());
		return SaveTile(physicalPath, tile, outError);
	}

	bool ClearTileFileDetails(const Path& physicalPath, u16 kind, str& outError) {
		TileData tile;
		if (!LoadTile(physicalPath, tile, outError)) {
			return false;
		}
		const size_t before = tile.details.size();
		std::erase_if(tile.details, [kind](const TileDetailDensity& detail) { return detail.kind == kind; });
		return tile.details.size() == before || SaveTile(physicalPath, tile, outError);
	}

	bool ClearTileFileTrees(const Path& physicalPath, u16 kind, str& outError) {
		TileData tile;
		if (!LoadTile(physicalPath, tile, outError)) {
			return false;
		}
		const size_t before = tile.trees.size();
		std::erase_if(tile.trees, [kind](const TileTree& tree) { return tree.kind == kind; });
		return tile.trees.size() == before || SaveTile(physicalPath, tile, outError);
	}

	bool ReconcileSharedEdge(const TileData& lower, TileData& upper, bool alongX) {
		const u32 side = lower.GetSide();
		if (upper.GetSide() != side || lower.heights.size() != upper.heights.size()) {
			return false;
		}
		const size_t samples = static_cast<size_t>(side) * side;
		const auto from = [&](u32 along) { return alongX ? static_cast<size_t>(along) * side + (side - 1) : static_cast<size_t>(side - 1) * side + along; };
		const auto to = [&](u32 along) { return alongX ? static_cast<size_t>(along) * side : static_cast<size_t>(along); };

		bool changed = false;
		for (u32 along = 0; along < side; ++along) {
			if (upper.heights[to(along)] != lower.heights[from(along)]) {
				upper.heights[to(along)] = lower.heights[from(along)];
				changed = true;
			}
		}

		const auto copyPlane = [&](const Vector<u8>* source, Vector<u8>& target) {
			for (u32 along = 0; along < side; ++along) {
				const u8 value = source ? (*source)[from(along)] : u8{0};
				if (target.empty()) {
					if (value == 0) {
						continue;
					}
					target.assign(samples, 0);
				}
				if (target[to(along)] != value) {
					target[to(along)] = value;
					changed = true;
				}
			}
		};
		copyPlane(lower.holes.empty() ? nullptr : &lower.holes, upper.holes);
		for (const TileLayerWeights& plane : lower.weights) {
			auto found = std::find_if(upper.weights.begin(), upper.weights.end(), [&](const TileLayerWeights& other) { return other.layer == plane.layer; });
			if (found == upper.weights.end()) {
				TileLayerWeights added;
				added.layer = plane.layer;
				copyPlane(&plane.weights, added.weights);
				if (!added.weights.empty()) {
					upper.weights.insert(std::upper_bound(upper.weights.begin(), upper.weights.end(), added,
														  [](const TileLayerWeights& a, const TileLayerWeights& b) { return a.layer < b.layer; }),
										 std::move(added));
				}
			} else {
				copyPlane(&plane.weights, found->weights);
			}
		}
		for (TileLayerWeights& plane : upper.weights) {
			const bool inLower = std::any_of(lower.weights.begin(), lower.weights.end(), [&](const TileLayerWeights& other) { return other.layer == plane.layer; });
			if (!inLower) {
				copyPlane(nullptr, plane.weights);
			}
		}
		return changed;
	}

} // namespace Shalltear::TerrainTools
