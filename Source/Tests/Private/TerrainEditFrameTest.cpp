#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainEditFixtures.h"
#include "TerrainRenderFixture.h"

#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Time.h"
#include "Shalltear/Physics3D/Physics.h"
#include "Shalltear/Terrain/TerrainViewer.h"
#include "Shalltear/TerrainPhysics3D/TerrainCollider.h"

#include "Details/DetailField.h"
#include "Details/DetailState.h"
#include "Sources/EditorSource.h"
#include "Store/PageStore.h"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <functional>
#include <thread>

SLT_DECLARE_LINKED_PACKAGE(Physics3D)
SLT_DECLARE_LINKED_PACKAGE(TerrainPhysics3D)

using namespace Shalltear;
using namespace TerrainTest;

namespace {

	using TerrainTools::StrokeOperation;

	constexpr f32 STEP = 1.0f / 60.0f;

	class TerrainEditFrameTest : public TerrainRenderFixture {
	protected:
		void TearDown() override {
			TerrainImpl::UnregisterSourceFactoriesOwnedBy(&_files);
			TerrainRenderFixture::TearDown();
			_hot.reset();
			if (!_folder.empty()) {
				std::error_code ec;
				std::filesystem::remove_all(_folder, ec);
			}
		}

		static TerrainImpl::IPageSource* MakeEditSource(const TerrainAsset&, void* user) {
			auto* self = static_cast<TerrainEditFrameTest*>(user);
			return New<TerrainTools::EditorSource>(MemTag::Scene, self->_grid, self->_files, Path((self->_folder / "terrain.slterrainfar").generic_string()),
												   self->_hot);
		}

		void Stage(u32 tilePages, i32 count) {
			_grid = ModelGrid(tilePages);
			if (!_asset) {
				_asset = New<TerrainAsset>(MemTag::Asset);
			}
			_asset->spacing = _grid.spacing;
			_asset->heightBase = _grid.heightBase;
			_asset->heightStep = _grid.heightStep;
			_asset->tilePages = _grid.tilePages;
			_folder = MakeTerrainScratch("edit_frame");
			_files = WriteTileFiles(_folder, _grid, 0, 0, count, count);
			_hot = std::make_shared<TerrainTools::HotTileSet>(_grid);
			TerrainImpl::RegisterSourceFactory(&MakeEditSource, this, &_files);
		}

		TerrainTools::EditorSource* Source() {
			TerrainImpl::TerrainRuntime* runtime = Runtime();
			return runtime ? static_cast<TerrainTools::EditorSource*>(&runtime->GetStore().GetSource()) : nullptr;
		}

		std::unique_ptr<TerrainTools::TerrainStroke> MakeStroke(f32 radius, StrokeOperation operation = StrokeOperation::Raise,
																const TerrainTools::StrokeParams& params = {}, f32 opacity = 1.0f) {
			TerrainTools::StrokeBrush brush;
			brush.radius = radius;
			brush.opacity = opacity;
			return std::make_unique<TerrainTools::TerrainStroke>(_hot, Source()->GetReader(), operation, brush, params);
		}

		void TickWith(const Vec3& eye, u32 ticks) {
			const TerrainImpl::StoreViewer viewer{eye, 1.0f};
			for (u32 tick = 0; tick < ticks; ++tick) {
				Runtime()->GetStore().Tick({&viewer, 1}, STEP);
			}
		}

		u32 CheckResident(u32& textured) {
			Vector<TerrainImpl::PageKey> keys{GetMemoryResource(MemTag::Scene)};
			Runtime()->GetStore().GetResidentKeys(keys);
			u32 wrong = 0;
			for (const TerrainImpl::PageKey& key : keys) {
				const u32 page = Mismatches(key, &textured);
				EXPECT_EQ(page, 0u) << "page " << key.x << ", " << key.z << " level " << static_cast<u32>(key.level);
				wrong += page;
			}
			return wrong;
		}

		bool StoreSettles(const Vec3& eye) {
			const TerrainImpl::StoreViewer viewer{eye, 1.0f};
			TerrainImpl::PageStore& store = Runtime()->GetStore();
			const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(20);
			u32 quiet = 0;
			while (quiet < 10 && std::chrono::steady_clock::now() < limit) {
				store.Tick({&viewer, 1}, STEP);
				const bool idle = store.GetPendingPatchCount() == 0 && !Source()->IsFarCacheUpdating() && store.GetCounters().reading == 0;
				quiet = idle ? quiet + 1 : 0;
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
			return quiet >= 10;
		}

		u32 Mismatches(TerrainImpl::PageKey key, u32* textured = nullptr) {
			const TerrainImpl::PageData* resident = Runtime()->GetStore().FindResident(key);
			TerrainImpl::PageData fresh;
			if (!resident || !Source()->Read(key, fresh)) {
				return 1000000;
			}
			u32 wrong = resident->heights == fresh.heights ? 0u : 1u;
			for (u32 node = 0; node < TerrainImpl::PAGE_NODE_COUNT; ++node) {
				const TerrainImpl::PageNode& a = resident->nodes[node];
				const TerrainImpl::PageNode& b = fresh.nodes[node];
				wrong += a.lowest != b.lowest || a.highest != b.highest || a.error != b.error ? 1u : 0u;
			}
			if (!resident->normals.empty() || !resident->weights.empty()) {
				wrong += resident->normals != fresh.normals ? 1u : 0u;
				wrong += resident->weights != fresh.weights ? 1u : 0u;
				if (textured) {
					++*textured;
				}
			}
			return wrong;
		}

		static void Frames(u32 count) {
			FrameTime clock;
			clock.deltaTime = STEP;
			clock.unscaledDeltaTime = STEP;
			clock.fixedDeltaTime = STEP;
			clock.maximumDeltaTime = 1000.0f;
			Time::FrameScope scope{clock};
			FrameStageArgs args;
			for (u32 frame = 0; frame < count; ++frame) {
				FrameStages::Run(FrameStage::FixedUpdate, args);
				FrameStages::Run(FrameStage::EndFrame, args);
			}
		}

		static bool FramesUntil(const std::function<bool()>& done) {
			const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(20);
			while (std::chrono::steady_clock::now() < limit) {
				if (done()) {
					return true;
				}
				Frames(1);
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			return done();
		}

		static u32 FieldOver(Handle<TerrainCollider> collider, f32 x, f32 z, u32& outSampleX, u32& outSampleZ) {
			for (u32 id = 1; id < 512; ++id) {
				HeightFieldLayout layout;
				if (!collider->GetFieldLayout(id, layout)) {
					continue;
				}
				const f32 localX = (x - layout.position.x) / layout.spacing;
				const f32 localZ = (z - layout.position.z) / layout.spacing;
				if (localX >= 0.0f && localZ >= 0.0f && localX < static_cast<f32>(layout.samplesX - 1) && localZ < static_cast<f32>(layout.samplesZ - 1)) {
					outSampleX = static_cast<u32>(localX);
					outSampleZ = static_cast<u32>(localZ);
					return id;
				}
			}
			return 0;
		}

		static f32 FieldHeight(Handle<TerrainCollider> collider, f32 x, f32 z) {
			u32 sampleX = 0;
			u32 sampleZ = 0;
			const u32 id = FieldOver(collider, x, z, sampleX, sampleZ);
			f32 height = -1.0e9f;
			if (id == 0 || !collider->GetFieldHeight(id, sampleX, sampleZ, height)) {
				return -1.0e9f;
			}
			return height;
		}

		TerrainImpl::TerrainGrid _grid;
		std::filesystem::path _folder;
		Vector<TerrainTools::TileFile> _files{GetMemoryResource(MemTag::Scene)};
		std::shared_ptr<TerrainTools::HotTileSet> _hot;
	};

} // anonymous namespace

TEST_F(TerrainEditFrameTest, DabIsInTheNextReadback) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Stage(1, 2);
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	MakeTerrain(scene, Shape::Model, 1);
	const Vec3 eye(128.0f, 100.0f, 128.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc desc = LookingDown(eye, 64.0f);
	desc.projection = Mat4::OrthographicReverseZ(-32.0f, 32.0f, -32.0f, 32.0f, 50.0f, 150.0f);
	desc.debugView = DebugView::Depth;
	Vector<u8> before{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> after{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, before, size));

	auto stroke = MakeStroke(16.0f);
	stroke->Begin(Vec2(128.0f, 128.0f), 0.0);
	stroke->Hold(1.001);
	TerrainImpl::TerrainAccess::Tick(*_terrain, STEP);
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, after, size));
	stroke->End();

	const Color32 centerBefore = ReadAt(before, size, desc, Vec3(128.0f, 0.0f, 128.0f));
	const Color32 centerAfter = ReadAt(after, size, desc, Vec3(128.0f, 0.0f, 128.0f));
	EXPECT_GE(std::abs(static_cast<i32>(centerAfter.r) - static_cast<i32>(centerBefore.r)), 6) << static_cast<i32>(centerBefore.r) << " -> "
																							   << static_cast<i32>(centerAfter.r);
	const Color32 outsideBefore = ReadAt(before, size, desc, Vec3(152.0f, 0.0f, 152.0f));
	const Color32 outsideAfter = ReadAt(after, size, desc, Vec3(152.0f, 0.0f, 152.0f));
	EXPECT_NEAR(static_cast<i32>(outsideAfter.r), static_cast<i32>(outsideBefore.r), 1);
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainEditFrameTest, PaintIsInTheNextReadback) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	AddLayer(Color32(220, 20, 20, 255));
	AddLayer(Color32(20, 20, 220, 255));
	Stage(1, 2);
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Model, 1);
	const Vec3 eye(128.0f, 100.0f, 128.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc desc = LookingDown(eye, 64.0f);
	desc.projection = Mat4::OrthographicReverseZ(-32.0f, 32.0f, -32.0f, 32.0f, 50.0f, 150.0f);
	TerrainImpl::TerrainAccess::SetHeldLayer(*_terrain, 1);
	ASSERT_TRUE(SettleLayers(target, desc));
	Vector<u8> before{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> after{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, before, size));
	const Color32 red = ReadAt(before, size, desc, Vec3(128.0f, 0.0f, 128.0f));
	ASSERT_GT(red.r, red.b + 40);

	TerrainTools::StrokeParams params;
	params.layer = 1;
	auto stroke = MakeStroke(16.0f, StrokeOperation::PaintLayer, params);
	stroke->Begin(Vec2(128.0f, 128.0f), 0.0);
	TerrainImpl::TerrainAccess::Tick(*_terrain, STEP);
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, after, size));
	stroke->End();
	const Color32 painted = ReadAt(after, size, desc, Vec3(128.0f, 0.0f, 128.0f));
	EXPECT_GT(painted.b, painted.r + 40) << static_cast<i32>(painted.r) << ", " << static_cast<i32>(painted.b);
	const Color32 outside = ReadAt(after, size, desc, Vec3(152.0f, 0.0f, 152.0f));
	EXPECT_GT(outside.r, outside.b + 40);
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainEditFrameTest, PaintedFrameMatchesTheSettledOne) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	AddLayer(Color32(128, 128, 128, 255));
	AddLayer(Color32(220, 20, 20, 255));
	AddLayer(Color32(20, 20, 220, 255));
	Stage(1, 2);
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Model, 1);
	const Vec3 eye(128.0f, 100.0f, 128.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc desc = LookingDown(eye, 64.0f);
	desc.projection = Mat4::OrthographicReverseZ(-32.0f, 32.0f, -32.0f, 32.0f, 50.0f, 150.0f);
	const auto frame = [&](Vector<u8>& pixels) {
		Vec2I size{};
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
		EXPECT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
		return size;
	};
	const auto settle = [&]() {
		EXPECT_TRUE(StoreSettles(eye));
		EXPECT_TRUE(SettleLayers(target, desc));
	};
	const auto paint = [&](u16 layer) {
		TerrainImpl::TerrainAccess::SetHeldLayer(*_terrain, static_cast<u8>(layer));
		settle();
		TerrainTools::StrokeParams params;
		params.layer = layer;
		auto stroke = MakeStroke(16.0f, StrokeOperation::PaintLayer, params, 0.5f);
		stroke->Begin(Vec2(120.0f, 128.0f), 0.0);
		stroke->MoveTo(Vec2(136.0f, 128.0f), 0.2);
		TerrainImpl::TerrainAccess::Tick(*_terrain, STEP);
		Vector<u8> live{GetMemoryResource(MemTag::Graphics)};
		const Vec2I size = frame(live);
		stroke->End();
		return std::pair{std::move(live), size};
	};
	settle();
	paint(1);
	settle();
	auto [live, size] = paint(2);
	settle();
	Vector<u8> settled{GetMemoryResource(MemTag::Graphics)};
	frame(settled);
	for (const Vec3& point : {Vec3(128.0f, 0.0f, 128.0f), Vec3(116.0f, 0.0f, 132.0f), Vec3(140.0f, 0.0f, 124.0f)}) {
		const Color32 a = ReadAt(live, size, desc, point);
		const Color32 b = ReadAt(settled, size, desc, point);
		EXPECT_NEAR(a.r, b.r, 8) << point.x << ", " << point.z;
		EXPECT_NEAR(a.g, b.g, 8) << point.x << ", " << point.z;
		EXPECT_NEAR(a.b, b.b, 8) << point.x << ", " << point.z;
		EXPECT_GT(b.b, b.g + 20) << point.x << ", " << point.z;
		EXPECT_GT(b.r, b.g + 10) << point.x << ", " << point.z;
	}
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainEditFrameTest, NeighborBorderFollows) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Stage(1, 2);
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	MakeTerrain(scene, Shape::Model, 1);
	const Vec3 eye(256.0f, 20.0f, 128.0f);
	ASSERT_TRUE(Settle(eye));
	const TerrainImpl::PageKey right{1, 0, 0};
	const TerrainImpl::PageData* page = Runtime()->GetStore().FindResident(right);
	ASSERT_NE(page, nullptr);
	const Vector<u16> heightsBefore = page->heights;
	TerrainImpl::PageData freshBefore;
	ASSERT_TRUE(Source()->Read(right, freshBefore));

	auto stroke = MakeStroke(4.0f);
	stroke->Begin(Vec2(250.0f, 128.0f), 0.0);
	stroke->Hold(0.501);
	stroke->End();
	ASSERT_TRUE(StoreSettles(eye));

	page = Runtime()->GetStore().FindResident(right);
	ASSERT_NE(page, nullptr);
	EXPECT_EQ(page->heights, heightsBefore);
	ASSERT_FALSE(page->normals.empty());
	EXPECT_NE(page->normals, freshBefore.normals);
	EXPECT_EQ(Mismatches(right), 0u);
	EXPECT_EQ(Mismatches(TerrainImpl::PageKey{0, 0, 0}), 0u);
}

TEST_F(TerrainEditFrameTest, PatchedPagesMatchFreshReads) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Stage(2, 4);
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	MakeTerrain(scene, Shape::Model, 1);
	const Vec3 eye(512.0f, 30.0f, 280.0f);
	ASSERT_TRUE(Settle(eye));
	auto stroke = MakeStroke(12.0f);
	const u64 patchesBefore = Runtime()->GetStore().GetCounters().patches;
	stroke->Begin(Vec2(200.0f, 240.0f), 0.0);
	for (u32 step = 1; step <= 30; ++step) {
		const f32 along = static_cast<f32>(step) / 30.0f;
		stroke->MoveTo(Vec2(200.0f + 360.0f * along, 240.0f + 60.0f * along), along);
		TickWith(eye, 1);
	}
	stroke->Hold(1.3);
	stroke->End();
	ASSERT_TRUE(StoreSettles(eye));

	Vector<TerrainImpl::PageKey> keys{GetMemoryResource(MemTag::Scene)};
	ASSERT_GT(Runtime()->GetStore().GetResidentKeys(keys), 8u);
	u32 levels = 0;
	for (const TerrainImpl::PageKey& key : keys) {
		levels |= 1u << key.level;
	}
	u32 textured = 0;
	EXPECT_EQ(CheckResident(textured), 0u);
	EXPECT_GE(textured, 4u);
	EXPECT_GT(Runtime()->GetStore().GetCounters().patches - patchesBefore, textured);
	EXPECT_NE(levels & 1u, 0u);
	EXPECT_NE(levels & 2u, 0u);
	EXPECT_NE(levels & ~3u, 0u);
}

TEST_F(TerrainEditFrameTest, DetailPatchFollowsInTheFrame) {
	Stage(1, 2);
	TerrainDetail grass;
	grass.texture = Handle<TextureAsset>(MakeLayerTexture({4, 4}, true, [](i32, i32) { return Color32(255, 255, 255, 255); }));
	_asset->details.push_back(grass);
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	MakeTerrain(scene, Shape::Model, 1);
	const Vec3 eye(200.0f, 30.0f, 200.0f);
	ASSERT_TRUE(Settle(eye));
	TerrainImpl::DetailField& field = Runtime()->GetDetails();
	Vector<TerrainImpl::DetailRule> rules{GetMemoryResource(MemTag::Scene)};
	TerrainImpl::FillDetailRules(*_asset, rules);
	const TerrainImpl::DetailSettings settings;
	ASSERT_TRUE(field.Finish({&eye, 1}, rules, settings, nullptr, 20.0));
	ASSERT_EQ(field.GetCounters().instances, 0u);

	auto stroke = MakeStroke(6.0f, StrokeOperation::PaintDetail);
	stroke->Begin(Vec2(200.0f, 200.0f), 0.0);
	const u64 generations = field.GetCounters().generations;
	field.Tick({&eye, 1}, rules, settings, nullptr);
	const u64 id = TerrainImpl::PackDetailPatch(TerrainImpl::PageKey{0, 0, 0}, 6, 6, 0);
	auto found = field.GetPatches().find(id);
	ASSERT_NE(found, field.GetPatches().end());
	EXPECT_TRUE(found->second.ready);
	EXPECT_GT(found->second.instances, 0u);
	EXPECT_GT(field.GetCounters().generations, generations);

	const u32 before = found->second.instances;
	stroke->MoveTo(Vec2(214.0f, 200.0f), 0.1);
	field.Tick({&eye, 1}, rules, settings, nullptr);
	found = field.GetPatches().find(id);
	ASSERT_NE(found, field.GetPatches().end());
	EXPECT_GT(found->second.instances, before);
	stroke->End();
}

TEST_F(TerrainEditFrameTest, FieldFollowsAtStrokeEnd) {
	SLT_CALL_LINKED_PACKAGE(Physics3D, &_token);
	SLT_CALL_LINKED_PACKAGE(TerrainPhysics3D, &_token);
	Stage(1, 2);
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	MakeTerrain(scene, Shape::Model, 1);
	Handle<TerrainCollider> collider = _terrain->GetOwner()->AddComponent<TerrainCollider>();
	Handle<SceneObject> viewer = SceneSystem::CreateObject("Viewer", scene);
	viewer->SetWorldPosition(Vec3(128.0f, 0.0f, 128.0f));
	viewer->AddComponent<TerrainViewer>();
	ASSERT_TRUE(FramesUntil([&]() { return FieldHeight(collider, 128.0f, 128.0f) > -1.0e8f; }));
	const f32 before = FieldHeight(collider, 128.0f, 128.0f);

	auto stroke = MakeStroke(16.0f);
	stroke->Begin(Vec2(128.0f, 128.0f), 0.0);
	stroke->Hold(1.001);
	Frames(4);
	f32 sampled = 0.0f;
	ASSERT_TRUE(_terrain->SampleHeight(Vec3(128.0f, 0.0f, 128.0f), sampled));
	EXPECT_GT(sampled, before + 3.0f);
	EXPECT_FLOAT_EQ(FieldHeight(collider, 128.0f, 128.0f), before);

	stroke->End();
	ASSERT_TRUE(FramesUntil([&]() { return FieldHeight(collider, 128.0f, 128.0f) > before + 3.0f; }));
	EXPECT_NEAR(FieldHeight(collider, 128.0f, 128.0f), sampled, 1.0e-3f);
}

namespace {

	class TerrainHoleEditTest : public TerrainEditFrameTest {};

} // anonymous namespace

TEST_F(TerrainHoleEditTest, HoleOpensTheFieldAtStrokeEnd) {
	SLT_CALL_LINKED_PACKAGE(Physics3D, &_token);
	SLT_CALL_LINKED_PACKAGE(TerrainPhysics3D, &_token);
	Stage(1, 2);
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	MakeTerrain(scene, Shape::Model, 1);
	Handle<TerrainCollider> collider = _terrain->GetOwner()->AddComponent<TerrainCollider>();
	Handle<SceneObject> viewer = SceneSystem::CreateObject("Viewer", scene);
	viewer->SetWorldPosition(Vec3(128.0f, 0.0f, 128.0f));
	viewer->AddComponent<TerrainViewer>();
	ASSERT_TRUE(FramesUntil([&]() { return FieldHeight(collider, 128.0f, 128.0f) > -1.0e8f; }));
	const Ray down{Vec3(128.0f, 500.0f, 128.0f), Vec3(0.0f, -1.0f, 0.0f)};
	const auto solid = [&]() {
		RaycastHit hit;
		return Physics::Raycast(down, hit, 1000.0f) && hit.collider.Get() == static_cast<Collider*>(collider.Get());
	};
	ASSERT_TRUE(solid());

	auto stroke = MakeStroke(8.0f, StrokeOperation::PaintHoles);
	stroke->Begin(Vec2(128.0f, 128.0f), 0.0);
	stroke->Hold(0.1);
	Frames(4);
	EXPECT_TRUE(solid());
	stroke->End();
	ASSERT_TRUE(FramesUntil([&]() { return !solid(); }));
	Frames(4);
	EXPECT_FALSE(solid());
}

namespace {

	class TerrainSlotReuseTest : public TerrainEditFrameTest {
	protected:
		str ProjectSettingsDocument() const override { return "[Terrain]\nlayerTextureSize = 64\npageBudget = 16\n"; }
	};

} // anonymous namespace

TEST_F(TerrainSlotReuseTest, ReusedSlotShowsNoOldPage) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Stage(1, 4);
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	MakeTerrain(scene, Shape::Model, 1);
	const Vec3 first(256.0f, 30.0f, 256.0f);
	ASSERT_TRUE(Settle(first));
	auto stroke = MakeStroke(24.0f);
	stroke->Begin(Vec2(40.0f, 40.0f), 0.0);
	stroke->MoveTo(Vec2(470.0f, 40.0f), 0.5);
	stroke->MoveTo(Vec2(470.0f, 470.0f), 1.0);
	stroke->MoveTo(Vec2(40.0f, 470.0f), 1.5);
	stroke->End();
	ASSERT_TRUE(StoreSettles(first));
	u32 patched = 0;
	for (const TerrainImpl::PageKey key : {TerrainImpl::PageKey{0, 0, 0}, TerrainImpl::PageKey{1, 0, 0}, TerrainImpl::PageKey{0, 1, 0}, TerrainImpl::PageKey{1, 1, 0}}) {
		const TerrainImpl::PageData* page = Runtime()->GetStore().FindResident(key);
		patched += page && !page->normals.empty() ? 1u : 0u;
	}
	ASSERT_EQ(patched, 4u);

	ASSERT_TRUE(StoreSettles(Vec3(896.0f, 30.0f, 128.0f)));
	const Vec3 last(896.0f, 30.0f, 896.0f);
	ASSERT_TRUE(StoreSettles(last));
	auto small = MakeStroke(2.0f);
	small->Begin(Vec2(896.0f, 896.0f), 0.0);
	small->Hold(0.1);
	small->End();
	ASSERT_TRUE(StoreSettles(last));
	TickWith(last, 1);
	small = MakeStroke(2.0f);
	small->Begin(Vec2(900.0f, 900.0f), 0.0);
	small->Hold(0.1);
	small->End();
	ASSERT_TRUE(StoreSettles(last));
	u32 textured = 0;
	EXPECT_EQ(CheckResident(textured), 0u);
	EXPECT_GE(textured, 1u);
}

#endif
