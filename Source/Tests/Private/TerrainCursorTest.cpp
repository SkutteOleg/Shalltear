#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainFixtures.h"

#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Module/ModuleAPI.h"
#include "Shalltear/Core/Module/ModuleSystem.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Editor/EditorViewportOps.h"
#include "Shalltear/Terrain.h"

#include "Edit/TerrainCursor.h"
#include "TerrainPackage.h"
#include "TerrainRuntime.h"

#include <chrono>
#include <cmath>
#include <memory>
#include <thread>
#include <vector>

SLT_DECLARE_LINKED_PACKAGE(Terrain)

using namespace Shalltear;
using namespace TerrainTest;

namespace {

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

	class TerrainCursorTest : public ::testing::Test {
	protected:
		void SetUp() override {
			_root = MakeTerrainScratch("terrain_cursor");
			_paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			_paths.user = Path((_root / "UserSettings.ini").generic_string());
			_paths.userProject = Path((_root / "UserProjectSettings.ini").generic_string());
			TypeRegistry::InitializePrimitives();
			Settings::Initialize(_paths);
			ModuleSystem::Initialize();
			SLT_CALL_LINKED_PACKAGE(Terrain, &_token);
			SceneSystem::Initialize();
			TerrainImpl::RegisterSourceFactory(&MakeSource, this, this);
			_jobs = std::make_unique<ScopedJobs>();
			_scene = SceneSystem::CreateScene("Ground");
		}

		void TearDown() override {
			SceneSystem::Terminate();
			_jobs.reset();
			TerrainImpl::UnregisterSourceFactoriesOwnedBy(this);
			if (_asset) {
				Delete(_asset);
			}
			TerrainImpl::ShutdownPackage();
			FrameStages::UnregisterOwnedBy(&_token);
			ModuleSystem::Terminate();
			Settings::Terminate();
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		static TerrainImpl::IPageSource* MakeSource(const TerrainAsset& asset, void* user) {
			auto* self = static_cast<TerrainCursorTest*>(user);
			if (&asset != self->_asset) {
				return nullptr;
			}
			auto* source = New<FunctionSource>(MemTag::Scene, ModelGrid(), 4, Shape::Model, NodeForm::Model);
			source->SetNormals(false, 0.0);
			return source;
		}

		Handle<Terrain> MakeTerrain() {
			_asset = New<TerrainAsset>(MemTag::Asset);
			Handle<SceneObject> object = SceneSystem::CreateObject("Terrain", _scene);
			Handle<Terrain> terrain = object->AddComponent<Terrain>();
			terrain->SetAsset(Handle<TerrainAsset>(_asset));
			SceneSystem::EndFrame();
			return terrain;
		}

		static TerrainTools::GroundHeightFn HeightOf(const Terrain& terrain) {
			return [&terrain](f32 x, f32 z, f32& outHeight) { return terrain.SampleHeight(Vec3(x, 0.0f, z), outHeight); };
		}

		std::filesystem::path _root;
		SettingsPaths _paths;
		Handle<Scene> _scene;
		TerrainAsset* _asset = nullptr;
		std::unique_ptr<ScopedJobs> _jobs;
		char _token = 0;
	};

} // anonymous namespace

TEST_F(TerrainCursorTest, RingFollowsTheGround) {
	Handle<Terrain> terrain = MakeTerrain();
	const Vec3 center(300.0f, 0.0f, 200.0f);
	ASSERT_TRUE(terrain->LoadRegion(center, 60.0f));
	TerrainHit hit;
	ASSERT_TRUE(terrain->Raycast(Ray(center + Vec3(0.0f, 500.0f, 0.0f), Vec3(0.0f, -1.0f, 0.0f)), 2000.0f, hit));

	Vector<DebugLine> lines{GetMemoryResource(MemTag::Debug)};
	const f32 radius = 40.0f;
	TerrainTools::AppendCursorRing(lines, HeightOf(*terrain), hit.point, radius, Color32::White());
	ASSERT_EQ(lines.size(), TerrainTools::CURSOR_RING_SEGMENTS);
	f32 lowest = lines.front().a.y;
	f32 highest = lowest;
	for (size_t index = 0; index < lines.size(); ++index) {
		const DebugLine& line = lines[index];
		f32 ground = 0.0f;
		ASSERT_TRUE(terrain->SampleHeight(line.a, ground));
		EXPECT_NEAR(line.a.y, ground, 1e-3f);
		EXPECT_NEAR(std::hypot(line.a.x - hit.point.x, line.a.z - hit.point.z), radius, 1e-2f);
		EXPECT_EQ(line.b, lines[(index + 1) % lines.size()].a);
		lowest = std::min(lowest, line.a.y);
		highest = std::max(highest, line.a.y);
	}
	EXPECT_GT(highest - lowest, 0.5f);
}

TEST_F(TerrainCursorTest, FarGroundDimsTheRing) {
	Handle<Terrain> terrain = MakeTerrain();
	const Vec3 near(100.0f, 0.0f, 100.0f);
	ASSERT_TRUE(terrain->LoadRegion(near, 30.0f));
	TerrainSample sample;
	ASSERT_TRUE(terrain->Sample(near, sample));
	EXPECT_EQ(sample.level, 0u);
	const Vec3 far(-3000.0f, 0.0f, -3000.0f);
	const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(20);
	while (!terrain->Sample(far, sample) && std::chrono::steady_clock::now() < limit) {
		TerrainImpl::TerrainAccess::Tick(*terrain, 1.0f / 60.0f);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	ASSERT_TRUE(terrain->Sample(far, sample));
	EXPECT_GT(sample.level, 0u);

	const Color32 accent(30, 120, 215, 255);
	EXPECT_EQ(TerrainTools::CursorRingColor(accent, 0), accent);
	const Color32 dimmed = TerrainTools::CursorRingColor(accent, sample.level);
	EXPECT_LT(dimmed.a, accent.a / 2);
	EXPECT_EQ(dimmed.r, accent.r);

	Vector<DebugLine> lines{GetMemoryResource(MemTag::Debug)};
	TerrainTools::AppendCursorRing(lines, HeightOf(*terrain), far, 20.0f, dimmed);
	ASSERT_FALSE(lines.empty());
	EXPECT_EQ(lines.front().color, dimmed);
}

TEST_F(TerrainCursorTest, FFramesTheCursor) {
	const Vec3 point(512.0f, 14.0f, -96.0f);
	const f32 radius = 12.5f;
	const AABB bounds = TerrainTools::CursorFrameBounds(point, radius);
	EXPECT_EQ(bounds.Center(), point);
	EXPECT_NEAR(bounds.Extents().x, radius, 1e-4f);
	EXPECT_NEAR(bounds.Extents().z, radius, 1e-4f);

	const Quat rotation = EditorViewportOps::BuildCameraRotation(30.0f, 40.0f);
	const Vec3 camera = EditorViewportOps::FramePositionFor(bounds, rotation);
	const Vec3 toPoint = (point - camera).Normalized();
	EXPECT_GT(Vec3::Dot(toPoint, rotation * Vec3::Forward()), 0.999f);
	EXPECT_LT((point - camera).Length(), radius * 10.0f);

	EXPECT_EQ(TerrainTools::CursorTile(1023.9f, 1024.0f), 0);
	EXPECT_EQ(TerrainTools::CursorTile(-0.1f, 1024.0f), -1);
	EXPECT_EQ(TerrainTools::CursorStatus(Vec3(1500.25f, 3.5f, -20.0f), Vec3{}, 1024.0f, "Grass"), "1500.2, -20.0 m  height 3.50 m  tile 1, -1  Grass");
}

#endif
