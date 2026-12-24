#include "TerrainEditor.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Editor/EditorPreviews.h"
#include "Shalltear/Editor/SpriteEditorOps.h"

#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainLayer.h"
#include "Shalltear/Terrain/TerrainTileAsset.h"

#include "Edit/TerrainPreview.h"
#include "Tiles/TileFile.h"

#include <algorithm>
#include <format>

namespace Shalltear::TerrainEditor {

	namespace {

		constexpr u32 PREVIEW_TILES = 2;

		struct GridFacts {
			f32 spacing = 1.0f;
			f32 heightStep = 1.0f / 128.0f;
		};

		GridFacts FactsOf(const TerrainAsset& asset) {
			return GridFacts{asset.spacing, asset.heightStep};
		}

		GridFacts FactsNear(const Path& tilePath) {
			const Path folder(tilePath.GetDirectory());
			const str name = folder.GetFilename();
			constexpr std::string_view Tiles = ".tiles";
			if (name.size() <= Tiles.size() || !name.ends_with(Tiles)) {
				return {};
			}
			const Path terrainPath(Path(folder.GetDirectory()).ToString() + "/" + name.substr(0, name.size() - Tiles.size()) + ".slterrain");
			Asset* loaded = AssetDatabase::LoadAsset(terrainPath);
			if (!loaded || !TypeRegistry::IsDerivedFrom(loaded->GetType(), TerrainAsset::GetReflectType())) {
				return {};
			}
			const GridFacts facts = FactsOf(*static_cast<TerrainAsset*>(loaded));
			AssetDatabase::UnloadAsset(loaded);
			return facts;
		}

		u32 Stride(const TerrainTools::TileData& tile) {
			return std::max<u32>(1, tile.tilePages);
		}

		bool Hand(Vector<u8>& texels, Vec2I size, std::string_view detail, AssetPreviewImage& out) {
			out.decodedPixels = std::move(texels);
			out.pixels = {out.decodedPixels.data(), out.decodedPixels.size()};
			out.pixelsFormat = RHI::Format::RGBA8SRGB;
			out.size = size;
			out.detail = str(detail);
			return true;
		}

		bool ProduceTile(const AssetPreviewRequest& request, AssetPreviewImage& out) {
			const Path virtualPath = AssetDatabase::LookupPath(request.guid);
			TerrainTools::TileData tile;
			str error;
			if (virtualPath.ToString().empty() || !TerrainTools::LoadTile(FileSystem::Resolve(virtualPath), tile, error)) {
				return false;
			}
			const GridFacts facts = FactsNear(virtualPath);
			const u32 side = tile.GetSide();
			const u32 stride = Stride(tile);
			const u32 coarse = (side - 1) / stride + 1;
			Vector<u16> heights{GetMemoryResource(MemTag::Editor)};
			heights.resize(static_cast<size_t>(coarse) * coarse);
			for (u32 z = 0; z < coarse; ++z) {
				for (u32 x = 0; x < coarse; ++x) {
					heights[static_cast<size_t>(z) * coarse + x] = tile.heights[static_cast<size_t>(z * stride) * side + x * stride];
				}
			}
			Vector<u8> texels{GetMemoryResource(MemTag::Editor)};
			Vec2I size{};
			const TerrainTools::ReliefSource source{heights, coarse, coarse, facts.spacing * static_cast<f32>(stride), facts.heightStep};
			return TerrainTools::ShadeRelief(source, texels, size) && Hand(texels, size, std::format("tile {}, {}", tile.x, tile.z), out);
		}

		bool ProduceTerrain(const AssetPreviewRequest& request, AssetPreviewImage& out) {
			const TerrainAsset& asset = static_cast<const TerrainAsset&>(*request.asset);
			Vector<TerrainTileRef> tiles{GetMemoryResource(MemTag::Editor)};
			for (u32 index = 0; index < asset.GetTileCount(); ++index) {
				TerrainTileRef ref;
				if (asset.GetTile(index, ref)) {
					tiles.push_back(ref);
				}
			}
			if (tiles.empty()) {
				return false;
			}
			f64 middleX = 0.0;
			f64 middleZ = 0.0;
			for (const TerrainTileRef& ref : tiles) {
				middleX += ref.x;
				middleZ += ref.z;
			}
			middleX /= static_cast<f64>(tiles.size());
			middleZ /= static_cast<f64>(tiles.size());
			std::sort(tiles.begin(), tiles.end(), [&](const TerrainTileRef& a, const TerrainTileRef& b) {
				const f64 da = (a.x - middleX) * (a.x - middleX) + (a.z - middleZ) * (a.z - middleZ);
				const f64 db = (b.x - middleX) * (b.x - middleX) + (b.z - middleZ) * (b.z - middleZ);
				return da != db ? da < db : (a.z != b.z ? a.z < b.z : a.x < b.x);
			});
			const i32 lowX = tiles.front().x - (tiles.front().x > middleX ? 1 : 0);
			const i32 lowZ = tiles.front().z - (tiles.front().z > middleZ ? 1 : 0);
			const u32 coarse = TERRAIN_PAGE_CELLS;
			i32 columns = 1;
			i32 rows = 1;
			for (const TerrainTileRef& ref : tiles) {
				if (ref.x >= lowX && ref.x < lowX + static_cast<i32>(PREVIEW_TILES) && ref.z >= lowZ && ref.z < lowZ + static_cast<i32>(PREVIEW_TILES)) {
					columns = std::max(columns, ref.x - lowX + 1);
					rows = std::max(rows, ref.z - lowZ + 1);
				}
			}
			const u32 width = static_cast<u32>(columns) * coarse + 1;
			const u32 depth = static_cast<u32>(rows) * coarse + 1;
			Vector<u16> heights{GetMemoryResource(MemTag::Editor)};
			heights.assign(static_cast<size_t>(width) * depth, static_cast<u16>(-asset.heightBase / asset.heightStep));
			u32 placed = 0;
			for (const TerrainTileRef& ref : tiles) {
				if (ref.x < lowX || ref.x >= lowX + columns || ref.z < lowZ || ref.z >= lowZ + rows) {
					continue;
				}
				const Path virtualPath = AssetDatabase::LookupPath(ref.tile);
				TerrainTools::TileData tile;
				str error;
				if (virtualPath.ToString().empty() || !TerrainTools::LoadTile(FileSystem::Resolve(virtualPath), tile, error)) {
					continue;
				}
				out.dependencies.push_back(ref.tile);
				const u32 side = tile.GetSide();
				const u32 stride = Stride(tile);
				const u32 originX = static_cast<u32>(ref.x - lowX) * coarse;
				const u32 originZ = static_cast<u32>(ref.z - lowZ) * coarse;
				for (u32 z = 0; z <= coarse && z * stride < side; ++z) {
					for (u32 x = 0; x <= coarse && x * stride < side; ++x) {
						heights[static_cast<size_t>(originZ + z) * width + originX + x] = tile.heights[static_cast<size_t>(z * stride) * side + x * stride];
					}
				}
				++placed;
			}
			if (placed == 0) {
				return false;
			}
			Vector<u8> texels{GetMemoryResource(MemTag::Editor)};
			Vec2I size{};
			const f32 sampleMeters = asset.spacing * static_cast<f32>(std::max<u32>(1, asset.tilePages));
			const TerrainTools::ReliefSource source{heights, width, depth, sampleMeters, asset.heightStep};
			return TerrainTools::ShadeRelief(source, texels, size) && Hand(texels, size, asset.GetTileCount() == 1 ? str("1 tile") : std::format("{} tiles", asset.GetTileCount()), out);
		}

		bool Decode(const Handle<TextureAsset>& texture, Vector<u8>& out, Vec2I& outSize) {
			const TextureAsset* live = texture.Get();
			if (!live || !SpriteEditorOps::DecodeTexels(*live, out)) {
				return false;
			}
			outSize = live->size;
			return true;
		}

		bool ProduceLayer(const AssetPreviewRequest& request, AssetPreviewImage& out) {
			const TerrainLayer& layer = static_cast<const TerrainLayer&>(*request.asset);
			Vector<u8> color{GetMemoryResource(MemTag::Editor)};
			Vector<u8> normal{GetMemoryResource(MemTag::Editor)};
			TerrainTools::LayerSource source;
			source.tint = layer.tint;
			if (Decode(layer.color, color, source.colorSize)) {
				source.color = color;
				out.dependencies.push_back(layer.color.Get()->assetId);
			}
			if (Decode(layer.normal, normal, source.normalSize)) {
				source.normal = normal;
				out.dependencies.push_back(layer.normal.Get()->assetId);
			}
			Vector<u8> texels{GetMemoryResource(MemTag::Editor)};
			TerrainTools::ShadeLayer(source, texels);
			const Vec2I side(static_cast<i32>(TerrainTools::PREVIEW_SIDE), static_cast<i32>(TerrainTools::PREVIEW_SIDE));
			return Hand(texels, side, std::format("{:g} by {:g} m", layer.size.x, layer.size.y), out);
		}

	} // anonymous namespace

	void RegisterPreviews(const void* owner) {
		EditorPreviews::RegisterProducer(TerrainAsset::GetReflectType()->name, &ProduceTerrain, owner);
		EditorPreviews::RegisterProducer(TerrainTileAsset::GetReflectType()->name, &ProduceTile, owner);
		EditorPreviews::RegisterProducer(TerrainLayer::GetReflectType()->name, &ProduceLayer, owner);
	}

} // namespace Shalltear::TerrainEditor
