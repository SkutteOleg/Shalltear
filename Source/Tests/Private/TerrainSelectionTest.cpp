#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainFixtures.h"

#include "Draw/Selection.h"
#include "Store/PageStore.h"
#include "TerrainRuntime.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

using namespace Shalltear;
using namespace Shalltear::TerrainImpl;
using namespace TerrainTest;

namespace {

	constexpr f64 EYE_X = 700.0;
	constexpr f64 EYE_Z = 300.0;
	constexpr f32 MODEL_HEIGHT_PX = 1080.0f;
	constexpr f32 MODEL_FOV_DEG = 60.0f;
	constexpr f32 MODEL_ASPECT = 1920.0f / 1080.0f;
	constexpr f32 MODEL_FAR = 8000.0f;

	f32 ModelScale() {
		return MODEL_HEIGHT_PX / (2.0f * std::tan(MODEL_FOV_DEG * 0.5f * Math::DEG_TO_RAD));
	}

	Plane Through(const Vec3& normal, const Vec3& point) {
		const Vec3 unit = normal.Normalized();
		return Plane(unit, -Vec3::Dot(unit, point));
	}

	SelectionView ModelView(const Vec3& eye, const Vec3& forward, bool farPlane = true) {
		SelectionView view;
		view.viewpoint = eye;
		view.scale = ModelScale();
		view.perspective = true;
		view.pixelError = 2.0f;
		view.fullDistance = 256.0f;
		const Vec3 right = Vec3::Cross(Vec3::Up(), forward).Normalized();
		const Vec3 up = Vec3::Cross(forward, right);
		const f32 halfV = std::tan(MODEL_FOV_DEG * 0.5f * Math::DEG_TO_RAD);
		const f32 halfH = halfV * MODEL_ASPECT;
		view.planes[view.planeCount++] = Through(forward * halfH + right, eye);
		view.planes[view.planeCount++] = Through(forward * halfH - right, eye);
		view.planes[view.planeCount++] = Through(forward * halfV + up, eye);
		view.planes[view.planeCount++] = Through(forward * halfV - up, eye);
		if (farPlane) {
			view.planes[view.planeCount++] = Plane(forward * -1.0f, Vec3::Dot(forward, eye) + MODEL_FAR);
		}
		return view;
	}

	Vec3 ModelEye() {
		return Vec3(static_cast<f32>(EYE_X), static_cast<f32>(ModelHeight(EYE_X, EYE_Z) + 2.0), static_cast<f32>(EYE_Z));
	}

	StoreSettings Defaults() {
		StoreSettings settings;
		settings.fullDistance = 256.0f;
		settings.budget = 256;
		return settings;
	}

	struct Fixture {
		FunctionSource source;
		PageStore store;

		Fixture(i32 half, Shape shape, NodeForm form) : source(ModelGrid(), half, shape, form), store(source, Defaults()) {}
	};

	u64 PatchKey(const SelectedPatch& patch) {
		return PackPageKey(patch.page) ^ (static_cast<u64>(patch.node) << 40);
	}

	const PageNode& ParentNode(const PageStore& store, const SelectedPatch& patch, f32& outNearest, const Vec3& eye) {
		const PageData* page = store.FindResident(patch.page);
		const u32 local = patch.node - NodeFirst(patch.depth);
		const u32 x = (local & ((1u << patch.depth) - 1)) / 2;
		const u32 z = (local >> patch.depth) / 2;
		const u32 depth = patch.depth - 1u;
		const PageNode& parent = page->nodes[NodeIndex(depth, x, z)];
		const TerrainGrid& grid = store.GetGrid();
		const f32 size = store.GetPageSize(patch.page.level) / static_cast<f32>(1u << depth);
		const Vec3 low(static_cast<f32>(patch.page.x) * store.GetPageSize(patch.page.level) + static_cast<f32>(x) * size,
					   grid.heightBase + static_cast<f32>(parent.lowest) * grid.heightStep,
					   static_cast<f32>(patch.page.z) * store.GetPageSize(patch.page.level) + static_cast<f32>(z) * size);
		const Vec3 high(low.x + size, grid.heightBase + static_cast<f32>(parent.highest) * grid.heightStep, low.z + size);
		const f32 dx = std::max({low.x - eye.x, eye.x - high.x, 0.0f});
		const f32 dy = std::max({low.y - eye.y, eye.y - high.y, 0.0f});
		const f32 dz = std::max({low.z - eye.z, eye.z - high.z, 0.0f});
		outNearest = std::sqrt(dx * dx + dy * dy + dz * dz);
		return parent;
	}

} // anonymous namespace

TEST(TerrainSelectionTest, DefaultViewSelectsAsTheModel) {
	Fixture terrain(8, Shape::Model, NodeForm::Model);
	ASSERT_TRUE(terrain.store.Initialize());
	const StoreViewer eye{ModelEye(), 1.0f};
	terrain.store.Finish({&eye, 1});
	PatchSelector selector;
	const u32 patches = selector.Select(terrain.store, ModelView(ModelEye(), Vec3(0.0f, 0.0f, 1.0f)));
	EXPECT_NEAR(static_cast<f64>(patches), 102.0, 4.0) << selector.GetVisited() << " nodes visited";
}

TEST(TerrainSelectionTest, FlatTerrainSelectsLargestPatches) {
	Fixture terrain(1, Shape::Level, NodeForm::Model);
	ASSERT_TRUE(terrain.store.Initialize());
	const StoreViewer eye{Vec3(100.0f, 2.0f, 100.0f), 1.0f};
	terrain.store.Finish({&eye, 1});
	PatchSelector selector;
	ASSERT_GT(selector.Select(terrain.store, ModelView(eye.position, Vec3(0.0f, 0.0f, 1.0f))), 0u);
	for (const SelectedPatch& patch : selector.GetPatches()) {
		EXPECT_LE(patch.depth, 1u) << "page " << patch.page.x << ", " << patch.page.z << " of level " << u32{patch.page.level};
	}
}

TEST(TerrainSelectionTest, RidgeGetsTheFinePatches) {
	Fixture terrain(1, Shape::Ridge, NodeForm::Model);
	ASSERT_TRUE(terrain.store.Initialize());
	const StoreViewer eye{Vec3(0.0f, 600.0f, 0.0f), 1.0f};
	terrain.store.Finish({&eye, 1});
	PatchSelector selector;
	SelectionView view = ModelView(eye.position, Vec3(0.0f, 0.0f, 1.0f));
	view.planeCount = 0;
	ASSERT_GT(selector.Select(terrain.store, view), 0u);
	u32 ridge = 0;
	u32 plain = 0;
	for (const SelectedPatch& patch : selector.GetPatches()) {
		const f32 pageSize = terrain.store.GetPageSize(patch.page.level);
		const u32 local = patch.node - NodeFirst(patch.depth);
		const f32 size = pageSize / static_cast<f32>(1u << patch.depth);
		const f32 left = static_cast<f32>(patch.page.x) * pageSize + static_cast<f32>(local & ((1u << patch.depth) - 1)) * size;
		const bool crosses = left < 60.0f && left + size > -60.0f;
		const bool far = left > 300.0f || left + size < -300.0f;
		if (crosses) {
			++ridge;
			EXPECT_LE(patch.level, 3u);
		}
		if (far) {
			++plain;
			EXPECT_GE(patch.level, 4u);
		}
	}
	EXPECT_GT(ridge, 0u);
	EXPECT_GT(plain, 0u);
}

TEST(TerrainSelectionTest, UnusablePageEmitsNoPatch) {
	FunctionSource source(ModelGrid(), 8, Shape::Model, NodeForm::Model);
	source.FailTile(0, 0);
	PageStore store(source, Defaults());
	ASSERT_TRUE(store.Initialize());
	const StoreViewer eye{ModelEye(), 1.0f};
	store.Finish({&eye, 1});
	PatchSelector selector;
	ASSERT_GT(selector.Select(store, ModelView(ModelEye(), Vec3(0.0f, 0.0f, 1.0f))), 0u);
	u32 overTheTile = 0;
	for (const SelectedPatch& patch : selector.GetPatches()) {
		u32 slot = 0;
		EXPECT_NE(store.FindResident(patch.page), nullptr);
		EXPECT_TRUE(store.GetSlot(patch.page, slot) && slot == patch.slot);
		EXPECT_FALSE(patch.page.level < 3 && (patch.page.x >> (2 - patch.page.level)) == 0 && (patch.page.z >> (2 - patch.page.level)) == 0)
			<< "page " << patch.page.x << ", " << patch.page.z << " of level " << u32{patch.page.level};
		overTheTile += patch.page.level >= 3 ? 1u : 0u;
	}
	EXPECT_GT(overTheTile, 0u);
}

TEST(TerrainSelectionTest, PatchNeverExceedsItsPage) {
	Fixture terrain(8, Shape::Model, NodeForm::Model);
	ASSERT_TRUE(terrain.store.Initialize());
	PatchSelector selector;
	const Vec3 places[3] = {ModelEye(), Vec3(-3000.0f, 500.0f, 2500.0f), Vec3(5000.0f, 80.0f, -6000.0f)};
	for (const Vec3& place : places) {
		const StoreViewer eye{place, 1.0f};
		terrain.store.Finish({&eye, 1});
		for (const Vec3& forward : {Vec3(0.0f, 0.0f, 1.0f), Vec3(1.0f, -0.5f, 0.0f).Normalized()}) {
			ASSERT_GT(selector.Select(terrain.store, ModelView(place, forward)), 0u);
			for (const SelectedPatch& patch : selector.GetPatches()) {
				EXPECT_GE(patch.level, patch.page.level);
				EXPECT_LE(patch.level, patch.page.level + 3u);
				EXPECT_EQ(patch.level, patch.page.level + 3u - patch.depth);
			}
		}
	}
}

TEST(TerrainSelectionTest, TwoFrustumsAgreeOnLevels) {
	Fixture terrain(8, Shape::Model, NodeForm::Model);
	ASSERT_TRUE(terrain.store.Initialize());
	const StoreViewer eye{ModelEye(), 1.0f};
	terrain.store.Finish({&eye, 1});
	PatchSelector selector;
	std::map<u64, u8> first;
	ASSERT_GT(selector.Select(terrain.store, ModelView(ModelEye(), Vec3(0.0f, 0.0f, 1.0f))), 0u);
	for (const SelectedPatch& patch : selector.GetPatches()) {
		first[PatchKey(patch)] = patch.level;
	}
	ASSERT_GT(selector.Select(terrain.store, ModelView(ModelEye(), Vec3(1.0f, 0.0f, 1.0f).Normalized())), 0u);
	u32 shared = 0;
	for (const SelectedPatch& patch : selector.GetPatches()) {
		const auto found = first.find(PatchKey(patch));
		if (found != first.end()) {
			EXPECT_EQ(found->second, patch.level);
			++shared;
		}
	}
	EXPECT_GT(shared, 10u);
}

TEST(TerrainSelectionTest, MaximumLevelIsHonored) {
	Fixture terrain(8, Shape::Model, NodeForm::Model);
	ASSERT_TRUE(terrain.store.Initialize());
	const StoreViewer eye{ModelEye(), 1.0f};
	terrain.store.Finish({&eye, 1});
	PatchSelector selector;
	SelectionView view = ModelView(ModelEye(), Vec3(0.0f, 0.0f, 1.0f));
	ASSERT_GT(selector.Select(terrain.store, view), 0u);
	u32 finest = 255;
	for (const SelectedPatch& patch : selector.GetPatches()) {
		finest = std::min<u32>(finest, patch.level);
	}
	ASSERT_EQ(finest, 0u);
	view.finestLevel = 2;
	ASSERT_GT(selector.Select(terrain.store, view), 0u);
	for (const SelectedPatch& patch : selector.GetPatches()) {
		EXPECT_GE(patch.level, 2u) << "page " << patch.page.x << ", " << patch.page.z << " of level " << u32{patch.page.level};
	}
}

TEST(TerrainSelectionTest, OrthographicViewUsesScale) {
	Fixture terrain(1, Shape::Model, NodeForm::Model);
	ASSERT_TRUE(terrain.store.Initialize());
	const Vec3 eye(100.0f, 800.0f, 100.0f);
	const StoreViewer viewer{eye, 1.0f};
	terrain.store.Finish({&viewer, 1});
	PatchSelector selector;
	SelectionView view = ModelView(eye, Vec3(0.0f, 0.0f, 1.0f), false);
	view.planeCount = 0;
	view.scale = 8.0f;
	const u32 perspective = selector.Select(terrain.store, view);
	view.perspective = false;
	const u32 orthographic = selector.Select(terrain.store, view);
	view.scale = 0.5f;
	const u32 coarser = selector.Select(terrain.store, view);
	EXPECT_GT(orthographic, perspective);
	EXPECT_LT(coarser, orthographic);
}

TEST(TerrainSelectionTest, ProfileBiasScalesTheError) {
	ProceduralLODView lod;
	lod.origin = Vec3(10.0f, 20.0f, 30.0f);
	lod.scale = 935.0f;
	const SelectionView plain = MakeSelectionView(lod, Vec3(), 256.0f, 2.0f, 1.0f, 0, 1.0f);
	EXPECT_EQ(plain.viewpoint, Vec3(10.0f, 20.0f, 30.0f));
	EXPECT_EQ(plain.fullDistance, 256.0f);
	EXPECT_EQ(plain.finestLevel, 0u);
	const SelectionView biased = MakeSelectionView(lod, Vec3(), 256.0f, 2.0f, 2.0f, 2, 1.0f);
	EXPECT_EQ(biased.fullDistance, 512.0f);
	EXPECT_EQ(biased.scale, 935.0f);
	EXPECT_EQ(biased.finestLevel, 2u);
	EXPECT_EQ(ScaledFullDistance(256.0f, 0.5f, 1.0f), 128.0f);
	EXPECT_EQ(ScaledFullDistance(16.0f, 0.5f, 4.0f), 32.0f);
	EXPECT_EQ(MakeSelectionView(lod, Vec3(), 16.0f, 2.0f, 1.0f, 0, 8.0f).fullDistance, 64.0f);

	Fixture terrain(8, Shape::Model, NodeForm::Model);
	ASSERT_TRUE(terrain.store.Initialize());
	const StoreViewer eye{ModelEye(), 1.0f};
	terrain.store.Finish({&eye, 1});
	PatchSelector selector;
	SelectionView view = ModelView(ModelEye(), Vec3(0.0f, 0.0f, 1.0f));
	const u32 unbiased = selector.Select(terrain.store, view);
	view.scale *= 2.0f;
	EXPECT_GT(selector.Select(terrain.store, view), unbiased);
}

TEST(TerrainSelectionTest, SameInputSameResult) {
	Fixture terrain(8, Shape::Model, NodeForm::Model);
	ASSERT_TRUE(terrain.store.Initialize());
	const StoreViewer eye{ModelEye(), 1.0f};
	terrain.store.Finish({&eye, 1});
	const SelectionView view = ModelView(ModelEye(), Vec3(0.0f, 0.0f, 1.0f));
	PatchSelector selector;
	selector.Select(terrain.store, view);
	const std::vector<SelectedPatch> once(selector.GetPatches().begin(), selector.GetPatches().end());
	PatchSelector other;
	other.Select(terrain.store, view);
	selector.Select(terrain.store, view);
	ASSERT_EQ(once.size(), other.GetPatches().size());
	ASSERT_EQ(once.size(), selector.GetPatches().size());
	for (size_t at = 0; at < once.size(); ++at) {
		EXPECT_EQ(PatchKey(once[at]), PatchKey(other.GetPatches()[at]));
		EXPECT_EQ(PatchKey(once[at]), PatchKey(selector.GetPatches()[at]));
	}
}

TEST(TerrainSelectionTest, NodesSplitOnlyInsideTheirRing) {
	Fixture terrain(8, Shape::Model, NodeForm::Model);
	ASSERT_TRUE(terrain.store.Initialize());
	const StoreViewer eye{ModelEye(), 1.0f};
	terrain.store.Finish({&eye, 1});
	PatchSelector selector;
	SelectionView view = ModelView(ModelEye(), Vec3(0.0f, 0.0f, 1.0f));
	view.scale *= 4.0f;
	view.fullDistance = 16.0f;
	ASSERT_GT(selector.Select(terrain.store, view), 0u);
	u32 checked = 0;
	for (const SelectedPatch& patch : selector.GetPatches()) {
		if (patch.depth == 0) {
			continue;
		}
		f32 nearest = 0.0f;
		ParentNode(terrain.store, patch, nearest, view.viewpoint);
		EXPECT_LT(nearest, view.fullDistance * static_cast<f32>(1u << patch.level))
			<< "level " << u32{patch.level} << " page " << patch.page.x << ", " << patch.page.z << " of level " << u32{patch.page.level};
		++checked;
	}
	EXPECT_GT(checked, 10u);
}

TEST(TerrainSelectionTest, PatchesCarryClampedAncestorErrors) {
	Fixture terrain(8, Shape::Model, NodeForm::Model);
	terrain.source.ScaleErrors(1, 1, 12.0f);
	ASSERT_TRUE(terrain.store.Initialize());
	const StoreViewer eye{ModelEye(), 1.0f};
	terrain.store.Finish({&eye, 1});
	PatchSelector selector;
	const SelectionView view = ModelView(ModelEye(), Vec3(0.0f, 0.0f, 1.0f));
	ASSERT_GT(selector.Select(terrain.store, view), 0u);
	const u32 top = terrain.store.GetTopLevel() + NODE_DEPTHS - 1;
	u32 clamped = 0;
	for (const SelectedPatch& patch : selector.GetPatches()) {
		for (u32 at = 0; at < PATCH_ANCESTORS; ++at) {
			const u32 level = patch.level + 1 + at;
			if (level > top) {
				EXPECT_EQ(patch.errors[at], NO_NODE_ERROR) << "level " << level;
				continue;
			}
			EXPECT_NE(patch.errors[at], NO_NODE_ERROR) << "level " << level;
			if (level < top && at + 1 < PATCH_ANCESTORS) {
				EXPECT_LE(patch.errors[at], patch.errors[at + 1]) << "level " << level;
			}
		}
		if (patch.depth > 0 && patch.level + 1u < top) {
			f32 nearest = 0.0f;
			const PageNode& parent = ParentNode(terrain.store, patch, nearest, view.viewpoint);
			EXPECT_EQ(patch.errors[0], std::min(parent.error, patch.errors[1]));
			clamped += parent.error > patch.errors[1] ? 1u : 0u;
		}
	}
	EXPECT_GT(clamped, 0u);
}

#endif
