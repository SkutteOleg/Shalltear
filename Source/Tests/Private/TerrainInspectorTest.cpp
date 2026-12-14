#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "TerrainEditorHarness.h"

#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Editor/EditorPanel.h"
#include "Shalltear/Editor/EditorTheme.h"

using namespace Shalltear;
using namespace TerrainEditorTest;
using namespace UITest;

namespace {

	constexpr std::string_view RotationNote = "Terrain ignores rotation/scale";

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

	bool Shown(UI::Context& context, UI::ElementHandle element) {
		for (UI::ElementHandle walk = element; context.IsAlive(walk);) {
			if (context.GetStyle(walk).display == UI::Display::None) {
				return false;
			}
			const UI::Element* pod = context.GetElement(walk);
			if (!pod || pod->parent == UI::INVALID_UI_INDEX) {
				break;
			}
			walk = context.MakeHandle(pod->parent);
		}
		return context.IsAlive(element);
	}

	class TerrainInspectorTest : public TerrainEditorFixture {
	protected:
		struct InspectorRig {
			MockFontSystem fonts;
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
			}

			static UI::ContextDesc Desc() {
				UI::ContextDesc desc;
				desc.sizePx = {500, 1400};
				return desc;
			}

			void Tick() {
				panel.Get()->OnTick(1.0f / 60.0f);
				context.Update();
			}
		};
	};

} // anonymous namespace

TEST_F(TerrainInspectorTest, ShowsItsGroups) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(CreateFromMenu().IsValid());
	Vector<ComponentInspectorSectionDesc> sections{GetMemoryResource(MemTag::Editor)};
	PropertyDrawers::GetComponentInspectorSections(StringHash("Terrain"), sections);
	ASSERT_EQ(sections.size(), 5u);
	EXPECT_EQ(sections[0].label, "Grid");
	EXPECT_EQ(sections[1].label, "Layers");
	EXPECT_EQ(sections[2].label, "Details");
	EXPECT_EQ(sections[3].label, "Trees");
	EXPECT_EQ(sections[4].label, "Streaming");

	InspectorRig rig;
	rig.Tick();
	for (std::string_view text : {"Grid", "Layers", "Streaming", "Spacing", "1 m", "Height Range", "Lowest Height", "-128 m", "Tile Resolution", "1024 cells",
								  "1024 by 1024 m", "Layer 1", "Default", "Add Detail", "Add Tree", "Pages", "Unsaved Tiles", "Debug View"}) {
		EXPECT_EQ(CountText(rig.context, rig.root, text), 1u) << text;
	}
}

TEST_F(TerrainInspectorTest, StreamingCountsUnsavedTiles) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	InspectorRig rig;
	rig.Tick();
	EXPECT_EQ(CountText(rig.context, rig.root, "Unsaved Tiles"), 1u);
	EXPECT_EQ(CountText(rig.context, rig.root, "0 of 64"), 1u);
	ASSERT_TRUE(StrokeAt(512.0f, 512.0f, 0.1));
	rig.Tick();
	EXPECT_EQ(CountText(rig.context, rig.root, "1 of 64"), 1u);
	EditorAssetOps::SaveAllDirty();
	rig.Tick();
	EXPECT_EQ(CountText(rig.context, rig.root, "0 of 64"), 1u);
}

TEST_F(TerrainInspectorTest, RotatedObjectShowsTheNote) {
	ASSERT_TRUE(Loaded());
	const Handle<SceneObject> made = CreateFromMenu();
	ASSERT_TRUE(made.IsValid());
	Vector<str> notes{GetMemoryResource(MemTag::Editor)};
	PropertyDrawers::GetTransformNotes(made, notes);
	EXPECT_TRUE(notes.empty());

	InspectorRig rig;
	rig.Tick();
	UI::ElementHandle line = FindByText(rig.context, rig.root, RotationNote);
	EXPECT_FALSE(Shown(rig.context, line));

	made->SetLocalRotation(Quat::FromEuler(Vec3(0.0f, 30.0f, 0.0f)));
	PropertyDrawers::GetTransformNotes(made, notes);
	ASSERT_EQ(notes.size(), 1u);
	EXPECT_EQ(notes[0], RotationNote);
	rig.Tick();
	line = FindByText(rig.context, rig.root, RotationNote);
	EXPECT_TRUE(Shown(rig.context, line));

	made->SetLocalRotation(Quat::Identity());
	made->SetLocalScale(Vec3(2.0f, 1.0f, 1.0f));
	PropertyDrawers::GetTransformNotes(made, notes);
	EXPECT_EQ(notes.size(), 1u);
	made->SetLocalScale(Vec3(1.0f, 1.0f, 1.0f));
	PropertyDrawers::GetTransformNotes(made, notes);
	EXPECT_TRUE(notes.empty());
}

TEST_F(TerrainInspectorTest, GridIsReadOnly) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(CreateFromMenu().IsValid());
	InspectorRig rig;
	rig.Tick();
	const UI::ElementHandle spacing = FindByText(rig.context, rig.root, "Spacing");
	ASSERT_TRUE(rig.context.IsAlive(spacing));
	const UI::Element* row = rig.context.GetElement(spacing);
	ASSERT_NE(row, nullptr);
	const UI::ElementHandle body = rig.context.MakeHandle(rig.context.GetElement(rig.context.MakeHandle(row->parent))->parent);
	EXPECT_EQ(CountByClass(rig.context, body, StringHash("slt-textfield")), 0u);
	EXPECT_EQ(CountByClass(rig.context, body, StringHash("slt-slider")), 0u);
	EXPECT_EQ(CountByClass(rig.context, body, StringHash("slt-checkbox")), 0u);

	const TypeInfo* asset = TypeRegistry::FindType(StringHash("TerrainAsset"));
	ASSERT_NE(asset, nullptr);
	for (const char* field : {"spacing", "heightBase", "heightStep", "tilePages"}) {
		const FieldInfo* info = FindField(asset, StringHash(field));
		ASSERT_NE(info, nullptr) << field;
		EXPECT_TRUE((info->flags & FieldFlagReadOnly) != 0) << field;
	}
}

#endif
