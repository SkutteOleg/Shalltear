#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Derive/PageTextures.h"
#include "Edit/HotTiles.h"
#include "Exchange/HeightMaps.h"
#include "Pages/PageFormat.h"
#include "Sources/TileReader.h"

#include <memory>
#include <span>
#include <string_view>

namespace Shalltear {
	class Terrain;
	class TerrainAsset;
	namespace UI {
		class Context;
	} // namespace UI
} // namespace Shalltear

namespace Shalltear::TerrainEditor {

	inline constexpr u32 HOT_IMPORT_TILES = 16;
	inline constexpr std::string_view TilePattern = "x{x}_z{z}";

	str GroupedCount(u64 value);
	Path TilesFolderOf(const TerrainAsset& asset);
	u16 FlatSampleOf(const TerrainAsset& asset);
	bool TileRect(std::span<const TerrainImpl::TileCoord> tiles, u32 tilePages, TerrainTools::SampleRect& out);
	u32 CountTilesUnder(std::span<const TerrainImpl::TileCoord> tiles, u32 tilePages, const TerrainTools::SampleRect& rect);

	struct PreparedTiles {
		TerrainAsset* asset = nullptr;
		Vector<TerrainTools::TileFile> files{GetMemoryResource(MemTag::Editor)};
		std::shared_ptr<TerrainTools::HotTileSet> hot;
		std::unique_ptr<TerrainTools::TileReader> reader;
	};

	bool PrepareTiles(TerrainAsset& asset, PreparedTiles& out);

	u32 AddTiles(TerrainAsset& asset, std::span<const TerrainImpl::TileCoord> cells, bool fill);
	u32 AddTiles(Terrain& terrain, std::span<const TerrainImpl::TileCoord> cells, bool fill);
	u32 RemoveTiles(TerrainAsset& asset, std::span<const TerrainImpl::TileCoord> tiles);
	u32 RemoveTiles(Terrain& terrain, std::span<const TerrainImpl::TileCoord> tiles);
	void AskRemoveTiles(UI::Context& context, u64 terrain, std::span<const TerrainImpl::TileCoord> tiles);
	bool FillFromNeighbors(Terrain& terrain, std::span<const TerrainImpl::TileCoord> tiles);
	bool FlattenTiles(Terrain& terrain, std::span<const TerrainImpl::TileCoord> tiles, f32 steps);

	bool StartChangeGrid(Terrain& terrain, const TerrainImpl::TerrainGrid& grid);

	enum class HeightFormat : u8 {
		Raw,
		PNG,
	};

	enum class ImportTarget : u8 {
		Selection,
		Terrain,
		NewTiles,
		Folder,
	};

	struct HeightImport {
		str file;
		HeightFormat format = HeightFormat::Raw;
		TerrainTools::RawLayout raw;
		TerrainTools::HeightRange range;
		ImportTarget target = ImportTarget::Selection;
		i32 cornerX = 0;
		i32 cornerZ = 0;
	};

	struct HeightExport {
		str file;
		HeightFormat format = HeightFormat::Raw;
		TerrainTools::ByteOrder order = TerrainTools::ByteOrder::Little;
		bool flip = false;
		TerrainTools::HeightRange range;
		bool eachTile = false;
	};

	struct WeightExchange {
		str file;
		u32 layers = 1;
		u16 firstLayer = 0;
		bool flip = false;
	};

	bool MeasureHeightFile(const HeightImport& import, u32& outWidth, u32& outHeight, str& outError);
	bool ImportHeights(Terrain& terrain, std::span<const TerrainImpl::TileCoord> selection, const HeightImport& import, str& outSummary);
	bool ImportTiledHeights(Terrain& terrain, const str& folder, std::string_view pattern, const HeightImport& import, str& outSummary);
	bool ExportHeights(Terrain& terrain, std::span<const TerrainImpl::TileCoord> selection, const HeightExport& out, str& outSummary);
	bool ImportWeights(Terrain& terrain, std::span<const TerrainImpl::TileCoord> selection, const WeightExchange& import, str& outSummary);
	bool ExportWeights(Terrain& terrain, std::span<const TerrainImpl::TileCoord> selection, const WeightExchange& out, str& outSummary);

} // namespace Shalltear::TerrainEditor
