#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainFixtures.h"

#include "Shalltear/Core/Asset/AssetImporter.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Module/ModuleAPI.h"
#include "Shalltear/Core/Module/ModuleSystem.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/Time.h"
#include "Shalltear/Physics3D/CharacterController.h"
#include "Shalltear/Physics3D/Colliders.h"
#include "Shalltear/Physics3D/Physics.h"
#include "Shalltear/Physics3D/Rigidbody.h"
#include "Shalltear/Terrain.h"
#include "Shalltear/TerrainPhysics3D/TerrainCollider.h"

#include "PhysicsWorld.h"
#include "TerrainPackage.h"
#include "TerrainRuntime.h"

#include <cmath>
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

	struct SourceSpec {
		Shape shape = Shape::Model;
		i32 half = 1;
		LayerWeights layers;
		u32 tilePages = 4;
	};

	f64 Square(f64 x, f64 z, f64 low, f64 high, f64 front, f64 back) {
		return x >= low && x <= high && z >= front && z <= back ? 0.0 : 1.0;
	}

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

	class TerrainColliderTest : public ::testing::Test {
	protected:
		void SetUp() override {
			_root = MakeTerrainScratch("terrain_collider");
			_paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			_paths.user = Path((_root / "UserSettings.ini").generic_string());
			_paths.userProject = Path((_root / "UserProjectSettings.ini").generic_string());
			_jobs = std::make_unique<ScopedJobs>();
			TypeRegistry::InitializePrimitives();
			Settings::Initialize(_paths);
			ModuleSystem::Initialize();
			SceneSystem::Initialize();
			SLT_CALL_LINKED_PACKAGE(Physics3D, &_token);
			SLT_CALL_LINKED_PACKAGE(Terrain, &_token);
			SLT_CALL_LINKED_PACKAGE(TerrainPhysics3D, &_token);
			ASSERT_TRUE(GetPhysicsWorld().IsUp());
			TerrainImpl::RegisterSourceFactory(&MakeSource, this, this);
			_scene = SceneSystem::CreateScene("Ground");
		}

		void TearDown() override {
			SceneSystem::Terminate();
			TerrainImpl::UnregisterSourceFactoriesOwnedBy(this);
			for (TerrainAsset* asset : _assets) {
				Delete(asset);
			}
			for (TerrainLayer* layer : _layerAssets) {
				Delete(layer);
			}
			TerrainImpl::ShutdownPackage();
			AssetImporterRegistry::UnregisterOwnedBy(&_token);
			FrameStages::UnregisterOwnedBy(&_token);
			ModuleSystem::Terminate();
			Settings::Terminate();
			_jobs.reset();
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		static TerrainImpl::IPageSource* MakeSource(const TerrainAsset& asset, void* user) {
			auto* self = static_cast<TerrainColliderTest*>(user);
			for (size_t at = 0; at < self->_assets.size(); ++at) {
				if (self->_assets[at] != &asset) {
					continue;
				}
				const SourceSpec& spec = self->_specs[at];
				auto* source = New<FunctionSource>(MemTag::Scene, ModelGrid(spec.tilePages), spec.half, spec.shape, NodeForm::Model);
				source->SetNormals(false, 0.0);
				if (spec.layers) {
					source->SetLayers(spec.layers, 1);
				}
				return source;
			}
			return nullptr;
		}

		Handle<TerrainCollider> MakeGround(const SourceSpec& spec) {
			TerrainAsset* asset = New<TerrainAsset>(MemTag::Asset);
			const TerrainImpl::TerrainGrid grid = ModelGrid(spec.tilePages);
			asset->spacing = grid.spacing;
			asset->heightBase = grid.heightBase;
			asset->heightStep = grid.heightStep;
			asset->tilePages = spec.tilePages;
			for (i32 z = -spec.half; z < spec.half; ++z) {
				for (i32 x = -spec.half; x < spec.half; ++x) {
					asset->SetTile(x, z, Guid{static_cast<u64>(x + 100), static_cast<u64>(z + 100)});
				}
			}
			if (spec.layers) {
				TerrainLayer* layer = New<TerrainLayer>(MemTag::Asset);
				_layerAssets.push_back(layer);
				asset->layers.push_back(Handle<TerrainLayer>(layer));
			}
			_assets.push_back(asset);
			_specs.push_back(spec);
			Handle<SceneObject> object = SceneSystem::CreateObject("Terrain", _scene);
			Handle<Terrain> terrain = object->AddComponent<Terrain>();
			terrain->SetAsset(Handle<TerrainAsset>(asset));
			Handle<TerrainCollider> collider = object->AddComponent<TerrainCollider>();
			SceneSystem::EndFrame();
			return collider;
		}

		Handle<SceneObject> MakeViewer(const Vec3& position) {
			Handle<SceneObject> object = SceneSystem::CreateObject("Viewer", _scene);
			object->SetWorldPosition(position);
			object->AddComponent<TerrainViewer>();
			return object;
		}

		Handle<SceneObject> MakeBall(const Vec3& position, f32 radius) {
			Handle<SceneObject> object = SceneSystem::CreateObject("Ball", _scene);
			object->SetWorldPosition(position);
			object->AddComponent<Rigidbody>();
			object->AddComponent<SphereCollider>()->SetRadius(radius);
			return object;
		}

		static Terrain& TerrainOf(Handle<TerrainCollider> collider) {
			return *collider->GetOwner()->GetComponent<Terrain>().Get();
		}

		static FrameTime Clock() {
			FrameTime clock;
			clock.deltaTime = STEP;
			clock.unscaledDeltaTime = STEP;
			clock.fixedDeltaTime = STEP;
			clock.maximumDeltaTime = 1000.0f;
			return clock;
		}

		static void Frames(u32 count) {
			Time::FrameScope clock{Clock()};
			FrameStageArgs args;
			for (u32 frame = 0; frame < count; ++frame) {
				FrameStages::Run(FrameStage::FixedUpdate, args);
				FrameStages::Run(FrameStage::EndFrame, args);
			}
		}

		static bool FramesUntil(u32 minimum, const std::function<bool()>& done) {
			const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(20);
			for (u32 frame = 0; frame < minimum || std::chrono::steady_clock::now() < limit; ++frame) {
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
		std::vector<TerrainAsset*> _assets;
		std::vector<SourceSpec> _specs;
		std::vector<TerrainLayer*> _layerAssets;
		std::unique_ptr<ScopedJobs> _jobs;
		char _token = 0;
	};

} // anonymous namespace

TEST_F(TerrainColliderTest, FieldHeightsAreTheSamples) {
	Handle<TerrainCollider> collider = MakeGround(SourceSpec{Shape::Model, 1});
	MakeViewer(Vec3(100.0f, 0.0f, 100.0f));
	Frames(1);
	ASSERT_GT(collider->GetFieldCount(), 0u);

	const TerrainImpl::TerrainGrid grid = ModelGrid();
	std::vector<u16> heights(static_cast<size_t>(TERRAIN_PAGE_SAMPLES) * TERRAIN_PAGE_SAMPLES);
	std::vector<u8> surface(static_cast<size_t>(TERRAIN_PAGE_CELLS) * TERRAIN_PAGE_CELLS);
	u32 fields = 0;
	u32 wrong = 0;
	for (u32 id = 1; id < 256; ++id) {
		HeightFieldLayout layout;
		if (!collider->GetFieldLayout(id, layout)) {
			continue;
		}
		++fields;
		const i32 pageX = static_cast<i32>(std::floor(layout.position.x / 256.0f));
		const i32 pageZ = static_cast<i32>(std::floor(layout.position.z / 256.0f));
		ASSERT_TRUE(TerrainOf(collider).CopyPage(pageX, pageZ, heights, surface));
		for (u32 z = 0; z < TERRAIN_PAGE_SAMPLES; ++z) {
			for (u32 x = 0; x < TERRAIN_PAGE_SAMPLES; ++x) {
				f32 height = 0.0f;
				ASSERT_TRUE(collider->GetFieldHeight(id, x, z, height));
				const f32 expected = grid.heightBase + static_cast<f32>(heights[z * TERRAIN_PAGE_SAMPLES + x]) * grid.heightStep;
				wrong += std::abs(height - expected) > 1e-4f ? 1u : 0u;
			}
		}
	}
	EXPECT_EQ(fields, collider->GetFieldCount());
	EXPECT_EQ(wrong, 0u);
}

TEST_F(TerrainColliderTest, ContactIsAtTheQueriedHeight) {
	Handle<TerrainCollider> collider = MakeGround(SourceSpec{Shape::Model, 1});
	MakeViewer(Vec3(60.0f, 0.0f, 60.0f));
	Frames(1);
	Terrain& terrain = TerrainOf(collider);

	f32 twist = 0.0f;
	i32 cellX = 0;
	i32 cellZ = 0;
	for (i32 z = 40; z < 80; ++z) {
		for (i32 x = 40; x < 80; ++x) {
			f32 h00 = 0.0f;
			f32 h10 = 0.0f;
			f32 h01 = 0.0f;
			f32 h11 = 0.0f;
			ASSERT_TRUE(terrain.SampleHeight(Vec3(static_cast<f32>(x), 0.0f, static_cast<f32>(z)), h00));
			ASSERT_TRUE(terrain.SampleHeight(Vec3(static_cast<f32>(x + 1), 0.0f, static_cast<f32>(z)), h10));
			ASSERT_TRUE(terrain.SampleHeight(Vec3(static_cast<f32>(x), 0.0f, static_cast<f32>(z + 1)), h01));
			ASSERT_TRUE(terrain.SampleHeight(Vec3(static_cast<f32>(x + 1), 0.0f, static_cast<f32>(z + 1)), h11));
			if (std::abs(h00 + h11 - h10 - h01) > twist) {
				twist = std::abs(h00 + h11 - h10 - h01);
				cellX = x;
				cellZ = z;
			}
		}
	}
	ASSERT_GT(twist, 0.05f);

	constexpr f32 RADIUS = 0.05f;
	const Vec3 point(static_cast<f32>(cellX) + 0.3f, 0.0f, static_cast<f32>(cellZ) + 0.3f);
	TerrainSample sample;
	ASSERT_TRUE(terrain.Sample(point, sample));
	Handle<SceneObject> ball = MakeBall(Vec3(point.x, sample.height + 0.5f, point.z), RADIUS);
	Rigidbody* body = ball->GetComponent<Rigidbody>().Get();
	body->SetFreezePositionX(true);
	body->SetFreezePositionZ(true);
	body->SetFreezeRotationX(true);
	body->SetFreezeRotationY(true);
	body->SetFreezeRotationZ(true);
	Frames(120);
	EXPECT_NEAR(ball->GetWorldPosition().y, sample.height + RADIUS / sample.normal.y, 0.005f);
}

TEST_F(TerrainColliderTest, RayHitsWhereTheQueryHits) {
	Handle<TerrainCollider> collider = MakeGround(SourceSpec{Shape::Model, 1});
	MakeViewer(Vec3(100.0f, 0.0f, 100.0f));
	Frames(1);
	Terrain& terrain = TerrainOf(collider);

	const Ray rays[] = {
		Ray{Vec3(90.5f, 400.0f, 110.25f), Vec3(0.0f, -1.0f, 0.0f)},
		Ray{Vec3(20.0f, 300.0f, 30.0f), Vec3(0.3f, -1.0f, 0.2f).Normalized()},
		Ray{Vec3(150.0f, 250.0f, 60.0f), Vec3(-0.5f, -1.0f, 0.4f).Normalized()},
		Ray{Vec3(-20.0f, 200.0f, 120.0f), Vec3(0.8f, -0.6f, 0.0f).Normalized()},
	};
	for (const Ray& ray : rays) {
		TerrainHit expected;
		ASSERT_TRUE(terrain.Raycast(ray, 1000.0f, expected));
		RaycastHit hit;
		ASSERT_TRUE(Physics::Raycast(ray, hit, 1000.0f));
		EXPECT_LT((hit.point - expected.point).Length(), 0.01f);
		EXPECT_EQ(hit.collider.Get(), static_cast<Collider*>(collider.Get()));
	}
}

TEST_F(TerrainColliderTest, FieldsFollowAViewer) {
	Handle<TerrainCollider> collider = MakeGround(SourceSpec{Shape::Model, 2});
	Handle<SceneObject> viewer = MakeViewer(Vec3(100.0f, 0.0f, 100.0f));
	Frames(1);
	const Vec3 first(100.0f, 0.0f, 100.0f);
	const Vec3 second(1500.0f, 0.0f, 1500.0f);
	EXPECT_TRUE(collider->IsLoadedAt(first));
	EXPECT_FALSE(collider->IsLoadedAt(second));

	viewer->SetWorldPosition(second);
	EXPECT_TRUE(FramesUntil(0, [&] { return collider->IsLoadedAt(second); }));
	EXPECT_TRUE(FramesUntil(0, [&] { return !collider->IsLoadedAt(first); }));
	EXPECT_TRUE(collider->IsLoadedAt(second));
	EXPECT_LE(collider->GetFieldCount(), 16u);
}

TEST_F(TerrainColliderTest, EverythingModeHasEachPage) {
	SourceSpec spec{Shape::Model, 1};
	spec.tilePages = 1;
	Handle<TerrainCollider> collider = MakeGround(spec);
	collider->SetMode(TerrainCollisionMode::Everything);
	Frames(1);
	EXPECT_EQ(collider->GetFieldCount(), 4u);
	EXPECT_TRUE(collider->IsLoadedAt(Vec3(-200.0f, 0.0f, -200.0f)));
	EXPECT_TRUE(collider->IsLoadedAt(Vec3(200.0f, 0.0f, 200.0f)));
	EXPECT_FALSE(collider->IsLoadedAt(Vec3(300.0f, 0.0f, 0.0f)));
	EXPECT_EQ(TerrainOf(collider).GetCollisionDistance(), 0.0f);
}

TEST_F(TerrainColliderTest, RunsWithNoDevice) {
	ASSERT_EQ(RenderSystem::GetDevice(), nullptr);
	Handle<TerrainCollider> collider = MakeGround(SourceSpec{Shape::Level, 1});
	MakeViewer(Vec3(10.0f, 0.0f, 10.0f));
	Handle<SceneObject> ball = MakeBall(Vec3(10.0f, 3.0f, 10.0f), 0.5f);
	Frames(150);
	f32 ground = 0.0f;
	ASSERT_TRUE(TerrainOf(collider).SampleHeight(Vec3(10.0f, 0.0f, 10.0f), ground));
	EXPECT_NEAR(ball->GetWorldPosition().y, ground + 0.5f, 0.02f);
}

TEST_F(TerrainColliderTest, ControllerCrossesPagesIntoAHole) {
	SourceSpec spec{Shape::Level, 1};
	spec.layers = [](f64 x, f64 z, std::span<f64> weights) {
		weights[0] = 1.0;
		return Square(x, z, 260.0, 270.0, -6.0, 6.0);
	};
	Handle<TerrainCollider> collider = MakeGround(spec);
	f32 ground = 0.0f;

	Handle<SceneObject> hero = SceneSystem::CreateObject("Hero", _scene);
	hero->SetWorldPosition(Vec3(248.0f, 3.0f, 0.0f));
	hero->AddComponent<TerrainViewer>();
	Handle<CharacterController> controller = hero->AddComponent<CharacterController>();
	Frames(1);
	ASSERT_TRUE(TerrainOf(collider).SampleHeight(Vec3(248.0f, 0.0f, 0.0f), ground));

	auto walk = [&](const Vec3& speed, u32 frames) {
		for (u32 frame = 0; frame < frames; ++frame) {
			Time::FrameScope clock{Clock()};
			controller->SimpleMove(speed);
			Frames(1);
		}
	};
	walk(Vec3(0.0f, 0.0f, 0.0f), 90);
	ASSERT_TRUE(controller->IsGrounded());
	const f32 rest = hero->GetWorldPosition().y;
	EXPECT_LT(rest, ground + 1.2f);

	walk(Vec3(4.0f, 0.0f, 0.0f), 135);
	EXPECT_GT(hero->GetWorldPosition().x, 256.5f);
	EXPECT_LT(hero->GetWorldPosition().x, 259.0f);
	EXPECT_TRUE(controller->IsGrounded());
	EXPECT_NEAR(hero->GetWorldPosition().y, rest, 0.01f);

	walk(Vec3(4.0f, 0.0f, 0.0f), 60);
	walk(Vec3(0.0f, 0.0f, 0.0f), 90);
	EXPECT_LT(hero->GetWorldPosition().y, ground - 2.0f);
}

#endif
