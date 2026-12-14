#include "TestsPCH.h"

#include "UITestUtil.h"

#include "Shalltear/Core/Graphics.h"
#include "Shalltear/Core/Scene.h"

#include "Shalltear/Editor/AssetBrowserOps.h"
#include "Shalltear/Editor/EditorPanel.h"
#include "Shalltear/Editor/EditorSceneOps.h"
#include "Shalltear/Editor/EditorSelection.h"
#include "Shalltear/Editor/EditorTheme.h"
#include "Shalltear/Editor/EditorViewportOps.h"
#include "Shalltear/Editor/PanelManager.h"
#include "Shalltear/Editor/PropertyDrawers.h"
#include "Shalltear/Editor/SceneAnnotations.h"
#include "Shalltear/Editor/UndoSystem.h"

#include <algorithm>

using namespace Shalltear;
using namespace UITest;

namespace {

	class EditorExtensionPointTest : public ::testing::Test {
	protected:
		void SetUp() override {
			TypeRegistry::InitializePrimitives();
			RegisterBuiltInPanels();
			SceneSystem::Initialize();
			EditorSceneOps::Initialize();
			EditorSelection::Initialize();
			UndoSystem::Initialize();
			SceneAnnotations::Initialize();
			PanelManager::Initialize();
			PropertyDrawers::Initialize();
			_scene = SceneSystem::CreateScene("Fixture");
		}
		void TearDown() override {
			EditorViewportOps::UnregisterPlacementSurfacesOwnedBy(&_owner);
			EditorSceneOps::UnregisterCreateEntriesOwnedBy(&_owner);
			AssetBrowserOps::UnregisterCreateEntriesOwnedBy(&_owner);
			PropertyDrawers::UnregisterOwnedBy(&_owner);
			PropertyDrawers::Terminate();
			PanelManager::Terminate();
			SceneAnnotations::Terminate();
			UndoSystem::Terminate();
			EditorSelection::Terminate();
			EditorSceneOps::Terminate();
			SceneSystem::Terminate();
		}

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
				desc.sizePx = {500, 1200};
				return desc;
			}

			void Tick() {
				panel.Get()->OnTick(1.0f / 60.0f);
				context.Update();
			}
		};

		Handle<Scene> _scene;
		char _owner = 0;
	};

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

} // anonymous namespace

TEST_F(EditorExtensionPointTest, PlacementAsksRegisteredSurfaces) {
	const Ray down(Vec3(5.0f, 10.0f, -3.0f), Vec3(0.0f, -1.0f, 0.0f));
	Vec3 placed;
	ASSERT_TRUE(EditorViewportOps::FindPlacementPoint(down, placed));
	EXPECT_NEAR(placed.y, 0.0f, 1e-4f);

	EXPECT_FALSE(EditorViewportOps::RegisterPlacementSurface([](const Ray&, f32&) { return false; }, nullptr));
	ASSERT_TRUE(EditorViewportOps::RegisterPlacementSurface(
		[](const Ray&, f32& outDistance) {
			outDistance = 8.0f;
			return true;
		},
		&_owner));
	ASSERT_TRUE(EditorViewportOps::RegisterPlacementSurface(
		[](const Ray&, f32& outDistance) {
			outDistance = 4.0f;
			return true;
		},
		&_owner));
	ASSERT_TRUE(EditorViewportOps::FindPlacementPoint(down, placed));
	EXPECT_NEAR(placed.y, 6.0f, 1e-4f);
	EXPECT_NEAR(placed.x, 5.0f, 1e-4f);

	EXPECT_EQ(EditorViewportOps::UnregisterPlacementSurfacesOwnedBy(&_owner), 2u);
	ASSERT_TRUE(EditorViewportOps::FindPlacementPoint(down, placed));
	EXPECT_NEAR(placed.y, 0.0f, 1e-4f);
}

TEST_F(EditorExtensionPointTest, ComponentSectionsFollowTheRows) {
	u32 drawn = 0;
	ComponentInspectorSectionDesc late{"Late Group", 20, [&drawn](UI::Context& context, UI::ElementHandle parent, Handle<Component>) {
										   ++drawn;
										   UI::ElementHandle text = context.CreateElement();
										   context.AppendChild(parent, text);
										   context.SetText(text, {}, 12.0f, Color::White(), "late body");
									   }};
	ComponentInspectorSectionDesc early{"Early Group", 10, [&drawn](UI::Context&, UI::ElementHandle, Handle<Component>) { ++drawn; }};
	EXPECT_FALSE(PropertyDrawers::RegisterComponentInspectorSection(StringHash("Light"), {"", 0, early.draw}, &_owner));
	ASSERT_TRUE(PropertyDrawers::RegisterComponentInspectorSection(StringHash("Light"), late, &_owner));
	ASSERT_TRUE(PropertyDrawers::RegisterComponentInspectorSection(StringHash("Light"), early, &_owner));
	Vector<ComponentInspectorSectionDesc> sections{GetMemoryResource(MemTag::Editor)};
	PropertyDrawers::GetComponentInspectorSections(StringHash("Light"), sections);
	ASSERT_EQ(sections.size(), 2u);
	EXPECT_EQ(sections[0].label, "Early Group");
	EXPECT_EQ(sections[1].label, "Late Group");

	Handle<SceneObject> lamp = SceneSystem::CreateObject("Lamp", _scene);
	lamp->AddComponent<Light>();
	EditorSelection::Select(Handle<Object>(static_cast<Object*>(lamp.Get())));
	InspectorRig rig;
	EXPECT_EQ(drawn, 2u);
	const UI::ElementHandle title = FindByText(rig.context, rig.root, "Late Group");
	const UI::ElementHandle body = FindByText(rig.context, rig.root, "late body");
	ASSERT_TRUE(rig.context.IsAlive(title));
	ASSERT_TRUE(rig.context.IsAlive(body));
	EXPECT_GT(rig.context.GetLayout(body).borderBox.y, rig.context.GetLayout(title).borderBox.y);
	EXPECT_TRUE(rig.context.IsAlive(FindByText(rig.context, rig.root, "Early Group")));

	EXPECT_EQ(PropertyDrawers::UnregisterOwnedBy(&_owner), 2u);
	PropertyDrawers::GetComponentInspectorSections(StringHash("Light"), sections);
	EXPECT_TRUE(sections.empty());
}

TEST_F(EditorExtensionPointTest, TransformNoteShowsUnderTheTransform) {
	ASSERT_TRUE(PropertyDrawers::RegisterTransformNote(
		StringHash("Light"),
		[](Handle<Component> component) {
			const SceneObject* owner = component.Get() ? component.Get()->GetOwner().Get() : nullptr;
			return owner && owner->GetLocalPosition().x > 0.0f ? str("Lights east of 0 glow") : str();
		},
		&_owner));
	Handle<SceneObject> lamp = SceneSystem::CreateObject("Lamp", _scene);
	lamp->AddComponent<Light>();
	EditorSelection::Select(Handle<Object>(static_cast<Object*>(lamp.Get())));
	Vector<str> notes{GetMemoryResource(MemTag::Editor)};
	PropertyDrawers::GetTransformNotes(lamp, notes);
	EXPECT_TRUE(notes.empty());

	InspectorRig rig;
	rig.Tick();
	EXPECT_FALSE(Shown(rig.context, FindByText(rig.context, rig.root, "Lights east of 0 glow")));
	lamp->SetLocalPosition(Vec3(3.0f, 0.0f, 0.0f));
	rig.Tick();
	const UI::ElementHandle note = FindByText(rig.context, rig.root, "Lights east of 0 glow");
	ASSERT_TRUE(Shown(rig.context, note));
	EXPECT_GT(rig.context.GetLayout(note).borderBox.y, rig.context.GetLayout(FindByText(rig.context, rig.root, "Scale")).borderBox.y);
	PropertyDrawers::GetTransformNotes(lamp, notes);
	EXPECT_EQ(notes.size(), 1u);
}

TEST_F(EditorExtensionPointTest, CreateActionJoinsItsGroup) {
	Handle<SceneObject> made;
	ASSERT_TRUE(EditorSceneOps::RegisterCreateAction(
		"3D Object", "Probe Shape",
		[&made](Handle<Scene> scene, Handle<SceneObject>) {
			made = SceneSystem::CreateObject("Probe", scene);
			return made;
		},
		&_owner));
	EXPECT_FALSE(EditorSceneOps::RegisterCreateAction("3D Object", "Probe Shape", [](Handle<Scene>, Handle<SceneObject>) { return Handle<SceneObject>{}; }, &_owner));

	Vector<UI::Widgets::MenuItem> items{GetMemoryResource(MemTag::Editor)};
	EditorSceneOps::BuildCreateMenu(_scene, {}, items);
	u32 groups = 0;
	const UI::Widgets::MenuItem* shapes = nullptr;
	for (const UI::Widgets::MenuItem& item : items) {
		if (item.label == "3D Object") {
			++groups;
			shapes = &item;
		}
	}
	ASSERT_EQ(groups, 1u);
	ASSERT_NE(shapes, nullptr);
	ASSERT_GT(shapes->children.size(), 1u);
	EXPECT_EQ(shapes->children.front().label, "Cube");
	ASSERT_EQ(shapes->children.back().label, "Probe Shape");
	shapes->children.back().onSelect();
	ASSERT_TRUE(made.IsValid());
	EXPECT_EQ(EditorSelection::GetActive().GetInstanceId(), made.GetInstanceId());
}

TEST_F(EditorExtensionPointTest, NamedEntryReplacesTheTemplate) {
	Vector<AssetBrowserOps::CreateMenuEntry> entries{GetMemoryResource(MemTag::Editor)};
	AssetBrowserOps::GetCreateMenuEntries(entries);
	const auto declared = std::find_if(entries.begin(), entries.end(), [](const AssetBrowserOps::CreateMenuEntry& entry) { return entry.typeId.GetValue() != 0; });
	ASSERT_NE(declared, entries.end());
	const str label = declared->label;
	ASSERT_TRUE(AssetBrowserOps::RegisterCreateEntry(label, "Probe", [](const Path&, const str&) { return Guid{}; }, &_owner));

	AssetBrowserOps::GetCreateMenuEntries(entries);
	const auto count = std::count_if(entries.begin(), entries.end(), [&label](const AssetBrowserOps::CreateMenuEntry& entry) { return entry.label == label; });
	EXPECT_EQ(count, 1);
	const auto kept = std::find_if(entries.begin(), entries.end(), [&label](const AssetBrowserOps::CreateMenuEntry& entry) { return entry.label == label; });
	ASSERT_NE(kept, entries.end());
	EXPECT_TRUE(kept->asksName);
	EXPECT_EQ(kept->typeId.GetValue(), 0u);

	EXPECT_EQ(AssetBrowserOps::UnregisterCreateEntriesOwnedBy(&_owner), 1u);
	AssetBrowserOps::GetCreateMenuEntries(entries);
	EXPECT_NE(std::find_if(entries.begin(), entries.end(), [&label](const AssetBrowserOps::CreateMenuEntry& entry) { return entry.label == label && entry.typeId.GetValue() != 0; }),
			  entries.end());
}
