#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainFixtures.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Asset/AssetImporter.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Module/ModuleAPI.h"
#include "Shalltear/Core/Module/ModuleSystem.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/Prefab.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/Time.h"
#include "Shalltear/Physics3D/Colliders.h"
#include "Shalltear/Physics3D/Physics.h"
#include "Shalltear/Physics3D/Rigidbody.h"
#include "Shalltear/Terrain.h"
#include "Shalltear/TerrainPhysics3D/TerrainCollider.h"

#include "PhysicsWorld.h"
#include "TerrainPackage.h"
#include "TerrainRuntime.h"

#include <chrono>
#include <functional>
#include <memory>
#include <vector>

SLT_DECLARE_LINKED_PACKAGE(Physics3D)
SLT_DECLARE_LINKED_PACKAGE(Terrain)
SLT_DECLARE_LINKED_PACKAGE(TerrainPhysics3D)

using namespace Shalltear;
using namespace TerrainTest;

namespace {

	constexpr f32 STEP = 1.0f / 60.0f;

	class ScopedJobs {
	public:
		ScopedJobs() : _owns(JobSystem::GetWorkerCount() == 0) {
			if (_owns) {
				JobSystem::Initialize();
			}
		}
		~ScopedJobs() {
			if (_owns) {
				JobSystem::Terminate();
			}
		}
	private:
		bool _owns = false;
	};

	class TerrainTreeColliderTest : public ::testing::Test {
	protected:
		void SetUp() override {
			_root = MakeTerrainScratch("terrain_tree_collider");
			_paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			_paths.user = Path((_root / "UserSettings.ini").generic_string());
			_paths.userProject = Path((_root / "UserProjectSettings.ini").generic_string());
			_jobs = std::make_unique<ScopedJobs>();
			TypeRegistry::InitializePrimitives();
			FileSystem::Mount("project", Path(_root.generic_string()));
			Settings::Initialize(_paths);
			AssetDatabase::Initialize();
			ModuleSystem::Initialize();
			SceneSystem::Initialize();
			SLT_CALL_LINKED_PACKAGE(Physics3D, &_token);
			SLT_CALL_LINKED_PACKAGE(Terrain, &_token);
			SLT_CALL_LINKED_PACKAGE(TerrainPhysics3D, &_token);
			ASSERT_TRUE(GetPhysicsWorld().IsUp());
			TerrainImpl::RegisterSourceFactory(&MakeSource, this, this);
			_scene = SceneSystem::CreateScene("Grove");
		}

		void TearDown() override {
			SceneSystem::Terminate();
			TerrainImpl::UnregisterSourceFactoriesOwnedBy(this);
			if (_asset) {
				Delete(_asset);
				_asset = nullptr;
			}
			TerrainImpl::ShutdownPackage();
			AssetImporterRegistry::UnregisterOwnedBy(&_token);
			FrameStages::UnregisterOwnedBy(&_token);
			ModuleSystem::Terminate();
			AssetDatabase::CollectGarbage();
			AssetDatabase::Terminate();
			Settings::Terminate();
			FileSystem::Unmount("project");
			_jobs.reset();
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		static TerrainImpl::IPageSource* MakeSource(const TerrainAsset&, void* user) {
			auto* self = static_cast<TerrainTreeColliderTest*>(user);
			auto* source = New<FunctionSource>(MemTag::Scene, ModelGrid(), 1, Shape::Level, NodeForm::Model);
			source->SetNormals(false, 0.0);
			source->SetTrees(self->_trees);
			return source;
		}

		Guid MakePost() {
			Handle<SceneObject> root = SceneSystem::CreateObject("Post", _scene);
			Handle<BoxCollider> box = root->AddComponent<BoxCollider>();
			box->SetSize(Vec3(1.0f, 4.0f, 1.0f));
			box->SetCenter(Vec3(0.0f, 2.0f, 0.0f));
			const Guid saved = SceneSystem::SavePrefab(root, Path("project://Post.prefab"));
			SceneSystem::Destroy(root);
			return saved;
		}

		Handle<TerrainCollider> MakeGround(const Guid& prefab) {
			_asset = New<TerrainAsset>(MemTag::Asset);
			const TerrainImpl::TerrainGrid grid = ModelGrid();
			_asset->spacing = grid.spacing;
			_asset->heightBase = grid.heightBase;
			_asset->heightStep = grid.heightStep;
			_asset->tilePages = grid.tilePages;
			for (i32 z = -1; z < 1; ++z) {
				for (i32 x = -1; x < 1; ++x) {
					_asset->SetTile(x, z, Guid{static_cast<u64>(x + 100), static_cast<u64>(z + 100)});
				}
			}
			TerrainTreeKind& kind = _asset->trees.emplace_back();
			kind.prefab = Handle<PrefabAsset>(static_cast<PrefabAsset*>(AssetDatabase::LoadAssetByGuid(prefab)));
			Handle<SceneObject> object = SceneSystem::CreateObject("Terrain", _scene);
			Handle<Terrain> terrain = object->AddComponent<Terrain>();
			terrain->SetAsset(Handle<TerrainAsset>(_asset));
			Handle<TerrainCollider> collider = object->AddComponent<TerrainCollider>();
			SceneSystem::EndFrame();
			Handle<SceneObject> viewer = SceneSystem::CreateObject("Viewer", _scene);
			viewer->SetWorldPosition(Vec3(10.0f, 0.0f, 10.0f));
			viewer->AddComponent<TerrainViewer>();
			_viewer = viewer;
			return collider;
		}

		Handle<SceneObject> MakeBall(const Vec3& position) {
			Handle<SceneObject> object = SceneSystem::CreateObject("Ball", _scene);
			object->SetWorldPosition(position);
			object->AddComponent<Rigidbody>();
			object->AddComponent<SphereCollider>()->SetRadius(0.5f);
			return object;
		}

		static Terrain& TerrainOf(Handle<TerrainCollider> collider) {
			return *collider->GetOwner()->GetComponent<Terrain>().Get();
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
			}
			return done();
		}

		std::filesystem::path _root;
		SettingsPaths _paths;
		Handle<Scene> _scene;
		TerrainAsset* _asset = nullptr;
		Handle<SceneObject> _viewer;
		std::vector<FixtureTree> _trees;
		std::unique_ptr<ScopedJobs> _jobs;
		char _token = 0;
	};

} // anonymous namespace

TEST_F(TerrainTreeColliderTest, BodyRestsOnATree) {
	const Guid post = MakePost();
	ASSERT_TRUE(post.IsValid());
	_trees = {FixtureTree{0, 10.5, 10.5}, FixtureTree{0, 20.5, 10.5, 1.0f, 2.0f}};
	Handle<TerrainCollider> collider = MakeGround(post);
	ASSERT_TRUE(FramesUntil([&] { return collider->GetTreeColliderCount() == 2; }));
	Handle<SceneObject> low = MakeBall(Vec3(10.5f, 10.0f, 10.5f));
	Handle<SceneObject> high = MakeBall(Vec3(20.5f, 14.0f, 10.5f));
	Handle<SceneObject> open = MakeBall(Vec3(30.5f, 10.0f, 10.5f));
	Frames(180);
	EXPECT_NEAR(low->GetWorldPosition().y, 4.5f, 0.05f);
	EXPECT_NEAR(high->GetWorldPosition().y, 8.5f, 0.05f);
	EXPECT_NEAR(open->GetWorldPosition().y, 0.5f, 0.05f);
	EXPECT_EQ(collider->GetPrototypeShapesCount(), 2u);
}

TEST_F(TerrainTreeColliderTest, HiddenTreeHasNoCollider) {
	_trees = {FixtureTree{0, 10.5, 10.5}};
	Handle<TerrainCollider> collider = MakeGround(MakePost());
	ASSERT_TRUE(FramesUntil([&] { return collider->GetTreeColliderCount() == 1; }));
	Vector<TerrainTree> found{GetMemoryResource(MemTag::Scene)};
	TerrainOf(collider).FindTrees(Vec3(10.5f, 0.0f, 10.5f), 1.0f, found);
	ASSERT_EQ(found.size(), 1u);
	ASSERT_TRUE(TerrainOf(collider).SetTreeHidden(found[0].id, true));
	Frames(2);
	EXPECT_EQ(collider->GetTreeColliderCount(), 0u);
	Handle<SceneObject> ball = MakeBall(Vec3(10.5f, 10.0f, 10.5f));
	Frames(180);
	EXPECT_NEAR(ball->GetWorldPosition().y, 0.5f, 0.05f);
	ASSERT_TRUE(TerrainOf(collider).SetTreeHidden(found[0].id, false));
	Frames(2);
	EXPECT_EQ(collider->GetTreeColliderCount(), 1u);
}

TEST_F(TerrainTreeColliderTest, CollidersFollowTheSetting) {
	_trees = {FixtureTree{0, 10.5, 10.5}};
	Handle<TerrainCollider> collider = MakeGround(MakePost());
	ASSERT_TRUE(FramesUntil([&] { return collider->GetTreeColliderCount() == 1; }));
	collider->SetTreeColliders(false);
	Frames(2);
	EXPECT_EQ(collider->GetTreeColliderCount(), 0u);
	EXPECT_EQ(collider->GetPrototypeShapesCount(), 0u);
	collider->SetTreeColliders(true);
	Frames(2);
	EXPECT_EQ(collider->GetTreeColliderCount(), 1u);
	const u64 before = TerrainOf(collider).GetTreeRevision();
	Frames(5);
	EXPECT_EQ(TerrainOf(collider).GetTreeRevision(), before);
	EXPECT_EQ(collider->GetTreeColliderCount(), 1u);
}

TEST_F(TerrainTreeColliderTest, TreesFollowAMovingViewer) {
	_trees = {FixtureTree{0, 10.5, 10.5}, FixtureTree{0, 700.5, 700.5}};
	Handle<TerrainCollider> collider = MakeGround(MakePost());
	ASSERT_TRUE(FramesUntil([&] { return collider->GetTreeColliderCount() == 1; }));
	RaycastHit hit;
	ASSERT_TRUE(Physics::Raycast(Ray(Vec3(10.5f, 20.0f, 10.5f), Vec3(0.0f, -1.0f, 0.0f)), hit));
	EXPECT_NEAR(hit.point.y, 4.0f, 0.02f);
	_viewer->SetWorldPosition(Vec3(700.0f, 0.0f, 700.0f));
	ASSERT_TRUE(FramesUntil([&] { return collider->IsLoadedAt(Vec3(700.5f, 0.0f, 700.5f)) && !collider->IsLoadedAt(Vec3(10.5f, 0.0f, 10.5f)); }));
	Frames(2);
	EXPECT_EQ(collider->GetTreeColliderCount(), 1u);
	ASSERT_TRUE(Physics::Raycast(Ray(Vec3(700.5f, 20.0f, 700.5f), Vec3(0.0f, -1.0f, 0.0f)), hit));
	EXPECT_NEAR(hit.point.y, 4.0f, 0.02f);
}

TEST_F(TerrainTreeColliderTest, EverythingModeHasEachTree) {
	_trees = {FixtureTree{0, 10.5, 10.5}, FixtureTree{0, -900.5, -900.5}};
	Handle<TerrainCollider> collider = MakeGround(MakePost());
	SceneSystem::Destroy(_viewer);
	collider->SetMode(TerrainCollisionMode::Everything);
	ASSERT_TRUE(FramesUntil([&] { return collider->GetTreeColliderCount() == 2; }));
	EXPECT_TRUE(TerrainOf(collider).GetLoadAllTrees());
	RaycastHit hit;
	ASSERT_TRUE(Physics::Raycast(Ray(Vec3(-900.5f, 20.0f, -900.5f), Vec3(0.0f, -1.0f, 0.0f)), hit));
	EXPECT_NEAR(hit.point.y, 4.0f, 0.02f);
	collider->SetMode(TerrainCollisionMode::AroundViewers);
	Frames(2);
	EXPECT_FALSE(TerrainOf(collider).GetLoadAllTrees());
}

TEST_F(TerrainTreeColliderTest, CollidersIgnoreTreeDistance) {
	_trees = {FixtureTree{0, 10.5, 10.5}};
	Handle<TerrainCollider> collider = MakeGround(MakePost());
	TerrainOf(collider).SetTreeDistance(0.0f);
	ASSERT_TRUE(FramesUntil([&] { return collider->GetTreeColliderCount() == 1; }));
	EXPECT_FALSE(TerrainOf(collider).GetLoadAllTrees());
}

#endif
