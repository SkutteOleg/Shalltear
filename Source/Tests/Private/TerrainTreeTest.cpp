#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainRenderFixture.h"

#include "Trees/TreeField.h"

#include "Shalltear/Core/BuildInfo.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Terrain/TerrainEvents.h"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace Shalltear;
using namespace TerrainTest;

namespace {

	constexpr f64 SETTLE_SECONDS = 20.0;

	ViewDesc Oblique(const Vec3& eye, const Vec3& target, f32 fovDegrees = 60.0f) {
		ViewDesc desc;
		desc.view = Mat4::LookAt(eye, target);
		desc.projection = Mat4::PerspectiveReverseZ(fovDegrees, 1.0f, 0.1f, 2000.0f);
		desc.cameraPosition = eye;
		desc.clearColor = Color::Black();
		return desc;
	}

	bool IsRed(const Color32& color) {
		return color.r > color.g + 80 && color.r > color.b + 80;
	}

	bool IsBlue(const Color32& color) {
		return color.b > color.r + 80 && color.b > color.g + 80;
	}

	bool IsGreen(const Color32& color) {
		return color.g > color.r + 80 && color.g > color.b + 80;
	}

	u32 Count(const Vector<u8>& pixels, bool (*match)(const Color32&)) {
		u32 count = 0;
		for (size_t at = 0; at + 3 < pixels.size(); at += 4) {
			count += match(Color32(pixels[at], pixels[at + 1], pixels[at + 2], pixels[at + 3])) ? 1u : 0u;
		}
		return count;
	}

	class CellRecorder : public Object {
	public:
		~CellRecorder() override { EventBus::GetGlobal().UnsubscribeAll(GetInstanceId()); }

		void Subscribe() { TerrainEvents::TreeCellLoaded.Subscribe(EventBus::GetGlobal(), Handle<CellRecorder>(this), &CellRecorder::OnLoaded); }

		void OnLoaded(const TerrainRegionEvent& event) { loaded.push_back(event); }

		std::vector<TerrainRegionEvent> loaded;
	};

	class BrokenTreeSource : public FunctionSource {
	public:
		using FunctionSource::FunctionSource;

		u64 GetEditSerial() const override { return _serial; }
		bool ListEdits(u64, Vector<TerrainImpl::PageEdit>&) const override { return false; }
		bool ReadTrees(TerrainImpl::PageKey key, Vector<TerrainImpl::PageTree>& out) override {
			return !_failing.load() && FunctionSource::ReadTrees(key, out);
		}

		void Replace(bool failing) {
			_failing.store(failing);
			++_serial;
		}
	private:
		u64 _serial = 0;
		std::atomic<bool> _failing{true};
	};

} // anonymous namespace

TEST(TerrainTreeFieldTest, UnreadableTreesSettle) {
	JobSystem::Initialize();
	{
		BrokenTreeSource source(ModelGrid(), 1);
		source.SetTrees({FixtureTree{0, 20.0, 30.0}});
		TerrainImpl::TreeField field(source);
		const TerrainImpl::TreeView view{Vec3{10.0f, 0.0f, 10.0f}};
		const TerrainTreeKind kinds[1];
		TerrainImpl::TreeSettings settings;
		settings.distance = 100.0f;
		EXPECT_TRUE(field.Finish({&view, 1}, kinds, {}, settings, SETTLE_SECONDS));
		EXPECT_GT(field.GetCounters().cells, 0u);
		EXPECT_EQ(field.GetCounters().trees, 0u);

		for (const bool failing : {false, true}) {
			source.Replace(failing);
			EXPECT_TRUE(field.Finish({&view, 1}, kinds, {}, settings, SETTLE_SECONDS)) << failing;
			EXPECT_EQ(field.GetCounters().trees, 1u) << failing;
		}
	}
	JobSystem::Terminate();
}

class TerrainTreeTest : public TerrainRenderFixture {
protected:
	void SetUp() override {
		TerrainRenderFixture::SetUp();
		_scene = SceneSystem::CreateScene("Forest");
	}

	void TearDown() override {
		if (_view != INVALID_VIEW_TARGET) {
			RenderSystem::DestroyViewTarget(_view);
		}
		_terrain = {};
		SceneSystem::Terminate();
		SceneSystem::Initialize();
		TerrainRenderFixture::TearDown();
	}

	bool Begin(Shape shape, const Vec3& eye, const Vec3& target, f32 fovDegrees = 60.0f) {
		MakeTerrain(_scene, shape, 1);
		if (!Settle(eye)) {
			return false;
		}
		_view = RenderSystem::CreateViewTarget({64, 64});
		return _view != INVALID_VIEW_TARGET && SettleTrees(Oblique(eye, target, fovDegrees));
	}

	bool SettleTrees(const ViewDesc& desc) {
		for (u32 frame = 0; frame < 3; ++frame) {
			RenderSystem::SubmitView(_view, desc);
			RenderSystem::RenderAll();
			TerrainImpl::TerrainAccess::Tick(*_terrain, 0.0f);
		}
		return TerrainImpl::TerrainAccess::FinishTrees(*_terrain, SETTLE_SECONDS);
	}

	bool Draw(const ViewDesc& desc, Vector<u8>& pixels) {
		for (u32 frame = 0; frame < 3; ++frame) {
			RenderSystem::SubmitView(_view, desc);
			RenderSystem::RenderAll();
			TerrainImpl::TerrainAccess::Tick(*_terrain, 0.0f);
		}
		Vec2I size;
		return RenderSystem::ReadbackViewTarget(_view, pixels, size);
	}

	Guid Pine() { return MakeTreePrefab(_scene, "Pine", Color(1.0f, 0.0f, 0.0f, 1.0f), Color(0.0f, 0.0f, 1.0f, 1.0f), Vec3(1.0f, 4.0f, 1.0f)); }

	std::vector<TerrainTree> Found(const Vec3& center, f32 radius) {
		Vector<TerrainTree> found{GetMemoryResource(MemTag::Scene)};
		_terrain->FindTrees(center, radius, found);
		std::vector<TerrainTree> sorted(found.begin(), found.end());
		std::sort(sorted.begin(), sorted.end(), [](const TerrainTree& a, const TerrainTree& b) { return a.position.x != b.position.x ? a.position.x < b.position.x : a.position.z < b.position.z; });
		return sorted;
	}

	const TerrainImpl::TreeCell* CellWith(u32 trees) {
		TerrainImpl::TerrainRuntime* runtime = Runtime();
		if (!runtime) {
			return nullptr;
		}
		for (const auto& [packed, cell] : runtime->GetTrees().GetCells()) {
			if (cell.ready && cell.trees.size() == trees) {
				return &cell;
			}
		}
		return nullptr;
	}

	const InstanceBatch* DrawnBatch() {
		const TerrainImpl::TreeCell* cell = CellWith(1);
		if (!cell) {
			return nullptr;
		}
		const auto found = std::find_if(cell->batches.begin(), cell->batches.end(), [](const InstanceBatch* batch) { return batch->IsDrawn(); });
		return found != cell->batches.end() ? *found : nullptr;
	}

	Handle<Scene> _scene;
	ViewTargetId _view = INVALID_VIEW_TARGET;
};

class TerrainTreeDrawTest : public TerrainTreeTest {};

TEST_F(TerrainTreeTest, TreesStandOnTheGround) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	const Guid pine = Pine();
	ASSERT_TRUE(pine.IsValid());
	AddTreeKind(pine);
	_trees = {FixtureTree{0, 100.25, 100.5}, FixtureTree{0, 110.5, 104.0, 1.5f, 2.0f, 90.0f}};
	ASSERT_TRUE(Begin(Shape::Slope, Vec3(105.0f, 80.0f, 80.0f), Vec3(105.0f, 45.0f, 102.0f)));
	EXPECT_EQ(_terrain->GetTreeCount(), 2u);
	const std::vector<TerrainTree> found = Found(Vec3(105.0f, 0.0f, 102.0f), 30.0f);
	ASSERT_EQ(found.size(), 2u);
	for (const TerrainTree& tree : found) {
		f32 ground = 0.0f;
		ASSERT_TRUE(_terrain->SampleHeight(tree.position, ground));
		EXPECT_NEAR(tree.position.y, ground, 0.01f);
		EXPECT_EQ(tree.kind, 0u);
		EXPECT_FALSE(_terrain->IsTreeHidden(tree.id));
	}
	EXPECT_NEAR(found[0].position.x, 100.25f, 0.01f);
	EXPECT_NEAR(found[0].position.z, 100.5f, 0.01f);
	EXPECT_NEAR(found[0].widthScale, 1.0f, 1e-4f);
	EXPECT_NEAR(found[0].heightScale, 1.0f, 1e-4f);
	EXPECT_NEAR(found[0].rotation, 0.0f, 1e-4f);
	EXPECT_NEAR(found[1].position.x, 110.5f, 0.01f);
	EXPECT_NEAR(found[1].position.z, 104.0f, 0.01f);
	EXPECT_NEAR(found[1].widthScale, 1.5f, 0.02f);
	EXPECT_NEAR(found[1].heightScale, 2.0f, 1e-4f);
	EXPECT_NEAR(found[1].rotation, 90.0f, 1e-3f);
	EXPECT_NE(found[0].id, found[1].id);
}

TEST_F(TerrainTreeTest, FindTreesSearchesADisc) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	AddTreeKind(Pine());
	_trees = {FixtureTree{0, 100.0, 100.0}, FixtureTree{0, 120.0, 100.0}, FixtureTree{0, 100.0, 130.0}};
	ASSERT_TRUE(Begin(Shape::Level, Vec3(110.0f, 40.0f, 80.0f), Vec3(110.0f, 0.0f, 110.0f)));
	EXPECT_EQ(Found(Vec3(100.0f, 500.0f, 100.0f), 5.0f).size(), 1u);
	EXPECT_EQ(Found(Vec3(100.0f, 0.0f, 100.0f), 25.0f).size(), 2u);
	EXPECT_EQ(Found(Vec3(100.0f, 0.0f, 100.0f), 31.0f).size(), 3u);
	EXPECT_TRUE(Found(Vec3(100.0f, 0.0f, 100.0f), -1.0f).empty());
	EXPECT_TRUE(Found(Vec3(400.0f, 0.0f, 400.0f), 50.0f).empty());
}

TEST_F(TerrainTreeTest, HiddenTreeLeavesItsBatch) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	AddTreeKind(Pine());
	_trees = {FixtureTree{0, 100.0, 100.0}, FixtureTree{0, 104.0, 100.0}, FixtureTree{0, 108.0, 100.0}};
	ASSERT_TRUE(Begin(Shape::Level, Vec3(104.0f, 30.0f, 80.0f), Vec3(104.0f, 0.0f, 100.0f)));
	const TerrainImpl::TreeCell* cell = CellWith(3);
	ASSERT_NE(cell, nullptr);
	ASSERT_EQ(cell->batches.size(), 2u);
	for (const InstanceBatch* batch : cell->batches) {
		EXPECT_EQ(batch->GetInstanceCount(), 3u);
	}
	const std::vector<TerrainTree> found = Found(Vec3(104.0f, 0.0f, 100.0f), 10.0f);
	ASSERT_EQ(found.size(), 3u);
	const u64 hidden = found[1].id;
	EXPECT_TRUE(_terrain->SetTreeHidden(hidden, true));
	EXPECT_TRUE(_terrain->IsTreeHidden(hidden));
	cell = CellWith(3);
	ASSERT_NE(cell, nullptr);
	for (const InstanceBatch* batch : cell->batches) {
		EXPECT_EQ(batch->GetInstanceCount(), 2u);
	}
	const std::vector<TerrainTree> shown = Found(Vec3(104.0f, 0.0f, 100.0f), 10.0f);
	ASSERT_EQ(shown.size(), 2u);
	EXPECT_TRUE(std::none_of(shown.begin(), shown.end(), [hidden](const TerrainTree& tree) { return tree.id == hidden; }));
	EXPECT_EQ(_terrain->GetTreeCount(), 3u);
	EXPECT_TRUE(_terrain->SetTreeHidden(hidden, false));
	EXPECT_FALSE(_terrain->IsTreeHidden(hidden));
	EXPECT_EQ(Found(Vec3(104.0f, 0.0f, 100.0f), 10.0f).size(), 3u);
	EXPECT_FALSE(_terrain->SetTreeHidden(TerrainImpl::PackTreeId(TerrainImpl::PageKey{40, 40, 0}, 0), true));
}

TEST_F(TerrainTreeDrawTest, NearAndFarDrawTheirLevels) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	AddTreeKind(Pine());
	_trees = {FixtureTree{0, 100.0, 100.0}};
	const Vec3 tree(100.0f, 2.0f, 100.0f);
	ASSERT_TRUE(Begin(Shape::Level, Vec3(100.0f, 2.0f, 92.0f), tree));
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(Draw(Oblique(Vec3(100.0f, 2.0f, 92.0f), tree), pixels));
	EXPECT_GT(Count(pixels, &IsRed), 50u);
	EXPECT_EQ(Count(pixels, &IsBlue), 0u);
	ASSERT_TRUE(Draw(Oblique(Vec3(100.0f, 2.0f, -200.0f), tree, 4.0f), pixels));
	EXPECT_EQ(Count(pixels, &IsRed), 0u);
	EXPECT_GT(Count(pixels, &IsBlue), 15u);
}

TEST_F(TerrainTreeDrawTest, TreesShrinkAwayPastTheDistance) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	AddTreeKind(Pine());
	_trees = {FixtureTree{0, 100.0, 100.0}};
	const Vec3 tree(100.0f, 2.0f, 100.0f);
	ASSERT_TRUE(Begin(Shape::Level, Vec3(100.0f, 2.0f, 70.0f), tree));
	_terrain->SetTreeDistance(50.0f);
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(Draw(Oblique(Vec3(100.0f, 2.0f, 70.0f), tree), pixels));
	const InstanceBatch* drawn = DrawnBatch();
	ASSERT_NE(drawn, nullptr);
	const Mat4 full = drawn->GetMeshMatrix();
	const Handle<MeshAsset> mesh = drawn->GetMesh();
	ASSERT_TRUE(Draw(Oblique(Vec3(100.0f, 2.0f, 52.5f), tree), pixels));
	drawn = DrawnBatch();
	ASSERT_NE(drawn, nullptr);
	EXPECT_EQ(drawn->GetMesh(), mesh);
	const Mat4 half = drawn->GetMeshMatrix();
	const Vec3 top = full.TransformPoint(Vec3(0.5f, 0.5f, 0.5f));
	const Vec3 shrunk = half.TransformPoint(Vec3(0.5f, 0.5f, 0.5f));
	const std::vector<TerrainTree> found = Found(tree, 5.0f);
	ASSERT_EQ(found.size(), 1u);
	const f32 fade = (50.0f - (found[0].position.z - 52.5f)) / 5.0f;
	EXPECT_NEAR(fade, 0.5f, 0.01f);
	EXPECT_NEAR(shrunk.x, top.x * fade, 1e-3f);
	EXPECT_NEAR(shrunk.y, top.y * fade, 1e-3f);
	EXPECT_NEAR(shrunk.z, top.z * fade, 1e-3f);
	ASSERT_TRUE(Draw(Oblique(Vec3(100.0f, 2.0f, 40.0f), tree), pixels));
	EXPECT_EQ(Runtime()->GetTrees().GetCounters().drawnBatches, 0u);
	EXPECT_EQ(Count(pixels, &IsRed), 0u);
	EXPECT_EQ(Count(pixels, &IsBlue), 0u);
}

TEST_F(TerrainTreeTest, CellEventNamesItsBounds) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	auto recorder = MakeShared<CellRecorder>();
	recorder->Subscribe();
	AddTreeKind(Pine());
	_trees = {FixtureTree{0, 100.0, 100.0}, FixtureTree{0, 110.0, 120.0, 1.0f, 2.0f}};
	ASSERT_TRUE(Begin(Shape::Slope, Vec3(105.0f, 90.0f, 80.0f), Vec3(105.0f, 50.0f, 110.0f)));
	ASSERT_EQ(recorder->loaded.size(), 1u);
	const TerrainRegionEvent& event = recorder->loaded[0];
	EXPECT_EQ(event.terrain, _terrain);
	for (const TerrainTree& tree : Found(Vec3(105.0f, 0.0f, 110.0f), 30.0f)) {
		EXPECT_TRUE(event.bounds.Contains(tree.position));
	}
	f32 ground = 0.0f;
	ASSERT_TRUE(_terrain->SampleHeight(Vec3(110.0f, 0.0f, 120.0f), ground));
	EXPECT_GE(event.bounds.max.y, ground + 8.0f - 0.01f);
}

TEST_F(TerrainTreeTest, NoKindsReadNoCells) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	_trees = {FixtureTree{0, 100.0, 100.0}};
	ASSERT_TRUE(Begin(Shape::Level, Vec3(100.0f, 20.0f, 80.0f), Vec3(100.0f, 0.0f, 100.0f)));
	EXPECT_EQ(Runtime()->GetTrees().GetCounters().reads, 0u);
	EXPECT_EQ(_terrain->GetTreeCount(), 0u);
	EXPECT_TRUE(Found(Vec3(100.0f, 0.0f, 100.0f), 50.0f).empty());
}

TEST_F(TerrainTreeDrawTest, PrefabChangeRebuildsTheBatches) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	AddTreeKind(Pine());
	const Guid fir = MakeTreePrefab(_scene, "Fir", Color(0.0f, 1.0f, 0.0f, 1.0f), Color(0.0f, 1.0f, 0.0f, 1.0f), Vec3(1.0f, 4.0f, 1.0f));
	ASSERT_TRUE(fir.IsValid());
	_trees = {FixtureTree{0, 100.0, 100.0}};
	const Vec3 eye(100.0f, 2.0f, 92.0f);
	const Vec3 tree(100.0f, 2.0f, 100.0f);
	ASSERT_TRUE(Begin(Shape::Level, eye, tree));
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(Draw(Oblique(eye, tree), pixels));
	EXPECT_GT(Count(pixels, &IsRed), 50u);
	_asset->trees[0].prefab = Handle<PrefabAsset>(static_cast<PrefabAsset*>(AssetDatabase::LoadAssetByGuid(fir)));
	ASSERT_TRUE(Draw(Oblique(eye, tree), pixels));
	EXPECT_EQ(Count(pixels, &IsRed), 0u);
	EXPECT_GT(Count(pixels, &IsGreen), 50u);
}

TEST_F(TerrainTreeDrawTest, PrefabOnDiskLoadsItsMeshes) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	MaterialAsset* red = LoadUnlitColor("Post.mat", Color(1.0f, 0.0f, 0.0f, 1.0f));
	Asset* capsule = AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Capsule)));
	ASSERT_TRUE(red && capsule);
	const Guid material = red->assetId;
	const Guid mesh = capsule->assetId;
	AssetDatabase::UnloadAsset(red);
	AssetDatabase::UnloadAsset(capsule);
	AssetDatabase::CollectGarbage();
	ASSERT_EQ(AssetDatabase::FindLoadedByGuid(material), nullptr);
	ASSERT_EQ(AssetDatabase::FindLoadedByGuid(mesh), nullptr);
	const auto handle = [](std::string_view type, const Guid& guid) {
		return std::format(R"({{"_handle": true, "pointeeType": "{}", "assetId": "{}"}})", type, guid.ToString());
	};
	const str renderer = std::format(R"({{"id": 2, "type": "{:016x}", "fields": {{"_type": "MeshRenderer", "_enabledSelf": true, "_mesh": {}, "_materials": [{}]}}}})",
									 StringHash("MeshRenderer").GetValue(), handle("MeshAsset", mesh), handle("MaterialAsset", material));
	WriteProjectFile("Post.prefab",
					 std::format(R"({{"_type": "Prefab", "formatVersion": 1, "engineHash": "{:016x}", "name": "Post", "nextLocalId": 3, "prefab": {{"base": "{}", "overrides": {{}}}}, "objects": [{{"id": 1, "parent": 0, "type": "{:016x}", "fields": {{"_type": "SceneObject", "name": "Post", "_activeSelf": true, "_localPosition": [0, 0, 0], "_localRotation": [0, 0, 0, 1], "_localScale": [1, 2, 1]}}, "components": [{}]}}]}})",
								 BuildInfo::GetEngineHash(), Guid{}.ToString(), StringHash("SceneObject").GetValue(), renderer));
	const Guid post = AssetDatabase::EnsureAssetIdentity(Path("project://Post.prefab"));
	ASSERT_TRUE(post.IsValid());
	AddTreeKind(post);
	_trees = {FixtureTree{0, 100.0, 100.0}};
	const Vec3 eye(100.0f, 2.0f, 95.0f);
	const Vec3 tree(100.0f, 2.0f, 100.0f);
	ASSERT_TRUE(Begin(Shape::Level, eye, tree));
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(Draw(Oblique(eye, tree), pixels));
	EXPECT_GT(Count(pixels, &IsRed), 50u);
}

#endif
