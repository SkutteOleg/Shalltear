#include "FarCache/FarCache.h"

#include "Shalltear/Core/Assert.h"
#include "Shalltear/Core/Log.h"

#include "Derive/Derive.h"
#include "Derive/PageTextures.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>

namespace Shalltear::TerrainTools {

	using namespace TerrainImpl;

	namespace {

		constexpr char MAGIC[4] = {'S', 'L', 'T', 'F'};
		constexpr u32 HEADER_BYTES = 64;
		constexpr u32 HEIGHT_BYTES = (PAGE_SAMPLE_COUNT * 2 + 3) / 4 * 4;
		constexpr u32 NODE_BYTES = 512;
		constexpr u32 TEXEL_BYTES = PAGE_TEXELS * PAGE_TEXELS * 2;
		constexpr u64 RECORD_BYTES = u64{HEIGHT_BYTES} + NODE_BYTES + TEXEL_BYTES;
		constexpr u32 ENTRY_BYTES = 32;
		constexpr u32 STAMP_BYTES = 32;
		constexpr u32 RECENT_RECORDS = 128;
		static_assert(PAGE_NODE_COUNT * 6 <= NODE_BYTES);

		std::filesystem::path NativePath(const Path& path) {
			const str& text = path.ToString();
			return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(text.data()), text.size()));
		}

		u64 Mix(u64 hash, u64 value) {
			hash ^= value + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2);
			hash *= 0xBF58476D1CE4E5B9ull;
			return hash ^ (hash >> 31);
		}

		u64 HashBytes(const u8* data, size_t size) {
			u64 hash = 0xCBF29CE484222325ull ^ size;
			size_t at = 0;
			for (; at + 8 <= size; at += 8) {
				u64 word = 0;
				std::memcpy(&word, data + at, 8);
				hash = (hash ^ word) * 0x100000001B3ull;
				hash ^= hash >> 29;
			}
			for (; at < size; ++at) {
				hash = (hash ^ data[at]) * 0x100000001B3ull;
			}
			return Mix(hash, size);
		}

		template <typename T>
		void Put(Vector<u8>& out, T value) {
			const size_t at = out.size();
			out.resize(at + sizeof(T));
			std::memcpy(out.data() + at, &value, sizeof(T));
		}

		template <typename T>
		T Take(const u8* from) {
			T value;
			std::memcpy(&value, from, sizeof(T));
			return value;
		}

		bool Before(const PageKey& a, const PageKey& b) {
			if (a.level != b.level) {
				return a.level < b.level;
			}
			return a.z != b.z ? a.z < b.z : a.x < b.x;
		}

		struct KeyedPage {
			PageKey key;
			u64 inputKey = 0;
		};

		const KeyedPage* FindKeyed(const Vector<KeyedPage>& pages, PageKey key) {
			const auto at = std::lower_bound(pages.begin(), pages.end(), key, [](const KeyedPage& page, const PageKey& wanted) { return Before(page.key, wanted); });
			return at != pages.end() && at->key == key ? &*at : nullptr;
		}

	} // anonymous namespace

	struct FarCache::Record {
		Vector<u16> heights{GetMemoryResource(MemTag::Editor)};
		PageNode nodes[PAGE_NODE_COUNT];
		Grid<u8> texels;
	};

	namespace {

		void EncodeRecord(const Vector<u16>& heights, const PageNode* nodes, const Grid<u8>& texels, Vector<u8>& out) {
			out.assign(RECORD_BYTES, u8{0});
			std::memcpy(out.data(), heights.data(), static_cast<size_t>(PAGE_SAMPLE_COUNT) * sizeof(u16));
			u8* nodeBytes = out.data() + HEIGHT_BYTES;
			for (u32 at = 0; at < PAGE_NODE_COUNT; ++at) {
				std::memcpy(nodeBytes + at * 6, &nodes[at].lowest, 2);
				std::memcpy(nodeBytes + at * 6 + 2, &nodes[at].highest, 2);
				std::memcpy(nodeBytes + at * 6 + 4, &nodes[at].error, 2);
			}
			std::memcpy(out.data() + HEIGHT_BYTES + NODE_BYTES, texels.values.data(), TEXEL_BYTES);
		}

	} // anonymous namespace

	FarCache::FarCache(TileReader& reader, const Path& file) : _reader(reader), _file(file) {
		const TerrainGrid& grid = reader.GetGrid();
		_tileLevels = TileLevelCount(grid.tilePages);
		_topLevel = TopLevelOf(reader.GetCoords(), grid.tilePages);
		ListFarPages(reader.GetCoords(), grid.tilePages, _topLevel, _pages);
		std::sort(_pages.begin(), _pages.end(), Before);
	}

	bool FarCache::HasPage(PageKey key) const {
		return std::binary_search(_pages.begin(), _pages.end(), key, Before);
	}

	const FarCache::Entry* FarCache::FindEntry(PageKey key) const {
		const auto at = std::lower_bound(_entries.begin(), _entries.end(), key, [](const Entry& entry, const PageKey& wanted) { return Before(entry.key, wanted); });
		return at != _entries.end() && at->key == key ? &*at : nullptr;
	}

	u64 FarCache::GetInputKey(PageKey key) const {
		std::shared_lock lock(_mutex);
		const Entry* entry = FindEntry(key);
		return entry ? entry->inputKey : 0;
	}

	bool FarCache::LoadDirectory(Vector<Entry>& entries, Vector<Stamp>& stamps) const {
		entries.clear();
		stamps.clear();
		FileReader reader;
		if (!reader.Open(_file, FileSharing::ReadDelete) || reader.GetSize() < HEADER_BYTES) {
			return false;
		}
		u8 header[HEADER_BYTES];
		if (!reader.ReadAt(0, header) || std::memcmp(header, MAGIC, 4) != 0) {
			return false;
		}
		const TerrainGrid& grid = _reader.GetGrid();
		if (Take<u16>(header + 4) != FAR_CACHE_VERSION || Take<u16>(header + 6) != grid.tilePages || Take<f32>(header + 8) != grid.spacing ||
			Take<f32>(header + 12) != grid.heightBase || Take<f32>(header + 16) != grid.heightStep) {
			return false;
		}
		const u32 pageCount = Take<u32>(header + 20);
		const u32 stampCount = Take<u32>(header + 24);
		const u64 directory = Take<u64>(header + 32);
		const u64 bytes = u64{pageCount} * ENTRY_BYTES + u64{stampCount} * STAMP_BYTES;
		if (directory + bytes > reader.GetSize()) {
			return false;
		}
		Vector<u8> table(static_cast<size_t>(bytes), u8{0}, GetMemoryResource(MemTag::Editor));
		if (!reader.ReadAt(directory, table)) {
			return false;
		}
		for (u32 at = 0; at < pageCount; ++at) {
			const u8* from = table.data() + static_cast<size_t>(at) * ENTRY_BYTES;
			Entry entry;
			entry.key = PageKey{Take<i32>(from + 4), Take<i32>(from + 8), from[0]};
			entry.inputKey = Take<u64>(from + 16);
			entry.offset = Take<u64>(from + 24);
			if (entry.offset + RECORD_BYTES > reader.GetSize()) {
				return false;
			}
			entries.push_back(entry);
		}
		for (u32 at = 0; at < stampCount; ++at) {
			const u8* from = table.data() + u64{pageCount} * ENTRY_BYTES + static_cast<size_t>(at) * STAMP_BYTES;
			stamps.push_back(Stamp{Take<i32>(from), Take<i32>(from + 4), Take<u64>(from + 8), Take<u64>(from + 16), Take<u64>(from + 24)});
		}
		std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return Before(a.key, b.key); });
		return true;
	}

	bool FarCache::ReadRecord(const Path& file, u64 offset, PageKey key, Record& out) const {
		FileReader reader;
		Vector<u8> bytes(static_cast<size_t>(RECORD_BYTES), u8{0}, GetMemoryResource(MemTag::Editor));
		if (!reader.Open(file, FileSharing::ReadDelete) || !reader.ReadAt(offset, bytes)) {
			return false;
		}
		out.heights.resize(PAGE_SAMPLE_COUNT);
		std::memcpy(out.heights.data(), bytes.data(), static_cast<size_t>(PAGE_SAMPLE_COUNT) * sizeof(u16));
		for (u32 at = 0; at < PAGE_NODE_COUNT; ++at) {
			const u8* from = bytes.data() + HEIGHT_BYTES + at * 6;
			out.nodes[at] = PageNode{Take<u16>(from), Take<u16>(from + 2), Take<u16>(from + 4)};
		}
		ResetPageTexels(key.level, key.x, key.z, 2, out.texels);
		std::memcpy(out.texels.values.data(), bytes.data() + HEIGHT_BYTES + NODE_BYTES, TEXEL_BYTES);
		return true;
	}

	bool FarCache::Read(PageKey key, PageData& out) const {
		Record record;
		{
			std::shared_lock lock(_mutex);
			const Entry* entry = FindEntry(key);
			if (!entry || !ReadRecord(_file, entry->offset, key, record)) {
				return false;
			}
		}
		out.key = key;
		out.flags = 0;
		std::fill(std::begin(out.palette), std::end(out.palette), NO_LAYER);
		out.palette[0] = 0;
		std::copy(std::begin(record.nodes), std::end(record.nodes), std::begin(out.nodes));
		out.heights.assign(record.heights.begin(), record.heights.end());
		out.surface.clear();
		BuildTextureChain(record.texels.values, 2, true, out.normals);
		out.weights.clear();
		out.wide.clear();
		return true;
	}

	bool FarCache::ReadTexels(PageKey key, Grid<u8>& out) const {
		Record record;
		std::shared_lock lock(_mutex);
		const Entry* entry = FindEntry(key);
		if (!entry || !ReadRecord(_file, entry->offset, key, record)) {
			return false;
		}
		out = std::move(record.texels);
		return true;
	}

	bool FarCache::Update(std::atomic<f32>* progress, const std::atomic<bool>* cancel) {
		_stats = FarCacheStats{};
		_stats.pages = static_cast<u32>(_pages.size());
		const TerrainGrid& grid = _reader.GetGrid();
		const std::span<const TileCoord> coords = _reader.GetCoords();
		Vector<Entry> oldEntries{GetMemoryResource(MemTag::Editor)};
		Vector<Stamp> oldStamps{GetMemoryResource(MemTag::Editor)};
		const bool hadFile = LoadDirectory(oldEntries, oldStamps);

		Vector<Stamp> stamps{GetMemoryResource(MemTag::Editor)};
		for (const TileCoord& coord : coords) {
			const TileFile* file = _reader.Find(coord.x, coord.z);
			Stamp stamp{coord.x, coord.z, FileSystem::GetFileSize(file->path), FileSystem::GetLastWriteTime(file->path), 0};
			const auto old = std::find_if(oldStamps.begin(), oldStamps.end(), [&](const Stamp& s) { return s.x == coord.x && s.z == coord.z; });
			if (old != oldStamps.end() && old->size == stamp.size && old->writeTime == stamp.writeTime) {
				stamp.fileKey = old->fileKey;
			} else {
				const Buffer bytes = FileSystem::ReadFile(file->path, MemTag::Editor);
				stamp.fileKey = bytes ? HashBytes(bytes.data, bytes.size) : 0;
				++_stats.tilesHashed;
			}
			stamps.push_back(stamp);
		}
		const auto fileKey = [&](i32 x, i32 z) -> u64 {
			for (const Stamp& stamp : stamps) {
				if (stamp.x == x && stamp.z == z) {
					return stamp.fileKey;
				}
			}
			return 0;
		};

		const u32 tileTop = _tileLevels - 1;
		Vector<KeyedPage> keyed{GetMemoryResource(MemTag::Editor)};
		for (const TileCoord& coord : coords) {
			u64 key = Mix(0x7469746C65ull, (static_cast<u64>(static_cast<u32>(coord.x)) << 32) | static_cast<u32>(coord.z));
			for (i32 dz = -1; dz <= 1; ++dz) {
				for (i32 dx = -1; dx <= 1; ++dx) {
					key = Mix(key, fileKey(coord.x + dx, coord.z + dz));
				}
			}
			keyed.push_back(KeyedPage{PageKey{coord.x, coord.z, static_cast<u8>(tileTop)}, key});
		}
		for (const PageKey& page : _pages) {
			u64 key = Mix(static_cast<u64>(page.level), (static_cast<u64>(static_cast<u32>(page.x)) << 32) | static_cast<u32>(page.z));
			for (i32 dz = -1; dz <= 2; ++dz) {
				for (i32 dx = -1; dx <= 2; ++dx) {
					const KeyedPage* child = FindKeyed(keyed, PageKey{page.x * 2 + dx, page.z * 2 + dz, static_cast<u8>(page.level - 1)});
					key = Mix(key, child ? child->inputKey : 0);
				}
			}
			const KeyedPage entry{page, key};
			keyed.insert(std::upper_bound(keyed.begin(), keyed.end(), entry, [](const KeyedPage& a, const KeyedPage& b) { return Before(a.key, b.key); }),
						 entry);
		}

		const Path temporary(_file.ToString() + ".tmp");
		std::error_code ec;
		std::filesystem::create_directories(NativePath(_file).parent_path(), ec);
		std::fstream stream(NativePath(temporary), std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
		if (!stream) {
			SLT_LOG_ERROR("Terrain", "couldn't write the far cache '{}'", temporary.ToString());
			return false;
		}
		Vector<u8> header(HEADER_BYTES, u8{0}, GetMemoryResource(MemTag::Editor));
		stream.write(reinterpret_cast<const char*>(header.data()), HEADER_BYTES);

		Vector<Entry> fresh{GetMemoryResource(MemTag::Editor)};
		fresh.reserve(_pages.size());
		struct Recent {
			PageKey key;
			std::shared_ptr<Record> record;
		};
		Vector<Recent> recent{GetMemoryResource(MemTag::Editor)};
		u64 written = HEADER_BYTES;
		Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
		bool failed = false;

		const auto remember = [&](PageKey key, std::shared_ptr<Record> record) {
			if (recent.size() >= RECENT_RECORDS) {
				recent.erase(recent.begin());
			}
			recent.push_back(Recent{key, std::move(record)});
		};
		const auto child = [&](PageKey key) -> std::shared_ptr<Record> {
			for (const Recent& entry : recent) {
				if (entry.key == key) {
					return entry.record;
				}
			}
			auto record = std::make_shared<Record>();
			if (key.level == tileTop) {
				if (!_reader.Find(key.x, key.z)) {
					return nullptr;
				}
				PageData page;
				str error;
				if (!DeriveTilePage(_reader, key, page, record->texels, error)) {
					SLT_LOG_WARN("Terrain", "far cache: {}", error);
					failed = true;
					return nullptr;
				}
				++_stats.tilesDerived;
				record->heights = std::move(page.heights);
				std::copy(std::begin(page.nodes), std::end(page.nodes), std::begin(record->nodes));
			} else {
				const auto at = std::find_if(fresh.begin(), fresh.end(), [&](const Entry& entry) { return entry.key == key; });
				if (at == fresh.end()) {
					return nullptr;
				}
				Vector<u8> stored(static_cast<size_t>(RECORD_BYTES), u8{0}, GetMemoryResource(MemTag::Editor));
				stream.seekg(static_cast<std::streamoff>(at->offset));
				stream.read(reinterpret_cast<char*>(stored.data()), static_cast<std::streamsize>(RECORD_BYTES));
				record->heights.resize(PAGE_SAMPLE_COUNT);
				std::memcpy(record->heights.data(), stored.data(), static_cast<size_t>(PAGE_SAMPLE_COUNT) * sizeof(u16));
				for (u32 node = 0; node < PAGE_NODE_COUNT; ++node) {
					const u8* from = stored.data() + HEIGHT_BYTES + node * 6;
					record->nodes[node] = PageNode{Take<u16>(from), Take<u16>(from + 2), Take<u16>(from + 4)};
				}
				ResetPageTexels(key.level, key.x, key.z, 2, record->texels);
				std::memcpy(record->texels.values.data(), stored.data() + HEIGHT_BYTES + NODE_BYTES, TEXEL_BYTES);
			}
			remember(key, record);
			return record;
		};

		for (size_t index = 0; index < _pages.size() && !failed; ++index) {
			if (cancel && cancel->load(std::memory_order_relaxed)) {
				failed = true;
				break;
			}
			const PageKey page = _pages[index];
			const u64 inputKey = FindKeyed(keyed, page)->inputKey;
			const Entry* old = nullptr;
			if (hadFile) {
				const auto at = std::lower_bound(oldEntries.begin(), oldEntries.end(), page, [](const Entry& entry, const PageKey& wanted) { return Before(entry.key, wanted); });
				old = at != oldEntries.end() && at->key == page && at->inputKey == inputKey ? &*at : nullptr;
			}
			auto record = std::make_shared<Record>();
			if (!old || !ReadRecord(_file, old->offset, page, *record)) {
				const u16* childHeights[4] = {};
				const PageNode* childNodes[4] = {};
				std::shared_ptr<Record> holders[4];
				for (u32 at = 0; at < 4; ++at) {
					holders[at] = child(PageKey{page.x * 2 + static_cast<i32>(at & 1), page.z * 2 + static_cast<i32>(at >> 1), static_cast<u8>(page.level - 1)});
					childHeights[at] = holders[at] ? holders[at]->heights.data() : nullptr;
					childNodes[at] = holders[at] ? holders[at]->nodes : nullptr;
				}
				if (failed) {
					break;
				}
				record->heights.resize(PAGE_SAMPLE_COUNT);
				ComposeParentHeights(childHeights, record->heights);
				DeriveParentNodes(record->heights, childHeights, childNodes, record->nodes);
				ResetPageTexels(page.level, page.x, page.z, 2, record->texels);
				Grid<u8> fine;
				ResetParentInput(record->texels, fine);
				Vector<u8> filled(static_cast<size_t>(fine.width) * fine.height, u8{0}, GetMemoryResource(MemTag::Editor));
				for (i32 dz = -1; dz <= 2; ++dz) {
					for (i32 dx = -1; dx <= 2; ++dx) {
						const std::shared_ptr<Record> from = child(PageKey{page.x * 2 + dx, page.z * 2 + dz, static_cast<u8>(page.level - 1)});
						if (!from) {
							continue;
						}
						const Grid<u8>& texels = from->texels;
						const i32 firstX = std::max(fine.x, texels.x);
						const i32 lastX = std::min(fine.x + static_cast<i32>(fine.width), texels.x + static_cast<i32>(texels.width)) - 1;
						const i32 firstZ = std::max(fine.z, texels.z);
						const i32 lastZ = std::min(fine.z + static_cast<i32>(fine.height), texels.z + static_cast<i32>(texels.height)) - 1;
						for (i32 z = firstZ; z <= lastZ; ++z) {
							std::memcpy(fine.At(firstX, z), texels.At(firstX, z), static_cast<size_t>(lastX - firstX + 1) * 2);
							std::fill_n(filled.begin() + static_cast<std::ptrdiff_t>(static_cast<size_t>(z - fine.z) * fine.width + (firstX - fine.x)),
										lastX - firstX + 1, u8{1});
						}
					}
				}
				if (failed) {
					break;
				}
				ExtendWritten(fine, filled);
				DownsampleNormals(fine, record->texels);
				++_stats.built;
			}
			EncodeRecord(record->heights, record->nodes, record->texels, bytes);
			stream.seekp(static_cast<std::streamoff>(written));
			stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			fresh.push_back(Entry{page, inputKey, written});
			written += RECORD_BYTES;
			remember(page, record);
			if (progress) {
				progress->store(static_cast<f32>(index + 1) / static_cast<f32>(_pages.size()), std::memory_order_relaxed);
			}
		}

		if (!failed) {
			Vector<u8> table{GetMemoryResource(MemTag::Editor)};
			for (const Entry& entry : fresh) {
				Put<u8>(table, entry.key.level);
				Put<u8>(table, 0);
				Put<u16>(table, 0);
				Put<i32>(table, entry.key.x);
				Put<i32>(table, entry.key.z);
				Put<u32>(table, 0);
				Put<u64>(table, entry.inputKey);
				Put<u64>(table, entry.offset);
			}
			for (const Stamp& stamp : stamps) {
				Put<i32>(table, stamp.x);
				Put<i32>(table, stamp.z);
				Put<u64>(table, stamp.size);
				Put<u64>(table, stamp.writeTime);
				Put<u64>(table, stamp.fileKey);
			}
			stream.seekp(static_cast<std::streamoff>(written));
			stream.write(reinterpret_cast<const char*>(table.data()), static_cast<std::streamsize>(table.size()));
			header.clear();
			header.insert(header.end(), MAGIC, MAGIC + 4);
			Put<u16>(header, FAR_CACHE_VERSION);
			Put<u16>(header, static_cast<u16>(grid.tilePages));
			Put<f32>(header, grid.spacing);
			Put<f32>(header, grid.heightBase);
			Put<f32>(header, grid.heightStep);
			Put<u32>(header, static_cast<u32>(fresh.size()));
			Put<u32>(header, static_cast<u32>(stamps.size()));
			Put<u32>(header, 0);
			Put<u64>(header, written);
			header.resize(HEADER_BYTES, u8{0});
			stream.seekp(0);
			stream.write(reinterpret_cast<const char*>(header.data()), HEADER_BYTES);
			failed = !stream.good();
		}
		stream.close();
		if (failed) {
			std::filesystem::remove(NativePath(temporary), ec);
			return false;
		}
		{
			std::unique_lock lock(_mutex);
			std::filesystem::rename(NativePath(temporary), NativePath(_file), ec);
			if (ec) {
				SLT_LOG_ERROR("Terrain", "couldn't replace the far cache '{}' ({})", _file.ToString(), ec.message());
				std::filesystem::remove(NativePath(temporary), ec);
				return false;
			}
			_entries = std::move(fresh);
			std::sort(_entries.begin(), _entries.end(), [](const Entry& a, const Entry& b) { return Before(a.key, b.key); });
		}
		_generation.fetch_add(1, std::memory_order_acq_rel);
		return true;
	}

	bool DeriveTilePage(TileReader& reader, PageKey key, PageData& out, Grid<u8>& outTexels, str& outError) {
		const TerrainGrid& grid = reader.GetGrid();
		const i32 perTile = static_cast<i32>(grid.tilePages >> key.level);
		const i32 tileX = FloorDivide(key.x, perTile);
		const i32 tileZ = FloorDivide(key.z, perTile);
		const std::shared_ptr<const DecodedTile> tile = reader.Get(tileX, tileZ, outError);
		if (!tile) {
			return false;
		}
		Grid<u16> heights;
		if (!reader.ReadHeights(PageNormalHeights(key.level, key.x, key.z), heights, outError)) {
			return false;
		}
		out.key = key;
		out.flags = 0;
		std::fill(std::begin(out.palette), std::end(out.palette), NO_LAYER);
		out.palette[0] = 0;
		out.heights.resize(PAGE_SAMPLE_COUNT);
		ExtractPageHeights(heights, key.level, key.x, key.z, out.heights);
		GetPageNodes(tile->patches, key.level, static_cast<u32>(key.x - tileX * perTile), static_cast<u32>(key.z - tileZ * perTile), out.nodes);
		if (key.level == 0) {
			out.surface.assign(static_cast<size_t>(PAGE_CELLS) * PAGE_CELLS, u8{0});
		} else {
			out.surface.clear();
		}
		DerivePageNormals(heights, key.level, key.x, key.z, grid.spacing, grid.heightStep, outTexels);
		return true;
	}

} // namespace Shalltear::TerrainTools
