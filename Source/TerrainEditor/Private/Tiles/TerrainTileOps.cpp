#include "Tiles/TerrainTileOps.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Editor/EditorAssetOps.h"
#include "Shalltear/Editor/EditorDialogs.h"
#include "Shalltear/Editor/UndoSystem.h"

#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainAsset.h"

#include "Sources/EditorSource.h"
#include "Tiles/TileFile.h"
#include "Tiles/TileOps.h"
#include "Tools/TerrainEditing.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <thread>

namespace Shalltear::TerrainEditor {

	namespace {

		namespace fs = std::filesystem;

		using TerrainImpl::TileCoord;
		using TerrainTools::SampleRect;

		Terrain* TerrainById(u64 id) {
			Object* object = id != 0 ? ObjectRegistry::Resolve(id) : nullptr;
			return object && TypeRegistry::IsDerivedFrom(object->GetType(), Terrain::GetReflectType()) ? static_cast<Terrain*>(object) : nullptr;
		}

		fs::path Native(const Path& path) {
			return fs::path(reinterpret_cast<const char8_t*>(path.ToString().c_str()));
		}

		fs::path NativeOf(const str& physical) {
			return fs::path(reinterpret_cast<const char8_t*>(physical.c_str()));
		}

		TerrainImpl::TerrainGrid GridOf(const TerrainAsset& asset) {
			TerrainImpl::TerrainGrid grid;
			grid.spacing = asset.spacing;
			grid.heightBase = asset.heightBase;
			grid.heightStep = asset.heightStep;
			grid.tilePages = asset.tilePages;
			return grid;
		}

		void SaveTerrainAsset(TerrainAsset& asset) {
			EditorAssetOps::MarkDirty(Handle<Asset>(&asset));
			EditorAssetOps::SaveAsset(Handle<Asset>(&asset));
		}

		TerrainAsset* LoadTerrainAsset(const Guid& guid) {
			Asset* loaded = guid.IsValid() ? AssetDatabase::LoadAssetByGuid(guid) : nullptr;
			if (loaded && !TypeRegistry::IsDerivedFrom(loaded->GetType(), TerrainAsset::GetReflectType())) {
				AssetDatabase::UnloadAsset(loaded);
				return nullptr;
			}
			return static_cast<TerrainAsset*>(loaded);
		}

		constexpr auto ReplaceRetryTime = std::chrono::seconds(2);

		bool ReplaceFile(const fs::path& from, const fs::path& to) {
			const auto giveUp = std::chrono::steady_clock::now() + ReplaceRetryTime;
			std::error_code ec;
			fs::rename(from, to, ec);
			// Windows can't rename over a target open in a reader
			while (ec && std::chrono::steady_clock::now() < giveUp) {
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
				fs::rename(from, to, ec);
			}
			return !ec;
		}

		bool MoveTileFiles(const fs::path& from, const fs::path& to) {
			std::error_code ec;
			fs::create_directories(to.parent_path(), ec);
			fs::rename(from, to, ec);
			if (ec) {
				return false;
			}
			fs::path fromMeta = from;
			fromMeta += ".meta";
			fs::path toMeta = to;
			toMeta += ".meta";
			fs::rename(fromMeta, toMeta, ec);
			return true;
		}

		class TileListCommand final : public IEditorCommand {
		public:
			TileListCommand(const Guid& terrain, i32 x, i32 z, Path tile, std::unique_ptr<TerrainTools::TileData> made)
				: _terrain(terrain), _x(x), _z(z), _path(std::move(tile)), _made(std::move(made)), _adding(_made != nullptr) {}

			~TileListCommand() override {
				if (!_stash.empty()) {
					std::error_code ec;
					fs::remove_all(_stash.parent_path(), ec);
				}
			}

			void Apply() override {
				if (_adding) {
					Restore();
				} else {
					Take();
				}
			}

			void Revert() override {
				if (_adding) {
					Take();
				} else {
					Restore();
				}
			}

			str GetLabel() const override { return _adding ? "Add Tile" : "Remove Tile"; }
			bool Done() const { return _done; }
		private:
			void Restore() {
				TerrainAsset* asset = LoadTerrainAsset(_terrain);
				if (!asset) {
					return;
				}
				if (_made) {
					str error;
					if (!TerrainTools::SaveTile(FileSystem::Resolve(_path), *_made, error)) {
						SLT_LOG_ERROR("Terrain", "couldn't write the tile '{}': {}", _path.ToString(), error);
						AssetDatabase::UnloadAsset(asset);
						return;
					}
					_made.reset();
				} else if (!_stash.empty()) {
					MoveTileFiles(_stash, Native(FileSystem::Resolve(_path)));
					std::error_code ec;
					fs::remove_all(_stash.parent_path(), ec);
					_stash.clear();
				}
				_tile = AssetDatabase::EnsureAssetIdentity(_path);
				_done = _tile.IsValid() && asset->SetTile(_x, _z, _tile);
				if (_done) {
					SaveTerrainAsset(*asset);
				}
				AssetDatabase::UnloadAsset(asset);
			}

			void Take() {
				TerrainAsset* asset = LoadTerrainAsset(_terrain);
				if (!asset) {
					return;
				}
				if (std::shared_ptr<TerrainTools::HotTileSet> hot = TerrainTools::FindHotTiles(_terrain)) {
					if (TerrainTools::HotTile* tile = hot->Find(_x, _z); tile && tile->dirty) {
						str error;
						if (!hot->Save(*tile, error)) {
							SLT_LOG_WARN("Terrain", "{}", error);
						}
					}
					hot->Discard(_x, _z);
				}
				asset->RemoveTile(_x, _z);
				SaveTerrainAsset(*asset);
				AssetDatabase::UnloadAsset(asset);
				const fs::path stash =
					Native(FileSystem::Resolve(Path(std::format("project://Library/Terrain/Undo/{}/{}", AssetDatabase::GenerateGuid().ToString(), Path(_path).GetFilename()))));
				if (MoveTileFiles(Native(FileSystem::Resolve(_path)), stash)) {
					_stash = stash;
				}
				AssetDatabase::RebuildDatabase();
				_done = true;
			}

			Guid _terrain;
			i32 _x = 0;
			i32 _z = 0;
			Path _path;
			std::unique_ptr<TerrainTools::TileData> _made;
			bool _adding = false;
			Guid _tile;
			fs::path _stash;
			bool _done = false;
		};

		bool PushNewTile(const TerrainAsset& asset, i32 x, i32 z, std::unique_ptr<TerrainTools::TileData> made) {
			const Path folder = TilesFolderOf(asset);
			std::error_code ec;
			fs::create_directories(Native(FileSystem::Resolve(folder)), ec);
			const Path path(folder.ToString() + "/" + TerrainTools::TileFileNameOf(x, z));
			auto command = MakeUnique<TileListCommand>(asset.assetId, x, z, path, std::move(made));
			TileListCommand* raw = command.get();
			UndoSystem::Push(std::move(command));
			return raw->Done();
		}

		void ListTileFiles(const TerrainAsset& asset, Vector<TerrainTools::TileFile>& out) {
			out.clear();
			for (u32 index = 0; index < asset.GetTileCount(); ++index) {
				TerrainTileRef tile;
				const Path path = asset.GetTile(index, tile) ? AssetDatabase::LookupPath(tile.tile) : Path();
				if (!path.ToString().empty()) {
					out.push_back(TerrainTools::TileFile{tile.x, tile.z, FileSystem::Resolve(path), tile.tile});
				}
			}
		}

		bool Prepare(Terrain& terrain, PreparedTiles& out) {
			TerrainAsset* asset = terrain.GetAsset().Get();
			return asset && PrepareTiles(*asset, out);
		}

		bool ReadFile(const str& physical, Vector<u8>& out) {
			std::ifstream file(NativeOf(physical), std::ios::binary);
			if (!file) {
				return false;
			}
			file.seekg(0, std::ios::end);
			const std::streamoff size = file.tellg();
			file.seekg(0, std::ios::beg);
			out.resize(static_cast<size_t>(std::max<std::streamoff>(size, 0)));
			return size <= 0 || static_cast<bool>(file.read(reinterpret_cast<char*>(out.data()), size));
		}

		bool WriteFile(const str& physical, std::span<const u8> bytes) {
			std::error_code ec;
			fs::create_directories(NativeOf(physical).parent_path(), ec);
			std::ofstream file(NativeOf(physical), std::ios::binary | std::ios::trunc);
			return file && static_cast<bool>(file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())));
		}

		bool DecodeHeights(const HeightImport& import, TerrainTools::HeightImage& out, str& outError) {
			Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
			if (!ReadFile(import.file, bytes)) {
				outError = std::format("couldn't read '{}'", import.file);
				return false;
			}
			if (import.format == HeightFormat::PNG) {
				return TerrainTools::DecodePNGHeights(bytes, import.raw.flip, out, outError);
			}
			TerrainTools::RawLayout layout = import.raw;
			if (layout.width == 0 || layout.height == 0) {
				const u32 side = TerrainTools::SquareRawSide(bytes.size(), layout.headerBytes, layout.bits);
				if (side == 0) {
					outError = std::format("'{}' isn't square. Give its size in samples", import.file);
					return false;
				}
				layout.width = side;
				layout.height = side;
			}
			return TerrainTools::DecodeRawHeights(bytes, layout, out, outError);
		}

		bool CoveredTiles(const TerrainTools::TileReader& reader, const SampleRect& rect, u32 tilePages, Vector<TileCoord>& out) {
			const i32 cells = static_cast<i32>(TerrainImpl::PAGE_CELLS * tilePages);
			out.clear();
			for (i32 z = TerrainTools::FloorDivide(rect.firstZ, cells); z <= TerrainTools::FloorDivide(rect.lastZ - 1, cells); ++z) {
				for (i32 x = TerrainTools::FloorDivide(rect.firstX, cells); x <= TerrainTools::FloorDivide(rect.lastX - 1, cells); ++x) {
					if (reader.Find(x, z)) {
						out.push_back(TileCoord{x, z});
					}
				}
			}
			return !out.empty();
		}

		// image row 0 at the rect's lowest z
		void SetTileSamples(TerrainTools::TileData& tile, i32 cells, const SampleRect& rect, const TerrainTools::HeightImage& image) {
			const u32 side = tile.GetSide();
			for (u32 row = 0; row < side; ++row) {
				const i32 z = tile.z * cells + static_cast<i32>(row);
				if (z < rect.firstZ || z > rect.lastZ) {
					continue;
				}
				for (u32 column = 0; column < side; ++column) {
					const i32 x = tile.x * cells + static_cast<i32>(column);
					if (x >= rect.firstX && x <= rect.lastX) {
						tile.heights[static_cast<size_t>(row) * side + column] =
							image.samples[static_cast<size_t>(z - rect.firstZ) * image.width + static_cast<size_t>(x - rect.firstX)];
					}
				}
			}
		}

		void TouchedFiles(const TerrainTools::TileReader& reader, const SampleRect& rect, i32 cells, Vector<Path>& out) {
			for (i32 z = TerrainTools::FloorDivide(rect.firstZ - 1, cells); z <= TerrainTools::FloorDivide(rect.lastZ, cells); ++z) {
				for (i32 x = TerrainTools::FloorDivide(rect.firstX - 1, cells); x <= TerrainTools::FloorDivide(rect.lastX, cells); ++x) {
					if (const TerrainTools::TileFile* file = reader.Find(x, z)) {
						out.push_back(file->path);
					}
				}
			}
		}

		bool WriteHeightsThroughTiles(const PreparedTiles& prepared, const SampleRect& rect, const TerrainTools::HeightImage& image, std::span<const TileCoord> tiles,
									  std::string_view label) {
			if (tiles.size() <= HOT_IMPORT_TILES) {
				TerrainTools::Grid<u16> values;
				values.Reset(rect.firstX, rect.firstZ, image.width, image.height);
				values.values.assign(image.samples.begin(), image.samples.end());
				TerrainTools::TerrainStroke stroke(prepared.hot, *prepared.reader, TerrainTools::StrokeOperation::SetHeight, TerrainTools::StrokeBrush{});
				if (!stroke.AssignHeights(values)) {
					return false;
				}
				PushStroke(prepared.hot, std::move(stroke.GetUndo()), label);
				MarkHeatedDirty(*prepared.hot);
				return true;
			}
			const i32 cells = static_cast<i32>(TerrainImpl::PAGE_CELLS * prepared.asset->tilePages);
			auto shared = std::make_shared<TerrainTools::HeightImage>(image);
			Vector<Path> files{GetMemoryResource(MemTag::Editor)};
			TouchedFiles(*prepared.reader, rect, cells, files);
			TileTaskDesc task;
			task.text = str(label);
			task.count = static_cast<u32>(files.size());
			task.work = [files, shared, rect, cells](u32 index, str& error) {
				TerrainTools::TileData tile;
				if (!TerrainTools::LoadTile(files[index], tile, error)) {
					return false;
				}
				SetTileSamples(tile, cells, rect, *shared);
				return TerrainTools::SaveTile(files[index], tile, error);
			};
			return StartTileTask(prepared.hot, std::move(task));
		}

		struct ExportTask {
			std::unique_ptr<TerrainTools::TileReader> reader;
			TerrainImpl::TerrainGrid grid;
			HeightExport out;
			Vector<std::pair<SampleRect, str>> parts{GetMemoryResource(MemTag::Editor)};
			std::atomic<u64> clamped{0};
		};

		bool WriteExportPart(TerrainTools::TileReader& reader, const TerrainImpl::TerrainGrid& grid, const HeightExport& out,
							 const std::pair<SampleRect, str>& part, u64& outClamped, str& outError) {
			TerrainTools::Grid<u16> heights;
			if (!reader.ReadHeights(part.first, heights, outError)) {
				return false;
			}
			TerrainTools::HeightImage terrainSamples;
			terrainSamples.width = heights.width;
			terrainSamples.height = heights.height;
			terrainSamples.samples.assign(heights.values.begin(), heights.values.end());
			TerrainTools::HeightImage file;
			u64 clamped = 0;
			TerrainTools::MapFromTerrain(terrainSamples, grid, out.range, file, clamped);
			outClamped += clamped;
			Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
			if (out.format == HeightFormat::PNG) {
				TerrainTools::EncodePNGHeights(file, out.flip, bytes);
			} else {
				TerrainTools::EncodeRawHeights(file, out.order, out.flip, bytes);
			}
			if (!WriteFile(part.second, bytes)) {
				outError = std::format("couldn't write '{}'", part.second);
				return false;
			}
			return true;
		}

		bool Before(const TileCoord& a, const TileCoord& b) {
			return a.z != b.z ? a.z < b.z : a.x < b.x;
		}

		bool TileSamplesFromFile(const HeightImport& import, const str& file, u32 side, const TerrainImpl::TerrainGrid& grid, TerrainTools::HeightImage& out,
								 u64& outClamped, str& outError) {
			HeightImport one = import;
			one.file = file;
			str extension = str(reinterpret_cast<const char*>(NativeOf(file).extension().u8string().c_str()));
			std::transform(extension.begin(), extension.end(), extension.begin(), [](char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
			one.format = extension == ".png" ? HeightFormat::PNG : HeightFormat::Raw;
			TerrainTools::HeightImage read;
			if (!DecodeHeights(one, read, outError)) {
				return false;
			}
			TerrainTools::HeightImage fitted;
			TerrainTools::ResampleHeights(read, side, side, fitted);
			TerrainTools::MapToTerrain(fitted, import.range, grid, out, outClamped);
			return true;
		}

		struct TiledFile {
			TileCoord coord;
			str file;
			Path tile;
		};

		struct TiledImport {
			Vector<TiledFile> files{GetMemoryResource(MemTag::Editor)};
			HeightImport import;
			TerrainImpl::TerrainGrid grid;
			i32 cells = 0;
			// per file: left/right/bottom/top samples, each side long
			Vector<u16> edges{GetMemoryResource(MemTag::Editor)};
			Vector<u8> read{GetMemoryResource(MemTag::Editor)};
			Vector<TerrainTools::TileFile> around{GetMemoryResource(MemTag::Editor)};
			u64 clamped = 0;
			u32 written = 0;
			u32 unreadable = 0;
		};

		u16 EdgeSample(const TiledImport& shared, size_t index, u32 column, u32 row) {
			const u32 side = static_cast<u32>(shared.cells) + 1;
			const u16* edges = shared.edges.data() + index * 4 * side;
			if (column == 0 || column == side - 1) {
				return edges[(column == 0 ? 0 : side) + row];
			}
			return edges[(row == 0 ? 2 * side : 3 * side) + column];
		}

		i64 ReadFileAt(const TiledImport& shared, i32 x, i32 z) {
			const TileCoord coord{x, z};
			const auto at = std::lower_bound(shared.files.begin(), shared.files.end(), coord, [](const TiledFile& file, const TileCoord& wanted) { return Before(file.coord, wanted); });
			if (at == shared.files.end() || at->coord.x != x || at->coord.z != z) {
				return -1;
			}
			const size_t index = static_cast<size_t>(at - shared.files.begin());
			return shared.read[index] ? static_cast<i64>(index) : -1;
		}

		// latest file in (z, x) order taken, matching TileReader
		i64 LatestFileOver(const TiledImport& shared, i32 x, i32 z) {
			const i32 tileX = TerrainTools::FloorDivide(x, shared.cells);
			const i32 tileZ = TerrainTools::FloorDivide(z, shared.cells);
			for (i32 dz = 0; dz >= (z == tileZ * shared.cells ? -1 : 0); --dz) {
				for (i32 dx = 0; dx >= (x == tileX * shared.cells ? -1 : 0); --dx) {
					if (const i64 index = ReadFileAt(shared, tileX + dx, tileZ + dz); index >= 0) {
						return index;
					}
				}
			}
			return -1;
		}

		bool WriteTiledFile(TiledImport& shared, u32 index, str& outError) {
			const TiledFile& file = shared.files[index];
			const u32 side = static_cast<u32>(shared.cells) + 1;
			TerrainTools::HeightImage samples;
			u64 clamped = 0;
			str error;
			if (!TileSamplesFromFile(shared.import, file.file, side, shared.grid, samples, clamped, error)) {
				++shared.unreadable;
				return true;
			}
			TerrainTools::TileData tile;
			if (!TerrainTools::LoadTile(file.tile, tile, outError)) {
				return false;
			}
			tile.heights.assign(samples.samples.begin(), samples.samples.end());
			if (!TerrainTools::SaveTile(file.tile, tile, outError)) {
				return false;
			}
			u16* edges = shared.edges.data() + static_cast<size_t>(index) * 4 * side;
			for (u32 along = 0; along < side; ++along) {
				edges[along] = samples.samples[static_cast<size_t>(along) * side];
				edges[side + along] = samples.samples[static_cast<size_t>(along) * side + side - 1];
				edges[2 * side + along] = samples.samples[along];
				edges[3 * side + along] = samples.samples[static_cast<size_t>(side - 1) * side + along];
			}
			shared.read[index] = 1;
			shared.clamped += clamped;
			++shared.written;
			return true;
		}

		bool JoinTiledEdges(const TiledImport& shared, const TerrainTools::TileFile& tile, str& outError) {
			const u32 side = static_cast<u32>(shared.cells) + 1;
			const i64 own = ReadFileAt(shared, tile.x, tile.z);
			Vector<std::pair<size_t, u16>> changes{GetMemoryResource(MemTag::Editor)};
			const auto visit = [&](u32 column, u32 row) {
				const i64 latest = LatestFileOver(shared, tile.x * shared.cells + static_cast<i32>(column), tile.z * shared.cells + static_cast<i32>(row));
				if (latest < 0 || latest == own) {
					return;
				}
				const u32 latestColumn = static_cast<u32>(tile.x * shared.cells + static_cast<i32>(column) - shared.files[static_cast<size_t>(latest)].coord.x * shared.cells);
				const u32 latestRow = static_cast<u32>(tile.z * shared.cells + static_cast<i32>(row) - shared.files[static_cast<size_t>(latest)].coord.z * shared.cells);
				const u16 value = EdgeSample(shared, static_cast<size_t>(latest), latestColumn, latestRow);
				if (own < 0 || EdgeSample(shared, static_cast<size_t>(own), column, row) != value) {
					changes.emplace_back(static_cast<size_t>(row) * side + column, value);
				}
			};
			for (u32 along = 0; along < side; ++along) {
				visit(0, along);
				visit(side - 1, along);
				visit(along, 0);
				visit(along, side - 1);
			}
			if (changes.empty()) {
				return true;
			}
			TerrainTools::TileData data;
			if (!TerrainTools::LoadTile(tile.path, data, outError)) {
				return false;
			}
			bool changed = false;
			for (const auto& [at, value] : changes) {
				changed = changed || data.heights[at] != value;
				data.heights[at] = value;
			}
			return !changed || TerrainTools::SaveTile(tile.path, data, outError);
		}

		bool StartTiledImport(const PreparedTiles& prepared, std::shared_ptr<TiledImport> shared, u32 skipped, str& outSummary) {
			const u32 side = static_cast<u32>(shared->cells) + 1;
			shared->edges.assign(shared->files.size() * 4 * side, u16{0});
			shared->read.assign(shared->files.size(), u8{0});
			for (const TiledFile& file : shared->files) {
				for (i32 dz = -1; dz <= 1; ++dz) {
					for (i32 dx = -1; dx <= 1; ++dx) {
						if (const TerrainTools::TileFile* near = prepared.reader->Find(file.coord.x + dx, file.coord.z + dz)) {
							shared->around.push_back(*near);
						}
					}
				}
			}
			const auto coordOf = [](const TerrainTools::TileFile& file) { return TileCoord{file.x, file.z}; };
			std::sort(shared->around.begin(), shared->around.end(), [&](const TerrainTools::TileFile& a, const TerrainTools::TileFile& b) { return Before(coordOf(a), coordOf(b)); });
			shared->around.erase(std::unique(shared->around.begin(), shared->around.end(), [](const TerrainTools::TileFile& a, const TerrainTools::TileFile& b) { return a.x == b.x && a.z == b.z; }),
								 shared->around.end());
			const u32 files = static_cast<u32>(shared->files.size());
			TileTaskDesc task;
			task.text = "Import Heights";
			task.count = files + static_cast<u32>(shared->around.size());
			task.work = [shared, files](u32 index, str& error) {
				return index < files ? WriteTiledFile(*shared, index, error) : JoinTiledEdges(*shared, shared->around[index - files], error);
			};
			task.finish = [shared](bool) {
				SLT_LOG_INFO("Terrain", "Import Heights: {} tile(s) from files, {} file(s) unreadable, {} clamped", shared->written, shared->unreadable,
							 GroupedCount(shared->clamped));
			};
			if (!StartTileTask(prepared.hot, std::move(task))) {
				outSummary = "A terrain task is running (wait for it to end)";
				return false;
			}
			outSummary = std::format("{} tile(s) from files, {} file(s) matched no tile (in an editor task)", files, skipped);
			return true;
		}

	} // anonymous namespace

	bool PrepareTiles(TerrainAsset& asset, PreparedTiles& out) {
		out.asset = &asset;
		out.hot = TerrainTools::HotTilesFor(asset.assetId, GridOf(asset));
		if (!out.hot || IsTerrainTaskRunning(*out.hot)) {
			return false;
		}
		ListTileFiles(asset, out.files);
		out.reader = std::make_unique<TerrainTools::TileReader>(GridOf(asset), out.files, TerrainTools::DECODED_TILES, out.hot);
		return !out.files.empty();
	}

	str GroupedCount(u64 value) {
		str digits = std::to_string(value);
		for (size_t at = digits.size(); at > 3; at -= 3) {
			digits.insert(at - 3, ",");
		}
		return digits;
	}

	Path TilesFolderOf(const TerrainAsset& asset) {
		TerrainTileRef first;
		if (asset.GetTile(0, first)) {
			const Path found = AssetDatabase::LookupPath(first.tile);
			if (!found.ToString().empty()) {
				return Path(found.GetDirectory());
			}
		}
		str path = asset.virtualPath;
		const size_t dot = path.find_last_of('.');
		return Path((dot == str::npos ? path : path.substr(0, dot)) + ".tiles");
	}

	u16 FlatSampleOf(const TerrainAsset& asset) {
		const f32 steps = std::round(-asset.heightBase / asset.heightStep);
		return static_cast<u16>(std::clamp(steps, 0.0f, 65535.0f));
	}

	bool TileRect(std::span<const TileCoord> tiles, u32 tilePages, SampleRect& out) {
		if (tiles.empty()) {
			return false;
		}
		const i32 cells = static_cast<i32>(TerrainImpl::PAGE_CELLS * tilePages);
		i32 lowX = tiles[0].x;
		i32 lowZ = tiles[0].z;
		i32 highX = tiles[0].x;
		i32 highZ = tiles[0].z;
		for (const TileCoord& tile : tiles) {
			lowX = std::min(lowX, tile.x);
			lowZ = std::min(lowZ, tile.z);
			highX = std::max(highX, tile.x);
			highZ = std::max(highZ, tile.z);
		}
		out = SampleRect{lowX * cells, lowZ * cells, (highX + 1) * cells, (highZ + 1) * cells};
		return true;
	}

	u32 CountTilesUnder(std::span<const TileCoord> tiles, u32 tilePages, const SampleRect& rect) {
		const i32 cells = static_cast<i32>(TerrainImpl::PAGE_CELLS * tilePages);
		return static_cast<u32>(std::count_if(tiles.begin(), tiles.end(), [&rect, cells](const TileCoord& tile) {
			return tile.x >= TerrainTools::FloorDivide(rect.firstX, cells) && tile.x <= TerrainTools::FloorDivide(rect.lastX - 1, cells) &&
				   tile.z >= TerrainTools::FloorDivide(rect.firstZ, cells) && tile.z <= TerrainTools::FloorDivide(rect.lastZ - 1, cells);
		}));
	}

	u32 AddTiles(Terrain& terrain, std::span<const TileCoord> cells, bool fill) {
		TerrainAsset* asset = terrain.GetAsset().Get();
		return asset ? AddTiles(*asset, cells, fill) : 0;
	}

	u32 AddTiles(TerrainAsset& asset, std::span<const TileCoord> cells, bool fill) {
		PreparedTiles prepared;
		if (!PrepareTiles(asset, prepared)) {
			return 0;
		}
		const TerrainTools::TileReader& current = *prepared.reader;
		Vector<TerrainTools::TileFile> files = prepared.files;
		Vector<TileCoord> pending{GetMemoryResource(MemTag::Editor)};
		for (const TileCoord& cell : cells) {
			const bool listed = std::any_of(pending.begin(), pending.end(), [&cell](const TileCoord& other) { return other.x == cell.x && other.z == cell.z; });
			if (!listed && !current.Find(cell.x, cell.z)) {
				pending.push_back(cell);
			}
		}
		const Path folder = TilesFolderOf(*prepared.asset);
		const u16 flat = FlatSampleOf(*prepared.asset);
		u32 added = 0;
		UndoSystem::BeginGroup(cells.size() == 1 ? "Add Tile" : "Add Tiles");
		for (bool progress = true; progress && !pending.empty();) {
			progress = false;
			for (auto at = pending.begin(); at != pending.end();) {
				TerrainTools::TileReader reader(current.GetGrid(), files, TerrainTools::DECODED_TILES, prepared.hot);
				if (!TerrainTools::HasNeighborTile(reader, at->x, at->z)) {
					++at;
					continue;
				}
				auto made = std::make_unique<TerrainTools::TileData>();
				str error;
				if (!TerrainTools::MakeNeighborTile(reader, at->x, at->z, flat, fill, *made, error)) {
					SLT_LOG_WARN("Terrain", "couldn't make the tile {}, {}: {}", at->x, at->z, error);
					at = pending.erase(at);
					continue;
				}
				const Path path(folder.ToString() + "/" + TerrainTools::TileFileNameOf(at->x, at->z));
				if (PushNewTile(*prepared.asset, at->x, at->z, std::move(made))) {
					files.push_back(TerrainTools::TileFile{at->x, at->z, FileSystem::Resolve(path), AssetDatabase::LookupGuid(path)});
					++added;
					progress = true;
				}
				at = pending.erase(at);
			}
		}
		UndoSystem::EndGroup();
		return added;
	}

	u32 RemoveTiles(Terrain& terrain, std::span<const TileCoord> tiles) {
		TerrainAsset* asset = terrain.GetAsset().Get();
		return asset ? RemoveTiles(*asset, tiles) : 0;
	}

	u32 RemoveTiles(TerrainAsset& asset, std::span<const TileCoord> tiles) {
		PreparedTiles prepared;
		if (!PrepareTiles(asset, prepared)) {
			return 0;
		}
		Vector<std::pair<TileCoord, Path>> doomed{GetMemoryResource(MemTag::Editor)};
		for (const TileCoord& tile : tiles) {
			const TerrainTools::TileFile* file = prepared.reader->Find(tile.x, tile.z);
			const Path path = file ? AssetDatabase::LookupPath(file->asset) : Path();
			if (!path.ToString().empty()) {
				doomed.emplace_back(tile, path);
			}
		}
		u32 removed = 0;
		UndoSystem::BeginGroup(doomed.size() == 1 ? "Remove Tile" : "Remove Tiles");
		for (const auto& [tile, path] : doomed) {
			if (prepared.asset->GetTileCount() <= 1) {
				break;
			}
			auto command = MakeUnique<TileListCommand>(prepared.asset->assetId, tile.x, tile.z, path, nullptr);
			TileListCommand* raw = command.get();
			UndoSystem::Push(std::move(command));
			removed += raw->Done() ? 1u : 0u;
		}
		UndoSystem::EndGroup();
		return removed;
	}

	void AskRemoveTiles(UI::Context& context, u64 terrain, std::span<const TileCoord> tiles) {
		if (tiles.empty()) {
			return;
		}
		Vector<TileCoord> kept{GetMemoryResource(MemTag::Editor)};
		kept.assign(tiles.begin(), tiles.end());
		const str question = kept.size() == 1 ? std::format("Remove the tile {}, {} from this terrain?", kept[0].x, kept[0].z)
											  : std::format("Remove {} tiles from this terrain?", kept.size());
		EditorDialogs::OpenConfirm(context, question, "Remove", [terrain, kept = std::move(kept)]() {
			if (Terrain* live = TerrainById(terrain)) {
				RemoveTiles(*live, kept);
			}
		});
	}

	bool FillFromNeighbors(Terrain& terrain, std::span<const TileCoord> tiles) {
		PreparedTiles prepared;
		if (!Prepare(terrain, prepared) || tiles.empty()) {
			return false;
		}
		TerrainTools::TileReader& reader = *prepared.reader;
		const i32 cells = static_cast<i32>(TerrainImpl::PAGE_CELLS * prepared.asset->tilePages);
		UndoSystem::BeginGroup("Fill From Neighbors");
		bool any = false;
		for (const TileCoord& coord : tiles) {
			TerrainTools::TileData made;
			str error;
			if (!reader.Find(coord.x, coord.z) || !TerrainTools::MakeNeighborTile(reader, coord.x, coord.z, FlatSampleOf(*prepared.asset), true, made, error)) {
				continue;
			}
			TerrainTools::Grid<u16> values;
			values.Reset(coord.x * cells, coord.z * cells, made.GetSide(), made.GetSide());
			values.values.assign(made.heights.begin(), made.heights.end());
			TerrainTools::TerrainStroke stroke(prepared.hot, reader, TerrainTools::StrokeOperation::SetHeight, TerrainTools::StrokeBrush{});
			if (stroke.AssignHeights(values)) {
				PushStroke(prepared.hot, std::move(stroke.GetUndo()), "Fill From Neighbors");
				any = true;
			}
		}
		UndoSystem::EndGroup();
		MarkHeatedDirty(*prepared.hot);
		return any;
	}

	bool FlattenTiles(Terrain& terrain, std::span<const TileCoord> tiles, f32 steps) {
		PreparedTiles prepared;
		if (!Prepare(terrain, prepared) || tiles.empty()) {
			return false;
		}
		UndoSystem::BeginGroup("Flatten");
		bool any = false;
		for (const TileCoord& coord : tiles) {
			TerrainTools::TerrainStroke stroke(prepared.hot, *prepared.reader, TerrainTools::StrokeOperation::SetHeight, TerrainTools::StrokeBrush{});
			if (stroke.FillTile(coord.x, coord.z, steps)) {
				PushStroke(prepared.hot, std::move(stroke.GetUndo()), "Flatten");
				any = true;
			}
		}
		UndoSystem::EndGroup();
		MarkHeatedDirty(*prepared.hot);
		return any;
	}

	bool StartChangeGrid(Terrain& terrain, const TerrainImpl::TerrainGrid& grid) {
		PreparedTiles prepared;
		if (!Prepare(terrain, prepared)) {
			return false;
		}
		const TerrainImpl::TerrainGrid old = GridOf(*prepared.asset);
		Vector<TerrainTools::TileFile> files{GetMemoryResource(MemTag::Editor)};
		Vector<TileCoord> coords{GetMemoryResource(MemTag::Editor)};
		for (const TileCoord& coord : prepared.reader->GetCoords()) {
			if (const TerrainTools::TileFile* file = prepared.reader->Find(coord.x, coord.z)) {
				files.push_back(*file);
				coords.push_back(coord);
			}
		}
		auto planned = std::make_shared<Vector<TileCoord>>(GetMemoryResource(MemTag::Editor));
		TerrainTools::GridTilesCovering(old, coords, grid, *planned);
		const Path folder = TilesFolderOf(*prepared.asset);
		const str staging = FileSystem::Resolve(Path(std::format("project://Library/Terrain/Regrid/{}", AssetDatabase::GenerateGuid().ToString()))).ToString();
		std::error_code ec;
		fs::create_directories(NativeOf(staging), ec);
		auto stale = std::make_shared<Vector<TileCoord>>(GetMemoryResource(MemTag::Editor));
		for (const TileCoord& coord : coords) {
			if (!std::any_of(planned->begin(), planned->end(), [&coord](const TileCoord& kept) { return kept.x == coord.x && kept.z == coord.z; })) {
				stale->push_back(coord);
			}
		}
		auto reader = std::make_shared<std::unique_ptr<TerrainTools::TileReader>>();
		const Guid terrainId = prepared.asset->assetId;
		TileTaskDesc task;
		task.text = "Change Grid";
		task.count = static_cast<u32>(planned->size());
		task.work = [reader, files, old, grid, planned, staging](u32 index, str& error) {
			if (!*reader) {
				*reader = std::make_unique<TerrainTools::TileReader>(old, files, TerrainTools::DECODED_TILES);
			}
			const TileCoord coord = (*planned)[index];
			TerrainTools::TileData tile;
			if (!TerrainTools::ResampleGridTile(**reader, grid, coord.x, coord.z, tile, error)) {
				return false;
			}
			return TerrainTools::SaveTile(Path(staging + "/" + TerrainTools::TileFileNameOf(coord.x, coord.z)), tile, error);
		};
		task.finish = [terrainId, folder, staging, grid, planned, stale](bool completed) {
			std::error_code error;
			TerrainAsset* asset = completed ? LoadTerrainAsset(terrainId) : nullptr;
			if (!asset) {
				fs::remove_all(NativeOf(staging), error);
				return;
			}
			const fs::path target = Native(FileSystem::Resolve(folder));
			for (const TileCoord& coord : *planned) {
				const str name = TerrainTools::TileFileNameOf(coord.x, coord.z);
				if (!ReplaceFile(NativeOf(staging) / NativeOf(name), target / NativeOf(name))) {
					SLT_LOG_ERROR("Terrain", "Change Grid couldn't replace the tile '{}'", name);
				}
			}
			for (const TileCoord& coord : *stale) {
				fs::path old = target / NativeOf(TerrainTools::TileFileNameOf(coord.x, coord.z));
				fs::remove(old, error);
				old += ".meta";
				fs::remove(old, error);
			}
			fs::remove_all(NativeOf(staging), error);
			while (asset->GetTileCount() > 0) {
				TerrainTileRef tile;
				asset->GetTile(asset->GetTileCount() - 1, tile);
				asset->RemoveTile(tile.x, tile.z);
			}
			asset->spacing = grid.spacing;
			asset->heightBase = grid.heightBase;
			asset->heightStep = grid.heightStep;
			asset->tilePages = grid.tilePages;
			AssetDatabase::RebuildDatabase();
			for (const TileCoord& coord : *planned) {
				const Guid tile = AssetDatabase::EnsureAssetIdentity(Path(folder.ToString() + "/" + TerrainTools::TileFileNameOf(coord.x, coord.z)));
				if (tile.IsValid()) {
					asset->SetTile(coord.x, coord.z, tile);
				}
			}
			SaveTerrainAsset(*asset);
			AssetDatabase::UnloadAsset(asset);
		};
		return StartTileTask(prepared.hot, std::move(task));
	}

	bool MeasureHeightFile(const HeightImport& import, u32& outWidth, u32& outHeight, str& outError) {
		if (import.format == HeightFormat::PNG) {
			TerrainTools::HeightImage image;
			if (!DecodeHeights(import, image, outError)) {
				return false;
			}
			outWidth = image.width;
			outHeight = image.height;
			return true;
		}
		if (import.raw.width > 0 && import.raw.height > 0) {
			outWidth = import.raw.width;
			outHeight = import.raw.height;
			return true;
		}
		std::error_code ec;
		const u64 bytes = fs::file_size(NativeOf(import.file), ec);
		const u32 side = ec ? 0u : TerrainTools::SquareRawSide(bytes, import.raw.headerBytes, import.raw.bits);
		if (side == 0) {
			outError = ec ? std::format("couldn't read '{}'", import.file) : std::format("'{}' isn't square. Give its size in samples", import.file);
			return false;
		}
		outWidth = side;
		outHeight = side;
		return true;
	}

	bool ImportHeights(Terrain& terrain, std::span<const TileCoord> selection, const HeightImport& import, str& outSummary) {
		PreparedTiles prepared;
		if (!Prepare(terrain, prepared)) {
			outSummary = "The terrain isn't ready (a task is running, or it has no tiles)";
			return false;
		}
		TerrainTools::HeightImage file;
		str error;
		if (!DecodeHeights(import, file, error)) {
			outSummary = error;
			return false;
		}
		TerrainTools::TileReader& reader = *prepared.reader;
		const TerrainImpl::TerrainGrid grid = GridOf(*prepared.asset);
		const i32 cells = static_cast<i32>(TerrainImpl::PAGE_CELLS * grid.tilePages);
		SampleRect rect;
		Vector<TileCoord> made{GetMemoryResource(MemTag::Editor)};
		if (import.target == ImportTarget::NewTiles) {
			const i32 tilesX = std::max(1, static_cast<i32>((file.width + static_cast<u32>(cells) - 2) / static_cast<u32>(cells)));
			const i32 tilesZ = std::max(1, static_cast<i32>((file.height + static_cast<u32>(cells) - 2) / static_cast<u32>(cells)));
			for (i32 z = 0; z < tilesZ; ++z) {
				for (i32 x = 0; x < tilesX; ++x) {
					const TileCoord coord{import.cornerX + x, import.cornerZ + z};
					if (reader.Find(coord.x, coord.z)) {
						outSummary = std::format("The tile {}, {} exists (import into the selection to replace its heights)", coord.x, coord.z);
						return false;
					}
					made.push_back(coord);
				}
			}
			TileRect(made, grid.tilePages, rect);
		} else if (import.target == ImportTarget::Terrain) {
			TileRect(reader.GetCoords(), grid.tilePages, rect);
		} else if (!TileRect(selection, grid.tilePages, rect)) {
			outSummary = "Select the tiles to import into";
			return false;
		}
		const u32 width = static_cast<u32>(rect.lastX - rect.firstX + 1);
		const u32 height = static_cast<u32>(rect.lastZ - rect.firstZ + 1);
		const bool resampled = file.width != width || file.height != height;
		TerrainTools::HeightImage fitted;
		if (resampled) {
			TerrainTools::ResampleHeights(file, width, height, fitted);
		} else {
			fitted = std::move(file);
		}
		TerrainTools::HeightImage samples;
		u64 clamped = 0;
		TerrainTools::MapToTerrain(fitted, import.range, grid, samples, clamped);
		const str resampledText = resampled ? std::format(" (resampled from {} by {})", GroupedCount(file.width), GroupedCount(file.height)) : str();
		if (!made.empty()) {
			UndoSystem::BeginGroup("Import Heights");
			u32 added = 0;
			for (const TileCoord& coord : made) {
				auto tile = std::make_unique<TerrainTools::TileData>();
				TerrainTools::MakeFlatTile(*tile, grid.tilePages, coord.x, coord.z, FlatSampleOf(*prepared.asset));
				SetTileSamples(*tile, cells, rect, samples);
				added += PushNewTile(*prepared.asset, coord.x, coord.z, std::move(tile)) ? 1u : 0u;
			}
			UndoSystem::EndGroup();
			outSummary = std::format("{} new tile(s), {} by {} samples{}, {} clamped", added, GroupedCount(width), GroupedCount(height), resampledText, GroupedCount(clamped));
			return added == made.size();
		}
		Vector<TileCoord> covered{GetMemoryResource(MemTag::Editor)};
		if (!CoveredTiles(reader, rect, grid.tilePages, covered)) {
			outSummary = "No tile under the target";
			return false;
		}
		if (!WriteHeightsThroughTiles(prepared, rect, samples, covered, "Import Heights")) {
			outSummary = "The heights couldn't be written";
			return false;
		}
		outSummary = std::format("{} tile(s), {} by {} samples{}, {} clamped{}", covered.size(), GroupedCount(width), GroupedCount(height), resampledText,
								 GroupedCount(clamped), covered.size() > HOT_IMPORT_TILES ? " (in an editor task)" : "");
		return true;
	}

	bool ImportTiledHeights(Terrain& terrain, const str& folder, std::string_view pattern, const HeightImport& import, str& outSummary) {
		PreparedTiles prepared;
		if (!Prepare(terrain, prepared)) {
			outSummary = "The terrain isn't ready (a task is running, or it has no tiles)";
			return false;
		}
		auto shared = std::make_shared<TiledImport>();
		shared->import = import;
		shared->grid = GridOf(*prepared.asset);
		shared->cells = static_cast<i32>(TerrainImpl::PAGE_CELLS * shared->grid.tilePages);
		u32 skipped = 0;
		std::error_code ec;
		for (const fs::directory_entry& entry : fs::directory_iterator(NativeOf(folder), ec)) {
			i32 x = 0;
			i32 z = 0;
			const str name = str(reinterpret_cast<const char*>(entry.path().filename().u8string().c_str()));
			const size_t dot = name.find_last_of('.');
			if (!entry.is_regular_file() || !TerrainTools::MatchPatternFileName(pattern, dot == str::npos ? name : name.substr(0, dot), x, z)) {
				continue;
			}
			const TerrainTools::TileFile* tile = prepared.reader->Find(x, z);
			if (!tile) {
				++skipped;
				continue;
			}
			shared->files.push_back(TiledFile{TileCoord{x, z}, str(reinterpret_cast<const char*>(entry.path().u8string().c_str())), tile->path});
		}
		std::sort(shared->files.begin(), shared->files.end(), [](const TiledFile& a, const TiledFile& b) { return Before(a.coord, b.coord); });
		if (shared->files.size() > HOT_IMPORT_TILES) {
			return StartTiledImport(prepared, std::move(shared), skipped, outSummary);
		}
		const i32 cells = shared->cells;
		u32 matched = 0;
		u32 unreadable = 0;
		u64 clamped = 0;
		UndoSystem::BeginGroup("Import Heights");
		for (const TiledFile& file : shared->files) {
			TerrainTools::HeightImage samples;
			u64 out = 0;
			str error;
			if (!TileSamplesFromFile(import, file.file, static_cast<u32>(cells) + 1, shared->grid, samples, out, error)) {
				++unreadable;
				continue;
			}
			clamped += out;
			const SampleRect rect{file.coord.x * cells, file.coord.z * cells, file.coord.x * cells + cells, file.coord.z * cells + cells};
			if (WriteHeightsThroughTiles(prepared, rect, samples, std::span<const TileCoord>(&file.coord, 1), "Import Heights")) {
				++matched;
			}
		}
		UndoSystem::EndGroup();
		outSummary = std::format("{} tile(s) from files, {} file(s) matched no tile{}, {} clamped", matched, skipped,
								 unreadable > 0 ? std::format(", {} file(s) unreadable", unreadable) : str(), GroupedCount(clamped));
		return matched > 0;
	}

	bool ExportHeights(Terrain& terrain, std::span<const TileCoord> selection, const HeightExport& out, str& outSummary) {
		PreparedTiles prepared;
		if (!Prepare(terrain, prepared)) {
			outSummary = "The terrain isn't ready (a task is running, or it has no tiles)";
			return false;
		}
		TerrainTools::TileReader& reader = *prepared.reader;
		const TerrainImpl::TerrainGrid grid = GridOf(*prepared.asset);
		Vector<TileCoord> tiles{GetMemoryResource(MemTag::Editor)};
		tiles.assign(selection.begin(), selection.end());
		if (tiles.empty()) {
			tiles.assign(reader.GetCoords().begin(), reader.GetCoords().end());
		}
		Vector<std::pair<SampleRect, str>> parts{GetMemoryResource(MemTag::Editor)};
		if (out.eachTile) {
			const fs::path base = NativeOf(out.file);
			const str folder = str(reinterpret_cast<const char*>(base.parent_path().u8string().c_str()));
			const str extension = str(reinterpret_cast<const char*>(base.extension().u8string().c_str()));
			for (const TileCoord& tile : tiles) {
				SampleRect rect;
				TileRect(std::span<const TileCoord>(&tile, 1), grid.tilePages, rect);
				parts.emplace_back(rect, folder + "/" + TerrainTools::PatternFileName(TilePattern, tile.x, tile.z) + extension);
			}
		} else {
			SampleRect rect;
			TileRect(tiles, grid.tilePages, rect);
			parts.emplace_back(rect, out.file);
		}
		if (tiles.size() > HOT_IMPORT_TILES) {
			auto task = std::make_shared<ExportTask>();
			task->reader = std::move(prepared.reader);
			task->grid = grid;
			task->out = out;
			task->parts = std::move(parts);
			TileTaskDesc desc;
			desc.text = "Export Heights";
			desc.count = static_cast<u32>(task->parts.size());
			desc.work = [task](u32 index, str& error) {
				u64 clamped = 0;
				const bool written = WriteExportPart(*task->reader, task->grid, task->out, task->parts[index], clamped, error);
				task->clamped.fetch_add(clamped, std::memory_order_relaxed);
				return written;
			};
			desc.finish = [task](bool completed) {
				if (completed) {
					SLT_LOG_INFO("Terrain", "Export Heights: {} file(s) written, {} clamped", task->parts.size(), GroupedCount(task->clamped.load(std::memory_order_relaxed)));
				}
			};
			const size_t files = task->parts.size();
			if (!StartTileTask(prepared.hot, std::move(desc))) {
				outSummary = "A terrain task is running (wait for it to end)";
				return false;
			}
			outSummary = std::format("{} file(s) to write (in an editor task)", files);
			return true;
		}
		u64 clamped = 0;
		for (const auto& part : parts) {
			if (!WriteExportPart(reader, grid, out, part, clamped, outSummary)) {
				return false;
			}
		}
		outSummary = std::format("{} file(s) written, {} clamped", parts.size(), GroupedCount(clamped));
		return true;
	}

	bool ImportWeights(Terrain& terrain, std::span<const TileCoord> selection, const WeightExchange& import, str& outSummary) {
		PreparedTiles prepared;
		if (!Prepare(terrain, prepared)) {
			outSummary = "The terrain isn't ready (a task is running, or it has no tiles)";
			return false;
		}
		if (import.layers != 1 && import.layers != 4) {
			outSummary = "Import 1 layer or 4";
			return false;
		}
		const u32 layerCount = static_cast<u32>(prepared.asset->layers.size());
		if (import.firstLayer + import.layers > layerCount) {
			outSummary = std::format("The terrain has {} layer(s), the file needs {}", layerCount, import.firstLayer + import.layers);
			return false;
		}
		Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
		TerrainTools::WeightImage image;
		str error;
		if (!ReadFile(import.file, bytes) || !TerrainTools::DecodePNGWeights(bytes, import.layers, import.flip, image, error)) {
			outSummary = error.empty() ? std::format("couldn't read '{}'", import.file) : error;
			return false;
		}
		TerrainTools::TileReader& reader = *prepared.reader;
		const TerrainImpl::TerrainGrid grid = GridOf(*prepared.asset);
		Vector<TileCoord> tiles{GetMemoryResource(MemTag::Editor)};
		tiles.assign(selection.begin(), selection.end());
		if (tiles.empty()) {
			tiles.assign(reader.GetCoords().begin(), reader.GetCoords().end());
		}
		SampleRect rect;
		TileRect(tiles, grid.tilePages, rect);
		const u32 width = static_cast<u32>(rect.lastX - rect.firstX + 1);
		const u32 height = static_cast<u32>(rect.lastZ - rect.firstZ + 1);
		const u32 fileWidth = image.width;
		const u32 fileHeight = image.height;
		const bool resampled = image.width != width || image.height != height;
		if (resampled) {
			TerrainTools::WeightImage fitted;
			TerrainTools::ResampleWeights(image, width, height, fitted);
			image = std::move(fitted);
		}
		Vector<TileCoord> covered{GetMemoryResource(MemTag::Editor)};
		if (!CoveredTiles(reader, rect, grid.tilePages, covered)) {
			outSummary = "No tile under the target";
			return false;
		}
		TerrainTools::Grid<u8> values;
		values.Reset(rect.firstX, rect.firstZ, width, height, import.layers);
		values.values.assign(image.values.begin(), image.values.end());
		Vector<u16> layers{GetMemoryResource(MemTag::Editor)};
		for (u32 at = 0; at < import.layers; ++at) {
			layers.push_back(static_cast<u16>(import.firstLayer + at));
		}
		const str resampledText = resampled ? std::format(" (resampled from {} by {})", GroupedCount(fileWidth), GroupedCount(fileHeight)) : str();
		if (covered.size() > HOT_IMPORT_TILES) {
			Vector<Path> files{GetMemoryResource(MemTag::Editor)};
			TouchedFiles(reader, rect, static_cast<i32>(TerrainImpl::PAGE_CELLS * grid.tilePages), files);
			auto shared = std::make_shared<TerrainTools::Grid<u8>>(std::move(values));
			TileTaskDesc task;
			task.text = "Import Weights";
			task.count = static_cast<u32>(files.size());
			task.work = [files, shared, layers](u32 index, str& error) {
				TerrainTools::TileData tile;
				if (!TerrainTools::LoadTile(files[index], tile, error)) {
					return false;
				}
				TerrainTools::AssignTileWeights(tile, layers, *shared);
				return TerrainTools::SaveTile(files[index], tile, error);
			};
			if (!StartTileTask(prepared.hot, std::move(task))) {
				outSummary = "A terrain task is running (wait for it to end)";
				return false;
			}
			outSummary = std::format("{} layer(s) over {} tile(s){} (in an editor task)", import.layers, covered.size(), resampledText);
			return true;
		}
		TerrainTools::TerrainStroke stroke(prepared.hot, reader, TerrainTools::StrokeOperation::PaintLayer, TerrainTools::StrokeBrush{});
		if (!stroke.AssignWeights(layers, values)) {
			outSummary = "The weights couldn't be written";
			return false;
		}
		PushStroke(prepared.hot, std::move(stroke.GetUndo()), "Import Weights");
		MarkHeatedDirty(*prepared.hot);
		outSummary = std::format("{} layer(s) over {} tile(s){}", import.layers, covered.size(), resampledText);
		return true;
	}

	bool ExportWeights(Terrain& terrain, std::span<const TileCoord> selection, const WeightExchange& out, str& outSummary) {
		PreparedTiles prepared;
		if (!Prepare(terrain, prepared)) {
			outSummary = "The terrain isn't ready (a task is running, or it has no tiles)";
			return false;
		}
		if (out.layers != 1 && out.layers != 4) {
			outSummary = "Export 1 layer or 4";
			return false;
		}
		TerrainTools::TileReader& reader = *prepared.reader;
		const TerrainImpl::TerrainGrid grid = GridOf(*prepared.asset);
		Vector<TileCoord> tiles{GetMemoryResource(MemTag::Editor)};
		tiles.assign(selection.begin(), selection.end());
		if (tiles.empty()) {
			tiles.assign(reader.GetCoords().begin(), reader.GetCoords().end());
		}
		SampleRect rect;
		TileRect(tiles, grid.tilePages, rect);
		TerrainTools::WeightImage image;
		image.width = static_cast<u32>(rect.lastX - rect.firstX + 1);
		image.height = static_cast<u32>(rect.lastZ - rect.firstZ + 1);
		image.channels = out.layers;
		image.values.assign(static_cast<size_t>(image.width) * image.height * image.channels, u8{0});
		for (u32 channel = 0; channel < out.layers; ++channel) {
			TerrainTools::Grid<u8> plane;
			str error;
			if (!reader.ReadPlane(rect, static_cast<u16>(out.firstLayer + channel), plane, error)) {
				outSummary = error;
				return false;
			}
			for (size_t at = 0; at < plane.values.size(); ++at) {
				image.values[at * image.channels + channel] = plane.values[at];
			}
		}
		Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
		if (!TerrainTools::EncodePNGWeights(image, out.flip, bytes) || !WriteFile(out.file, bytes)) {
			outSummary = std::format("couldn't write '{}'", out.file);
			return false;
		}
		outSummary = std::format("{} layer(s), {} by {} samples written", out.layers, GroupedCount(image.width), GroupedCount(image.height));
		return true;
	}

} // namespace Shalltear::TerrainEditor
