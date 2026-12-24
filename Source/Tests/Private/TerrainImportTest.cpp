#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "TerrainTilesHarness.h"

#include "Exchange/HeightMaps.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace Shalltear;
using namespace TerrainEditorTest;

namespace {

	constexpr u32 SIDE = 1025;

	class TerrainImportTest : public TerrainTilesFixture {
	protected:
		void WriteRaw(std::string_view name, u32 width, u32 height, u16 value) const {
			Vector<u8> bytes(static_cast<size_t>(width) * height * 2, u8{0}, GetMemoryResource(MemTag::Editor));
			for (size_t at = 0; at < bytes.size(); at += 2) {
				bytes[at] = static_cast<u8>(value);
				bytes[at + 1] = static_cast<u8>(value >> 8);
			}
			std::ofstream out(Physical(name), std::ios::binary);
			out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		}

		static bool Dialog(TilesRig& tiles, i32 x, i32 z, std::string_view item) {
			tiles.RightClickCell(x, z);
			return tiles.Click(item);
		}

		static bool SetText(TilesRig& tiles, std::string_view label, std::string_view text) {
			const UI::ElementHandle field = tiles.FieldAfter(label);
			if (!tiles.context.IsAlive(field)) {
				return false;
			}
			tiles.context.SetTextString(field, text);
			return true;
		}

		static bool SetNumber(TilesRig& tiles, std::string_view label, std::string_view text) {
			const UI::Element* number = tiles.context.GetElement(tiles.FieldAfter(label));
			for (u32 child = number ? number->firstChild : UI::INVALID_UI_INDEX; child != UI::INVALID_UI_INDEX;) {
				const UI::ElementHandle handle = tiles.context.MakeHandle(child);
				if (tiles.context.HasTextInput(handle)) {
					tiles.context.SetFocus(handle);
					tiles.context.SetTextString(handle, text);
					tiles.context.ClearFocus();
					tiles.context.Update();
					return true;
				}
				child = tiles.context.GetElement(handle)->nextSibling;
			}
			return false;
		}

		static bool Choose(TilesRig& tiles, std::string_view label, std::string_view item) {
			const UI::ElementHandle dropdown = tiles.FieldAfter(label);
			if (!tiles.context.IsAlive(dropdown)) {
				return false;
			}
			UITest::ClickElement(tiles.context, dropdown);
			tiles.context.Update();
			return tiles.Click(item);
		}

		static bool Says(TilesRig& tiles, std::string_view text) {
			return tiles.context.IsAlive(UITest::FindByTextContaining(tiles.context, tiles.context.GetRoot(), text));
		}

		static bool ManyTiles() {
			if (!SceneViewTools::Activate("Terrain", TILES_MODE)) {
				return false;
			}
			for (i32 z = 0; z <= 3; ++z) {
				for (i32 x = 0; x + z <= 7 && x <= 5; ++x) {
					if ((x > 0 || z > 0) && !PressAt(512.0f + 1024.0f * static_cast<f32>(x), 512.0f + 1024.0f * static_cast<f32>(z))) {
						return false;
					}
				}
			}
			return TileList().size() == 23;
		}

		static void DragSelect(TilesRig& tiles, i32 fromX, i32 fromZ, i32 toX, i32 toZ) {
			tiles.Inject(InputEventType::MouseMove, tiles.CellCenter(fromX, fromZ));
			tiles.Inject(InputEventType::MouseDown, tiles.CellCenter(fromX, fromZ));
			tiles.Inject(InputEventType::MouseMove, tiles.CellCenter(toX, toZ));
			tiles.Inject(InputEventType::MouseUp, tiles.CellCenter(toX, toZ));
			tiles.context.Update();
			tiles.Tick();
		}

		static u16 FileValue(i32 x, i32 z) {
			return static_cast<u16>(10000 + 1000 * x + 100 * z);
		}

		static Vector<u8> FileWeights(const TerrainTools::TileData& tile, u16 layer) {
			for (const TerrainTools::TileLayerWeights& plane : tile.weights) {
				if (plane.layer == layer) {
					return plane.weights;
				}
			}
			return Vector<u8>{GetMemoryResource(MemTag::Editor)};
		}

		static Vector<u8> HotWeights(i32 x, i32 z, u16 layer) {
			const std::shared_ptr<TerrainTools::HotTileSet> hot = HotTilesOf(TerrainPath);
			const TerrainTools::HotTile* tile = hot ? hot->Find(x, z) : nullptr;
			if (tile && tile->data) {
				for (const TerrainTools::TileLayerWeights& plane : tile->data->weights) {
					if (plane.layer == layer) {
						return plane.weights;
					}
				}
			}
			return Vector<u8>{GetMemoryResource(MemTag::Editor)};
		}
	};

} // anonymous namespace

TEST_F(TerrainImportTest, ExportThenImportRoundTrips) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(StrokeAt(500.0f, 500.0f, 0.4));
	const Vector<u16> raised = HotHeights(0, 0);
	ASSERT_EQ(raised.size(), static_cast<size_t>(SIDE) * SIDE);
	TilesRig tiles;
	ASSERT_TRUE(Dialog(tiles, 0, 0, "Export Heights..."));
	ASSERT_TRUE(tiles.Click("Export"));
	EXPECT_TRUE(Says(tiles, "1 file(s) written, 0 clamped"));
	EXPECT_EQ(std::filesystem::file_size(Physical("New Terrain.raw")), static_cast<uintmax_t>(SIDE) * SIDE * 2);
	ASSERT_TRUE(SetText(tiles, "File", Physical("Exported.png").generic_string()));
	ASSERT_TRUE(Choose(tiles, "Format", "PNG"));
	ASSERT_TRUE(tiles.Click("Export"));
	EXPECT_TRUE(Says(tiles, "1 file(s) written, 0 clamped"));
	ASSERT_TRUE(std::filesystem::exists(Physical("Exported.png")));
	ASSERT_TRUE(tiles.Click("Close"));
	ASSERT_TRUE(SetTerrainSetting<f32>("setHeightHeight", 0.0f));
	ASSERT_TRUE(Dialog(tiles, 0, 0, "Flatten"));
	ASSERT_NE(HotHeights(0, 0), raised);
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(Dialog(tiles, 0, 0, "Import Heights..."));
	ASSERT_TRUE(SetText(tiles, "File", Physical("Exported.png").generic_string()));
	ASSERT_TRUE(Choose(tiles, "Format", "PNG"));
	ASSERT_TRUE(tiles.Click("Import"));
	EXPECT_TRUE(Says(tiles, "1 tile(s), 1,025 by 1,025 samples, 0 clamped"));
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(HotHeights(0, 0), raised);
}

TEST_F(TerrainImportTest, DialogWidthIgnoresLongPaths) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	TilesRig tiles;
	ASSERT_TRUE(Dialog(tiles, 0, 0, "Export Heights..."));
	const UI::ElementHandle card = UITest::FindByClass(tiles.context, tiles.context.GetRoot(), EditorTheme::Class::PopupCard, 0);
	ASSERT_TRUE(tiles.context.IsAlive(card));
	const f32 width = tiles.context.GetLayout(card).borderBox.w;
	ASSERT_TRUE(SetText(tiles, "File", std::string(400, 'a')));
	tiles.context.Update();
	const UI::Rect box = tiles.context.GetLayout(card).borderBox;
	const UI::Rect field = tiles.context.GetLayout(tiles.FieldAfter("File")).borderBox;
	EXPECT_EQ(box.w, width);
	EXPECT_LE(field.x + field.w, box.x + box.w);
}

TEST_F(TerrainImportTest, TiledFolderFillsEachTile) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", TILES_MODE));
	ASSERT_TRUE(PressAt(1536.0f, 512.0f));
	std::filesystem::create_directories(Physical("Folder"));
	WriteRaw("Folder/x0_z0.raw", SIDE, SIDE, 20000);
	WriteRaw("Folder/x1_z0.raw", 513, 513, 30000);
	WriteRaw("Folder/x5_z5.raw", SIDE, SIDE, 40000);
	TilesRig tiles;
	ASSERT_TRUE(Dialog(tiles, 0, 0, "Import Heights..."));
	ASSERT_TRUE(SetText(tiles, "File", Physical("Folder").generic_string()));
	ASSERT_TRUE(Choose(tiles, "Target", "Tiles From a Folder"));
	EXPECT_TRUE(Says(tiles, "Each file named by Pattern fills its tile of 1,025 by 1,025 samples (more than 16 files can't be undone)"));
	ASSERT_TRUE(tiles.Click("Import"));
	EXPECT_TRUE(Says(tiles, "2 tile(s) from files, 1 file(s) matched no tile, 0 clamped"));
	const Vector<u16> left = HotHeights(0, 0);
	const Vector<u16> right = HotHeights(1, 0);
	ASSERT_EQ(left.size(), static_cast<size_t>(SIDE) * SIDE);
	ASSERT_EQ(right.size(), left.size());
	EXPECT_EQ(left[512 * SIDE + 512], 20000u);
	EXPECT_EQ(right[512 * SIDE + 512], 30000u);
	EXPECT_EQ(right[0], left[1024]);
}

TEST_F(TerrainImportTest, LargeTargetRunsAsATask) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(ManyTiles());
	const u16 kept = FileTile(5, 1).heights[512 * SIDE + 512];
	WriteRaw("Large.raw", 5 * 1024 + 1, 4 * 1024 + 1, 30000);
	TilesRig tiles;
	DragSelect(tiles, 0, 0, 4, 3);
	ASSERT_TRUE(Dialog(tiles, 1, 1, "Import Heights..."));
	ASSERT_TRUE(SetText(tiles, "File", Physical("Large.raw").generic_string()));
	ASSERT_TRUE(SetNumber(tiles, "Width", "5121"));
	ASSERT_TRUE(SetNumber(tiles, "Height", "4097"));
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(tiles.Click("Import"));
	EXPECT_TRUE(Says(tiles, "20 tile(s), 5,121 by 4,097 samples, 0 clamped (in an editor task)"));
	ASSERT_TRUE(TasksEnd());
	EXPECT_LE(UndoSystem::GetUndoDepth(), depth);
	const TerrainTools::TileData corner = FileTile(4, 1);
	ASSERT_EQ(corner.heights.size(), static_cast<size_t>(SIDE) * SIDE);
	EXPECT_TRUE(std::all_of(corner.heights.begin(), corner.heights.end(), [](u16 sample) { return sample == 30000; }));
	const TerrainTools::TileData origin = FileTile(0, 0);
	EXPECT_TRUE(std::all_of(origin.heights.begin(), origin.heights.end(), [](u16 sample) { return sample == 30000; }));
	const TerrainTools::TileData outside = FileTile(5, 1);
	ASSERT_EQ(outside.heights.size(), static_cast<size_t>(SIDE) * SIDE);
	for (u32 row = 0; row < SIDE; ++row) {
		ASSERT_EQ(outside.heights[row * SIDE], 30000u) << row;
	}
	EXPECT_EQ(outside.heights[512 * SIDE + 512], kept);
	ASSERT_TRUE(SceneViewTools::SetMode(1));
	EXPECT_TRUE(FramesUntil([]() { return std::abs(HoverHeight(4500.0f, 1500.0f) - (-128.0f + 30000.0f / 128.0f)) < 0.01f; }));
}

TEST_F(TerrainImportTest, LargeFolderRunsAsATask) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(ManyTiles());
	const u16 kept = FileTile(2, 1).heights[512 * SIDE + 512];
	std::filesystem::create_directories(Physical("Folder"));
	for (const str& listed : TileList()) {
		i32 x = 0;
		i32 z = 0;
		ASSERT_EQ(std::sscanf(listed.c_str(), "%d %d", &x, &z), 2) << listed;
		if (x != 2 || z != 1) {
			WriteRaw(std::format("Folder/x{}_z{}.raw", x, z), 3, 3, FileValue(x, z));
		}
	}
	TilesRig tiles;
	ASSERT_TRUE(Dialog(tiles, 0, 0, "Import Heights..."));
	ASSERT_TRUE(SetText(tiles, "File", Physical("Folder").generic_string()));
	ASSERT_TRUE(Choose(tiles, "Target", "Tiles From a Folder"));
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(tiles.Click("Import"));
	EXPECT_TRUE(Says(tiles, "22 tile(s) from files, 0 file(s) matched no tile (in an editor task)"));
	ASSERT_TRUE(TasksEnd());
	EXPECT_LE(UndoSystem::GetUndoDepth(), depth);
	const TerrainTools::TileData low = FileTile(0, 0);
	const TerrainTools::TileData right = FileTile(1, 0);
	const TerrainTools::TileData plain = FileTile(2, 1);
	ASSERT_EQ(low.heights.size(), static_cast<size_t>(SIDE) * SIDE);
	ASSERT_EQ(right.heights.size(), low.heights.size());
	ASSERT_EQ(plain.heights.size(), low.heights.size());
	EXPECT_EQ(low.heights[512 * SIDE + 512], FileValue(0, 0));
	for (u32 row = 0; row < SIDE; ++row) {
		ASSERT_EQ(low.heights[row * SIDE + 1024], right.heights[row * SIDE]) << row;
	}
	EXPECT_EQ(right.heights[512 * SIDE], FileValue(1, 0));
	EXPECT_EQ(plain.heights[512 * SIDE + 512], kept);
	EXPECT_EQ(plain.heights[512 * SIDE], FileValue(1, 1));
	EXPECT_EQ(plain.heights[512 * SIDE + 1024], FileValue(3, 1));
	EXPECT_EQ(plain.heights[512], FileValue(2, 0));
	EXPECT_EQ(plain.heights[1024 * SIDE + 512], FileValue(2, 2));
	EXPECT_EQ(plain.heights[0], FileValue(1, 1));
	EXPECT_EQ(plain.heights[1024 * SIDE + 1024], FileValue(3, 2));
}

TEST_F(TerrainImportTest, LargeExportRunsAsATask) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(ManyTiles());
	std::filesystem::create_directories(Physical("Out"));
	TilesRig tiles;
	DragSelect(tiles, 0, 0, 5, 3);
	ASSERT_TRUE(Dialog(tiles, 1, 1, "Export Heights..."));
	ASSERT_TRUE(SetText(tiles, "File", Physical("Out/World.raw").generic_string()));
	const UI::ElementHandle eachTile = tiles.FieldAfter("One File per Tile");
	ASSERT_TRUE(tiles.context.IsAlive(eachTile));
	UITest::ClickElement(tiles.context, eachTile);
	tiles.context.Update();
	ASSERT_TRUE(tiles.Click("Export"));
	EXPECT_TRUE(Says(tiles, "23 file(s) to write (in an editor task)"));
	ASSERT_TRUE(TasksEnd());
	u32 written = 0;
	for (const auto& entry : std::filesystem::directory_iterator(Physical("Out"))) {
		EXPECT_EQ(entry.file_size(), static_cast<uintmax_t>(SIDE) * SIDE * 2) << entry.path().filename().string();
		++written;
	}
	EXPECT_EQ(written, 23u);
	EXPECT_TRUE(std::filesystem::exists(Physical("Out/x5_z1.raw")));
}

TEST_F(TerrainImportTest, LargeWeightsRunAsATask) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(AddRockLayer());
	ASSERT_TRUE(ManyTiles());
	TerrainTools::WeightImage gray;
	gray.width = 4;
	gray.height = 4;
	gray.values.assign(16, u8{200});
	Vector<u8> png{GetMemoryResource(MemTag::Editor)};
	ASSERT_TRUE(TerrainTools::EncodePNGWeights(gray, false, png));
	{
		std::ofstream out(Physical("Rock.png"), std::ios::binary);
		out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
	}
	TilesRig tiles;
	DragSelect(tiles, 0, 0, 5, 3);
	ASSERT_TRUE(Dialog(tiles, 1, 1, "Import Weights..."));
	ASSERT_TRUE(SetText(tiles, "File", Physical("Rock.png").generic_string()));
	ASSERT_TRUE(Choose(tiles, "First Layer", "2 Rock"));
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(tiles.Click("Import"));
	EXPECT_TRUE(Says(tiles, "1 layer(s) over 23 tile(s) (resampled from 4 by 4) (in an editor task)"));
	ASSERT_TRUE(TasksEnd());
	EXPECT_LE(UndoSystem::GetUndoDepth(), depth);
	for (const auto& [x, z] : {std::pair{0, 0}, std::pair{5, 2}, std::pair{4, 3}}) {
		const TerrainTools::TileData tile = FileTile(x, z);
		const Vector<u8> rock = FileWeights(tile, 1);
		const Vector<u8> base = FileWeights(tile, 0);
		ASSERT_EQ(rock.size(), static_cast<size_t>(SIDE) * SIDE) << x << ", " << z;
		ASSERT_EQ(base.size(), rock.size()) << x << ", " << z;
		EXPECT_TRUE(std::all_of(rock.begin(), rock.end(), [](u8 value) { return value == 200; })) << x << ", " << z;
		EXPECT_TRUE(std::all_of(base.begin(), base.end(), [](u8 value) { return value == 55; })) << x << ", " << z;
	}
}

TEST_F(TerrainImportTest, WeightsRoundTrip) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(AddRockLayer());
	TerrainTools::WeightImage gray;
	gray.width = SIDE;
	gray.height = SIDE;
	gray.values.assign(static_cast<size_t>(SIDE) * SIDE, u8{200});
	Vector<u8> png{GetMemoryResource(MemTag::Editor)};
	ASSERT_TRUE(TerrainTools::EncodePNGWeights(gray, false, png));
	{
		std::ofstream out(Physical("Rock.png"), std::ios::binary);
		out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
	}
	TilesRig tiles;
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(Dialog(tiles, 0, 0, "Import Weights..."));
	ASSERT_TRUE(SetText(tiles, "File", Physical("Rock.png").generic_string()));
	ASSERT_TRUE(Choose(tiles, "First Layer", "2 Rock"));
	ASSERT_TRUE(tiles.Click("Import"));
	EXPECT_TRUE(Says(tiles, "1 layer(s) over 1 tile(s)"));
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Import Weights");
	const Vector<u8> rockWeights = HotWeights(0, 0, 1);
	const Vector<u8> baseWeights = HotWeights(0, 0, 0);
	ASSERT_EQ(rockWeights.size(), static_cast<size_t>(SIDE) * SIDE);
	ASSERT_EQ(baseWeights.size(), rockWeights.size());
	EXPECT_TRUE(std::all_of(rockWeights.begin(), rockWeights.end(), [](u8 value) { return value == 200; }));
	EXPECT_TRUE(std::all_of(baseWeights.begin(), baseWeights.end(), [](u8 value) { return value == 55; }));
	ASSERT_TRUE(tiles.Click("Close"));
	ASSERT_TRUE(Dialog(tiles, 0, 0, "Export Weights..."));
	ASSERT_TRUE(SetText(tiles, "File", Physical("Out.png").generic_string()));
	ASSERT_TRUE(Choose(tiles, "First Layer", "2 Rock"));
	ASSERT_TRUE(tiles.Click("Export"));
	EXPECT_TRUE(Says(tiles, "1 layer(s), 1,025 by 1,025 samples written"));
	std::ifstream in(Physical("Out.png"), std::ios::binary);
	const Vector<u8> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>(), GetMemoryResource(MemTag::Editor)};
	TerrainTools::WeightImage read;
	str error;
	ASSERT_TRUE(TerrainTools::DecodePNGWeights(bytes, 1, false, read, error)) << error;
	EXPECT_EQ(read.values, gray.values);
	UndoSystem::Undo();
	EditorFrames(1);
	EXPECT_TRUE(HotWeights(0, 0, 1).empty() || std::all_of(HotWeights(0, 0, 1).begin(), HotWeights(0, 0, 1).end(), [](u8 value) { return value == 0; }));
}

#endif
