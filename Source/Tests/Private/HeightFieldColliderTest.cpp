#include "TestsPCH.h"

#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Module.h"
#include "Shalltear/Core/Module/ModuleAPI.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/Behavior.h"
#include "Shalltear/Core/Scene/Scene.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/Time.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <random>
#include <string>
#include <vector>

#ifndef SHALLTEAR_SHARED

#include "PhysicsWorld.h"

#include "Shalltear/Physics3D/Colliders.h"
#include "Shalltear/Physics3D/HeightFieldCollider.h"
#include "Shalltear/Physics3D/Physics.h"
#include "Shalltear/Physics3D/PhysicsListener.h"
#include "Shalltear/Physics3D/PhysicsMaterial.h"
#include "Shalltear/Physics3D/Rigidbody.h"
SLT_DECLARE_LINKED_PACKAGE(Physics3D)

using namespace Shalltear;

#ifdef SHALLTEAR_PHYSICS_BACKEND_STUB
#define SLT_SKIP_WITHOUT_FIELDS() GTEST_SKIP() << "stub backend has no height fields"
#else
#define SLT_SKIP_WITHOUT_FIELDS() ((void)0)
#endif

namespace {

	constexpr f32 FIXED_STEP = 1.0f / 60.0f;
	constexpr f32 STEP = 1.0f / 128.0f;

	class TouchCounter : public Behavior, public PhysicsListener {
	public:
		SLT_REFLECT_COMPONENT(TouchCounter, Behavior)
		SLT_END_REFLECT()

		i32 enters = 0;
		i32 exits = 0;

		void OnCollisionEnter(const Collision&) override {
			++enters;
		}

		void OnCollisionExit(const Collision&) override {
			++exits;
		}
	};

	SLT_REGISTER_TYPE(TouchCounter)

	class WarningSink : public ILogSink {
	public:
		void ReceiveLog(const LogEvent& event) override {
			std::lock_guard<std::mutex> lock(_mutex);
			_messages.push_back(str(event.message));
		}
		void Flush() override {}

		u32 CountMatching(std::string_view needle) const {
			std::lock_guard<std::mutex> lock(_mutex);
			u32 count = 0;
			for (const str& message : _messages) {
				if (message.find(needle) != str::npos) {
					++count;
				}
			}
			return count;
		}
	private:
		mutable std::mutex _mutex;
		std::vector<str> _messages;
	};

	struct Field {
		HeightFieldLayout layout;
		std::vector<u16> heights;
		std::vector<u8> cells;
	};

	Field FlatField(const Vec3& position, u32 samplesX, u32 samplesZ, f32 height) {
		Field field;
		field.layout.position = position;
		field.layout.samplesX = samplesX;
		field.layout.samplesZ = samplesZ;
		field.layout.spacing = 1.0f;
		field.layout.heightBase = 0.0f;
		field.layout.heightStep = STEP;
		field.heights.assign(static_cast<size_t>(samplesX) * samplesZ, static_cast<u16>(height / STEP));
		return field;
	}

	class HeightFieldColliderTest : public ::testing::Test {
	protected:
		std::filesystem::path _root;
		SettingsPaths _paths;
		Handle<Scene> _scene;
		char _token = 0;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 unique = counter.fetch_add(1);
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() /
					("shalltear_height_field_" + std::to_string(stamp) + "_" + std::to_string(unique));
			std::filesystem::create_directories(_root);
			_paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			_paths.user = Path((_root / "UserSettings.ini").generic_string());
			_paths.userProject = Path((_root / "UserProjectSettings.ini").generic_string());

			TypeRegistry::InitializePrimitives();
			Settings::Initialize(_paths);
			SceneSystem::Initialize();
			ModuleSystem::Initialize();

			SLT_CALL_LINKED_PACKAGE(Physics3D, &_token);
			ASSERT_TRUE(GetPhysicsWorld().IsUp());

			_scene = SceneSystem::CreateScene("height-fields");
			ASSERT_TRUE(_scene.IsValid());
		}

		void TearDown() override {
			SceneSystem::Terminate();
			FrameStages::UnregisterOwnedBy(&_token);
			ModuleSystem::Terminate();
			Settings::Terminate();
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		Handle<SceneObject> MakeObject(const char* name, const Vec3& position) {
			Handle<SceneObject> object = SceneSystem::CreateObject(name, _scene);
			if (object.IsValid()) {
				object->SetWorldPosition(position);
			}
			return object;
		}

		Handle<HeightFieldCollider> MakeGround(const Vec3& position = Vec3{}) {
			Handle<SceneObject> object = MakeObject("ground", position);
			return object.IsValid() ? object->AddComponent<HeightFieldCollider>() : Handle<HeightFieldCollider>{};
		}

		static u32 Add(Handle<HeightFieldCollider> ground, const Field& field) {
			return ground->AddField(field.layout, field.heights, field.cells);
		}

		Handle<SceneObject> MakeBall(const char* name, const Vec3& position, f32 radius = 0.5f) {
			Handle<SceneObject> object = MakeObject(name, position);
			object->AddComponent<Rigidbody>();
			Handle<SphereCollider> sphere = object->AddComponent<SphereCollider>();
			sphere->SetRadius(radius);
			return object;
		}

		Handle<SceneObject> MakeBox(const char* name, const Vec3& position, const Vec3& size) {
			Handle<SceneObject> object = MakeObject(name, position);
			object->AddComponent<Rigidbody>();
			Handle<BoxCollider> box = object->AddComponent<BoxCollider>();
			box->SetSize(size);
			return object;
		}

		static void RunFixedSteps(u32 count) {
			FrameTime clockState;
			clockState.fixedDeltaTime = FIXED_STEP;
			clockState.maximumDeltaTime = 1000.0f;
			Time::FrameScope clock{clockState};
			Time::BeginFrame(FIXED_STEP);

			FrameStageArgs args;
			for (u32 index = 0; index < count; ++index) {
				FrameStages::Run(FrameStage::FixedUpdate, args);
			}
		}
	};

} // anonymous namespace

TEST_F(HeightFieldColliderTest, BodyRestsOnAField) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	ASSERT_TRUE(ground.IsValid());
	const u32 field = Add(ground, FlatField(Vec3{-16.0f, 0.0f, -16.0f}, 33, 33, 2.0f));
	ASSERT_NE(field, 0u);
	EXPECT_EQ(ground->GetFieldCount(), 1u);

	Handle<SceneObject> ball = MakeBall("ball", Vec3{0.0f, 6.0f, 0.0f});
	RunFixedSteps(180);
	EXPECT_TRUE(ground->IsInSimulation());
	EXPECT_NEAR(ball->GetWorldPosition().y, 2.5f, 0.02f);
}

TEST_F(HeightFieldColliderTest, OpenCellLetsABodyThrough) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	Field field = FlatField(Vec3{-16.0f, 0.0f, -16.0f}, 33, 33, 2.0f);
	field.cells.assign(32u * 32u, 0);
	for (u32 z = 13; z < 19; ++z) {
		for (u32 x = 13; x < 19; ++x) {
			field.cells[z * 32u + x] = HEIGHT_FIELD_OPEN_CELL;
		}
	}
	ASSERT_NE(Add(ground, field), 0u);

	Handle<SceneObject> through = MakeBall("through", Vec3{0.0f, 6.0f, 0.0f}, 0.4f);
	Handle<SceneObject> resting = MakeBall("resting", Vec3{10.0f, 6.0f, 10.0f}, 0.4f);
	RunFixedSteps(150);
	EXPECT_LT(through->GetWorldPosition().y, 0.0f);
	EXPECT_NEAR(resting->GetWorldPosition().y, 2.4f, 0.02f);
}

TEST_F(HeightFieldColliderTest, ReplacingAFieldKeepsTheOthers) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	const u32 west = Add(ground, FlatField(Vec3{-16.0f, 0.0f, -8.0f}, 17, 17, 2.0f));
	const u32 east = Add(ground, FlatField(Vec3{0.0f, 0.0f, -8.0f}, 17, 17, 2.0f));
	ASSERT_NE(west, 0u);
	ASSERT_NE(east, 0u);

	Handle<SceneObject> westBall = MakeBall("west", Vec3{-8.0f, 6.0f, 0.0f});
	Handle<SceneObject> eastBall = MakeBall("east", Vec3{8.0f, 6.0f, 0.0f});
	RunFixedSteps(150);
	ASSERT_NEAR(westBall->GetWorldPosition().y, 2.5f, 0.02f);
	ASSERT_NEAR(eastBall->GetWorldPosition().y, 2.5f, 0.02f);

	const Field lower = FlatField(Vec3{-16.0f, 0.0f, -8.0f}, 17, 17, 1.0f);
	ASSERT_TRUE(ground->ReplaceField(west, lower.layout, lower.heights, lower.cells));
	EXPECT_EQ(ground->GetFieldCount(), 2u);
	EXPECT_TRUE(ground->HasField(west));
	RunFixedSteps(90);
	EXPECT_NEAR(westBall->GetWorldPosition().y, 1.5f, 0.02f);
	EXPECT_NEAR(eastBall->GetWorldPosition().y, 2.5f, 0.02f);

	EXPECT_TRUE(ground->RemoveField(west));
	EXPECT_FALSE(ground->HasField(west));
	EXPECT_EQ(ground->GetFieldCount(), 1u);
	RunFixedSteps(90);
	EXPECT_LT(westBall->GetWorldPosition().y, 0.0f);
	EXPECT_NEAR(eastBall->GetWorldPosition().y, 2.5f, 0.02f);
}

TEST_F(HeightFieldColliderTest, CellMaterialSetsFriction) {
	SLT_SKIP_WITHOUT_FIELDS();
	PhysicsMaterial grippy;
	grippy.friction = 1.0f;
	PhysicsMaterial slippery;
	slippery.friction = 0.0f;

	Handle<HeightFieldCollider> ground = MakeGround();
	ground->SetMaterial(Handle<PhysicsMaterial>(&grippy));
	const Handle<PhysicsMaterial> cellMaterials[2] = {{}, Handle<PhysicsMaterial>(&slippery)};
	ground->SetCellMaterials(cellMaterials);
	Field field = FlatField(Vec3{-8.0f, 0.0f, -16.0f}, 129, 33, 0.0f);
	field.cells.assign(128u * 32u, 0);
	for (u32 z = 16; z < 32; ++z) {
		for (u32 x = 0; x < 128; ++x) {
			field.cells[z * 128u + x] = 1;
		}
	}
	ASSERT_NE(Add(ground, field), 0u);

	auto slide = [&](const char* name, f32 z) {
		Handle<SceneObject> box = MakeBox(name, Vec3{0.0f, 0.55f, z}, Vec3{1.0f, 1.0f, 1.0f});
		RunFixedSteps(30);
		box->GetComponent<Rigidbody>()->SetLinearVelocity(Vec3{20.0f, 0.0f, 0.0f});
		RunFixedSteps(240);
		return box->GetWorldPosition().x;
	};
	const f32 grippyX = slide("grippy", -8.0f);
	const f32 slipperyX = slide("slippery", 8.0f);
	ASSERT_GT(grippyX, 1.0f);
	EXPECT_GT(slipperyX, grippyX * 1.5f);
}

TEST_F(HeightFieldColliderTest, RigidbodyObjectIsRefused) {
	SLT_SKIP_WITHOUT_FIELDS();
	JobSystem::Initialize();
	LogManager::Initialize({false, false});
	auto sink = std::make_shared<WarningSink>();
	LogManager::AddSink(sink);

	Handle<SceneObject> object = MakeObject("moving ground", Vec3{});
	Handle<Rigidbody> body = object->AddComponent<Rigidbody>();
	body->SetKinematic(true);
	Handle<HeightFieldCollider> ground = object->AddComponent<HeightFieldCollider>();
	ASSERT_NE(Add(ground, FlatField(Vec3{-16.0f, 0.0f, -16.0f}, 33, 33, 2.0f)), 0u);

	Handle<SceneObject> ball = MakeBall("ball", Vec3{0.0f, 6.0f, 0.0f});
	RunFixedSteps(150);
	LogManager::Terminate();
	JobSystem::Terminate();

	EXPECT_EQ(sink->CountMatching("'moving ground' has a HeightFieldCollider under a Rigidbody (height fields are static only). Remove the Rigidbody"), 1u);
	EXPECT_FALSE(ground->IsInSimulation());
	EXPECT_EQ(ground->GetFieldCount(), 1u);
	EXPECT_LT(ball->GetWorldPosition().y, 0.0f);
}

TEST_F(HeightFieldColliderTest, FieldKeepsEachHeight) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround(Vec3{3.0f, 7.0f, -2.0f});
	Field field;
	field.layout.position = Vec3{1.0f, 0.5f, 1.0f};
	field.layout.samplesX = 17;
	field.layout.samplesZ = 13;
	field.layout.spacing = 0.75f;
	field.layout.heightBase = -3.0f;
	field.layout.heightStep = 0.01f;
	std::mt19937 random(7);
	std::uniform_int_distribution<u32> units(0, 65535);
	for (u32 index = 0; index < 17u * 13u; ++index) {
		field.heights.push_back(static_cast<u16>(units(random)));
	}
	const u32 id = Add(ground, field);
	ASSERT_NE(id, 0u);

	for (u32 z = 0; z < 13; ++z) {
		for (u32 x = 0; x < 17; ++x) {
			f32 height = 0.0f;
			ASSERT_TRUE(ground->GetFieldHeight(id, x, z, height));
			const f32 expected = 0.5f - 3.0f + 0.01f * static_cast<f32>(field.heights[z * 17u + x]);
			EXPECT_NEAR(height, expected, 0.0025f) << x << ", " << z;
		}
	}
	f32 height = 0.0f;
	EXPECT_FALSE(ground->GetFieldHeight(id, 17, 0, height));
	EXPECT_FALSE(ground->GetFieldHeight(id + 1, 0, 0, height));
}

TEST_F(HeightFieldColliderTest, RayHitsAFieldBeforeAStep) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround(Vec3{100.0f, 0.0f, 0.0f});
	ASSERT_NE(Add(ground, FlatField(Vec3{-16.0f, 0.0f, -16.0f}, 33, 33, 3.0f)), 0u);

	RaycastHit hit;
	ASSERT_TRUE(Physics::Raycast(Ray{Vec3{100.0f, 20.0f, 0.0f}, Vec3{0.0f, -1.0f, 0.0f}}, hit, 50.0f));
	EXPECT_NEAR(hit.point.y, 3.0f, 1e-3f);
	EXPECT_EQ(hit.collider.Get(), static_cast<Collider*>(ground.Get()));
	EXPECT_FALSE(Physics::Raycast(Ray{Vec3{0.0f, 20.0f, 0.0f}, Vec3{0.0f, -1.0f, 0.0f}}, hit, 50.0f));
}

TEST_F(HeightFieldColliderTest, FieldsFollowTheirObject) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	ASSERT_NE(Add(ground, FlatField(Vec3{-16.0f, 0.0f, -16.0f}, 33, 33, 2.0f)), 0u);
	RunFixedSteps(1);

	ground->GetOwner()->SetWorldPosition(Vec3{200.0f, 1.0f, 0.0f});
	Handle<SceneObject> ball = MakeBall("ball", Vec3{200.0f, 8.0f, 0.0f});
	RunFixedSteps(180);
	EXPECT_NEAR(ball->GetWorldPosition().y, 3.5f, 0.02f);

	RaycastHit hit;
	EXPECT_FALSE(Physics::Raycast(Ray{Vec3{0.0f, 20.0f, 0.0f}, Vec3{0.0f, -1.0f, 0.0f}}, hit, 50.0f));
}

TEST_F(HeightFieldColliderTest, ContactSpansFields) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	const u32 west = Add(ground, FlatField(Vec3{-16.0f, 0.0f, -8.0f}, 17, 17, 2.0f));
	const u32 east = Add(ground, FlatField(Vec3{0.0f, 0.0f, -8.0f}, 17, 17, 2.0f));

	Handle<SceneObject> box = MakeBox("box", Vec3{0.0f, 2.6f, 0.0f}, Vec3{2.0f, 1.0f, 2.0f});
	Handle<TouchCounter> counter = box->AddComponent<TouchCounter>();
	RunFixedSteps(90);
	EXPECT_EQ(counter->enters, 1);
	EXPECT_EQ(counter->exits, 0);

	ASSERT_TRUE(ground->RemoveField(west));
	RunFixedSteps(30);
	EXPECT_EQ(counter->exits, 0);
	EXPECT_NEAR(box->GetWorldPosition().y, 2.5f, 0.05f);

	ASSERT_TRUE(ground->RemoveField(east));
	RunFixedSteps(30);
	EXPECT_EQ(counter->enters, 1);
	EXPECT_EQ(counter->exits, 1);
}

TEST_F(HeightFieldColliderTest, BodyMovesAcrossFields) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	ASSERT_NE(Add(ground, FlatField(Vec3{-16.0f, 0.0f, -8.0f}, 17, 17, 2.0f)), 0u);
	ASSERT_NE(Add(ground, FlatField(Vec3{0.0f, 0.0f, -8.0f}, 17, 17, 2.0f)), 0u);

	Handle<SceneObject> box = MakeBox("box", Vec3{-8.0f, 2.6f, 0.0f}, Vec3{2.0f, 1.0f, 2.0f});
	Handle<TouchCounter> counter = box->AddComponent<TouchCounter>();
	RunFixedSteps(60);
	ASSERT_EQ(counter->enters, 1);

	box->SetWorldPosition(Vec3{8.0f, 2.5f, 0.0f});
	RunFixedSteps(30);
	EXPECT_EQ(counter->enters, 1);
	EXPECT_EQ(counter->exits, 0);
	EXPECT_NEAR(box->GetWorldPosition().y, 2.5f, 0.05f);
}

TEST_F(HeightFieldColliderTest, UnusableLayoutIsRefused) {
	Handle<HeightFieldCollider> ground = MakeGround();
	Field field = FlatField(Vec3{}, 9, 9, 1.0f);
	field.heights.pop_back();
	EXPECT_EQ(Add(ground, field), 0u);
	field = FlatField(Vec3{}, 9, 9, 1.0f);
	field.cells.assign(7, 0);
	EXPECT_EQ(Add(ground, field), 0u);
	field = FlatField(Vec3{}, 1, 9, 1.0f);
	EXPECT_EQ(Add(ground, field), 0u);
	field = FlatField(Vec3{}, 9, 9, 1.0f);
	field.layout.spacing = 0.0f;
	EXPECT_EQ(Add(ground, field), 0u);
	EXPECT_EQ(ground->GetFieldCount(), 0u);
}

TEST_F(HeightFieldColliderTest, PrototypeShapesStopABall) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	ASSERT_NE(Add(ground, FlatField(Vec3{-16.0f, 0.0f, -16.0f}, 33, 33, 0.0f)), 0u);
	Handle<SceneObject> post = MakeObject("post", Vec3{0.0f, -500.0f, 0.0f});
	Handle<BoxCollider> box = post->AddComponent<BoxCollider>();
	box->SetSize(Vec3{1.0f, 1.0f, 1.0f});
	box->SetCenter(Vec3{0.0f, 0.5f, 0.0f});
	const u32 shapes = ground->AddPrototypeShapes(post, Vec3{5.0f, 0.0f, 5.0f}, Quat::Identity(), Vec3{1.0f, 2.0f, 1.0f});
	ASSERT_NE(shapes, 0u);
	EXPECT_EQ(ground->GetPrototypeShapesCount(), 1u);
	EXPECT_EQ(ground->GetFieldCount(), 1u);
	EXPECT_FALSE(ground->HasField(shapes));
	Handle<SceneObject> resting = MakeBall("resting", Vec3{5.0f, 6.0f, 5.0f});
	Handle<SceneObject> open = MakeBall("open", Vec3{-5.0f, 6.0f, 5.0f});
	RunFixedSteps(180);
	EXPECT_NEAR(resting->GetWorldPosition().y, 2.5f, 0.03f);
	EXPECT_NEAR(open->GetWorldPosition().y, 0.5f, 0.03f);

	EXPECT_TRUE(ground->RemovePrototypeShapes(shapes));
	EXPECT_FALSE(ground->RemovePrototypeShapes(shapes));
	EXPECT_EQ(ground->GetPrototypeShapesCount(), 0u);
	EXPECT_EQ(ground->GetFieldCount(), 1u);
	RunFixedSteps(120);
	EXPECT_NEAR(resting->GetWorldPosition().y, 0.5f, 0.03f);
}

TEST_F(HeightFieldColliderTest, PrototypeFollowsItsTurnAndScale) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	ASSERT_NE(Add(ground, FlatField(Vec3{-16.0f, 0.0f, -16.0f}, 33, 33, 0.0f)), 0u);
	Handle<SceneObject> post = MakeObject("post", Vec3{0.0f, -500.0f, 0.0f});
	Handle<SceneObject> branch = MakeObject("branch", Vec3{0.0f, -500.0f, 0.0f});
	branch->SetParent(post);
	branch->SetLocalPosition(Vec3{2.0f, 0.0f, 0.0f});
	Handle<BoxCollider> box = branch->AddComponent<BoxCollider>();
	box->SetSize(Vec3{1.0f, 1.0f, 1.0f});
	box->SetCenter(Vec3{0.0f, 0.5f, 0.0f});
	ASSERT_NE(ground->AddPrototypeShapes(post, Vec3{0.0f, 0.0f, 0.0f}, Quat::AngleAxis(90.0f, Vec3{0.0f, 1.0f, 0.0f}), Vec3{2.0f, 2.0f, 2.0f}), 0u);
	const Vec3 arm = Quat::AngleAxis(90.0f, Vec3{0.0f, 1.0f, 0.0f}) * Vec3{4.0f, 0.0f, 0.0f};
	RaycastHit hit;
	ASSERT_TRUE(Physics::Raycast(Ray{Vec3{arm.x, 10.0f, arm.z}, Vec3{0.0f, -1.0f, 0.0f}}, hit));
	EXPECT_NEAR(hit.point.y, 2.0f, 0.02f);
	ASSERT_TRUE(Physics::Raycast(Ray{Vec3{4.0f, 10.0f, 0.0f}, Vec3{0.0f, -1.0f, 0.0f}}, hit));
	EXPECT_NEAR(hit.point.y, 0.0f, 0.02f);
}

TEST_F(HeightFieldColliderTest, PrototypeWithoutCollidersAddsNothing) {
	Handle<HeightFieldCollider> ground = MakeGround();
	Handle<SceneObject> bare = MakeObject("bare", Vec3{0.0f, -500.0f, 0.0f});
	EXPECT_EQ(ground->AddPrototypeShapes(bare, Vec3{}, Quat::Identity(), Vec3{1.0f, 1.0f, 1.0f}), 0u);
	EXPECT_EQ(ground->AddPrototypeShapes(Handle<SceneObject>{}, Vec3{}, Quat::Identity(), Vec3{1.0f, 1.0f, 1.0f}), 0u);
	EXPECT_EQ(ground->GetPrototypeShapesCount(), 0u);
}

#endif
