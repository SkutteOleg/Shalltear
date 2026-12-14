#include "Encode/Encode.h"

#include "Shalltear/Core/Graphics/TextureCodecs.h"
#include "Shalltear/Core/Log.h"

#include "Derive/PageDetails.h"
#include "Derive/PageTextures.h"
#include "Details/DetailPlanes.h"
#include "FarCache/FarCache.h"
#include "Sources/EditorSource.h"
#include "Sources/TileReader.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <mutex>
#include <vector>

namespace Shalltear::TerrainTools {

	using namespace TerrainImpl;

	namespace {

		constexpr char TILE_MAGIC[4] = {'S', 'L', 'T', 'C'};
		constexpr char FAR_MAGIC[4] = {'S', 'L', 'T', 'E'};
		constexpr u32 CACHE_HEADER_BYTES = 32;
		constexpr u32 FAR_RECORD_BYTES = 40;
		constexpr u64 ABSENT_TILE = 0x6E6F6E65ull;

		using Clock = std::chrono::steady_clock;

		struct HeldReader {
			Guid terrain;
			u64 shape = 0;
			std::unique_ptr<TileReader> reader;
			Clock::time_point used;
		};

		struct CookState {
			std::mutex mutex;
			std::vector<HeldReader> readers;
			EncodeCounters counters;
		};

		CookState& State() {
			[[clang::no_destroy]] static CookState state;
			return state;
		}

		std::filesystem::path NativePath(const Path& path) {
			const str& text = path.ToString();
			return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(text.data()), text.size()));
		}

		u64 Mix(u64 hash, u64 value) {
			hash ^= value + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2);
			hash *= 0xBF58476D1CE4E5B9ull;
			return hash ^ (hash >> 31);
		}

		u64 HashText(const str& text) {
			u64 hash = 0xCBF29CE484222325ull;
			for (const char c : text) {
				hash = (hash ^ static_cast<u8>(c)) * 0x100000001B3ull;
			}
			return hash;
		}

		u64 PackPlace(i32 x, i32 z) {
			return (static_cast<u64>(static_cast<u32>(x)) << 32) | static_cast<u32>(z);
		}

		u64 Bits(f32 value) {
			u32 bits = 0;
			std::memcpy(&bits, &value, sizeof(bits));
			return bits;
		}

		u64 GridKey(const TerrainGrid& grid, TextureFamily family) {
			u64 key = Mix(0x636F6F6Bull, ENCODER_VERSION);
			key = Mix(key, COOKED_TILE_VERSION);
			key = Mix(key, COOKED_FAR_VERSION);
			key = Mix(key, static_cast<u64>(family));
			key = Mix(key, grid.tilePages);
			key = Mix(key, Bits(grid.spacing));
			key = Mix(key, Bits(grid.heightBase));
			return Mix(key, Bits(grid.heightStep));
		}

		const CookTileFile* FindFile(const CookContext& context, i32 x, i32 z) {
			for (const CookTileFile& file : context.tiles) {
				if (file.x == x && file.z == z) {
					return &file;
				}
			}
			return nullptr;
		}

		u64 ShapeOf(const CookContext& context) {
			u64 key = Mix(GridKey(context.grid, TextureFamily::Desktop), context.revision);
			for (const CookTileFile& file : context.tiles) {
				key = Mix(key, PackPlace(file.x, file.z));
				key = Mix(key, HashText(file.path.ToString()));
			}
			return key;
		}

		TileReader& ReaderFor(CookState& state, const CookContext& context) {
			const u64 shape = ShapeOf(context);
			HeldReader* held = nullptr;
			for (HeldReader& candidate : state.readers) {
				held = candidate.terrain == context.terrain ? &candidate : held;
			}
			if (!held) {
				held = &state.readers.emplace_back();
				held->terrain = context.terrain;
			}
			if (!held->reader || held->shape != shape) {
				Vector<TileFile> files{GetMemoryResource(MemTag::Editor)};
				for (const CookTileFile& file : context.tiles) {
					files.push_back(TileFile{file.x, file.z, file.path});
				}
				held->reader = std::make_unique<TileReader>(context.grid, files, DECODED_TILES);
				held->shape = shape;
			}
			held->used = Clock::now();
			return *held->reader;
		}

		u64 TileKey(const CookContext& context, i32 tileX, i32 tileZ, TextureFamily family) {
			u64 key = Mix(GridKey(context.grid, family), PackPlace(tileX, tileZ));
			for (i32 dz = -1; dz <= 1; ++dz) {
				for (i32 dx = -1; dx <= 1; ++dx) {
					const CookTileFile* file = FindFile(context, tileX + dx, tileZ + dz);
					if (!file) {
						key = Mix(key, ABSENT_TILE);
						continue;
					}
					key = Mix(key, FileSystem::GetFileSize(file->path));
					key = Mix(key, FileSystem::GetLastWriteTime(file->path));
				}
			}
			return key;
		}

		const char* FamilyFolder(TextureFamily family) {
			return family == TextureFamily::Mobile ? "Mobile" : "Desktop";
		}

		bool HasCache(const CookContext& context) {
			const str& text = context.cacheFolder.ToString();
			return !text.empty() && text.find("://") == str::npos;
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

		bool WriteWhole(const Path& file, std::span<const u8> head, std::span<const u8> body) {
			std::error_code ec;
			std::filesystem::create_directories(NativePath(file).parent_path(), ec);
			const Path temporary(file.ToString() + ".tmp");
			{
				std::ofstream stream(NativePath(temporary), std::ios::binary | std::ios::trunc);
				stream.write(reinterpret_cast<const char*>(head.data()), static_cast<std::streamsize>(head.size()));
				stream.write(reinterpret_cast<const char*>(body.data()), static_cast<std::streamsize>(body.size()));
				if (!stream) {
					std::filesystem::remove(NativePath(temporary), ec);
					return false;
				}
			}
			std::filesystem::rename(NativePath(temporary), NativePath(file), ec);
			if (ec) {
				std::filesystem::remove(NativePath(temporary), ec);
				return false;
			}
			return true;
		}

		bool ReadTileCache(const Path& file, u64 key, u32 pageCount, CookedTileBytes& out) {
			FileReader reader;
			if (!reader.Open(file, FileSharing::ReadDelete) || reader.GetSize() < CACHE_HEADER_BYTES) {
				return false;
			}
			u8 header[CACHE_HEADER_BYTES];
			if (!reader.ReadAt(0, header) || std::memcmp(header, TILE_MAGIC, 4) != 0 || Take<u16>(header + 4) != COOKED_TILE_VERSION ||
				Take<u16>(header + 6) != ENCODER_VERSION || Take<u64>(header + 8) != key || Take<u32>(header + 24) != pageCount) {
				return false;
			}
			const u64 payloadSize = Take<u64>(header + 16);
			const u64 entryBytes = u64{pageCount} * sizeof(CookedPageEntry);
			if (reader.GetSize() != CACHE_HEADER_BYTES + entryBytes + payloadSize) {
				return false;
			}
			out.entries.resize(pageCount);
			out.payload.resize(static_cast<size_t>(payloadSize));
			if (!reader.ReadAt(CACHE_HEADER_BYTES, std::span<u8>(reinterpret_cast<u8*>(out.entries.data()), static_cast<size_t>(entryBytes))) ||
				!reader.ReadAt(CACHE_HEADER_BYTES + entryBytes, out.payload)) {
				return false;
			}
			for (const CookedPageEntry& entry : out.entries) {
				if (u64{entry.offset} + entry.size > payloadSize || entry.headSize > entry.size) {
					return false;
				}
			}
			return true;
		}

		void WriteTileCache(const Path& file, u64 key, const CookedTileBytes& tile) {
			Vector<u8> head{GetMemoryResource(MemTag::Editor)};
			head.insert(head.end(), TILE_MAGIC, TILE_MAGIC + 4);
			Put<u16>(head, COOKED_TILE_VERSION);
			Put<u16>(head, static_cast<u16>(ENCODER_VERSION));
			Put<u64>(head, key);
			Put<u64>(head, tile.payload.size());
			Put<u32>(head, static_cast<u32>(tile.entries.size()));
			Put<u32>(head, 0);
			const u8* entries = reinterpret_cast<const u8*>(tile.entries.data());
			head.insert(head.end(), entries, entries + tile.entries.size() * sizeof(CookedPageEntry));
			if (!WriteWhole(file, head, tile.payload)) {
				SLT_LOG_WARN("Terrain", "couldn't keep encoded pages in '{}' (encoded again at the next build)", file.ToString());
			}
		}

		struct FarRecord {
			PageKey key;
			u64 inputKey = 0;
			u64 offset = 0;
			u32 size = 0;
			u32 headSize = 0;
		};

		bool ReadFarDirectory(FileReader& reader, u64 gridKey, Vector<FarRecord>& out, u64& outPayloadAt) {
			out.clear();
			u8 header[CACHE_HEADER_BYTES];
			if (reader.GetSize() < CACHE_HEADER_BYTES || !reader.ReadAt(0, header) || std::memcmp(header, FAR_MAGIC, 4) != 0 ||
				Take<u16>(header + 4) != COOKED_FAR_VERSION || Take<u16>(header + 6) != ENCODER_VERSION || Take<u64>(header + 8) != gridKey) {
				return false;
			}
			const u32 count = Take<u32>(header + 16);
			const u64 payloadSize = Take<u64>(header + 24);
			outPayloadAt = CACHE_HEADER_BYTES + u64{count} * FAR_RECORD_BYTES;
			if (reader.GetSize() != outPayloadAt + payloadSize) {
				return false;
			}
			Vector<u8> table(static_cast<size_t>(u64{count} * FAR_RECORD_BYTES), u8{0}, GetMemoryResource(MemTag::Editor));
			if (!reader.ReadAt(CACHE_HEADER_BYTES, table)) {
				return false;
			}
			for (u32 at = 0; at < count; ++at) {
				const u8* from = table.data() + static_cast<size_t>(at) * FAR_RECORD_BYTES;
				FarRecord record;
				record.key = PageKey{Take<i32>(from + 4), Take<i32>(from + 8), from[0]};
				record.headSize = Take<u32>(from + 12);
				record.inputKey = Take<u64>(from + 16);
				record.offset = Take<u64>(from + 24);
				record.size = Take<u32>(from + 32);
				if (record.offset + record.size > payloadSize || record.headSize > record.size) {
					return false;
				}
				out.push_back(record);
			}
			return true;
		}

		void WriteFarCache(const Path& file, u64 gridKey, const Vector<FarRecord>& records, const Vector<u8>& payload) {
			Vector<u8> head{GetMemoryResource(MemTag::Editor)};
			head.insert(head.end(), FAR_MAGIC, FAR_MAGIC + 4);
			Put<u16>(head, COOKED_FAR_VERSION);
			Put<u16>(head, static_cast<u16>(ENCODER_VERSION));
			Put<u64>(head, gridKey);
			Put<u32>(head, static_cast<u32>(records.size()));
			Put<u32>(head, 0);
			Put<u64>(head, payload.size());
			for (const FarRecord& record : records) {
				Put<u8>(head, record.key.level);
				Put<u8>(head, 0);
				Put<u16>(head, 0);
				Put<i32>(head, record.key.x);
				Put<i32>(head, record.key.z);
				Put<u32>(head, record.headSize);
				Put<u64>(head, record.inputKey);
				Put<u64>(head, record.offset);
				Put<u32>(head, record.size);
				Put<u32>(head, 0);
			}
			if (!WriteWhole(file, head, payload)) {
				SLT_LOG_WARN("Terrain", "couldn't keep encoded far pages in '{}' (encoded again at the next build)", file.ToString());
			}
		}

		bool EncodeTexture(const Vector<u8>& chain, RHI::Format format, Vector<u8>& out, str& outError) {
			if (chain.size() != PAGE_TEXTURE_BYTES) {
				outError = "a page has no texture chain to encode";
				return false;
			}
			if (format == RHI::Format::RGBA8Unorm) {
				out.insert(out.end(), chain.begin(), chain.end());
				return true;
			}
			const TextureCodec* codec = TextureCodecs::Find(format);
			if (!codec || !codec->encode) {
				outError = std::format("no encoder for texture format {} is registered", static_cast<u32>(format));
				return false;
			}
			TextureEncodeInput input;
			input.texels = chain;
			input.texelFormat = RHI::Format::RGBA8Unorm;
			input.size = Vec2I(static_cast<i32>(PAGE_TEXELS), static_cast<i32>(PAGE_TEXELS));
			input.mipLevels = PAGE_MIPS;
			input.suppliedLevels = PAGE_MIPS;
			input.meaning = TexelMeaning::Linear;
			Vector<u8> encoded{GetMemoryResource(MemTag::Editor)};
			if (!codec->encode(format, input, encoded) || encoded.size() != PageTextureBytes(format)) {
				outError = std::format("couldn't encode a page's mips as texture format {}", static_cast<u32>(format));
				return false;
			}
			out.insert(out.end(), encoded.begin(), encoded.end());
			return true;
		}

	} // anonymous namespace

	bool EncodePage(const PageData& page, const PageFormats& formats, Vector<u8>& out, u32& outHeadSize, str& outError) {
		if (page.heights.size() != PAGE_SAMPLE_COUNT) {
			outError = "a page has no heights to encode";
			return false;
		}
		Vector<u8> runs{GetMemoryResource(MemTag::Editor)};
		if (!page.surface.empty()) {
			if (page.surface.size() != static_cast<size_t>(PAGE_CELLS) * PAGE_CELLS) {
				outError = "a page's surface has the wrong size";
				return false;
			}
			AppendRuns(page.surface, runs);
		}
		const bool wide = (page.flags & PAGE_FLAG_WIDE_WEIGHTS) != 0;
		CookedPageHead head;
		head.flags = page.flags;
		std::copy(std::begin(page.palette), std::end(page.palette), std::begin(head.palette));
		head.lowest = page.nodes[0].lowest;
		head.highest = page.nodes[0].highest;
		head.runsSize = static_cast<u32>(runs.size());
		head.normalsSize = static_cast<u32>(PageTextureBytes(formats.normals));
		head.weightsSize = static_cast<u32>(PageTextureBytes(formats.weights));
		head.wideSize = wide ? head.weightsSize : 0;

		const size_t start = out.size();
		outHeadSize = CookedHeadBytes(head);
		out.resize(start + outHeadSize, u8{0});
		u8* at = out.data() + start;
		std::memcpy(at, &head, sizeof(head));
		u8* nodes = at + sizeof(CookedPageHead);
		for (u32 node = 0; node < PAGE_NODE_COUNT; ++node) {
			std::memcpy(nodes + node * 6, &page.nodes[node].lowest, 2);
			std::memcpy(nodes + node * 6 + 2, &page.nodes[node].highest, 2);
			std::memcpy(nodes + node * 6 + 4, &page.nodes[node].error, 2);
		}
		std::memcpy(nodes + COOKED_NODES_BYTES, page.heights.data(), static_cast<size_t>(PAGE_SAMPLE_COUNT) * 2);
		if (!runs.empty()) {
			std::memcpy(nodes + COOKED_NODES_BYTES + COOKED_HEIGHTS_BYTES, runs.data(), runs.size());
		}
		if (!EncodeTexture(page.normals, formats.normals, out, outError) || !EncodeTexture(page.weights, formats.weights, out, outError) ||
			(wide && !EncodeTexture(page.wide, formats.weights, out, outError))) {
			out.resize(start);
			return false;
		}
		return true;
	}

	bool CookTilePages(const CookContext& context, i32 tileX, i32 tileZ, TextureFamily family, CookedTileBytes& out, str& outError) {
		CookState& state = State();
		std::lock_guard<std::mutex> lock(state.mutex);
		const TerrainGrid& grid = context.grid;
		const u32 pageCount = TilePageCount(grid.tilePages);
		out.header = CookedTileHeader{};
		out.header.tilePages = static_cast<u16>(grid.tilePages);
		out.header.x = tileX;
		out.header.z = tileZ;
		out.header.pageCount = pageCount;
		out.entries.clear();
		out.payload.clear();
		if (!FindFile(context, tileX, tileZ)) {
			outError = std::format("tile ({}, {}) isn't one of its terrain's tiles", tileX, tileZ);
			return false;
		}

		const u64 key = TileKey(context, tileX, tileZ, family);
		Path cache;
		if (HasCache(context)) {
			cache = Path(std::format("{}/{}/{}_{}.slterraincooked", context.cacheFolder.ToString(), FamilyFolder(family), tileX, tileZ));
			if (ReadTileCache(cache, key, pageCount, out)) {
				++state.counters.tilesCached;
				return true;
			}
			out.entries.clear();
			out.payload.clear();
		}

		TileReader& reader = ReaderFor(state, context);
		const PageFormats formats = PageFormatsFor(family);
		PageData page;
		PageTexels texels;
		Vector<PageDetailPlane> details{GetMemoryResource(MemTag::Editor)};
		Vector<PageTree> trees{GetMemoryResource(MemTag::Editor)};
		for (u32 index = 0; index < pageCount; ++index) {
			const PageKey pageKey = TilePageKey(grid.tilePages, tileX, tileZ, index);
			if (!DeriveTilePage(reader, pageKey, page, texels, outError)) {
				return false;
			}
			BuildTextureChain(texels.normals.values, 2, true, page.normals);
			CookedPageEntry entry;
			entry.offset = static_cast<u32>(out.payload.size());
			entry.flags = page.flags;
			if (!EncodePage(page, formats, out.payload, entry.headSize, outError)) {
				outError = std::format("page ({}, {}) of level {}: {}", pageKey.x, pageKey.z, pageKey.level, outError);
				return false;
			}
			entry.size = static_cast<u32>(out.payload.size() - entry.offset);
			if (!ReadPageDetails(reader, pageKey, details, outError)) {
				outError = std::format("details of page ({}, {}): {}", pageKey.x, pageKey.z, outError);
				return false;
			}
			if (!details.empty()) {
				entry.detailOffset = static_cast<u32>(out.payload.size());
				EncodeDetailPlanes(details, out.payload);
				entry.detailSize = static_cast<u32>(out.payload.size() - entry.detailOffset);
			}
			if (!ReadPageTrees(reader, pageKey, trees, outError)) {
				outError = std::format("trees of page ({}, {}): {}", pageKey.x, pageKey.z, outError);
				return false;
			}
			if (!trees.empty()) {
				entry.treeOffset = static_cast<u32>(out.payload.size());
				const u8* bytes = reinterpret_cast<const u8*>(trees.data());
				out.payload.insert(out.payload.end(), bytes, bytes + trees.size() * sizeof(PageTree));
				entry.treeSize = static_cast<u32>(out.payload.size() - entry.treeOffset);
			}
			out.entries.push_back(entry);
		}
		++state.counters.tilesEncoded;
		if (!cache.ToString().empty()) {
			WriteTileCache(cache, key, out);
		}
		return true;
	}

	bool CookFarPages(const CookContext& context, TextureFamily family, CookedFarBytes& out, str& outError) {
		CookState& state = State();
		std::lock_guard<std::mutex> lock(state.mutex);
		out.entries.clear();
		out.payload.clear();
		const TerrainGrid& grid = context.grid;
		TileReader& reader = ReaderFor(state, context);
		const u32 top = TopLevelOf(reader.GetCoords(), grid.tilePages);
		if (top < TileLevelCount(grid.tilePages)) {
			return true;
		}
		if (!HasCache(context)) {
			outError = "no project is open (far pages are built in its Library folder)";
			return false;
		}

		const str folder = context.cacheFolder.ToString();
		FarCache far(reader, Path(folder + "/far.slterrainfar"));
		if (!far.Update()) {
			outError = "the terrain's far pages couldn't be built";
			return false;
		}
		Vector<PageKey> pages{GetMemoryResource(MemTag::Editor)};
		ListFarPages(reader.GetCoords(), grid.tilePages, top, pages);

		const u64 gridKey = GridKey(grid, family);
		const Path encodedFile(std::format("{}/{}/far.slterraincooked", folder, FamilyFolder(family)));
		Vector<FarRecord> old{GetMemoryResource(MemTag::Editor)};
		u64 oldPayloadAt = 0;
		FileReader oldReader;
		if (oldReader.Open(encodedFile, FileSharing::ReadDelete) && !ReadFarDirectory(oldReader, gridKey, old, oldPayloadAt)) {
			old.clear();
		}

		const PageFormats formats = PageFormatsFor(family);
		Vector<FarRecord> records{GetMemoryResource(MemTag::Editor)};
		PageData page;
		for (const PageKey& key : pages) {
			FarRecord record;
			record.key = key;
			record.inputKey = far.GetInputKey(key);
			record.offset = out.payload.size();
			const auto reused = std::find_if(old.begin(), old.end(), [&](const FarRecord& candidate) {
				return candidate.key == key && candidate.inputKey == record.inputKey && record.inputKey != 0;
			});
			bool copied = false;
			if (reused != old.end()) {
				out.payload.resize(static_cast<size_t>(record.offset + reused->size));
				const std::span<u8> into(out.payload.data() + record.offset, reused->size);
				copied = oldReader.ReadAt(oldPayloadAt + reused->offset, into);
				record.headSize = reused->headSize;
				if (!copied) {
					out.payload.resize(static_cast<size_t>(record.offset));
				}
			}
			if (copied) {
				++state.counters.farCached;
			} else {
				if (!far.Read(key, page)) {
					outError = std::format("far page ({}, {}) of level {} couldn't be read", key.x, key.z, key.level);
					return false;
				}
				if (!EncodePage(page, formats, out.payload, record.headSize, outError)) {
					outError = std::format("far page ({}, {}) of level {}: {}", key.x, key.z, key.level, outError);
					return false;
				}
				++state.counters.farEncoded;
			}
			record.size = static_cast<u32>(out.payload.size() - record.offset);
			records.push_back(record);

			CookedFarEntry entry;
			entry.level = key.level;
			entry.x = key.x;
			entry.z = key.z;
			entry.offset = record.offset;
			entry.size = record.size;
			entry.headSize = record.headSize;
			out.entries.push_back(entry);
		}
		oldReader = FileReader{};
		WriteFarCache(encodedFile, gridKey, records, out.payload);
		return true;
	}

	EncodeCounters GetEncodeCounters() {
		CookState& state = State();
		std::lock_guard<std::mutex> lock(state.mutex);
		return state.counters;
	}

	void ReleaseCookReaders(f64 idleSeconds) {
		CookState& state = State();
		std::unique_lock<std::mutex> lock(state.mutex, std::defer_lock);
		if (idleSeconds <= 0.0) {
			lock.lock();
		} else if (!lock.try_lock()) {
			return;
		}
		const Clock::time_point now = Clock::now();
		state.readers.erase(std::remove_if(state.readers.begin(), state.readers.end(),
										   [&](const HeldReader& held) { return std::chrono::duration<f64>(now - held.used).count() >= idleSeconds; }),
							state.readers.end());
	}

} // namespace Shalltear::TerrainTools
