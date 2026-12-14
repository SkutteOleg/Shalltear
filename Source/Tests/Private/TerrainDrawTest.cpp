#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "EngineShaders.h"
#include "ShadingHarness.h"
#include "TerrainFixtures.h"

#include "Shalltear/Core/Graphics/Camera.h"
#include "Shalltear/Core/Graphics/ProceduralRenderer.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainAsset.h"

#include "TerrainRuntime.h"

using namespace Shalltear;
using namespace TerrainTest;

namespace {

	using namespace ShadingTest;

	constexpr const char* LIT_SHADER_ID = "5d0eee565c0eb506-d813bbcaa86ba3a8";

	class Reference : public ProceduralRenderer {
	public:
		SLT_REFLECT_COMPONENT(Reference, ProceduralRenderer)
		SLT_END_REFLECT()

		Handle<MaterialAsset> material;
		Vector<MeshVertex> triangles{GetMemoryResource(MemTag::Scene)};

		void Declare(ProceduralPlan& plan) override {
			AABB bounds = AABB::Empty();
			for (const MeshVertex& vertex : triangles) {
				bounds.Encapsulate(vertex.position);
			}
			plan.SetBounds(bounds);
			plan.AddItem(material, bounds.Center(), ShadowCasting::Off);
		}

		void Record(ProceduralContext& context) override { context.DrawTriangles(triangles, true); }
	};

	SLT_REGISTER_TYPE(Reference)

	f64 SurfaceHeight(const TerrainImpl::TerrainGrid& grid, Shape shape, f64 x, f64 z);

	Vector<MeshVertex> Triangles(const TerrainImpl::TerrainGrid& grid, Shape shape, i32 firstX, i32 firstZ, i32 cells) {
		Vector<MeshVertex> out{GetMemoryResource(MemTag::Scene)};
		for (i32 z = firstZ; z < firstZ + cells; ++z) {
			for (i32 x = firstX; x < firstX + cells; ++x) {
				const auto at = [&](i32 sx, i32 sz) {
					return Vec3(static_cast<f32>(sx), static_cast<f32>(SurfaceHeight(grid, shape, sx, sz)), static_cast<f32>(sz));
				};
				const Vec3 corners[2][3] = {{at(x, z), at(x, z + 1), at(x + 1, z)}, {at(x + 1, z), at(x, z + 1), at(x + 1, z + 1)}};
				for (const auto& triangle : corners) {
					Vec3 normal = Vec3::Cross(triangle[1] - triangle[0], triangle[2] - triangle[0]).Normalized();
					normal = normal.y < 0.0f ? normal * -1.0f : normal;
					for (const Vec3& corner : triangle) {
						MeshVertex vertex;
						vertex.position = corner;
						vertex.normal = normal;
						vertex.tangent = Vec3(1.0f, 0.0f, 0.0f);
						out.push_back(vertex);
					}
				}
			}
		}
		return out;
	}

	f64 SurfaceHeight(const TerrainImpl::TerrainGrid& grid, Shape shape, f64 x, f64 z) {
		const f64 x0 = std::floor(x);
		const f64 z0 = std::floor(z);
		const auto sample = [&](f64 sx, f64 sz) {
			return static_cast<f64>(grid.heightBase) +
				   static_cast<f64>(Quantize(grid, ShapeHeight(shape, ModelFactorsX(sx), ModelFactorsZ(sz)))) * static_cast<f64>(grid.heightStep);
		};
		return TerrainImpl::CellHeight(static_cast<f32>(sample(x0, z0)), static_cast<f32>(sample(x0 + 1.0, z0)), static_cast<f32>(sample(x0, z0 + 1.0)),
									   static_cast<f32>(sample(x0 + 1.0, z0 + 1.0)), static_cast<f32>(x - x0), static_cast<f32>(z - z0));
	}

} // anonymous namespace

class TerrainDrawTest : public MaterialReadbackFixture {
protected:
	void SetUp() override {
		MaterialReadbackFixture::SetUp();
		TerrainImpl::RegisterSourceFactory(&MakeSource, this, this);
	}

	void TearDown() override {
		_terrain = {};
		SceneSystem::Terminate();
		SceneSystem::Initialize();
		TerrainImpl::UnregisterSourceFactoriesOwnedBy(this);
		if (_asset) {
			Delete(_asset);
			_asset = nullptr;
		}
		MaterialReadbackFixture::TearDown();
	}

	bool Ready() { return RenderSystem::IsRenderingAvailable() && EngineShaders::Import(); }

	static TerrainImpl::IPageSource* MakeSource(const TerrainAsset&, void* user) {
		auto* self = static_cast<TerrainDrawTest*>(user);
		return New<FunctionSource>(MemTag::Scene, ModelGrid(), self->_half, self->_shape);
	}

	Handle<Terrain> MakeTerrain(Handle<Scene> scene, Shape shape, i32 half) {
		_shape = shape;
		_half = half;
		if (!_asset) {
			_asset = New<TerrainAsset>(MemTag::Asset);
		}
		Handle<SceneObject> object = SceneSystem::CreateObject("Terrain", scene);
		_terrain = object->AddComponent<Terrain>();
		_terrain->SetAsset(Handle<TerrainAsset>(_asset));
		SceneSystem::EndFrame();
		return _terrain;
	}

	bool Settle(const Vec3& eye) {
		if (!_terrain) {
			return false;
		}
		TerrainImpl::TerrainAccess::Tick(*_terrain, 0.0f);
		TerrainImpl::TerrainRuntime* runtime = TerrainImpl::TerrainAccess::GetRuntime(*_terrain);
		if (!runtime) {
			return false;
		}
		const TerrainImpl::StoreViewer viewer{eye - _terrain->GetOwner()->GetWorldPosition(), 1.0f};
		runtime->GetStore().Finish({&viewer, 1});
		return runtime->GetStore().GetCounters().resident > 0;
	}

	static ViewDesc LookingDown(const Vec3& eye, f32 width) {
		ViewDesc desc;
		desc.view = Mat4::LookAt(eye, eye - Vec3(0.0f, 1.0f, 0.0f), Vec3(0.0f, 0.0f, 1.0f));
		desc.projection = Mat4::OrthographicReverseZ(-width * 0.5f, width * 0.5f, -width * 0.5f, width * 0.5f, 0.5f, 2000.0f);
		desc.cameraPosition = eye;
		desc.clearColor = Color::Black();
		return desc;
	}

	Shape _shape = Shape::Model;
	i32 _half = 1;
	TerrainAsset* _asset = nullptr;
	Handle<Terrain> _terrain;
};

TEST_F(TerrainDrawTest, DrawsOncePerPass) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	Handle<Terrain> terrain = MakeTerrain(scene, Shape::Model, 1);
	const Vec3 eye(300.0f, 120.0f, 200.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc desc = LookingDown(eye, 400.0f);

	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	const u32 withTerrain = RenderSystem::GetStats().drawCalls;
	terrain->GetOwner()->SetActive(false);
	SceneSystem::EndFrame();
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	const u32 without = RenderSystem::GetStats().drawCalls;
	EXPECT_EQ(withTerrain, without + 1);
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainDrawTest, LitTerrainMatchesAtTexels) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	Handle<SceneObject> sun = SceneSystem::CreateObject("Sun", scene);
	sun->SetLocalRotation(Quat::FromEuler(Vec3(50.0f, 30.0f, 0.0f)));
	Handle<Light> light = sun->AddComponent<Light>();
	light->SetLightType(LightType::Directional);
	light->SetIntensity(1.0f);
	light->SetCastShadows(false);
	MakeTerrain(scene, Shape::Ridge, 1);
	const Vec3 eye(8.0f, 60.0f, 4.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const ViewDesc desc = LookingDown(eye, 32.0f);

	Vector<u8> drawn{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, drawn, size));

	MaterialAsset* gray = LoadMaterial("Gray.mat", Guid::FromString(LIT_SHADER_ID),
									   "\t\"floats\": { \"roughness\": 0.9, \"metallic\": 0 },\n\t\"colors\": { \"baseColor\": [0.5, 0.5, 0.5, 1] }");
	ASSERT_NE(gray, nullptr);
	_terrain->GetOwner()->SetActive(false);
	Handle<Reference> reference = SceneSystem::CreateObject("Reference", scene)->AddComponent<Reference>();
	reference->material = Handle<MaterialAsset>(gray);
	reference->triangles = Triangles(ModelGrid(), Shape::Ridge, -16, -16, 48);
	SceneSystem::EndFrame();
	Vector<u8> expected{GetMemoryResource(MemTag::Graphics)};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, expected, size));

	const i32 texels[3][2] = {{8, 32}, {32, 32}, {56, 32}};
	for (const auto& texel : texels) {
		const size_t index = (static_cast<size_t>(texel[1]) * size.x + texel[0]) * 4;
		for (u32 channel = 0; channel < 3; ++channel) {
			EXPECT_NEAR(static_cast<i32>(drawn[index + channel]), static_cast<i32>(expected[index + channel]), 6)
				<< "texel " << texel[0] << ", " << texel[1] << " channel " << channel;
		}
		EXPECT_GT(drawn[index], 10u);
	}
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainDrawTest, DepthMatchesTheFixture) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	MakeTerrain(scene, Shape::Model, 1);
	const Vec3 eye(300.0f, 200.0f, 200.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc desc = LookingDown(eye, 32.0f);
	desc.projection = Mat4::OrthographicReverseZ(-16.0f, 16.0f, -16.0f, 16.0f, 100.0f, 200.0f);
	desc.debugView = DebugView::Depth;

	Vector<u8> drawn{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, drawn, size));

	MaterialAsset* gray = LoadMaterial("Gray.mat", Guid::FromString(LIT_SHADER_ID), "\t\"colors\": { \"baseColor\": [0.5, 0.5, 0.5, 1] }");
	ASSERT_NE(gray, nullptr);
	_terrain->GetOwner()->SetActive(false);
	Handle<Reference> reference = SceneSystem::CreateObject("Reference", scene)->AddComponent<Reference>();
	reference->material = Handle<MaterialAsset>(gray);
	reference->triangles = Triangles(ModelGrid(), Shape::Model, 270, 170, 60);
	SceneSystem::EndFrame();
	Vector<u8> expected{GetMemoryResource(MemTag::Graphics)};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, expected, size));

	u8 lowest = 255;
	u8 highest = 0;
	for (u32 row = 0; row < 3; ++row) {
		for (u32 column = 0; column < 3; ++column) {
			const size_t index = (static_cast<size_t>(12 + row * 20) * size.x + 12 + column * 20) * 4;
			EXPECT_NEAR(static_cast<i32>(drawn[index]), static_cast<i32>(expected[index]), 3) << "pixel " << 12 + column * 20 << ", " << 12 + row * 20;
			lowest = std::min(lowest, expected[index]);
			highest = std::max(highest, expected[index]);
		}
	}
	EXPECT_GT(highest, lowest);
	RenderSystem::DestroyViewTarget(target);
}

#endif
