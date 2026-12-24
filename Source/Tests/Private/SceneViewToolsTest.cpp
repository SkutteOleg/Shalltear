#include "TestsPCH.h"

#include "UITestUtil.h"

#include "Shalltear/Core/Graphics.h"
#include "Shalltear/Core/Reflection/Walk.h"
#include "Shalltear/Core/Scene.h"

#include "Shalltear/Editor/EditorPanel.h"
#include "Shalltear/Editor/EditorSceneOps.h"
#include "Shalltear/Editor/EditorSelection.h"
#include "Shalltear/Editor/EditorTheme.h"
#include "Shalltear/Editor/EditorViewportOps.h"
#include "Shalltear/Editor/PanelManager.h"
#include "Shalltear/Editor/SceneAnnotations.h"
#include "Shalltear/Editor/SceneViewTools.h"
#include "Shalltear/Editor/UndoSystem.h"

#include <format>
#include <vector>

using namespace Shalltear;
using namespace UITest;

namespace {

	using SceneViewTools::PointerEvent;
	using SceneViewTools::PointerKind;

	struct ToolLog {
		std::vector<str> lines;
		bool consumePress = true;
		Key consumedKey = Key::F;
		AABB frame;
	};

	SceneViewTools::ToolDesc ProbeTool(ToolLog& log, std::string_view name = "Probe Tool") {
		SceneViewTools::ToolDesc desc;
		desc.name = str(name);
		desc.tooltip = "Probe";
		desc.component = StringHash("Light");
		desc.modes.push_back({"First", "First mode", {}, false});
		desc.modes.push_back({"Second", "Second mode", {}, false});
		desc.modes.push_back({"Third", "Third mode", {}, true});
		desc.activate = [&log](std::span<const Handle<Component>> targets, u32 mode) {
			log.lines.push_back(std::format("activate {} {}", targets.size(), mode));
		};
		desc.deactivate = [&log]() { log.lines.push_back("deactivate"); };
		desc.setMode = [&log](u32 mode) { log.lines.push_back(std::format("mode {}", mode)); };
		desc.pointer = [&log](const PointerEvent& event) {
			static constexpr std::string_view Kinds[] = {"hover", "press", "drag", "release", "cancel", "leave"};
			log.lines.push_back(str(Kinds[static_cast<u32>(event.kind)]));
			return event.kind != PointerKind::Press || log.consumePress;
		};
		desc.key = [&log](Key key, bool, bool) {
			log.lines.push_back(std::format("key {}", ToString(key)));
			if (key != log.consumedKey) {
				return false;
			}
			SceneViewTools::RequestFrame(log.frame);
			return true;
		};
		desc.panel = [&log](UI::Context&, UI::ElementHandle, u32 mode) -> SceneViewTools::PanelRefreshFn {
			log.lines.push_back(std::format("panel {}", mode));
			return [](UI::Context&) {};
		};
		return desc;
	}

	PointerEvent Pointer(PointerKind kind, bool alt = false) {
		PointerEvent event;
		event.kind = kind;
		event.alt = alt;
		return event;
	}

	class SceneViewToolsTest : public ::testing::Test {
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
			_scene = SceneSystem::CreateScene("Fixture");
		}
		void TearDown() override {
			SceneViewTools::Terminate();
			PanelManager::Terminate();
			SceneAnnotations::Terminate();
			UndoSystem::Terminate();
			EditorSelection::Terminate();
			EditorSceneOps::Terminate();
			SceneSystem::Terminate();
		}

		Handle<SceneObject> LitObject(std::string_view name) {
			Handle<SceneObject> object = SceneSystem::CreateObject(str(name), _scene);
			object->AddComponent<Light>();
			return object;
		}

		Handle<Scene> _scene;
	};

	void Select(Handle<SceneObject> object) {
		EditorSelection::Select(Handle<Object>(static_cast<Object*>(object.Get())));
	}

	struct SceneViewRig {
		MockFontSystem fonts;
		UI::Context context;
		UI::ElementHandle root;
		Handle<EditorPanel> panel;

		SceneViewRig()
			: context(Desc(), &fonts) {
			EditorTheme::ApplyToContext(context);
			panel = PanelManager::OpenPanel(TypeRegistry::FindType(StringHash("SceneViewPanel")));
			UI::Style fill;
			fill.width = UI::Length::Percent(1.0f);
			fill.height = UI::Length::Percent(1.0f);
			root = context.CreateElement();
			context.AppendChild(context.GetRoot(), root);
			context.SetStyle(root, fill);
			panel.Get()->BuildContent(context, root);
			context.Update();
		}

		static UI::ContextDesc Desc() {
			UI::ContextDesc desc;
			desc.sizePx = {600, 400};
			return desc;
		}

		void Tick() {
			panel.Get()->OnTick(1.0f / 60.0f);
			context.Update();
		}

		UI::ElementHandle ButtonOf(UI::ElementHandle face) {
			for (UI::ElementHandle walk = face; context.IsAlive(walk);) {
				if (context.HasClass(walk, EditorTheme::Class::ToolButton)) {
					return walk;
				}
				const UI::Element* pod = context.GetElement(walk);
				if (!pod || pod->parent == UI::INVALID_UI_INDEX) {
					break;
				}
				walk = context.MakeHandle(pod->parent);
			}
			return {};
		}

		UI::ElementHandle KeyTarget(UI::ElementHandle from) {
			if (context.Events(from).onKeyDown) {
				return from;
			}
			const UI::Element* pod = context.GetElement(from);
			for (u32 child = pod ? pod->firstChild : UI::INVALID_UI_INDEX; child != UI::INVALID_UI_INDEX;) {
				const UI::ElementHandle handle = context.MakeHandle(child);
				const UI::ElementHandle found = KeyTarget(handle);
				if (found.IsValid()) {
					return found;
				}
				child = context.GetElement(handle)->nextSibling;
			}
			return {};
		}

		template <typename T>
		T Read(StringHash field) {
			Variant value;
			Object* object = panel.Get();
			EXPECT_TRUE(GetField(object, object->GetType(), field, &value));
			return value.Is<T>() ? value.As<T>() : T{};
		}
	};

} // anonymous namespace

TEST_F(SceneViewToolsTest, RegistersAndSweepsByOwner) {
	ToolLog log;
	char first = 0;
	char second = 0;
	EXPECT_TRUE(SceneViewTools::Register(ProbeTool(log), &first));
	EXPECT_FALSE(SceneViewTools::Register(ProbeTool(log), &second));
	EXPECT_FALSE(SceneViewTools::Register(ProbeTool(log, "Ownerless"), nullptr));
	EXPECT_FALSE(SceneViewTools::Register(ProbeTool(log, ""), &second));
	EXPECT_TRUE(SceneViewTools::Register(ProbeTool(log, "Other Tool"), &second));
	ASSERT_NE(SceneViewTools::FindTool("Probe Tool"), nullptr);
	EXPECT_EQ(SceneViewTools::FindTool("Probe Tool")->modes.size(), 3u);

	Select(LitObject("Lamp"));
	ASSERT_TRUE(SceneViewTools::Activate("Probe Tool"));
	const u64 before = SceneViewTools::GetGeneration();
	EXPECT_EQ(SceneViewTools::UnregisterOwnedBy(&first), 1u);
	EXPECT_EQ(SceneViewTools::FindTool("Probe Tool"), nullptr);
	EXPECT_TRUE(SceneViewTools::GetActive().empty());
	EXPECT_GT(SceneViewTools::GetGeneration(), before);
	EXPECT_EQ(log.lines.back(), "deactivate");
	EXPECT_NE(SceneViewTools::FindTool("Other Tool"), nullptr);
	EXPECT_EQ(SceneViewTools::UnregisterOwnedBy(&first), 0u);
}

TEST_F(SceneViewToolsTest, ButtonShowsWithTheComponent) {
	ToolLog log;
	char owner = 0;
	ASSERT_TRUE(SceneViewTools::Register(ProbeTool(log), &owner));
	Handle<SceneObject> lamp = LitObject("Lamp");
	Handle<SceneObject> plain = SceneSystem::CreateObject("Plain", _scene);
	SceneViewRig rig;
	Select(plain);
	rig.Tick();
	EXPECT_FALSE(rig.context.IsAlive(FindByText(rig.context, rig.root, "Probe Tool")));

	Select(lamp);
	rig.Tick();
	UI::ElementHandle button = rig.ButtonOf(FindByText(rig.context, rig.root, "Probe Tool"));
	ASSERT_TRUE(rig.context.IsAlive(button));
	EXPECT_FALSE(rig.context.HasClass(button, EditorTheme::Class::ToolButtonOn));
	ClickElement(rig.context, button);
	EXPECT_EQ(SceneViewTools::GetActive(), "Probe Tool");
	rig.Tick();
	button = rig.ButtonOf(FindByText(rig.context, rig.root, "Probe Tool"));
	EXPECT_TRUE(rig.context.HasClass(button, EditorTheme::Class::ToolButtonOn));

	ClickElement(rig.context, button);
	EXPECT_TRUE(SceneViewTools::GetActive().empty());
	Select(plain);
	rig.Tick();
	EXPECT_FALSE(rig.context.IsAlive(FindByText(rig.context, rig.root, "Probe Tool")));
}

TEST_F(SceneViewToolsTest, StrokeGoesToTheActiveTool) {
	ToolLog log;
	char owner = 0;
	ASSERT_TRUE(SceneViewTools::Register(ProbeTool(log), &owner));
	EXPECT_FALSE(SceneViewTools::RoutePointer(Pointer(PointerKind::Press)));
	Select(LitObject("Lamp"));
	ASSERT_TRUE(SceneViewTools::Activate("Probe Tool"));
	log.lines.clear();

	EXPECT_TRUE(SceneViewTools::RoutePointer(Pointer(PointerKind::Hover)));
	EXPECT_TRUE(SceneViewTools::RoutePointer(Pointer(PointerKind::Press)));
	EXPECT_TRUE(SceneViewTools::IsStroking());
	EXPECT_FALSE(SceneViewTools::RoutePointer(Pointer(PointerKind::Hover)));
	EXPECT_TRUE(SceneViewTools::RoutePointer(Pointer(PointerKind::Drag)));
	EXPECT_TRUE(SceneViewTools::RoutePointer(Pointer(PointerKind::Release)));
	EXPECT_FALSE(SceneViewTools::IsStroking());
	EXPECT_FALSE(SceneViewTools::RoutePointer(Pointer(PointerKind::Drag)));
	EXPECT_EQ(log.lines, (std::vector<str>{"hover", "press", "drag", "release"}));
}

TEST_F(SceneViewToolsTest, AltStrokeEditsNothing) {
	ToolLog log;
	char owner = 0;
	ASSERT_TRUE(SceneViewTools::Register(ProbeTool(log), &owner));
	Select(LitObject("Lamp"));
	ASSERT_TRUE(SceneViewTools::Activate("Probe Tool"));
	log.lines.clear();

	EXPECT_FALSE(SceneViewTools::RoutePointer(Pointer(PointerKind::Press, true)));
	EXPECT_FALSE(SceneViewTools::IsStroking());
	EXPECT_FALSE(SceneViewTools::RoutePointer(Pointer(PointerKind::Drag, true)));
	EXPECT_FALSE(SceneViewTools::RoutePointer(Pointer(PointerKind::Release, true)));
	EXPECT_TRUE(log.lines.empty());
}

TEST_F(SceneViewToolsTest, UnconsumedPressFallsThrough) {
	ToolLog log;
	log.consumePress = false;
	char owner = 0;
	ASSERT_TRUE(SceneViewTools::Register(ProbeTool(log), &owner));
	Select(LitObject("Lamp"));
	ASSERT_TRUE(SceneViewTools::Activate("Probe Tool"));
	log.lines.clear();

	EXPECT_FALSE(SceneViewTools::RoutePointer(Pointer(PointerKind::Press)));
	EXPECT_FALSE(SceneViewTools::IsStroking());
	EXPECT_FALSE(SceneViewTools::RoutePointer(Pointer(PointerKind::Drag)));
	EXPECT_FALSE(SceneViewTools::RoutePointer(Pointer(PointerKind::Release)));
	EXPECT_EQ(log.lines, (std::vector<str>{"press"}));
}

TEST_F(SceneViewToolsTest, EscapeEndsTheTool) {
	ToolLog log;
	char owner = 0;
	ASSERT_TRUE(SceneViewTools::Register(ProbeTool(log), &owner));
	Select(LitObject("Lamp"));
	ASSERT_TRUE(SceneViewTools::Activate("Probe Tool"));
	ASSERT_TRUE(SceneViewTools::RoutePointer(Pointer(PointerKind::Press)));
	log.lines.clear();

	EXPECT_TRUE(SceneViewTools::RouteKey(Key::Escape, false, false));
	EXPECT_TRUE(SceneViewTools::GetActive().empty());
	EXPECT_FALSE(SceneViewTools::IsStroking());
	EXPECT_EQ(log.lines, (std::vector<str>{"cancel", "deactivate"}));
	EXPECT_FALSE(SceneViewTools::RouteKey(Key::Escape, false, false));

	ASSERT_TRUE(SceneViewTools::Activate("Probe Tool"));
	EXPECT_EQ(log.lines.back(), "activate 1 0");
}

TEST_F(SceneViewToolsTest, LosingTheComponentEndsTheTool) {
	ToolLog log;
	char owner = 0;
	ASSERT_TRUE(SceneViewTools::Register(ProbeTool(log), &owner));
	Handle<SceneObject> lamp = LitObject("Lamp");
	Handle<SceneObject> other = LitObject("Other Lamp");
	Handle<SceneObject> plain = SceneSystem::CreateObject("Plain", _scene);
	Select(lamp);
	ASSERT_TRUE(SceneViewTools::Activate("Probe Tool", 2));
	log.lines.clear();

	SceneViewTools::SyncSelection(EditorSelection::GetSelection());
	EXPECT_TRUE(log.lines.empty());
	Select(other);
	SceneViewTools::SyncSelection(EditorSelection::GetSelection());
	EXPECT_EQ(SceneViewTools::GetActive(), "Probe Tool");
	EXPECT_EQ(log.lines, (std::vector<str>{"deactivate", "activate 1 2"}));

	log.lines.clear();
	Select(plain);
	SceneViewTools::SyncSelection(EditorSelection::GetSelection());
	EXPECT_TRUE(SceneViewTools::GetActive().empty());
	EXPECT_EQ(log.lines, (std::vector<str>{"deactivate"}));
	EXPECT_FALSE(SceneViewTools::Activate("Probe Tool"));

	Select(lamp);
	ASSERT_TRUE(SceneViewTools::Activate("Probe Tool"));
	EXPECT_EQ(SceneViewTools::GetActiveMode(), 2u);
}

TEST_F(SceneViewToolsTest, KeysReachTheToolFirst) {
	ToolLog log;
	log.frame = AABB(Vec3(99.0f, -1.0f, 99.0f), Vec3(101.0f, 1.0f, 101.0f));
	char owner = 0;
	ASSERT_TRUE(SceneViewTools::Register(ProbeTool(log), &owner));
	Select(LitObject("Lamp"));
	SceneViewRig rig;
	ASSERT_TRUE(SceneViewTools::Activate("Probe Tool"));
	rig.Tick();
	const UI::ElementHandle view = rig.KeyTarget(rig.root);
	ASSERT_TRUE(view.IsValid());
	log.lines.clear();

	ASSERT_TRUE(rig.context.Events(view).onKeyDown(Key::F, KeyMod::None));
	EXPECT_EQ(log.lines, (std::vector<str>{"key F"}));
	const Quat rotation = EditorViewportOps::BuildCameraRotation(rig.Read<f32>("cameraYawDeg"_hash), rig.Read<f32>("cameraPitchDeg"_hash));
	const Vec3 framed = EditorViewportOps::FramePositionFor(log.frame, rotation);
	const Vec3 camera = rig.Read<Vec3>("cameraPosition"_hash);
	EXPECT_NEAR(camera.x, framed.x, 1e-3f);
	EXPECT_NEAR(camera.y, framed.y, 1e-3f);
	EXPECT_NEAR(camera.z, framed.z, 1e-3f);

	log.lines.clear();
	ASSERT_TRUE(rig.context.Events(view).onKeyDown(Key::W, KeyMod::None));
	EXPECT_EQ(log.lines, (std::vector<str>{"key W", "deactivate"}));
	EXPECT_TRUE(SceneViewTools::GetActive().empty());
}

TEST_F(SceneViewToolsTest, StripFollowsTheModes) {
	ToolLog log;
	char owner = 0;
	ASSERT_TRUE(SceneViewTools::Register(ProbeTool(log), &owner));
	Select(LitObject("Lamp"));
	SceneViewRig rig;
	rig.Tick();
	const UI::ElementHandle strip = FindByClass(rig.context, rig.root, EditorTheme::Class::SceneToolStrip, 0);
	ASSERT_TRUE(rig.context.IsAlive(strip));
	EXPECT_EQ(ChildCountOf(rig.context, strip), 0u);

	ASSERT_TRUE(SceneViewTools::Activate("Probe Tool"));
	rig.Tick();
	ASSERT_EQ(ChildCountOf(rig.context, strip), 4u);
	EXPECT_TRUE(rig.context.IsAlive(FindByText(rig.context, NthChildOf(rig.context, strip, 0), "First")));
	EXPECT_TRUE(rig.context.IsAlive(FindByText(rig.context, NthChildOf(rig.context, strip, 1), "Second")));
	EXPECT_FALSE(rig.context.HasClass(NthChildOf(rig.context, strip, 2), EditorTheme::Class::ToolButton));
	EXPECT_TRUE(rig.context.IsAlive(FindByText(rig.context, NthChildOf(rig.context, strip, 3), "Third")));
	EXPECT_TRUE(rig.context.HasClass(NthChildOf(rig.context, strip, 0), EditorTheme::Class::ToolButtonOn));
	UI::ElementHandle card = FindByClass(rig.context, rig.root, EditorTheme::Class::SceneOverlayCard, 0);
	ASSERT_TRUE(rig.context.IsAlive(card));
	EXPECT_TRUE(rig.context.IsAlive(FindByText(rig.context, card, "First")));

	log.lines.clear();
	ClickElement(rig.context, NthChildOf(rig.context, strip, 1));
	EXPECT_EQ(SceneViewTools::GetActiveMode(), 1u);
	rig.Tick();
	EXPECT_EQ(log.lines, (std::vector<str>{"mode 1", "panel 1"}));
	EXPECT_TRUE(rig.context.HasClass(NthChildOf(rig.context, strip, 1), EditorTheme::Class::ToolButtonOn));
	EXPECT_FALSE(rig.context.HasClass(NthChildOf(rig.context, strip, 0), EditorTheme::Class::ToolButtonOn));
	card = FindByClass(rig.context, rig.root, EditorTheme::Class::SceneOverlayCard, 0);
	EXPECT_TRUE(rig.context.IsAlive(FindByText(rig.context, card, "Second")));

	SceneViewTools::Deactivate();
	rig.Tick();
	EXPECT_EQ(ChildCountOf(rig.context, strip), 0u);
	EXPECT_FALSE(rig.context.IsAlive(FindByClass(rig.context, rig.root, EditorTheme::Class::SceneOverlayCard, 0)));
}
