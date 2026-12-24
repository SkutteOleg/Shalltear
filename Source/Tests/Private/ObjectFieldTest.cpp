#include "TestsPCH.h"

#include "CookHarness.h"
#include "UITestUtil.h"

#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Graphics/Light.h"
#include "Shalltear/Core/Graphics/MaterialAsset.h"
#include "Shalltear/Core/Graphics/MeshAsset.h"
#include "Shalltear/Core/Scene.h"

#include "Shalltear/Editor/EditorEvents.h"
#include "Shalltear/Editor/EditorIcons.h"
#include "Shalltear/Editor/EditorPreviews.h"
#include "Shalltear/Editor/EditorSceneOps.h"
#include "Shalltear/Editor/EditorTheme.h"
#include "Shalltear/Editor/ObjectField.h"

#include <atomic>
#include <chrono>
#include <filesystem>

using namespace Shalltear;
using namespace UITest;

namespace {

	class NamedProductImporter final : public IAssetImporter {
	public:
		StringHash GetAssetType() const override { return StringHash("TextAsset"); }

		Asset* Import(const Path& sourcePath) override {
			TextAsset* asset = New<TextAsset>(MemTag::Asset);
			asset->Import(sourcePath);
			return asset;
		}

		Asset* ImportWithSettings(const Path& sourcePath, const Path&, const JSONValue&, AssetImportContext& context) override {
			context.AddProduct("Materials/Skin", New<MaterialAsset>(MemTag::Asset));
			context.AddProduct("Notes/7", New<TextAsset>(MemTag::Asset), "Left/Right");
			return Import(sourcePath);
		}
	};

	class PingCounter final : public Object {
	public:
		u32 count = 0;
		EditorPingTarget last;

		void OnPing(const EditorPingRequestedEvent& event) {
			++count;
			last = event.target;
		}
	};

	class ObjectFieldFixture : public ::testing::Test {
	protected:
		std::filesystem::path _root;
		NamedProductImporter _importer;
		Handle<Scene> _scene;
		MockFontSystem _fonts;
		std::unique_ptr<UI::Context> _context;
		ObjectField::Parts _parts;
		bool _engineMounted = false;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() / std::format("shalltear_field_{}_{}", stamp, counter.fetch_add(1));
			std::filesystem::create_directories(_root / "Assets");
			FileSystem::Mount("project", Path(_root.generic_string()));
			if (const std::filesystem::path engine = CookHarness::FindRepoDir("EngineAssets"); !engine.empty()) {
				FileSystem::Mount("engine", Path(engine.generic_string()));
				_engineMounted = true;
			}
			TypeRegistry::InitializePrimitives();
			MaterialAsset::GetReflectType();
			MeshAsset::GetReflectType();
			PrefabAsset::GetReflectType();
			TextAsset::GetReflectType();
			Light::GetReflectType();
			AssetDatabase::Initialize();
			AssetImporterRegistry::Register(StringHash("NamedProducts"), &_importer, {".sub"});
			EditorPreviews::AssetBadges::RegisterBuiltIns();
			SceneSystem::Initialize();
			EditorSceneOps::Initialize();
			_scene = SceneSystem::CreateScene("Fields");

			UI::ContextDesc desc;
			desc.sizePx = {400, 200};
			_context = std::make_unique<UI::Context>(desc, &_fonts);
			EditorTheme::ApplyToContext(*_context);
		}

		void TearDown() override {
			_context.reset();
			EditorSceneOps::Terminate();
			SceneSystem::Terminate();
			EditorIcons::Shutdown();
			AssetImporterRegistry::Unregister(&_importer);
			AssetDatabase::Terminate();
			if (_engineMounted) {
				FileSystem::Unmount("engine");
			}
			FileSystem::Unmount("project");
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		Guid Stage(const char* name, std::string_view text) {
			const Path path(std::format("project://Assets/{}", name));
			FileSystem::WriteTextFile(FileSystem::Resolve(path), str(text));
			AssetDatabase::ScanProjectDirectory();
			return AssetDatabase::LookupGuid(path);
		}

		void Build(const ObjectField::Desc& desc) {
			_parts = ObjectField::Build(*_context, _context->GetRoot(), desc);
			_context->Update();
		}

		void Retarget(const EditorPingTarget& target, StringHash type) {
			ObjectField::SetTarget(*_context, _parts, target, type);
			_context->Update();
		}

		str Caption() const { return _context->GetTextString(_parts.caption); }
		Handle<VectorAsset> Icon() const { return _context->GetIconAsset(_parts.icon); }
		f32 IconRoom() const { return _context->GetLayout(_parts.caption).borderBox.x - _context->GetLayout(_parts.root).content.x; }
	};

} // anonymous namespace

TEST_F(ObjectFieldFixture, AssetShowsNameAndTypeIcon) {
	const Guid rock = Stage("Loose Rock.v2.mat", "{}");
	ASSERT_TRUE(rock.IsValid());
	ObjectField::Desc desc;
	desc.type = MaterialAsset::GetReflectType()->name;
	desc.resolveTarget = [rock]() -> EditorPingTarget { return {.asset = rock}; };
	Build(desc);
	EXPECT_EQ(Caption(), "Loose Rock.v2");
	ASSERT_TRUE(Icon().IsValid());
	EXPECT_EQ(Icon(), EditorIcons::GetGlyph(EditorIcons::Glyph::AssetMaterial));
	const UI::Rect icon = _context->GetLayout(_parts.icon).borderBox;
	EXPECT_GT(icon.w, 0.0f);
	EXPECT_GT(IconRoom(), icon.w);
}

TEST_F(ObjectFieldFixture, EmptyFieldNamesItsType) {
	const StringHash mesh = MeshAsset::GetReflectType()->name;
	ObjectField::Desc desc;
	desc.type = mesh;
	Build(desc);
	EXPECT_EQ(Caption(), "None (Mesh)");
	EXPECT_FALSE(Icon().IsValid());
	EXPECT_EQ(IconRoom(), 0.0f);

	Retarget({.object = 0x7FFFFFFFFFFFull}, mesh);
	EXPECT_EQ(Caption(), "Missing (Mesh)");
	Retarget({.asset = Guid{0x1234, 0x5678}}, mesh);
	EXPECT_EQ(Caption(), "Missing (Mesh)");
	EXPECT_FALSE(Icon().IsValid());

	EXPECT_EQ(ObjectField::GetCaption({}, Light::GetReflectType()->name), "None (Light)");
	EXPECT_EQ(ObjectField::GetCaption({}, mesh, "None (white)"), "None (white)");
	EXPECT_EQ(ObjectField::GetCaption({.asset = Guid{0x1234, 0x5678}}, mesh, "None (white)"), "Missing (Mesh)");
	EXPECT_EQ(ObjectField::GetCaption({}, {}), "None");
}

TEST_F(ObjectFieldFixture, ComponentShowsItsObject) {
	if (!_engineMounted) {
		GTEST_SKIP() << "EngineAssets not found";
	}
	Handle<SceneObject> lamp = SceneSystem::CreateObject("Lamp", _scene);
	const Handle<Light> light = lamp->AddComponent<Light>();
	const StringHash type = Light::GetReflectType()->name;
	ObjectField::Desc desc;
	desc.type = type;
	desc.resolveTarget = [light]() -> EditorPingTarget { return {.object = light.GetInstanceId()}; };
	Build(desc);
	EXPECT_EQ(Caption(), "Lamp (Light)");
	ASSERT_TRUE(Icon().IsValid());
	EXPECT_EQ(Icon(), EditorIcons::GetVector(EditorIcons::Mark::Light));
	const f32 room = IconRoom();
	EXPECT_GT(room, 0.0f);

	lamp->name = "Porch";
	Retarget({.object = light.GetInstanceId()}, type);
	EXPECT_EQ(Caption(), "Porch (Light)");
	Retarget({.object = lamp.GetInstanceId()}, SceneObject::GetReflectType()->name);
	EXPECT_EQ(Caption(), "Porch");
	EXPECT_EQ(Icon(), EditorIcons::GetGlyph(EditorIcons::Glyph::SceneObject));
	EXPECT_EQ(IconRoom(), room);

	const u64 id = light.GetInstanceId();
	SceneSystem::Destroy(lamp);
	SceneSystem::EndFrame();
	Retarget({.object = id}, type);
	EXPECT_EQ(Caption(), "Missing (Light)");
	EXPECT_FALSE(Icon().IsValid());
	EXPECT_EQ(IconRoom(), 0.0f);
}

TEST_F(ObjectFieldFixture, SubAssetShowsItsName) {
	const Guid source = Stage("rig.sub", "rig");
	Asset* rig = AssetDatabase::LoadAssetByGuid(source);
	ASSERT_NE(rig, nullptr);
	AssetDatabase::UnloadAsset(rig);
	AssetDatabase::CollectGarbage();
	Vector<AssetProduct> products{GetMemoryResource(MemTag::Editor)};
	AssetDatabase::GetProducts(source, products);
	ASSERT_EQ(products.size(), 2u);
	const Guid skin = products[0].guid;
	const Guid sides = products[1].guid;
	const StringHash type = MaterialAsset::GetReflectType()->name;

	ASSERT_EQ(AssetDatabase::FindLoadedByGuid(skin), nullptr);
	EXPECT_EQ(ObjectField::GetCaption({.asset = skin}, type), "Skin");
	EXPECT_EQ(ObjectField::GetCaption({.asset = sides}, type), "Left/Right");

	Asset* loaded = AssetDatabase::LoadAssetByGuid(skin);
	ASSERT_NE(loaded, nullptr);
	ObjectField::Desc desc;
	desc.type = type;
	desc.resolveTarget = [loaded]() -> EditorPingTarget { return {.object = loaded->GetInstanceId()}; };
	Build(desc);
	EXPECT_EQ(Caption(), "Skin");
	EXPECT_EQ(Icon(), EditorIcons::GetGlyph(EditorIcons::Glyph::AssetMaterial));
	AssetDatabase::UnloadAsset(loaded);
}

TEST_F(ObjectFieldFixture, PrefabVariantWearsItsIcon) {
	Handle<SceneObject> crate = SceneSystem::CreateObject("Crate", _scene);
	const Guid base = EditorSceneOps::CreatePrefabFrom(crate, Path("project://Assets/Crate.prefab"));
	const Guid variant = EditorSceneOps::CreatePrefabVariantOf(base, Path("project://Assets/Red Crate.prefab"));
	Asset* loaded = AssetDatabase::LoadAssetByGuid(variant);
	ASSERT_NE(loaded, nullptr);
	ObjectField::Desc desc;
	desc.type = PrefabAsset::GetReflectType()->name;
	desc.resolveTarget = [variant]() -> EditorPingTarget { return {.asset = variant}; };
	Build(desc);
	EXPECT_EQ(Caption(), "Red Crate");
	EXPECT_EQ(Icon(), EditorIcons::GetGlyph(EditorIcons::Glyph::AssetPrefabVariant));
	Retarget({.asset = base}, desc.type);
	EXPECT_EQ(Caption(), "Crate");
	EXPECT_EQ(Icon(), EditorIcons::GetGlyph(EditorIcons::Glyph::AssetPrefab));
	AssetDatabase::UnloadAsset(loaded);
}

TEST_F(ObjectFieldFixture, CustomCaptionHasNoIcon) {
	const Guid rock = Stage("Rock.mat", "{}");
	ObjectField::Desc desc;
	desc.caption = "2 materials";
	desc.type = MaterialAsset::GetReflectType()->name;
	desc.resolveTarget = [rock]() -> EditorPingTarget { return {.asset = rock}; };
	Build(desc);
	EXPECT_EQ(Caption(), "2 materials");
	EXPECT_FALSE(Icon().IsValid());
	EXPECT_EQ(IconRoom(), 0.0f);
}

TEST_F(ObjectFieldFixture, LongNameMovesNoColumn) {
	const auto leftEdge = [this](std::string_view name) {
		_context->ClearChildren(_context->GetRoot());
		const UI::ElementHandle row = _context->CreateElement();
		_context->AppendChild(_context->GetRoot(), row);
		UI::Style line;
		line.flexDirection = UI::FlexDirection::Row;
		line.width = UI::Length::Percent(1.0f);
		_context->SetStyle(row, line);
		const UI::ElementHandle label = _context->CreateElement();
		_context->AppendChild(row, label);
		UI::Style column;
		column.width = UI::Length::Pixel(110.0f);
		_context->SetStyle(label, column);
		ObjectField::Desc desc;
		desc.caption = name;
		const ObjectField::Parts parts = ObjectField::Build(*_context, row, desc);
		_context->Update();
		EXPECT_GT(_context->GetLayout(parts.caption).borderBox.w, 200.0f);
		return _context->GetLayout(parts.root).borderBox.x;
	};
	EXPECT_EQ(leftEdge("Sun"), leftEdge(str(120, 'n')));
}

TEST_F(ObjectFieldFixture, ClickPingsTheAssetBehindAnId) {
	const Guid rock = Stage("Rock.mat", "{}");
	Asset* loaded = AssetDatabase::LoadAssetByGuid(rock);
	ASSERT_NE(loaded, nullptr);
	u64 id = loaded->GetInstanceId();
	ObjectField::Desc desc;
	desc.type = MaterialAsset::GetReflectType()->name;
	desc.resolveTarget = [&id]() -> EditorPingTarget { return {.object = id}; };
	Build(desc);
	PingCounter* counter = New<PingCounter>(MemTag::Editor);
	EditorEvents::PingRequested.Subscribe(EventBus::GetGlobal(), Handle<PingCounter>(counter), &PingCounter::OnPing);

	ClickElement(*_context, _parts.icon);
	EXPECT_EQ(counter->count, 1u);
	EXPECT_EQ(counter->last.asset, rock);
	EXPECT_EQ(counter->last.object, 0u);
	id = 0x7FFFFFFFFFFFull;
	ClickElement(*_context, _parts.caption);
	EXPECT_EQ(counter->count, 1u);

	Delete(counter);
	AssetDatabase::UnloadAsset(loaded);
}
