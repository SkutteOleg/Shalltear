#include "Shalltear/Terrain/TerrainAsset.h"

#include "Shalltear/Core/Asset/AssetImporter.h"
#include "Shalltear/Core/Log.h"

#include "Shalltear/Terrain/TerrainTileAsset.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>

namespace Shalltear {

	namespace {

		bool ParseTile(std::string_view line, TerrainTileRef& out) {
			const char* at = line.data();
			const char* end = at + line.size();
			const auto x = std::from_chars(at, end, out.x);
			if (x.ec != std::errc{} || x.ptr == end || *x.ptr != ' ') {
				return false;
			}
			const auto z = std::from_chars(x.ptr + 1, end, out.z);
			if (z.ec != std::errc{} || z.ptr == end || *z.ptr != ' ') {
				return false;
			}
			out.tile = Guid::FromString(std::string_view(z.ptr + 1, static_cast<size_t>(end - z.ptr - 1)));
			return out.tile.IsValid();
		}

		bool Before(const TerrainTileRef& a, const TerrainTileRef& b) {
			return a.z != b.z ? a.z < b.z : a.x < b.x;
		}

		size_t FindPlace(const Vector<str>& tiles, i32 x, i32 z) {
			const TerrainTileRef wanted{x, z, Guid{}};
			size_t first = 0;
			size_t count = tiles.size();
			while (count > 0) {
				const size_t half = count / 2;
				TerrainTileRef entry;
				if (ParseTile(tiles[first + half], entry) && Before(entry, wanted)) {
					first += half + 1;
					count -= half + 1;
				} else {
					count = half;
				}
			}
			return first;
		}

	} // anonymous namespace

	TerrainAsset::~TerrainAsset() = default;

	TerrainLayer::~TerrainLayer() = default;

	TerrainTileAsset::~TerrainTileAsset() = default;

	StringHash TerrainTileAsset::GetAssetTypeId() const {
		return TerrainTileAsset::GetReflectType()->name;
	}

	bool TerrainAsset::Import(const Path& sourcePath) {
		if (!DataAsset::Import(sourcePath)) {
			return false;
		}
		int exponent = 0;
		const bool powerOf2 = heightStep > 0.0f && std::frexp(heightStep, &exponent) == 0.5f;
		if (!(spacing > 0.0f) || !powerOf2 || (tilePages != 1 && tilePages != 2 && tilePages != 4)) {
			SLT_LOG_ERROR("Terrain", "'{}' has spacing {}, height step {}, {} pages per tile "
									 "(should be spacing > 0, a power of 2 step, 1/2/4 pages)",
						  sourcePath.ToString(), spacing, heightStep, tilePages);
			return false;
		}

		Vector<TerrainTileRef> parsed{GetMemoryResource(MemTag::Asset)};
		parsed.reserve(tiles.size());
		u32 dropped = 0;
		for (const str& line : tiles) {
			TerrainTileRef entry;
			if (ParseTile(line, entry)) {
				parsed.push_back(entry);
			} else {
				++dropped;
			}
		}
		std::stable_sort(parsed.begin(), parsed.end(), Before);
		const auto repeated = std::unique(parsed.begin(), parsed.end(), [](const TerrainTileRef& a, const TerrainTileRef& b) { return a.x == b.x && a.z == b.z; });
		dropped += static_cast<u32>(parsed.end() - repeated);
		parsed.erase(repeated, parsed.end());
		if (dropped > 0) {
			SLT_LOG_WARN("Terrain", "'{}' has {} unreadable/repeated tile line(s) (ignored)", sourcePath.ToString(), dropped);
		}
		tiles.clear();
		for (const TerrainTileRef& entry : parsed) {
			tiles.push_back(std::format("{} {} {}", entry.x, entry.z, entry.tile.ToString()));
		}
		++_layoutRevision;
		return true;
	}

	bool TerrainAsset::GetTile(u32 index, TerrainTileRef& out) const {
		return index < tiles.size() && ParseTile(tiles[index], out);
	}

	bool TerrainAsset::FindTile(i32 x, i32 z, Guid& outTile) const {
		const size_t at = FindPlace(tiles, x, z);
		TerrainTileRef entry;
		if (at >= tiles.size() || !ParseTile(tiles[at], entry) || entry.x != x || entry.z != z) {
			return false;
		}
		outTile = entry.tile;
		return true;
	}

	bool TerrainAsset::SetTile(i32 x, i32 z, const Guid& tile) {
		if (!tile.IsValid()) {
			return false;
		}
		const size_t at = FindPlace(tiles, x, z);
		str line = std::format("{} {} {}", x, z, tile.ToString());
		TerrainTileRef entry;
		if (at < tiles.size() && ParseTile(tiles[at], entry) && entry.x == x && entry.z == z) {
			tiles[at] = std::move(line);
		} else {
			tiles.insert(tiles.begin() + static_cast<std::ptrdiff_t>(at), std::move(line));
		}
		++_layoutRevision;
		return true;
	}

	bool TerrainAsset::RemoveTile(i32 x, i32 z) {
		const size_t at = FindPlace(tiles, x, z);
		TerrainTileRef entry;
		if (at >= tiles.size() || !ParseTile(tiles[at], entry) || entry.x != x || entry.z != z) {
			return false;
		}
		tiles.erase(tiles.begin() + static_cast<std::ptrdiff_t>(at));
		++_layoutRevision;
		return true;
	}

	namespace TerrainImpl {

		void RegisterAssetImporters(const void* owner) {
			AssetImporterRegistry::RegisterDeclared(TerrainAsset::GetReflectType(), owner);
			AssetImporterRegistry::RegisterDeclared(TerrainLayer::GetReflectType(), owner);
		}

	} // namespace TerrainImpl

} // namespace Shalltear
