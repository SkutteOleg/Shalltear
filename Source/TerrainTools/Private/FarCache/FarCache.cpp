#include "FarCache/FarCache.h"

#include "Edit/HotTiles.h"

#include "Shalltear/Core/Assert.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"

#include "Derive/Derive.h"
#include "Derive/PageTextures.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <mutex>

namespace Shalltear::TerrainTools {

	using namespace TerrainImpl;

	namespace {

		constexpr char MAGIC[4] = {'S', 'L', 'T', 'F'};
		constexpr u32 HEADER_BYTES = 64;
		constexpr u32 HEIGHT_BYTES = (PAGE_SAMPLE_COUNT * 2 + 3) / 4 * 4;
		constexpr u32 NODE_BYTES = 512;
		constexpr u32 TEXEL_BYTES = PAGE_TEXELS * PAGE_TEXELS * 2;
		constexpr u32 WEIGHT_TEXELS = PAGE_TEXELS * PAGE_TEXELS;
		constexpr u32 META_BYTES = 16;
		constexpr u32 FIXED_BYTES = HEIGHT_BYTES + NODE_BYTES + TEXEL_BYTES + META_BYTES;
		constexpr u32 BLOCK_RAW = 0;
		constexpr u32 BLOCK_RUNS = 1;
		constexpr u32 ENTRY_BYTES = 32;
		constexpr u32 STAMP_BYTES = 32;
		constexpr u32 RECENT_RECORDS = 128;
		constexpr u32 FAR_LANES = 4;
		constexpr u32 LANE_TILES = 12;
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

		// u32 kind, then raw RGBA texels or runs (u32 count, u8 texel[4])
		void EncodeBlock(const Vector<u8>& texels, Vector<u8>& out) {
			const size_t start = out.size();
			Put<u32>(out, BLOCK_RUNS);
			const u32 count = static_cast<u32>(texels.size() / 4);
			u32 at = 0;
			while (at < count) {
				u32 run = 1;
				while (at + run < count && std::memcmp(texels.data() + static_cast<size_t>(at + run) * 4, texels.data() + static_cast<size_t>(at) * 4, 4) == 0) {
					++run;
				}
				Put<u32>(out, run);
				out.insert(out.end(), texels.begin() + static_cast<std::ptrdiff_t>(at) * 4, texels.begin() + static_cast<std::ptrdiff_t>(at + run) * 4);
				at += run;
			}
			if (out.size() - start > texels.size() + 4) {
				out.resize(start);
				Put<u32>(out, BLOCK_RAW);
				out.insert(out.end(), texels.begin(), texels.end());
			}
		}

		bool DecodeBlock(const u8* from, size_t size, Vector<u8>& out) {
			if (size < 4) {
				return false;
			}
			out.resize(static_cast<size_t>(WEIGHT_TEXELS) * 4);
			const u32 kind = Take<u32>(from);
			if (kind == BLOCK_RAW) {
				if (size != out.size() + 4) {
					return false;
				}
				std::memcpy(out.data(), from + 4, out.size());
				return true;
			}
			size_t read = 4;
			size_t written = 0;
			while (read + 8 <= size) {
				const u32 run = Take<u32>(from + read);
				if (written + static_cast<size_t>(run) * 4 > out.size()) {
					return false;
				}
				for (u32 at = 0; at < run; ++at) {
					std::memcpy(out.data() + written + static_cast<size_t>(at) * 4, from + read + 4, 4);
				}
				written += static_cast<size_t>(run) * 4;
				read += 8;
			}
			return kind == BLOCK_RUNS && read == size && written == out.size();
		}

	} // anonymous namespace

	struct FarCache::Record {
		Vector<u16> heights{GetMemoryResource(MemTag::Editor)};
		PageNode nodes[PAGE_NODE_COUNT];
		u8 palette[PALETTE_SIZE] = {};
		u32 flags = 0;
		PageTexels texels;
	};

	namespace {

		void EncodeRecord(const Vector<u16>& heights, const PageNode* nodes, const u8* palette, u32 flags, const PageTexels& texels, Vector<u8>& out) {
			out.assign(FIXED_BYTES, u8{0});
			std::memcpy(out.data(), heights.data(), static_cast<size_t>(PAGE_SAMPLE_COUNT) * sizeof(u16));
			u8* nodeBytes = out.data() + HEIGHT_BYTES;
			for (u32 at = 0; at < PAGE_NODE_COUNT; ++at) {
				std::memcpy(nodeBytes + at * 6, &nodes[at].lowest, 2);
				std::memcpy(nodeBytes + at * 6 + 2, &nodes[at].highest, 2);
				std::memcpy(nodeBytes + at * 6 + 4, &nodes[at].error, 2);
			}
			std::memcpy(out.data() + HEIGHT_BYTES + NODE_BYTES, texels.normals.values.data(), TEXEL_BYTES);
			u8* meta = out.data() + HEIGHT_BYTES + NODE_BYTES + TEXEL_BYTES;
			std::memcpy(meta, palette, PALETTE_SIZE);
			std::memcpy(meta + 8, &flags, 4);
			EncodeBlock(texels.weights.values, out);
			const u32 weightBytes = static_cast<u32>(out.size() - FIXED_BYTES);
			std::memcpy(out.data() + HEIGHT_BYTES + NODE_BYTES + TEXEL_BYTES + 12, &weightBytes, 4);
			if (flags & PAGE_FLAG_WIDE_WEIGHTS) {
				const size_t sizeAt = out.size();
				Put<u32>(out, 0);
				EncodeBlock(texels.wide.values, out);
				const u32 wideBytes = static_cast<u32>(out.size() - sizeAt - 4);
				std::memcpy(out.data() + sizeAt, &wideBytes, 4);
			}
		}

		bool DecodeRecord(const Vector<u8>& bytes, PageKey key, PageNode* nodes, Vector<u16>& heights, u8* palette, u32& flags, PageTexels& texels) {
			if (bytes.size() < FIXED_BYTES) {
				return false;
			}
			heights.resize(PAGE_SAMPLE_COUNT);
			std::memcpy(heights.data(), bytes.data(), static_cast<size_t>(PAGE_SAMPLE_COUNT) * sizeof(u16));
			for (u32 at = 0; at < PAGE_NODE_COUNT; ++at) {
				const u8* from = bytes.data() + HEIGHT_BYTES + at * 6;
				nodes[at] = PageNode{Take<u16>(from), Take<u16>(from + 2), Take<u16>(from + 4)};
			}
			ResetPageTexels(key.level, key.x, key.z, 2, texels.normals);
			std::memcpy(texels.normals.values.data(), bytes.data() + HEIGHT_BYTES + NODE_BYTES, TEXEL_BYTES);
			const u8* meta = bytes.data() + HEIGHT_BYTES + NODE_BYTES + TEXEL_BYTES;
			std::memcpy(palette, meta, PALETTE_SIZE);
			flags = Take<u32>(meta + 8);
			const u32 weightBytes = Take<u32>(meta + 12);
			if (FIXED_BYTES + static_cast<size_t>(weightBytes) > bytes.size()) {
				return false;
			}
			ResetPageTexels(key.level, key.x, key.z, 4, texels.weights);
			if (!DecodeBlock(bytes.data() + FIXED_BYTES, weightBytes, texels.weights.values)) {
				return false;
			}
			texels.wide = Grid<u8>{};
			size_t at = FIXED_BYTES + weightBytes;
			if (flags & PAGE_FLAG_WIDE_WEIGHTS) {
				if (at + 4 > bytes.size()) {
					return false;
				}
				const u32 wideBytes = Take<u32>(bytes.data() + at);
				at += 4;
				ResetPageTexels(key.level, key.x, key.z, 4, texels.wide);
				if (at + wideBytes > bytes.size() || !DecodeBlock(bytes.data() + at, wideBytes, texels.wide.values)) {
					return false;
				}
				at += wideBytes;
			}
			return at == bytes.size();
		}

		void FillPage(const Vector<u16>& heights, const PageNode* nodes, const u8* palette, u32 flags, const PageTexels& texels, PageKey key, PageData& out) {
			out.key = key;
			out.flags = flags;
			std::copy(palette, palette + PALETTE_SIZE, std::begin(out.palette));
			std::copy(nodes, nodes + PAGE_NODE_COUNT, std::begin(out.nodes));
			out.heights.assign(heights.begin(), heights.end());
			out.surface.clear();
			BuildTextureChain(texels.normals.values, 2, true, out.normals);
			BuildTextureChain(texels.weights.values, 4, false, out.weights);
			if (flags & PAGE_FLAG_WIDE_WEIGHTS) {
				BuildTextureChain(texels.wide.values, 4, false, out.wide);
			} else {
				out.wide.clear();
			}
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
			entry.size = Take<u32>(from + 12);
			entry.inputKey = Take<u64>(from + 16);
			entry.offset = Take<u64>(from + 24);
			if (entry.size < FIXED_BYTES || entry.offset + entry.size > directory) {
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

	bool FarCache::ReadRecord(const Path& file, const Entry& entry, Record& out) const {
		FileReader reader;
		Vector<u8> bytes(static_cast<size_t>(entry.size), u8{0}, GetMemoryResource(MemTag::Editor));
		if (!reader.Open(file, FileSharing::ReadDelete) || !reader.ReadAt(entry.offset, bytes)) {
			return false;
		}
		return DecodeRecord(bytes, entry.key, out.nodes, out.heights, out.palette, out.flags, out.texels);
	}

	bool FarCache::Read(PageKey key, PageData& out) const {
		Record record;
		{
			std::shared_lock lock(_mutex);
			const Entry* entry = FindEntry(key);
			if (!entry || !ReadRecord(_file, *entry, record)) {
				return false;
			}
		}
		FillPage(record.heights, record.nodes, record.palette, record.flags, record.texels, key, out);
		return true;
	}

	bool FarCache::ReadTexels(PageKey key, PageTexels& out) const {
		Record record;
		std::shared_lock lock(_mutex);
		const Entry* entry = FindEntry(key);
		if (!entry || !ReadRecord(_file, *entry, record)) {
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
		const HotTileSet* hot = _reader.GetHot();
		for (const TileCoord& coord : coords) {
			u64 hotKey = 0;
			if (hot && hot->HashTile(coord.x, coord.z, hotKey)) {
				stamps.push_back(Stamp{coord.x, coord.z, 0, 0, hotKey});
				continue;
			}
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

		const u32 firstFar = _tileLevels;
		Vector<const Entry*> kept(_pages.size(), nullptr, GetMemoryResource(MemTag::Editor));
		Vector<TileCoord> needed{GetMemoryResource(MemTag::Editor)};
		for (size_t index = 0; index < _pages.size(); ++index) {
			const PageKey page = _pages[index];
			if (hadFile) {
				const u64 inputKey = FindKeyed(keyed, page)->inputKey;
				const auto at = std::lower_bound(oldEntries.begin(), oldEntries.end(), page, [](const Entry& entry, const PageKey& wanted) { return Before(entry.key, wanted); });
				kept[index] = at != oldEntries.end() && at->key == page && at->inputKey == inputKey ? &*at : nullptr;
			}
			if (page.level != firstFar || kept[index]) {
				continue;
			}
			for (i32 dz = -1; dz <= 2; ++dz) {
				for (i32 dx = -1; dx <= 2; ++dx) {
					if (_reader.Find(page.x * 2 + dx, page.z * 2 + dz)) {
						needed.push_back(TileCoord{page.x * 2 + dx, page.z * 2 + dz});
					}
				}
			}
		}
		std::sort(needed.begin(), needed.end(), [](const TileCoord& a, const TileCoord& b) { return a.z != b.z ? a.z < b.z : a.x < b.x; });
		needed.erase(std::unique(needed.begin(), needed.end(), [](const TileCoord& a, const TileCoord& b) { return a.x == b.x && a.z == b.z; }), needed.end());
		const auto sameStamp = [](const Stamp& a, const Stamp& b) {
			return a.x == b.x && a.z == b.z && a.size == b.size && a.writeTime == b.writeTime && a.fileKey == b.fileKey;
		};
		if (hadFile && stamps.size() == oldStamps.size() && std::equal(stamps.begin(), stamps.end(), oldStamps.begin(), sameStamp) &&
			std::find(kept.begin(), kept.end(), nullptr) == kept.end()) {
			{
				std::unique_lock lock(_mutex);
				_entries = std::move(oldEntries);
			}
			_generation.fetch_add(1, std::memory_order_acq_rel);
			return true;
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

		struct TopRecord {
			TileCoord tile;
			std::shared_ptr<Record> record;
		};
		Vector<TopRecord> tops{GetMemoryResource(MemTag::Editor)};
		Vector<std::unique_ptr<TileReader>> laneReaders{GetMemoryResource(MemTag::Editor)};
		const u32 laneLimit = std::clamp((JobSystem::GetWorkerCount() + 1) / 2, 1u, FAR_LANES);
		std::atomic<u32> derivedTiles{0};
		size_t nextNeeded = 0;
		const auto deriveThrough = [&](i32 lastRow) {
			size_t end = nextNeeded;
			while (end < needed.size() && needed[end].z <= lastRow) {
				++end;
			}
			Vector<TileCoord> batch(needed.begin() + static_cast<std::ptrdiff_t>(nextNeeded), needed.begin() + static_cast<std::ptrdiff_t>(end),
									GetMemoryResource(MemTag::Editor));
			nextNeeded = end;
			if (batch.empty()) {
				return true;
			}
			std::sort(batch.begin(), batch.end(), [](const TileCoord& a, const TileCoord& b) { return a.x != b.x ? a.x < b.x : a.z < b.z; });
			const u32 count = static_cast<u32>(batch.size());
			const u32 lanes = std::min(JobSystem::LaneCount(count, 2), laneLimit);
			_stats.lanes = std::max(_stats.lanes, lanes);
			while (laneReaders.size() < lanes) {
				laneReaders.push_back(_reader.MakeSibling(LANE_TILES));
			}
			Vector<std::shared_ptr<Record>> made(count, nullptr, GetMemoryResource(MemTag::Editor));
			std::atomic<bool> broken{false};
			std::mutex errorMutex;
			str firstError;
			JobSystem::ParallelFor(lanes, count, [&](u32 lane, u32 first, u32 last) {
				for (u32 at = first; at < last && !broken.load(std::memory_order_relaxed); ++at) {
					if (cancel && cancel->load(std::memory_order_relaxed)) {
						broken.store(true, std::memory_order_relaxed);
						return;
					}
					auto record = std::make_shared<Record>();
					PageData derived;
					str error;
					if (!DeriveTilePage(*laneReaders[lane], PageKey{batch[at].x, batch[at].z, static_cast<u8>(tileTop)}, derived, record->texels, error)) {
						std::lock_guard<std::mutex> lock(errorMutex);
						firstError = error;
						broken.store(true, std::memory_order_relaxed);
						return;
					}
					record->heights = std::move(derived.heights);
					std::copy(std::begin(derived.nodes), std::end(derived.nodes), std::begin(record->nodes));
					std::copy(std::begin(derived.palette), std::end(derived.palette), std::begin(record->palette));
					record->flags = derived.flags;
					made[at] = std::move(record);
					derivedTiles.fetch_add(1, std::memory_order_relaxed);
				}
			});
			if (broken.load(std::memory_order_relaxed)) {
				if (!firstError.empty()) {
					SLT_LOG_WARN("Terrain", "far cache: {}", firstError);
				}
				return false;
			}
			for (u32 at = 0; at < count; ++at) {
				tops.push_back(TopRecord{batch[at], std::move(made[at])});
			}
			return true;
		};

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
			if (key.level == tileTop) {
				for (const TopRecord& top : tops) {
					if (top.tile.x == key.x && top.tile.z == key.z) {
						return top.record;
					}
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
				std::copy(std::begin(page.palette), std::end(page.palette), std::begin(record->palette));
				record->flags = page.flags;
			} else {
				const auto at = std::find_if(fresh.begin(), fresh.end(), [&](const Entry& entry) { return entry.key == key; });
				if (at == fresh.end()) {
					return nullptr;
				}
				Vector<u8> stored(static_cast<size_t>(at->size), u8{0}, GetMemoryResource(MemTag::Editor));
				stream.seekg(static_cast<std::streamoff>(at->offset));
				stream.read(reinterpret_cast<char*>(stored.data()), static_cast<std::streamsize>(at->size));
				if (!DecodeRecord(stored, key, record->nodes, record->heights, record->palette, record->flags, record->texels)) {
					failed = true;
					return nullptr;
				}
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
			const Entry* old = kept[index];
			if (page.level == firstFar) {
				std::erase_if(tops, [&page](const TopRecord& top) { return top.tile.z < page.z * 2 - 1; });
				if (!deriveThrough(page.z * 2 + 2)) {
					failed = true;
					break;
				}
			} else if (!tops.empty()) {
				tops.clear();
			}
			auto record = std::make_shared<Record>();
			if (!old || !ReadRecord(_file, *old, *record)) {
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

				ResetPageTexels(page.level, page.x, page.z, 2, record->texels.normals);
				Grid<u8> fine;
				ResetParentInput(record->texels.normals, fine);
				Vector<u8> filled(static_cast<size_t>(fine.width) * fine.height, u8{0}, GetMemoryResource(MemTag::Editor));
				Vector<u16> layers{GetMemoryResource(MemTag::Editor)};
				Vector<Grid<u8>> layerFine{GetMemoryResource(MemTag::Editor)};
				bool holes = false;
				const auto layerPlane = [&](u16 layer) -> Grid<u8>& {
					for (size_t at = 0; at < layers.size(); ++at) {
						if (layers[at] == layer) {
							return layerFine[at];
						}
					}
					layers.push_back(layer);
					Grid<u8>& made = layerFine.emplace_back();
					made.Reset(fine.x, fine.z, fine.width, fine.height, 1);
					return made;
				};
				for (i32 dz = -1; dz <= 2; ++dz) {
					for (i32 dx = -1; dx <= 2; ++dx) {
						const std::shared_ptr<Record> from = child(PageKey{page.x * 2 + dx, page.z * 2 + dz, static_cast<u8>(page.level - 1)});
						if (!from) {
							continue;
						}
						const Grid<u8>& texels = from->texels.normals;
						const i32 firstX = std::max(fine.x, texels.x);
						const i32 lastX = std::min(fine.x + static_cast<i32>(fine.width), texels.x + static_cast<i32>(texels.width)) - 1;
						const i32 firstZ = std::max(fine.z, texels.z);
						const i32 lastZ = std::min(fine.z + static_cast<i32>(fine.height), texels.z + static_cast<i32>(texels.height)) - 1;
						if (firstX > lastX || firstZ > lastZ) {
							continue;
						}
						for (i32 z = firstZ; z <= lastZ; ++z) {
							std::memcpy(fine.At(firstX, z), texels.At(firstX, z), static_cast<size_t>(lastX - firstX + 1) * 2);
							std::fill_n(filled.begin() + static_cast<std::ptrdiff_t>(static_cast<size_t>(z - fine.z) * fine.width + (firstX - fine.x)),
										lastX - firstX + 1, u8{1});
						}
						holes = holes || (from->flags & PAGE_FLAG_HOLES) != 0;
						Vector<u16> childLayers{GetMemoryResource(MemTag::Editor)};
						Vector<Grid<u8>> childPlanes{GetMemoryResource(MemTag::Editor)};
						UnpackWeights(from->palette, from->texels.weights, from->texels.wide, childLayers, childPlanes);
						for (size_t at = 0; at < childLayers.size(); ++at) {
							Grid<u8>& plane = layerPlane(childLayers[at]);
							for (i32 z = firstZ; z <= lastZ; ++z) {
								std::memcpy(plane.At(firstX, z), childPlanes[at].At(firstX, z), static_cast<size_t>(lastX - firstX + 1));
							}
						}
					}
				}
				if (failed) {
					break;
				}
				Vector<u8> extend{GetMemoryResource(MemTag::Editor)};
				extend = filled;
				ExtendWritten(fine, extend);
				DownsampleNormals(fine, record->texels.normals);

				Vector<Grid<u8>> parentPlanes(layers.size(), Grid<u8>{}, GetMemoryResource(MemTag::Editor));
				Vector<const Grid<u8>*> pointers{GetMemoryResource(MemTag::Editor)};
				for (size_t at = 0; at < layers.size(); ++at) {
					extend = filled;
					ExtendWritten(layerFine[at], extend);
					ResetPageTexels(page.level, page.x, page.z, 1, parentPlanes[at]);
					DownsamplePlane(layerFine[at], parentPlanes[at]);
					pointers.push_back(&parentPlanes[at]);
				}
				Grid<u8> coverage;
				if (holes) {
					ResetPageTexels(page.level, page.x, page.z, 1, coverage);
					for (size_t texel = 0; texel < coverage.values.size(); ++texel) {
						u32 sum = 0;
						for (const Grid<u8>& plane : parentPlanes) {
							sum += plane.values[texel];
						}
						coverage.values[texel] = static_cast<u8>(std::min(sum, 255u));
					}
				}
				PageData packed;
				if (pointers.empty()) {
					Grid<u8> full;
					ResetPageTexels(page.level, page.x, page.z, 1, full);
					std::fill(full.values.begin(), full.values.end(), u8{255});
					const Grid<u8>* only[1] = {&full};
					const u16 first[1] = {0};
					PackPageWeights(only, first, coverage, packed, &record->texels.weights, &record->texels.wide);
				} else {
					PackPageWeights(pointers, layers, coverage, packed, &record->texels.weights, &record->texels.wide);
				}
				std::copy(std::begin(packed.palette), std::end(packed.palette), std::begin(record->palette));
				record->flags = packed.flags;
				++_stats.built;
			}
			EncodeRecord(record->heights, record->nodes, record->palette, record->flags, record->texels, bytes);
			stream.seekp(static_cast<std::streamoff>(written));
			stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			Entry entry;
			entry.key = page;
			entry.inputKey = inputKey;
			entry.offset = written;
			entry.size = static_cast<u32>(bytes.size());
			fresh.push_back(entry);
			written += bytes.size();
			remember(page, record);
			if (progress) {
				progress->store(static_cast<f32>(index + 1) / static_cast<f32>(_pages.size()), std::memory_order_relaxed);
			}
		}
		_stats.tilesDerived += derivedTiles.load(std::memory_order_relaxed);

		if (!failed) {
			Vector<u8> table{GetMemoryResource(MemTag::Editor)};
			for (const Entry& entry : fresh) {
				Put<u8>(table, entry.key.level);
				Put<u8>(table, 0);
				Put<u16>(table, 0);
				Put<i32>(table, entry.key.x);
				Put<i32>(table, entry.key.z);
				Put<u32>(table, entry.size);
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

	bool DeriveTilePage(TileReader& reader, PageKey key, PageData& out, PageTexels& outTexels, str& outError) {
		const TerrainGrid& grid = reader.GetGrid();
		if (!reader.ReadPageNodes(key, out.nodes, outError)) {
			return false;
		}
		Grid<u16> heights;
		if (!reader.ReadHeights(PageNormalHeights(key.level, key.x, key.z), heights, outError)) {
			return false;
		}
		out.key = key;
		out.flags = 0;
		out.heights.resize(PAGE_SAMPLE_COUNT);
		ExtractPageHeights(heights, key.level, key.x, key.z, out.heights);
		DerivePageNormals(heights, key.level, key.x, key.z, grid.spacing, grid.heightStep, outTexels.normals);

		const SampleRect samples = PageWeightSamples(key.level, key.x, key.z);
		Vector<u16> planes{GetMemoryResource(MemTag::Editor)};
		if (!reader.ListPlanes(samples, planes, outError)) {
			return false;
		}
		Grid<u8> holes;
		Vector<u16> layers{GetMemoryResource(MemTag::Editor)};
		Vector<Grid<u8>> layerPlanes{GetMemoryResource(MemTag::Editor)};
		for (const u16 plane : planes) {
			Grid<u8>& into = plane == HOLE_PLANE ? holes : layerPlanes.emplace_back();
			if (!reader.ReadPlane(samples, plane, into, outError)) {
				return false;
			}
			if (plane != HOLE_PLANE) {
				layers.push_back(plane);
			}
		}
		Vector<const Grid<u8>*> pointers{GetMemoryResource(MemTag::Editor)};
		for (const Grid<u8>& plane : layerPlanes) {
			pointers.push_back(&plane);
		}
		DerivePageWeights(pointers, layers, holes, key.level, key.x, key.z, out, &outTexels.weights, &outTexels.wide);
		return true;
	}

} // namespace Shalltear::TerrainTools
