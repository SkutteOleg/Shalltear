#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainRenderFixture.h"

#include "Draw/Pools.h"
#include "Store/PageStore.h"

using namespace Shalltear;
using namespace TerrainTest;

class TerrainDeviceLossTest : public TerrainRenderFixture {};

TEST_F(TerrainDeviceLossTest, SamePictureAfterALoss) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Model, 1);
	const Vec3 eye(300.0f, 120.0f, 200.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const ViewDesc desc = LookingDown(eye, 96.0f);
	const auto picture = [&](Vector<u8>& out) {
		for (u32 frame = 0; frame < 2; ++frame) {
			RenderSystem::SubmitView(target, desc);
			RenderSystem::RenderAll();
		}
		Vec2I size{};
		return RenderSystem::ReadbackViewTarget(target, out, size);
	};
	Vector<u8> before{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(picture(before));

	RHI::Device* device = RenderSystem::GetDevice();
	device->SimulateLoss();
	u32 missing = 0;
	const TerrainImpl::PageStore& store = Runtime()->GetStore();
	const auto untextured = [&]() {
		Vector<TerrainImpl::PageKey> keys{GetMemoryResource(MemTag::Scene)};
		store.GetResidentKeys(keys);
		u32 count = 0;
		for (const TerrainImpl::PageKey& key : keys) {
			u32 slot = 0;
			count += store.GetSlot(key, slot) && !Runtime()->GetPools()->HasTextures(slot) ? 1u : 0u;
		}
		return count;
	};
	u64 largest = 0;
	for (u32 frame = 0; frame < 120; ++frame) {
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
		missing = std::max(missing, untextured());
		const u64 before = store.GetCounters().uploads + store.GetCounters().refreshes;
		TerrainImpl::TerrainAccess::Tick(*_terrain, 1.0f / 60.0f);
		largest = std::max(largest, store.GetCounters().uploads + store.GetCounters().refreshes - before);
		if (!device->IsLost() && frame > 2 && store.GetCounters().missingTextures == 0) {
			break;
		}
	}
	ASSERT_FALSE(device->IsLost());
	EXPECT_GT(missing, 0u);
	EXPECT_GT(store.GetCounters().refreshes, 0u);
	EXPECT_LE(largest, static_cast<u64>(store.GetSettings().uploadsPerFrame));
	EXPECT_EQ(store.GetCounters().missingTextures, 0u);

	Vector<u8> after{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(picture(after));
	ASSERT_EQ(before.size(), after.size());
	u32 differing = 0;
	for (size_t at = 0; at < before.size(); ++at) {
		differing += std::abs(static_cast<i32>(before[at]) - static_cast<i32>(after[at])) > 1 ? 1u : 0u;
	}
	EXPECT_EQ(differing, 0u);
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainDeviceLossTest, UntexturedPagesReadTheirParent) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	MakeTerrain(scene, Shape::Model, 1);
	const Vec3 eye(300.0f, 120.0f, 200.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({32, 32});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const ViewDesc desc = LookingDown(eye, 96.0f);
	RHI::Device* device = RenderSystem::GetDevice();
	device->SimulateLoss();
	const TerrainImpl::PageStore& store = Runtime()->GetStore();
	TerrainImpl::TerrainPools* pools = Runtime()->GetPools();
	u32 mapped = 0;
	for (u32 frame = 0; frame < 120; ++frame) {
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
		Vector<TerrainImpl::PageKey> keys{GetMemoryResource(MemTag::Scene)};
		store.GetResidentKeys(keys);
		for (const TerrainImpl::PageKey& key : keys) {
			u32 slot = 0;
			u32 parent = 0;
			if (!store.GetSlot(key, slot) || pools->HasTextures(slot) ||
				!store.GetSlot(TerrainImpl::PageKey{key.x >> 1, key.z >> 1, static_cast<u8>(key.level + 1)}, parent) || !pools->HasTextures(parent)) {
				continue;
			}
			const TerrainImpl::GPUTerrainPage& record = pools->GetTableRecord(slot);
			EXPECT_EQ(record.dataSlice, parent);
			EXPECT_EQ(record.dataScale, 0.5f);
			EXPECT_EQ(record.dataOffsetX, static_cast<f32>((key.x & 1) * 128));
			EXPECT_EQ(record.dataOffsetZ, static_cast<f32>((key.z & 1) * 128));
			++mapped;
		}
		TerrainImpl::TerrainAccess::Tick(*_terrain, 1.0f / 60.0f);
		if (!device->IsLost() && frame > 2 && store.GetCounters().missingTextures == 0) {
			break;
		}
	}
	EXPECT_GT(mapped, 0u);
	RenderSystem::DestroyViewTarget(target);
}

#endif
