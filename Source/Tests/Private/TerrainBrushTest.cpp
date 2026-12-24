#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "TerrainEditorHarness.h"

#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Input/InputCodes.h"
#include "Shalltear/Core/Math/AnimationCurve.h"
#include "Shalltear/Core/UI/Context.h"

#include "Shalltear/Editor/AssetBrowserOps.h"
#include "Shalltear/Editor/EditorTheme.h"

#include <filesystem>

using namespace Shalltear;
using namespace TerrainEditorTest;
using namespace UITest;

namespace {

	u32 CountText(UI::Context& context, UI::ElementHandle from, std::string_view text) {
		u32 count = context.GetTextString(from) == text ? 1u : 0u;
		const UI::Element* element = context.GetElement(from);
		for (u32 child = element ? element->firstChild : UI::INVALID_UI_INDEX; child != UI::INVALID_UI_INDEX;) {
			const UI::ElementHandle handle = context.MakeHandle(child);
			count += CountText(context, handle, text);
			child = context.GetElement(handle)->nextSibling;
		}
		return count;
	}

	class TerrainBrushTest : public TerrainEditorFixture {
	protected:
		template <typename T>
		static T* FieldOf(Asset* asset, std::string_view name) {
			const FieldInfo* field = asset ? FindField(asset->GetType(), StringHash(name)) : nullptr;
			return field && field->addrFn ? static_cast<T*>(field->addrFn(asset)) : nullptr;
		}
	};

} // anonymous namespace

TEST_F(TerrainBrushTest, DocumentRoundTrip) {
	ASSERT_TRUE(Loaded());
	const Guid made = AssetBrowserOps::CreateAsset(Path("project://Assets"), StringHash("TerrainBrush"), "Rocks.slterrainbrush");
	ASSERT_TRUE(made.IsValid());
	ASSERT_TRUE(std::filesystem::is_regular_file(Physical("Assets/Rocks.slterrainbrush")));
	Asset* brush = AssetDatabase::LoadAssetByGuid(made);
	ASSERT_NE(brush, nullptr);
	ASSERT_EQ(brush->GetType(), TypeRegistry::FindType(StringHash("TerrainBrush")));
	auto* falloff = FieldOf<AnimationCurve>(brush, "falloff");
	ASSERT_NE(falloff, nullptr);
	ASSERT_EQ(falloff->keys.size(), 2u);
	EXPECT_EQ(*FieldOf<f32>(brush, "spacing"), 0.25f);

	Asset* stone = AssetDatabase::LoadAsset(Path("engine://Terrain/Brushes/Stone.png"));
	ASSERT_NE(stone, nullptr);
	*FieldOf<Handle<TextureAsset>>(brush, "mask") = Handle<TextureAsset>(static_cast<TextureAsset*>(stone));
	falloff->keys = {Keyframe{.time = 0.0f, .value = 1.0f}, Keyframe{.time = 0.6f, .value = 0.9f, .inTangent = -0.5f, .outTangent = -0.5f},
					 Keyframe{.time = 1.0f, .value = 0.0f}};
	*FieldOf<f32>(brush, "radiusScale") = 0.75f;
	*FieldOf<f32>(brush, "remapMin") = 0.2f;
	*FieldOf<f32>(brush, "remapMax") = 0.8f;
	*FieldOf<bool>(brush, "invert") = true;
	*FieldOf<f32>(brush, "spacing") = 0.5f;
	*FieldOf<f32>(brush, "rotation") = 45.0f;
	*FieldOf<bool>(brush, "randomRotation") = true;
	*FieldOf<bool>(brush, "followPath") = true;
	AssetDatabase::SaveAsset(brush);

	std::filesystem::copy_file(Physical("Assets/Rocks.slterrainbrush"), Physical("Assets/Copy.slterrainbrush"));
	Asset* copy = AssetDatabase::LoadAsset(Path("project://Assets/Copy.slterrainbrush"));
	ASSERT_NE(copy, nullptr);
	ASSERT_NE(copy, brush);
	EXPECT_EQ(FieldOf<Handle<TextureAsset>>(copy, "mask")->Get(), stone);
	EXPECT_EQ(*FieldOf<AnimationCurve>(copy, "falloff"), *falloff);
	for (const char* name : {"radiusScale", "remapMin", "remapMax", "spacing", "rotation"}) {
		EXPECT_EQ(*FieldOf<f32>(copy, name), *FieldOf<f32>(brush, name)) << name;
	}
	for (const char* name : {"invert", "randomRotation", "followPath"}) {
		EXPECT_TRUE(*FieldOf<bool>(copy, name)) << name;
	}
}

TEST_F(TerrainBrushTest, EngineSetLoads) {
	ASSERT_TRUE(Loaded());
	struct Expected {
		const char* name;
		bool masked;
		size_t keys;
	};
	const Expected brushes[] = {{"Soft Disc", false, 2}, {"Medium Disc", false, 3}, {"Hard Disc", false, 3}, {"Noise", true, 2}, {"Noise Large", true, 2}, {"Ridges", true, 2}, {"Splat", true, 2}, {"Cracks", true, 2}, {"Stone", true, 2}};
	for (const Expected& expected : brushes) {
		const str base = str("engine://Terrain/Brushes/") + expected.name;
		Asset* brush = AssetDatabase::LoadAsset(Path(base + ".slterrainbrush"));
		ASSERT_NE(brush, nullptr) << expected.name;
		EXPECT_EQ(brush->GetType(), TypeRegistry::FindType(StringHash("TerrainBrush"))) << expected.name;
		const Handle<TextureAsset>& mask = *FieldOf<Handle<TextureAsset>>(brush, "mask");
		if (expected.masked) {
			ASSERT_NE(mask.Get(), nullptr) << expected.name;
			EXPECT_EQ(mask.Get()->assetId, AssetDatabase::LookupGuid(Path(base + ".png"))) << expected.name;
		} else {
			EXPECT_EQ(mask.Get(), nullptr) << expected.name;
		}
		EXPECT_EQ(FieldOf<AnimationCurve>(brush, "falloff")->keys.size(), expected.keys) << expected.name;
		EXPECT_EQ(*FieldOf<f32>(brush, "spacing"), 0.25f) << expected.name;
	}
}

TEST_F(TerrainBrushTest, KeysChangeSizeOpacityAndBrush) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	const f32 size = TerrainSetting<f32>("raiseLowerSize");
	ASSERT_TRUE(SceneViewTools::RouteKey(Key::RightBracket, false, false));
	EXPECT_NEAR(TerrainSetting<f32>("raiseLowerSize"), size * 1.1f, 1.0e-3f);
	ASSERT_TRUE(SceneViewTools::RouteKey(Key::LeftBracket, false, false));
	EXPECT_NEAR(TerrainSetting<f32>("raiseLowerSize"), size, 1.0e-3f);
	const f32 opacity = TerrainSetting<f32>("raiseLowerOpacity");
	ASSERT_TRUE(SceneViewTools::RouteKey(Key::Minus, false, false));
	EXPECT_EQ(TerrainSetting<f32>("raiseLowerOpacity"), opacity - 5.0f);
	ASSERT_TRUE(SceneViewTools::RouteKey(Key::Equal, false, false));
	EXPECT_EQ(TerrainSetting<f32>("raiseLowerOpacity"), opacity);
	ASSERT_TRUE(SceneViewTools::RouteKey(Key::Period, false, false));
	const str chosen = TerrainSetting<str>("raiseLowerBrush");
	EXPECT_FALSE(chosen.empty());
	ASSERT_TRUE(SceneViewTools::RouteKey(Key::Period, false, false));
	EXPECT_NE(TerrainSetting<str>("raiseLowerBrush"), chosen);
	ASSERT_TRUE(SceneViewTools::RouteKey(Key::Comma, false, false));
	EXPECT_EQ(TerrainSetting<str>("raiseLowerBrush"), chosen);
	EXPECT_FALSE(SceneViewTools::RouteKey(Key::Period, true, false));
	EXPECT_EQ(TerrainSetting<str>("raiseLowerBrush"), chosen);
}

TEST_F(TerrainBrushTest, PanelFollowsTheKeys) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	MockFontSystem fonts;
	UI::ContextDesc desc;
	desc.sizePx = {400, 600};
	UI::Context context(desc, &fonts);
	EditorTheme::ApplyToContext(context);
	ASSERT_TRUE(SceneViewTools::BuildPanel(context, context.GetRoot(), &fonts));
	context.Update();
	EXPECT_EQ(CountText(context, context.GetRoot(), "Brush Size"), 1u);
	EXPECT_EQ(CountText(context, context.GetRoot(), "25"), 1u);
	EXPECT_EQ(CountText(context, context.GetRoot(), "50"), 1u);
	ASSERT_TRUE(SceneViewTools::RouteKey(Key::RightBracket, false, false));
	ASSERT_TRUE(SceneViewTools::RouteKey(Key::Equal, false, false));
	SceneViewTools::RefreshPanel(context, &fonts);
	context.Update();
	EXPECT_EQ(CountText(context, context.GetRoot(), "27.5"), 1u);
	EXPECT_EQ(CountText(context, context.GetRoot(), "55"), 1u);
	EXPECT_EQ(CountText(context, context.GetRoot(), "25"), 0u);
	SceneViewTools::ReleasePanel(&fonts);
}

#endif
