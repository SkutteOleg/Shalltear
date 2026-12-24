#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "TerrainEditorHarness.h"

#include "Shalltear/Editor/AssetBrowserOps.h"

#include <algorithm>
#include <set>

using namespace Shalltear;
using namespace TerrainEditorTest;

namespace {

	class TerrainPreviewTest : public TerrainEditorFixture {
	protected:
		static bool Produce(const Guid& guid, AssetPreviewImage& out) {
			Asset* asset = AssetDatabase::LoadAssetByGuid(guid);
			if (!asset) {
				return false;
			}
			AssetPreviewRequest request;
			request.guid = guid;
			request.asset = asset;
			const bool produced = EditorPreviews::Produce(request, out);
			AssetDatabase::UnloadAsset(asset);
			return produced;
		}

		static u32 Shades(const AssetPreviewImage& image) {
			std::set<u32> seen;
			for (size_t at = 0; at + 3 < image.pixels.size(); at += 4) {
				seen.insert(static_cast<u32>(image.pixels[at]) << 16 | static_cast<u32>(image.pixels[at + 1]) << 8 | image.pixels[at + 2]);
			}
			return static_cast<u32>(seen.size());
		}
	};

} // anonymous namespace

TEST_F(TerrainPreviewTest, TerrainTileAndLayerHavePreviews) {
	ASSERT_TRUE(Loaded());
	const Guid terrain = AssetBrowserOps::RunCreateEntry("Terrain/Terrain", Path("project://Assets"), "Hills");
	ASSERT_TRUE(terrain.IsValid());
	const Guid tile = AssetDatabase::LookupGuid(Path("project://Assets/Hills.tiles/x0_z0.slterraintile"));
	ASSERT_TRUE(tile.IsValid());

	AssetPreviewImage terrainImage;
	ASSERT_TRUE(Produce(terrain, terrainImage));
	EXPECT_EQ(terrainImage.size, Vec2I(128, 128));
	EXPECT_EQ(terrainImage.pixelsFormat, RHI::Format::RGBA8SRGB);
	EXPECT_EQ(terrainImage.pixels.size(), 128u * 128u * 4u);
	EXPECT_EQ(terrainImage.detail, "1 tile");
	EXPECT_NE(std::find(terrainImage.dependencies.begin(), terrainImage.dependencies.end(), tile), terrainImage.dependencies.end());

	AssetPreviewImage tileImage;
	ASSERT_TRUE(Produce(tile, tileImage));
	EXPECT_EQ(tileImage.size, Vec2I(128, 128));
	EXPECT_EQ(tileImage.detail, "tile 0, 0");

	const Guid layer = AssetDatabase::LookupGuid(Path("engine://Terrain/Default.slterrainlayer"));
	ASSERT_TRUE(layer.IsValid());
	AssetPreviewImage layerImage;
	ASSERT_TRUE(Produce(layer, layerImage));
	EXPECT_EQ(layerImage.size, Vec2I(128, 128));
	EXPECT_EQ(layerImage.detail, "4 by 4 m");
	EXPECT_GT(Shades(layerImage), 8u);
}

TEST_F(TerrainPreviewTest, PreviewImportsNoTile) {
	ASSERT_TRUE(Loaded());
	const Guid terrain = AssetBrowserOps::RunCreateEntry("Terrain/Terrain", Path("project://Assets"), "Plain");
	ASSERT_TRUE(terrain.IsValid());
	const Guid tile = AssetDatabase::LookupGuid(Path("project://Assets/Plain.tiles/x0_z0.slterraintile"));
	ASSERT_TRUE(tile.IsValid());
	AssetDatabase::CollectGarbage();
	ASSERT_EQ(AssetDatabase::FindLoadedByGuid(tile), nullptr);

	AssetPreviewImage image;
	ASSERT_TRUE(Produce(terrain, image));
	EXPECT_EQ(AssetDatabase::FindLoadedByGuid(tile), nullptr);
}

#endif
