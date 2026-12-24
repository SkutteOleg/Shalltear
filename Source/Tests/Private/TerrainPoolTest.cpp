#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainRenderFixture.h"

#include "Draw/Pools.h"
#include "Store/PageStore.h"

#include <cstring>
#include <map>

using namespace Shalltear;
using namespace TerrainTest;

class TerrainPoolTest : public TerrainRenderFixture {
protected:
	void Reset() {
		_terrain = {};
		SceneSystem::Terminate();
		SceneSystem::Initialize();
	}

	bool SliceMatches(u32 slot, TerrainImpl::PageKey key, const Vector<u8>& chain) {
		const u32 side = TerrainImpl::PAGE_TEXELS;
		Vector<u8> read(static_cast<size_t>(side) * side * 4, u8{0}, GetMemoryResource(MemTag::Graphics));
		RenderSystem::GetDevice()->ReadbackTexture(Runtime()->GetPools()->GetNormals(), read, 0, slot);
		const bool same = std::memcmp(read.data(), chain.data(), read.size()) == 0;
		EXPECT_TRUE(same) << "slot " << slot << " page " << key.x << ", " << key.z << " of level " << static_cast<u32>(key.level);
		return same;
	}
};

TEST_F(TerrainPoolTest, SlotsAreReused) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	MakeTerrain(scene, Shape::Model, 1);
	ASSERT_TRUE(Settle(Vec3(600.0f, 60.0f, 600.0f)));
	const TerrainImpl::PageStore& store = Runtime()->GetStore();
	std::map<u32, u64> before;
	Vector<TerrainImpl::PageKey> keys{GetMemoryResource(MemTag::Scene)};
	store.GetResidentKeys(keys);
	for (const TerrainImpl::PageKey& key : keys) {
		u32 slot = 0;
		ASSERT_TRUE(store.GetSlot(key, slot));
		before[slot] = TerrainImpl::PackPageKey(key);
	}

	ASSERT_TRUE(Settle(Vec3(-600.0f, 60.0f, -600.0f)));
	store.GetResidentKeys(keys);
	u32 reused = 0;
	for (const TerrainImpl::PageKey& key : keys) {
		u32 slot = 0;
		ASSERT_TRUE(store.GetSlot(key, slot));
		ASSERT_LT(slot, Runtime()->GetPools()->GetSlotCount());
		const auto old = before.find(slot);
		if (old == before.end() || old->second == TerrainImpl::PackPageKey(key)) {
			continue;
		}
		++reused;
		Vector<u8> chain{GetMemoryResource(MemTag::Scene)};
		FillModelNormals(ModelGrid(), key, Shape::Model, 0.0, chain);
		SliceMatches(slot, key, chain);
	}
	EXPECT_GT(reused, 4u);
}

TEST_F(TerrainPoolTest, BudgetCapsTheSlices) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	MakeTerrain(scene, Shape::Model, 1);
	ASSERT_TRUE(Settle(Vec3(0.0f, 60.0f, 0.0f)));
	EXPECT_EQ(Runtime()->GetStore().GetPageCount(), 84u);
	EXPECT_EQ(Runtime()->GetPools()->GetSlotCount(), 84u);
	Reset();

	scene = SceneSystem::CreateScene("Ground");
	MakeTerrain(scene, Shape::Model, 4);
	ASSERT_TRUE(Settle(Vec3(0.0f, 60.0f, 0.0f)));
	EXPECT_GT(Runtime()->GetStore().GetPageCount(), 1000u);
	EXPECT_EQ(Runtime()->GetPools()->GetSlotCount(), 128u);
	EXPECT_LE(Runtime()->GetStore().GetCounters().resident, 128u);
}

TEST_F(TerrainPoolTest, ResidentCopiesHaveNoTextures) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	MakeTerrain(scene, Shape::Model, 1);
	ASSERT_TRUE(Settle(Vec3(100.0f, 60.0f, 100.0f)));
	const TerrainImpl::PageStore& store = Runtime()->GetStore();
	Vector<TerrainImpl::PageKey> keys{GetMemoryResource(MemTag::Scene)};
	store.GetResidentKeys(keys);
	ASSERT_GT(keys.size(), 8u);
	for (const TerrainImpl::PageKey& key : keys) {
		const TerrainImpl::PageData* page = store.FindResident(key);
		ASSERT_NE(page, nullptr);
		EXPECT_EQ(page->heights.size(), static_cast<size_t>(TerrainImpl::PAGE_SAMPLE_COUNT));
		EXPECT_TRUE(page->normals.empty() && page->weights.empty() && page->wide.empty());
		u32 slot = 0;
		ASSERT_TRUE(store.GetSlot(key, slot));
		EXPECT_TRUE(Runtime()->GetPools()->HasTextures(slot));
	}
}

TEST_F(TerrainPoolTest, WideWeightsAreMadeOnNeed) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	MakeTerrain(scene, Shape::Model, 1);
	ASSERT_TRUE(Settle(Vec3(100.0f, 60.0f, 100.0f)));
	EXPECT_FALSE(Runtime()->GetPools()->GetWide().IsValid());
	Reset();

	_wideLevel = 0;
	scene = SceneSystem::CreateScene("Ground");
	MakeTerrain(scene, Shape::Model, 1);
	ASSERT_TRUE(Settle(Vec3(100.0f, 60.0f, 100.0f)));
	TerrainImpl::TerrainPools* pools = Runtime()->GetPools();
	ASSERT_TRUE(pools->GetWide().IsValid());
	u32 slot = 0;
	ASSERT_TRUE(Runtime()->GetStore().GetSlot(TerrainImpl::PageKey{0, 0, 0}, slot));
	Vector<u8> read(static_cast<size_t>(TerrainImpl::PAGE_TEXELS) * TerrainImpl::PAGE_TEXELS * 4, u8{0}, GetMemoryResource(MemTag::Graphics));
	RenderSystem::GetDevice()->ReadbackTexture(pools->GetWide(), read, 0, slot);
	EXPECT_TRUE(std::all_of(read.begin(), read.end(), [](u8 value) { return value == 64; }));
}

#endif
