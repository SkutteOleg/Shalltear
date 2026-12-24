#pragma once

#include "TerrainFixtures.h"

#include "Edit/HotTiles.h"
#include "Edit/TerrainEditOps.h"
#include "Edit/TerrainStroke.h"
#include "Sources/TileReader.h"
#include "Tiles/TileFile.h"

#include <filesystem>
#include <memory>

namespace TerrainTest {

	using namespace Shalltear;

	inline constexpr u16 FLAT_SAMPLE = 16384;

	inline TerrainImpl::TerrainGrid EditGrid(f32 heightStep = 1.0f / 128.0f) {
		TerrainImpl::TerrainGrid grid;
		grid.spacing = 1.0f;
		grid.heightBase = -128.0f;
		grid.heightStep = heightStep;
		grid.tilePages = 1;
		return grid;
	}

	inline u16 PatternSample(i32 x, i32 z) {
		return static_cast<u16>(FLAT_SAMPLE + ((x * 7 + z * 13) % 509 + 509) % 509);
	}

	class FlatTiles {
	public:
		FlatTiles(const char* name, i32 countX, i32 countZ, f32 heightStep = 1.0f / 128.0f, bool pattern = false) : _grid(EditGrid(heightStep)) {
			_folder = MakeTerrainScratch(name);
			TerrainTools::TileData tile;
			str error;
			const i32 cells = Cells();
			for (i32 z = 0; z < countZ; ++z) {
				for (i32 x = 0; x < countX; ++x) {
					TerrainTools::MakeFlatTile(tile, _grid.tilePages, x, z, FLAT_SAMPLE);
					if (pattern) {
						const u32 side = tile.GetSide();
						for (u32 row = 0; row < side; ++row) {
							for (u32 column = 0; column < side; ++column) {
								tile.heights[static_cast<size_t>(row) * side + column] =
									PatternSample(x * cells + static_cast<i32>(column), z * cells + static_cast<i32>(row));
							}
						}
					}
					const std::filesystem::path path = _folder / TileFileName(x, z);
					TerrainTools::SaveTile(Path(path.generic_string()), tile, error);
					_files.push_back(TerrainTools::TileFile{x, z, Path(path.generic_string())});
				}
			}
			_hot = std::make_shared<TerrainTools::HotTileSet>(_grid);
			_reader = std::make_unique<TerrainTools::TileReader>(_grid, _files, 16, _hot);
		}

		~FlatTiles() {
			_reader.reset();
			_hot.reset();
			std::error_code ec;
			std::filesystem::remove_all(_folder, ec);
		}

		const TerrainImpl::TerrainGrid& Grid() const { return _grid; }
		const std::shared_ptr<TerrainTools::HotTileSet>& Hot() const { return _hot; }
		TerrainTools::TileReader& Reader() { return *_reader; }
		const std::filesystem::path& Folder() const { return _folder; }
		const Vector<TerrainTools::TileFile>& Files() const { return _files; }
		i32 Cells() const { return static_cast<i32>(TerrainImpl::PAGE_CELLS * _grid.tilePages); }

		u16 Sample(i32 x, i32 z) {
			TerrainTools::Grid<u16> grid;
			str error;
			if (!_reader->ReadHeights(TerrainTools::SampleRect{x, z, x, z}, grid, error) || grid.values.empty()) {
				return 0;
			}
			return grid.values[0];
		}

		std::unique_ptr<TerrainTools::TerrainStroke> Stroke(TerrainTools::StrokeOperation operation, f32 radius, f32 opacity, const TerrainTools::StrokeParams& params = {}) {
			TerrainTools::StrokeBrush brush;
			brush.radius = radius;
			brush.opacity = opacity;
			return std::make_unique<TerrainTools::TerrainStroke>(_hot, *_reader, operation, brush, params);
		}
	private:
		TerrainImpl::TerrainGrid _grid;
		std::filesystem::path _folder;
		Vector<TerrainTools::TileFile> _files{GetMemoryResource(MemTag::Scene)};
		std::shared_ptr<TerrainTools::HotTileSet> _hot;
		std::unique_ptr<TerrainTools::TileReader> _reader;
	};

} // namespace TerrainTest
