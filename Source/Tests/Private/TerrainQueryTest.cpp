#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainFixtures.h"

#include "Shalltear/Core/Asset/AssetImporter.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Module/ModuleAPI.h"
#include "Shalltear/Core/Module/ModuleSystem.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Terrain.h"

#include "TerrainPackage.h"
#include "TerrainRuntime.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <thread>
#include <vector>

SLT_DECLARE_LINKED_PACKAGE(Terrain)

using namespace Shalltear;
using namespace TerrainTest;

namespace {

	struct SourceSpec {
		Shape shape = Shape::Model;
		i32 half = 1;
		LayerWeights layers;
		u32 layerCount = 1;
		u32 tilePages = 4;
		std::vector<TerrainImpl::TileCoord> dropped;
	};

	f64 SurfaceAt(Shape shape, u32 level, f64 x, f64 z) {
		const TerrainImpl::TerrainGrid grid = ModelGrid();
		const f64 cell = static_cast<f64>(grid.spacing) * std::ldexp(1.0, static_cast<i32>(level));
		const f64 x0 = std::floor(x / cell) * cell;
		const f64 z0 = std::floor(z / cell) * cell;
		const auto sample = [&](f64 sx, f64 sz) {
			return static_cast<f32>(grid.heightBase + static_cast<f64>(Quantize(grid, ShapeHeight(shape, ModelFactorsX(sx), ModelFactorsZ(sz)))) * grid.heightStep);
		};
		return TerrainImpl::CellHeight(sample(x0, z0), sample(x0 + cell, z0), sample(x0, z0 + cell), sample(x0 + cell, z0 + cell),
									   static_cast<f32>((x - x0) / cell), static_cast<f32>((z - z0) / cell));
	}

	Vec3 NormalAt(Shape shape, f64 x, f64 z) {
		const TerrainImpl::TerrainGrid grid = ModelGrid();
		const f64 x0 = std::floor(x);
		const f64 z0 = std::floor(z);
		const auto sample = [&](f64 sx, f64 sz) {
			return static_cast<f32>(grid.heightBase + static_cast<f64>(Quantize(grid, ShapeHeight(shape, ModelFactorsX(sx), ModelFactorsZ(sz)))) * grid.heightStep);
		};
		const f32 h00 = sample(x0, z0);
		const f32 h10 = sample(x0 + 1.0, z0);
		const f32 h01 = sample(x0, z0 + 1.0);
		const f32 h11 = sample(x0 + 1.0, z0 + 1.0);
		const bool upper = (x - x0) + (z - z0) > 1.0;
		return Vec3(-(upper ? h11 - h01 : h10 - h00), grid.spacing, -(upper ? h11 - h10 : h01 - h00)).Normalized();
	}

	f64 Square(f64 x, f64 z, f64 low, f64 high, f64 front, f64 back) {
		return x >= low && x <= high && z >= front && z <= back ? 0.0 : 1.0;
	}

	class RegionRecorder : public Object {
	public:
		~RegionRecorder() override { EventBus::GetGlobal().UnsubscribeAll(GetInstanceId()); }

		void Subscribe() {
			TerrainEvents::RegionLoaded.Subscribe(EventBus::GetGlobal(), Handle<RegionRecorder>(this), &RegionRecorder::OnLoaded);
			TerrainEvents::RegionUnloaded.Subscribe(EventBus::GetGlobal(), Handle<RegionRecorder>(this), &RegionRecorder::OnUnloaded);
		}

		void OnLoaded(const TerrainRegionEvent& event) { loaded.push_back(event); }
		void OnUnloaded(const TerrainRegionEvent& event) { unloaded.push_back(event); }

		std::vector<TerrainRegionEvent> loaded;
		std::vector<TerrainRegionEvent> unloaded;
	};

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

	class TerrainQueryTest : public ::testing::Test {
	protected:
		void SetUp() override {
			_root = MakeTerrainScratch("terrain_query");
			_paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			_paths.user = Path((_root / "UserSettings.ini").generic_string());
			_paths.userProject = Path((_root / "UserProjectSettings.ini").generic_string());
			TypeRegistry::InitializePrimitives();
			Settings::Initialize(_paths);
			ModuleSystem::Initialize();
			SLT_CALL_LINKED_PACKAGE(Terrain, &_token);
			SceneSystem::Initialize();
			TerrainImpl::RegisterSourceFactory(&MakeSource, this, this);
			_scene = SceneSystem::CreateScene("Ground");
		}

		void TearDown() override {
			if (_stalled) {
				_stalled->StallLevelZero(false);
			}
			SceneSystem::Terminate();
			_jobs.reset();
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
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		static TerrainImpl::IPageSource* MakeSource(const TerrainAsset& asset, void* user) {
			auto* self = static_cast<TerrainQueryTest*>(user);
			for (size_t at = 0; at < self->_assets.size(); ++at) {
				if (self->_assets[at] != &asset) {
					continue;
				}
				const SourceSpec& spec = self->_specs[at];
				auto* source = New<FunctionSource>(MemTag::Scene, ModelGrid(spec.tilePages), spec.half, spec.shape, NodeForm::Model);
				for (const TerrainImpl::TileCoord& tile : spec.dropped) {
					source->DropTile(tile.x, tile.z);
				}
				source->SetNormals(false, 0.0);
				if (spec.layers) {
					source->SetLayers(spec.layers, spec.layerCount);
				}
				self->_sources[at] = source;
				return source;
			}
			return nullptr;
		}

		Handle<Terrain> MakeTerrain(const SourceSpec& spec, const Vec3& position = {}, u32 layers = 0) {
			TerrainAsset* asset = New<TerrainAsset>(MemTag::Asset);
			for (u32 at = 0; at < layers; ++at) {
				TerrainLayer* layer = New<TerrainLayer>(MemTag::Asset);
				_layerAssets.push_back(layer);
				asset->layers.push_back(Handle<TerrainLayer>(layer));
			}
			_assets.push_back(asset);
			_specs.push_back(spec);
			_sources.push_back(nullptr);
			Handle<SceneObject> object = SceneSystem::CreateObject("Terrain", _scene);
			object->SetLocalPosition(position);
			Handle<Terrain> terrain = object->AddComponent<Terrain>();
			terrain->SetAsset(Handle<TerrainAsset>(asset));
			SceneSystem::EndFrame();
			return terrain;
		}

		static void Tick(Terrain& terrain, f32 deltaSeconds = 0.0f) { TerrainImpl::TerrainAccess::Tick(terrain, deltaSeconds); }

		std::filesystem::path _root;
		SettingsPaths _paths;
		Handle<Scene> _scene;
		std::vector<TerrainAsset*> _assets;
		std::vector<SourceSpec> _specs;
		std::vector<FunctionSource*> _sources;
		std::vector<TerrainLayer*> _layerAssets;
		FunctionSource* _stalled = nullptr;
		std::unique_ptr<ScopedJobs> _jobs;
		char _token = 0;
	};

} // anonymous namespace

TEST_F(TerrainQueryTest, HeightIsOnTheTriangle) {
	const Vec3 offset(300.0f, 25.0f, -200.0f);
	Handle<Terrain> terrain = MakeTerrain(SourceSpec{Shape::Model, 1}, offset);
	ASSERT_TRUE(terrain->LoadRegion(offset + Vec3(100.0f, 0.0f, 100.0f), 40.0f));

	u32 near = 0;
	u32 far = 0;
	for (u32 at = 0; at < 64; ++at) {
		const f64 x = 80.0 + at * 0.613;
		const f64 z = 90.0 + at * 0.377;
		const Vec3 world = offset + Vec3(static_cast<f32>(x), 0.0f, static_cast<f32>(z));
		f32 height = 0.0f;
		ASSERT_TRUE(terrain->SampleHeight(world, height));
		EXPECT_NEAR(height, offset.y + SurfaceAt(Shape::Model, 0, x, z), 2e-3) << x << ", " << z;
		TerrainSample sample;
		ASSERT_TRUE(terrain->Sample(world, sample));
		EXPECT_EQ(sample.height, height);
		const Vec3 local = world - offset;
		const Vec3 normal = NormalAt(Shape::Model, local.x, local.z);
		EXPECT_NEAR(sample.normal.x, normal.x, 1e-5f) << x << ", " << z;
		EXPECT_NEAR(sample.normal.z, normal.z, 1e-5f) << x << ", " << z;
		const bool upper = (x - std::floor(x)) + (z - std::floor(z)) > 1.0;
		far += upper ? 1u : 0u;
		near += upper ? 0u : 1u;
	}
	EXPECT_GT(near, 8u);
	EXPECT_GT(far, 8u);

	TerrainSample sample;
	EXPECT_FALSE(terrain->Sample(offset + Vec3(2000.0f, 0.0f, 0.0f), sample));
	EXPECT_FALSE(terrain->Sample(Vec3(std::nanf(""), 0.0f, 0.0f), sample));
}

TEST_F(TerrainQueryTest, NormalOfAKnownSlope) {
	Handle<Terrain> terrain = MakeTerrain(SourceSpec{Shape::Slope, 1});
	ASSERT_TRUE(terrain->LoadRegion(Vec3(100.0f, 0.0f, 50.0f), 10.0f));
	const Vec3 expected = Vec3(-0.3f, 1.0f, -0.15f).Normalized();
	for (const Vec3& point : {Vec3(100.25f, 0.0f, 50.25f), Vec3(100.75f, 0.0f, 50.75f)}) {
		TerrainSample sample;
		ASSERT_TRUE(terrain->Sample(point, sample));
		EXPECT_EQ(sample.level, 0);
		EXPECT_NEAR(sample.normal.x, expected.x, 0.02f);
		EXPECT_NEAR(sample.normal.y, expected.y, 0.02f);
		EXPECT_NEAR(sample.normal.z, expected.z, 0.02f);
		EXPECT_NEAR(sample.normal.Length(), 1.0f, 1e-5f);

		TerrainHit hit;
		ASSERT_TRUE(terrain->Raycast(Ray(point + Vec3(0.0f, 300.0f, 0.0f), Vec3(0.0f, -1.0f, 0.0f)), 1000.0f, hit));
		EXPECT_NEAR(hit.normal.x, sample.normal.x, 1e-5f);
		EXPECT_NEAR(hit.normal.z, sample.normal.z, 1e-5f);
	}
}

TEST_F(TerrainQueryTest, LayerIsTheSurfaceMaps) {
	SourceSpec spec{Shape::Level, 1};
	spec.layers = [](f64 x, f64 z, std::span<f64> weights) {
		weights[x + z > 200.5 ? 1 : 0] = 1.0;
		return 1.0;
	};
	spec.layerCount = 2;
	Handle<Terrain> terrain = MakeTerrain(spec, {}, 2);
	ASSERT_TRUE(terrain->LoadRegion(Vec3(100.0f, 0.0f, 100.0f), 10.0f));

	TerrainSample sample;
	ASSERT_TRUE(terrain->Sample(Vec3(100.1f, 0.0f, 100.1f), sample));
	EXPECT_EQ(sample.layer, 1);
	ASSERT_TRUE(terrain->Sample(Vec3(99.9f, 0.0f, 100.9f), sample));
	EXPECT_EQ(sample.layer, 0);
	ASSERT_TRUE(terrain->Sample(Vec3(99.5f, 0.0f, 99.5f), sample));
	EXPECT_EQ(sample.layer, 0);
	EXPECT_FALSE(sample.hole);

	Handle<TerrainLayer> layer;
	ASSERT_TRUE(terrain->SampleLayer(Vec3(100.1f, 0.0f, 100.1f), layer));
	EXPECT_EQ(layer.Get(), terrain->GetAsset()->layers[1].Get());
	ASSERT_TRUE(terrain->SampleLayer(Vec3(99.9f, 0.0f, 100.9f), layer));
	EXPECT_EQ(layer.Get(), terrain->GetAsset()->layers[0].Get());
}

TEST_F(TerrainQueryTest, HoleIsReported) {
	SourceSpec spec{Shape::Level, 1};
	spec.layers = [](f64 x, f64 z, std::span<f64> weights) {
		weights[0] = 1.0;
		return Square(x, z, 200.0, 210.0, 300.0, 310.0);
	};
	Handle<Terrain> terrain = MakeTerrain(spec, {}, 1);
	ASSERT_TRUE(terrain->LoadRegion(Vec3(205.0f, 0.0f, 305.0f), 20.0f));

	TerrainSample sample;
	ASSERT_TRUE(terrain->Sample(Vec3(205.5f, 0.0f, 305.5f), sample));
	EXPECT_TRUE(sample.hole);
	EXPECT_EQ(sample.layer, NO_TERRAIN_LAYER);
	EXPECT_EQ(sample.level, 0);
	ASSERT_TRUE(terrain->Sample(Vec3(200.2f, 0.0f, 305.5f), sample));
	EXPECT_TRUE(sample.hole);
	ASSERT_TRUE(terrain->Sample(Vec3(199.5f, 0.0f, 305.5f), sample));
	EXPECT_FALSE(sample.hole);
	EXPECT_EQ(sample.layer, 0);

	f32 height = 0.0f;
	Handle<TerrainLayer> layer;
	EXPECT_FALSE(terrain->SampleHeight(Vec3(205.5f, 0.0f, 305.5f), height));
	EXPECT_FALSE(terrain->SampleLayer(Vec3(205.5f, 0.0f, 305.5f), layer));
	EXPECT_TRUE(terrain->SampleHeight(Vec3(199.5f, 0.0f, 305.5f), height));
	EXPECT_TRUE(terrain->SampleLayer(Vec3(199.5f, 0.0f, 305.5f), layer));
}

TEST_F(TerrainQueryTest, CoarserLevelIsReported) {
	Handle<Terrain> terrain = MakeTerrain(SourceSpec{Shape::Model, 2}, {}, 1);
	ASSERT_TRUE(terrain->LoadRegion(Vec3(-1500.0f, 0.0f, -1500.0f), 10.0f));

	TerrainSample sample;
	ASSERT_TRUE(terrain->Sample(Vec3(-1500.0f, 0.0f, -1500.0f), sample));
	EXPECT_EQ(sample.level, 0);

	const f64 x = 1500.3;
	const f64 z = 1400.7;
	ASSERT_TRUE(terrain->Sample(Vec3(static_cast<f32>(x), 0.0f, static_cast<f32>(z)), sample));
	EXPECT_EQ(sample.level, TerrainImpl::TerrainAccess::GetRuntime(*terrain)->GetStore().GetTopLevel());
	EXPECT_GT(sample.level, 0);
	EXPECT_NEAR(sample.height, SurfaceAt(Shape::Model, sample.level, x, z), 2e-3);
	EXPECT_FALSE(sample.hole);

	Handle<TerrainLayer> layer;
	EXPECT_FALSE(terrain->SampleLayer(Vec3(static_cast<f32>(x), 0.0f, static_cast<f32>(z)), layer));
}

TEST_F(TerrainQueryTest, NoGroundOutsideTheTiles) {
	SourceSpec spec{Shape::Level, 2};
	spec.tilePages = 1;
	for (i32 z = -2; z < 2; ++z) {
		spec.dropped.push_back(TerrainImpl::TileCoord{1, z});
	}
	Handle<Terrain> terrain = MakeTerrain(spec);
	Tick(*terrain);
	ASSERT_GT(TerrainImpl::TerrainAccess::GetRuntime(*terrain)->GetStore().GetTopLevel(), 0u);

	TerrainSample sample;
	f32 height = 0.0f;
	TerrainHit hit;
	ASSERT_TRUE(terrain->Sample(Vec3(200.0f, 0.0f, 0.0f), sample));
	EXPECT_GT(sample.level, 0);
	EXPECT_TRUE(terrain->Raycast(Ray(Vec3(200.0f, 50.0f, 0.0f), Vec3(0.0f, -1.0f, 0.0f)), 100.0f, hit));
	EXPECT_FALSE(terrain->SampleHeight(Vec3(300.0f, 0.0f, 0.0f), height));
	EXPECT_FALSE(terrain->Raycast(Ray(Vec3(300.0f, 50.0f, 0.0f), Vec3(0.0f, -1.0f, 0.0f)), 100.0f, hit));
	EXPECT_EQ(Terrain::FindAt(Vec3(300.0f, 0.0f, 0.0f)), nullptr);
	EXPECT_EQ(Terrain::FindAt(Vec3(200.0f, 0.0f, 0.0f)), terrain.Get());
}

TEST_F(TerrainQueryTest, RayHitsARidge) {
	Handle<Terrain> terrain = MakeTerrain(SourceSpec{Shape::Ridge, 1});
	ASSERT_TRUE(terrain->LoadRegion(Vec3(-20.0f, 0.0f, 50.0f), 100.0f));

	const Ray ray(Vec3(-100.0f, 20.0f, 50.3f), Vec3(1.0f, 0.0f, 0.0f));
	TerrainHit hit;
	ASSERT_TRUE(terrain->Raycast(ray, 500.0f, hit));
	EXPECT_NEAR(hit.point.x, -20.0f * std::sqrt(std::log(2.0f)), 0.02f);
	EXPECT_NEAR(hit.point.y, 20.0f, 1e-3f);
	EXPECT_NEAR(hit.distance, hit.point.x + 100.0f, 1e-3f);
	EXPECT_LT(hit.normal.x, -0.3f);
	f32 height = 0.0f;
	ASSERT_TRUE(terrain->SampleHeight(hit.point, height));
	EXPECT_NEAR(height, hit.point.y, 1e-3f);
	for (f32 along = 0.0f; along < hit.distance - 0.01f; along += 0.05f) {
		ASSERT_TRUE(terrain->SampleHeight(ray.GetPoint(along), height));
		EXPECT_GT(ray.GetPoint(along).y, height) << along;
	}

	EXPECT_FALSE(terrain->Raycast(ray, hit.distance - 0.5f, hit));
	EXPECT_FALSE(terrain->Raycast(Ray(Vec3(-100.0f, 20.0f, 50.3f), Vec3(-1.0f, 0.2f, 0.0f)), 500.0f, hit));
	ASSERT_TRUE(terrain->Raycast(Ray(Vec3(5.5f, 500.0f, 50.5f), Vec3(0.0f, -1.0f, 0.0f)), 1000.0f, hit));
	ASSERT_TRUE(terrain->SampleHeight(Vec3(5.5f, 0.0f, 50.5f), height));
	EXPECT_NEAR(hit.point.y, height, 1e-3f);
}

TEST_F(TerrainQueryTest, RayPassesThroughAHole) {
	SourceSpec spec{Shape::Level, 1};
	spec.layers = [](f64 x, f64 z, std::span<f64> weights) {
		weights[0] = 1.0;
		return Square(x, z, 200.0, 210.0, 300.0, 310.0);
	};
	Handle<Terrain> terrain = MakeTerrain(spec, {}, 1);
	ASSERT_TRUE(terrain->LoadRegion(Vec3(205.0f, 0.0f, 305.0f), 40.0f));

	TerrainHit hit;
	EXPECT_FALSE(terrain->Raycast(Ray(Vec3(205.5f, 50.0f, 305.5f), Vec3(0.0f, -1.0f, 0.0f)), 100.0f, hit));
	EXPECT_FALSE(terrain->Raycast(Ray(Vec3(201.0f, 4.0f, 305.5f), Vec3(1.0f, -1.0f, 0.0f)), 100.0f, hit));
	ASSERT_TRUE(terrain->Raycast(Ray(Vec3(195.5f, 50.0f, 305.5f), Vec3(0.0f, -1.0f, 0.0f)), 100.0f, hit));
	EXPECT_NEAR(hit.point.y, 0.0f, 1e-3f);
	ASSERT_TRUE(terrain->Raycast(Ray(Vec3(206.0f, 6.0f, 305.5f), Vec3(1.0f, -1.0f, 0.0f)), 100.0f, hit));
	EXPECT_NEAR(hit.point.x, 212.0f, 1e-3f);
}

TEST_F(TerrainQueryTest, LoadRegionWaitsForLevelZero) {
	Handle<Terrain> terrain = MakeTerrain(SourceSpec{Shape::Model, 2});
	Tick(*terrain);
	const Vec3 center(700.0f, 0.0f, -900.0f);
	EXPECT_FALSE(terrain->IsRegionLoaded(center, 30.0f));
	TerrainSample sample;
	ASSERT_TRUE(terrain->Sample(center, sample));
	EXPECT_GT(sample.level, 0);

	EXPECT_TRUE(terrain->LoadRegion(center, 30.0f));
	EXPECT_TRUE(terrain->IsRegionLoaded(center, 30.0f));
	ASSERT_TRUE(terrain->Sample(center, sample));
	EXPECT_EQ(sample.level, 0);

	Tick(*terrain, 1.0f);
	EXPECT_TRUE(terrain->IsRegionLoaded(center, 30.0f));
	Tick(*terrain, 1.5f);
	EXPECT_FALSE(terrain->IsRegionLoaded(center, 30.0f));
	EXPECT_TRUE(terrain->LoadRegion(Vec3(5000.0f, 0.0f, 0.0f), 30.0f));
}

TEST_F(TerrainQueryTest, LoadRegionTimesOut) {
	_jobs = std::make_unique<ScopedJobs>();
	Handle<Terrain> terrain = MakeTerrain(SourceSpec{Shape::Model, 2});
	Tick(*terrain);
	ASSERT_NE(_sources[0], nullptr);
	_stalled = _sources[0];
	_stalled->StallLevelZero(true);
	std::atomic<bool> returned{false};
	std::thread watchdog([this, &returned] {
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		while (!returned.load() && std::chrono::steady_clock::now() < until) {
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		_stalled->StallLevelZero(false);
	});

	const Vec3 center(700.0f, 0.0f, -900.0f);
	const auto start = std::chrono::steady_clock::now();
	const bool loaded = terrain->LoadRegion(center, 30.0f, 0.05f);
	const f64 seconds = std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count();
	const bool reported = terrain->IsRegionLoaded(center, 30.0f);
	returned.store(true);
	watchdog.join();
	EXPECT_FALSE(loaded);
	EXPECT_LT(seconds, 4.0);
	EXPECT_FALSE(reported);

	EXPECT_TRUE(terrain->LoadRegion(center, 30.0f, 10.0f));
	EXPECT_TRUE(terrain->IsRegionLoaded(center, 30.0f));
}

TEST_F(TerrainQueryTest, FindAtPicksTheRightTerrain) {
	Handle<Terrain> first = MakeTerrain(SourceSpec{Shape::Level, 1});
	Handle<Terrain> second = MakeTerrain(SourceSpec{Shape::Level, 1}, Vec3(5000.0f, 0.0f, 0.0f));
	for (TerrainAsset* asset : _assets) {
		for (i32 z = -1; z < 1; ++z) {
			for (i32 x = -1; x < 1; ++x) {
				ASSERT_TRUE(asset->SetTile(x, z, Guid(static_cast<u64>(x + 7), static_cast<u64>(z + 11))));
			}
		}
	}
	EXPECT_EQ(Terrain::FindAt(Vec3(10.0f, 0.0f, 10.0f)), first.Get());
	EXPECT_EQ(Terrain::FindAt(Vec3(5010.0f, 0.0f, 10.0f)), second.Get());

	Tick(*first);
	Tick(*second);
	EXPECT_EQ(Terrain::FindAt(Vec3(10.0f, 0.0f, 10.0f)), first.Get());
	EXPECT_EQ(Terrain::FindAt(Vec3(-1020.0f, 0.0f, 1020.0f)), first.Get());
	EXPECT_EQ(Terrain::FindAt(Vec3(5010.0f, 0.0f, 10.0f)), second.Get());
	EXPECT_EQ(Terrain::FindAt(Vec3(3000.0f, 0.0f, 0.0f)), nullptr);
	EXPECT_EQ(Terrain::FindAt(Vec3(-1030.0f, 0.0f, 0.0f)), nullptr);
	EXPECT_EQ(Terrain::GetEnabledCount(), 2u);

	second->SetEnabled(false);
	EXPECT_EQ(Terrain::FindAt(Vec3(5010.0f, 0.0f, 10.0f)), nullptr);
	EXPECT_EQ(Terrain::GetEnabledCount(), 1u);
	EXPECT_EQ(Terrain::GetEnabled(0), first.Get());
	EXPECT_EQ(Terrain::GetEnabled(1), nullptr);
}

TEST_F(TerrainQueryTest, EventsFollowLevelZero) {
	auto recorder = MakeShared<RegionRecorder>();
	recorder->Subscribe();
	const Vec3 offset(0.0f, 10.0f, 4096.0f);
	Handle<Terrain> terrain = MakeTerrain(SourceSpec{Shape::Model, 2}, offset);
	Tick(*terrain);
	EXPECT_TRUE(recorder->loaded.empty());

	const Vec3 center = offset + Vec3(256.0f, 0.0f, 256.0f);
	ASSERT_TRUE(terrain->LoadRegion(center, 10.0f));
	ASSERT_EQ(recorder->loaded.size(), 4u);
	for (const TerrainRegionEvent& event : recorder->loaded) {
		EXPECT_EQ(event.terrain.Get(), terrain.Get());
		EXPECT_NEAR(event.bounds.max.x - event.bounds.min.x, 256.0f, 1e-3f);
		EXPECT_NEAR(event.bounds.max.z - event.bounds.min.z, 256.0f, 1e-3f);
		EXPECT_LE(event.bounds.min.x, center.x);
		EXPECT_GE(event.bounds.max.x, center.x);
		EXPECT_LE(event.bounds.min.z, center.z);
		EXPECT_GE(event.bounds.max.z, center.z);
		f32 height = 0.0f;
		ASSERT_TRUE(terrain->SampleHeight(event.bounds.Center(), height));
		EXPECT_GE(height, event.bounds.min.y - 1e-3f);
		EXPECT_LE(height, event.bounds.max.y + 1e-3f);
	}
	EXPECT_TRUE(recorder->unloaded.empty());

	Tick(*terrain, 3.0f);
	EXPECT_EQ(recorder->unloaded.size(), 4u);

	ASSERT_TRUE(terrain->LoadRegion(center, 10.0f));
	EXPECT_EQ(recorder->loaded.size(), 8u);
	terrain->SetEnabled(false);
	EXPECT_EQ(recorder->unloaded.size(), 8u);
}

TEST_F(TerrainQueryTest, LoadOnStartFillsTheFirstFrame) {
	const Vec3 eye(300.0f, 40.0f, 300.0f);
	Handle<SceneObject> viewer = SceneSystem::CreateObject("Viewer", _scene);
	viewer->SetLocalPosition(eye);
	ASSERT_TRUE(viewer->AddComponent<TerrainViewer>());

	Handle<Terrain> waiting = MakeTerrain(SourceSpec{Shape::Model, 2});
	waiting->SetLoadOnStart(false);
	FrameStages::Run(FrameStage::EndFrame, FrameStageArgs{});
	EXPECT_FALSE(waiting->IsRegionLoaded(eye, 50.0f));
	waiting->SetEnabled(false);

	Handle<Terrain> loaded = MakeTerrain(SourceSpec{Shape::Model, 2});
	FrameStages::Run(FrameStage::EndFrame, FrameStageArgs{});
	EXPECT_TRUE(loaded->IsRegionLoaded(eye, 50.0f));
	EXPECT_EQ(loaded->GetResidentPageCount(), loaded->GetWantedPageCount());
	TerrainSample sample;
	ASSERT_TRUE(loaded->Sample(eye, sample));
	EXPECT_EQ(sample.level, 0);
}

#endif
