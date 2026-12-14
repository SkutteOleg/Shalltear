#pragma once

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

#include <chrono>
#include <cmath>
#include <thread>

namespace TerrainTest {

	using namespace Shalltear;

	inline constexpr const char* LIT_SHADER_ID = "5d0eee565c0eb506-d813bbcaa86ba3a8";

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

	inline f64 SurfaceHeight(const TerrainImpl::TerrainGrid& grid, Shape shape, f64 x, f64 z) {
		const f64 x0 = std::floor(x);
		const f64 z0 = std::floor(z);
		const auto sample = [&](f64 sx, f64 sz) {
			return static_cast<f64>(grid.heightBase) +
				   static_cast<f64>(Quantize(grid, ShapeHeight(shape, ModelFactorsX(sx), ModelFactorsZ(sz)))) * static_cast<f64>(grid.heightStep);
		};
		return TerrainImpl::CellHeight(static_cast<f32>(sample(x0, z0)), static_cast<f32>(sample(x0 + 1.0, z0)), static_cast<f32>(sample(x0, z0 + 1.0)),
									   static_cast<f32>(sample(x0 + 1.0, z0 + 1.0)), static_cast<f32>(x - x0), static_cast<f32>(z - z0));
	}

	inline Vector<MeshVertex> Triangles(const TerrainImpl::TerrainGrid& grid, Shape shape, i32 firstX, i32 firstZ, i32 cells) {
		Vector<MeshVertex> out{GetMemoryResource(MemTag::Scene)};
		const auto normalAt = [&](i32 sx, i32 sz) {
			const f64 epsilon = 0.25;
			const f64 dx = (ShapeHeight(shape, ModelFactorsX(sx + epsilon), ModelFactorsZ(sz)) - ShapeHeight(shape, ModelFactorsX(sx - epsilon), ModelFactorsZ(sz))) /
						   (2.0 * epsilon);
			const f64 dz = (ShapeHeight(shape, ModelFactorsX(sx), ModelFactorsZ(sz + epsilon)) - ShapeHeight(shape, ModelFactorsX(sx), ModelFactorsZ(sz - epsilon))) /
						   (2.0 * epsilon);
			return Vec3(static_cast<f32>(-dx), 1.0f, static_cast<f32>(-dz)).Normalized();
		};
		for (i32 z = firstZ; z < firstZ + cells; ++z) {
			for (i32 x = firstX; x < firstX + cells; ++x) {
				const auto at = [&](i32 sx, i32 sz) {
					return Vec3(static_cast<f32>(sx), static_cast<f32>(SurfaceHeight(grid, shape, sx, sz)), static_cast<f32>(sz));
				};
				const i32 corners[2][3][2] = {{{x, z}, {x, z + 1}, {x + 1, z}}, {{x + 1, z}, {x, z + 1}, {x + 1, z + 1}}};
				for (const auto& triangle : corners) {
					for (const auto& corner : triangle) {
						MeshVertex vertex;
						vertex.position = at(corner[0], corner[1]);
						vertex.normal = normalAt(corner[0], corner[1]);
						vertex.tangent = Vec3(1.0f, 0.0f, 0.0f);
						out.push_back(vertex);
					}
				}
			}
		}
		return out;
	}

	inline Vector<MeshVertex> Floor(f32 height, f32 half) {
		Vector<MeshVertex> out{GetMemoryResource(MemTag::Scene)};
		const Vec3 corners[2][3] = {{Vec3(-half, height, -half), Vec3(-half, height, half), Vec3(half, height, -half)},
									{Vec3(half, height, -half), Vec3(-half, height, half), Vec3(half, height, half)}};
		for (const auto& triangle : corners) {
			for (const Vec3& corner : triangle) {
				MeshVertex vertex;
				vertex.position = corner;
				vertex.normal = Vec3(0.0f, 1.0f, 0.0f);
				vertex.tangent = Vec3(1.0f, 0.0f, 0.0f);
				out.push_back(vertex);
			}
		}
		return out;
	}

	class TerrainRenderFixture : public ShadingTest::MaterialReadbackFixture {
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
			auto* self = static_cast<TerrainRenderFixture*>(user);
			auto* source = New<FunctionSource>(MemTag::Scene, ModelGrid(), self->_half, self->_shape, NodeForm::Model);
			source->ScaleErrors(self->_scaledFirst, self->_scaledLast, self->_errorFactor);
			source->SetNormals(self->_normals, self->_tilt);
			source->SetWideLevel(self->_wideLevel);
			return source;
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

		TerrainImpl::TerrainRuntime* Runtime() { return _terrain ? TerrainImpl::TerrainAccess::GetRuntime(*_terrain) : nullptr; }

		bool Settle(const Vec3& eye) {
			if (!_terrain) {
				return false;
			}
			TerrainImpl::TerrainAccess::Tick(*_terrain, 0.0f);
			for (u32 round = 0; round < 2000 && Runtime() && !Runtime()->IsInitialized(); ++round) {
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
				TerrainImpl::TerrainAccess::Tick(*_terrain, 0.0f);
			}
			TerrainImpl::TerrainRuntime* runtime = Runtime();
			if (!runtime || !runtime->IsInitialized()) {
				return false;
			}
			const TerrainImpl::StoreViewer viewer{eye - _terrain->GetOwner()->GetWorldPosition(), 1.0f};
			runtime->GetStore().Finish({&viewer, 1});
			return runtime->GetStore().GetCounters().resident > 0;
		}

		MaterialAsset* LoadUnlitColor(const char* file, const Color& color) {
			Asset* unlit = AssetDatabase::LoadAsset(Path("engine://Shaders/Unlit.hlsl"));
			if (!unlit) {
				return nullptr;
			}
			return LoadMaterial(file, unlit->assetId,
								"\t\"colors\": { \"baseColor\": [" + std::to_string(color.r) + ", " + std::to_string(color.g) + ", " +
									std::to_string(color.b) + ", " + std::to_string(color.a) + "] }");
		}

		Handle<Light> AddSun(Handle<Scene> scene, const Vec3& euler, bool shadows, f32 intensity = 1.0f) {
			Handle<SceneObject> sun = SceneSystem::CreateObject("Sun", scene);
			sun->SetLocalRotation(Quat::FromEuler(euler));
			Handle<Light> light = sun->AddComponent<Light>();
			light->SetLightType(LightType::Directional);
			light->SetIntensity(intensity);
			light->SetCastShadows(shadows);
			return light;
		}

		static ViewDesc LookingDown(const Vec3& eye, f32 width) {
			ViewDesc desc;
			desc.view = Mat4::LookAt(eye, eye - Vec3(0.0f, 1.0f, 0.0f), Vec3(0.0f, 0.0f, 1.0f));
			desc.projection = Mat4::OrthographicReverseZ(-width * 0.5f, width * 0.5f, -width * 0.5f, width * 0.5f, 0.5f, 2000.0f);
			desc.cameraPosition = eye;
			desc.clearColor = Color::Black();
			return desc;
		}

		static ViewDesc Looking(const Vec3& eye, const Vec3& target, f32 fovDegrees) {
			ViewDesc desc;
			desc.view = Mat4::LookAt(eye, target);
			desc.projection = Mat4::PerspectiveReverseZ(fovDegrees, 1.0f, 0.1f, 5000.0f);
			desc.cameraPosition = eye;
			desc.clearColor = Color::Black();
			return desc;
		}

		Shape _shape = Shape::Model;
		i32 _half = 1;
		u32 _scaledFirst = 0;
		u32 _scaledLast = 0;
		f32 _errorFactor = 1.0f;
		bool _normals = true;
		f64 _tilt = 0.0;
		i32 _wideLevel = -1;
		TerrainAsset* _asset = nullptr;
		Handle<Terrain> _terrain;
	};

} // namespace TerrainTest

#endif
