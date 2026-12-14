#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "TerrainTilesHarness.h"

#include <algorithm>
#include <cmath>
#include <filesystem>

using namespace Shalltear;
using namespace TerrainEditorTest;

namespace {

	constexpr u32 SIDE = 1025;

	class TerrainGridTest : public TerrainTilesFixture {
	protected:
		struct InspectorRig {
			UITest::MockFontSystem fonts;
			UI::Context context;
			UI::ElementHandle root;
			Handle<EditorPanel> panel;

			InspectorRig() : context(Desc(), &fonts) {
				EditorTheme::ApplyToContext(context);
				panel = PanelManager::OpenPanel(TypeRegistry::FindType(StringHash("InspectorPanel")));
				root = context.CreateElement();
				context.AppendChild(context.GetRoot(), root);
				panel.Get()->BuildContent(context, root);
				context.Update();
				panel.Get()->OnTick(1.0f / 60.0f);
				context.Update();
			}

			bool Click(std::string_view text) {
				const UI::ElementHandle found = UITest::FindByText(context, context.GetRoot(), text);
				if (!context.IsAlive(found)) {
					return false;
				}
				UITest::ClickElement(context, found);
				context.Update();
				return true;
			}

			UI::ElementHandle Dialog() {
				const u32 count = context.GetOpenPopupCount();
				return count > 0 ? context.GetOpenPopup(count - 1) : UI::ElementHandle{};
			}

			UI::ElementHandle After(std::string_view label) {
				const UI::Element* name = context.GetElement(UITest::FindByText(context, Dialog(), label));
				return name ? context.MakeHandle(name->nextSibling) : UI::ElementHandle{};
			}

			bool SetNumber(std::string_view label, std::string_view text) {
				const UI::Element* number = context.GetElement(After(label));
				for (u32 child = number ? number->firstChild : UI::INVALID_UI_INDEX; child != UI::INVALID_UI_INDEX;) {
					const UI::ElementHandle handle = context.MakeHandle(child);
					if (context.HasTextInput(handle)) {
						context.SetFocus(handle);
						context.SetTextString(handle, text);
						context.ClearFocus();
						context.Update();
						return true;
					}
					child = context.GetElement(handle)->nextSibling;
				}
				return false;
			}

			bool Choose(std::string_view label, std::string_view item) {
				const UI::ElementHandle dropdown = After(label);
				if (!context.IsAlive(dropdown)) {
					return false;
				}
				UITest::ClickElement(context, dropdown);
				context.Update();
				return Click(item);
			}

			str Plan() {
				const UI::ElementHandle found = UITest::FindByTextContaining(context, Dialog(), "replace the");
				return context.IsAlive(found) ? context.GetTextString(found) : str();
			}

			static UI::ContextDesc Desc() {
				UI::ContextDesc desc;
				desc.sizePx = {600, 1200};
				return desc;
			}
		};

		bool ChangeGrid(const std::function<bool(InspectorRig&)>& fill) {
			InspectorRig inspector;
			if (!inspector.Click("Change Grid...") || !fill(inspector)) {
				return false;
			}
			return inspector.Click("Change Grid (cannot be undone)") && TasksEnd();
		}

		static f32 SettledHeight(f32 x, f32 z) {
			f32 height = std::numeric_limits<f32>::quiet_NaN();
			FramesUntil([&height, x, z]() {
				height = HoverHeight(x, z);
				return !std::isnan(height);
			});
			return height;
		}
	};

} // anonymous namespace

TEST_F(TerrainGridTest, HalvingSpacingDoublesSamples) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(StrokeAt(500.0f, 500.0f, 0.4));
	ASSERT_TRUE(SceneViewTools::SetMode(1));
	const f32 peak = SettledHeight(500.0f, 500.0f);
	const f32 slope = SettledHeight(508.0f, 500.0f);
	ASSERT_GT(peak, 0.5f);
	ASSERT_TRUE(ChangeGrid([](InspectorRig& inspector) {
		if (!inspector.Plan().starts_with("1 tile(s) of 1,025 by 1,025 samples replace the 1 tile(s)") || !inspector.SetNumber("Spacing", "0.5")) {
			return false;
		}
		return inspector.Plan().starts_with("4 tile(s) of 1,025 by 1,025 samples replace the 1 tile(s)");
	}));
	EXPECT_EQ(AssetValue<f32>("spacing"), 0.5f);
	EXPECT_EQ(TileList().size(), 4u);
	for (const auto& [x, z] : {std::pair{0, 0}, std::pair{1, 0}, std::pair{0, 1}, std::pair{1, 1}}) {
		EXPECT_EQ(FileTile(x, z).GetSide(), SIDE) << x << ", " << z;
	}
	EXPECT_NEAR(SettledHeight(500.0f, 500.0f), peak, 0.02f);
	EXPECT_NEAR(SettledHeight(508.0f, 500.0f), slope, 0.05f);
	EXPECT_TRUE(std::filesystem::exists(Physical("Assets/New Terrain.tiles")));
	const std::filesystem::path staged = Physical("Library/Terrain/Regrid");
	EXPECT_TRUE(!std::filesystem::exists(staged) || std::filesystem::is_empty(staged));
}

TEST_F(TerrainGridTest, HeightRangeChangeKeepsMeters) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(StrokeAt(500.0f, 500.0f, 0.4));
	ASSERT_TRUE(SceneViewTools::SetMode(1));
	const f32 peak = SettledHeight(500.0f, 500.0f);
	const f32 ground = SettledHeight(100.0f, 100.0f);
	ASSERT_TRUE(ChangeGrid([](InspectorRig& inspector) {
		return inspector.Choose("Height Range", "1,024 m") && inspector.SetNumber("Lowest Height", "-256") &&
			   inspector.Plan().ends_with("from -256 m to 767.984 m");
	}));
	EXPECT_EQ(AssetValue<f32>("heightBase"), -256.0f);
	EXPECT_EQ(AssetValue<f32>("heightStep"), 1.0f / 64.0f);
	EXPECT_EQ(TileList().size(), 1u);
	EXPECT_NEAR(SettledHeight(500.0f, 500.0f), peak, 1.0f / 64.0f);
	EXPECT_NEAR(SettledHeight(100.0f, 100.0f), ground, 1.0f / 64.0f);
}

TEST_F(TerrainGridTest, TilePagesChangeRegroupsTiles) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(StrokeAt(500.0f, 500.0f, 0.4));
	ASSERT_TRUE(StrokeAt(260.0f, 700.0f, 0.2));
	const Vector<u16> before = HotHeights(0, 0);
	ASSERT_EQ(before.size(), static_cast<size_t>(SIDE) * SIDE);
	ASSERT_TRUE(ChangeGrid([](InspectorRig& inspector) { return inspector.Choose("Tile Resolution", "256 cells"); }));
	EXPECT_EQ(AssetValue<u32>("tilePages"), 1u);
	ASSERT_EQ(TileList().size(), 16u);
	for (i32 z = 0; z < 4; ++z) {
		for (i32 x = 0; x < 4; ++x) {
			const TerrainTools::TileData tile = FileTile(x, z);
			ASSERT_EQ(tile.GetSide(), 257u) << x << ", " << z;
			for (u32 row = 0; row < 257; ++row) {
				for (u32 column = 0; column < 257; ++column) {
					const size_t old = static_cast<size_t>(z * 256 + static_cast<i32>(row)) * SIDE + static_cast<size_t>(x * 256 + static_cast<i32>(column));
					ASSERT_EQ(tile.heights[static_cast<size_t>(row) * 257 + column], before[old]) << x << ", " << z << " at " << column << ", " << row;
				}
			}
		}
	}
	EXPECT_TRUE(HotHeights(0, 0).empty());
}

#endif
