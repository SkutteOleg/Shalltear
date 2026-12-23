#pragma once

#ifndef SHALLTEAR_SHARED

#include "EngineShaders.h"
#include "ShadingHarness.h"
#include "TerrainFixtures.h"

#include "Shalltear/Core/Graphics/Camera.h"
#include "Shalltear/Core/Graphics/LODGroup.h"
#include "Shalltear/Core/Graphics/MeshRenderer.h"
#include "Shalltear/Core/Graphics/ProceduralRenderer.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Module/ModuleAPI.h"
#include "Shalltear/Core/Module/ModuleSystem.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Scene/Prefab.h"
#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainLayer.h"

#include "Draw/Pools.h"
#include "TerrainPackage.h"
#include "TerrainRuntime.h"

#include <chrono>
#include <cmath>
#include <thread>

SLT_DECLARE_LINKED_PACKAGE(Terrain)

namespace TerrainTest {

	using namespace Shalltear;

	inline constexpr const char* LIT_SHADER_ID = "5d0eee565c0eb506-d813bbcaa86ba3a8";

	inline constexpr const char* GROUND_SHADER = "#pragma shalltear_blend opaque\n"
												 "#pragma shalltear_depth test_write\n"
												 "#pragma shalltear_cull back\n"
												 "#pragma shalltear_depth_program clip value\n"
												 "#include \"Terrain/TerrainVertex.hlsli\"\n"
												 "#include \"Terrain/TerrainData.hlsli\"\n"
												 "#include \"Terrain/TerrainDepth.hlsli\"\n"
												 "[[vk::binding(0, 1)]] cbuffer ShalltearMaterial { float4 baseColor; };\n"
												 "TerrainVaryings VSMain(uint vertexId : SV_VertexID, uint instance : SV_InstanceID) {\n"
												 "\tTerrainVaryings output = TerrainVertex(vertexId, instance);\n"
												 "#ifdef SWAYS\n"
												 "\toutput.positionCS.y += 0.001 * sin(ShalltearTimeParameters().x);\n"
												 "#endif\n"
												 "\treturn output;\n"
												 "}\n"
												 "#if !defined(SHALLTEAR_DEPTH_PROGRAM) && !defined(SHALLTEAR_DEPTH_NO_COLOR) && !defined(SHALLTEAR_DEPTH_VALUE)\n"
												 "float4 PSMain(TerrainVaryings input) : SV_Target0 {\n"
												 "#ifdef HOLES\n"
												 "\tclip(input.positionRWS.y + 1000.0);\n"
												 "#endif\n"
												 "\treturn baseColor;\n"
												 "}\n"
												 "#endif\n";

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
			ModuleSystem::Initialize();
			SLT_CALL_LINKED_PACKAGE(Terrain, &_token);
			TerrainImpl::RegisterSourceFactory(&MakeSource, this, this);
		}

		str ProjectSettingsDocument() const override { return "[Terrain]\nlayerTextureSize = 64\n"; }

		void TearDown() override {
			_terrain = {};
			SceneSystem::Terminate();
			SceneSystem::Initialize();
			TerrainImpl::UnregisterSourceFactoriesOwnedBy(this);
			if (_asset) {
				Delete(_asset);
				_asset = nullptr;
			}
			for (TerrainLayer* layer : _layers) {
				Delete(layer);
			}
			_layers.clear();
			for (TextureAsset* texture : _textures) {
				texture->texture = {};
				Delete(texture);
			}
			_textures.clear();
			TerrainImpl::ShutdownPackage();
			AssetImporterRegistry::UnregisterOwnedBy(&_token);
			FrameStages::UnregisterOwnedBy(&_token);
			ModuleSystem::Terminate();
			MaterialReadbackFixture::TearDown();
		}

		bool Ready() { return RenderSystem::IsRenderingAvailable() && EngineShaders::Import(); }

		static TerrainImpl::IPageSource* MakeSource(const TerrainAsset&, void* user) {
			auto* self = static_cast<TerrainRenderFixture*>(user);
			auto* source = New<FunctionSource>(MemTag::Scene, ModelGrid(), self->_half, self->_shape, NodeForm::Model);
			source->ScaleErrors(self->_scaledFirst, self->_scaledLast, self->_errorFactor);
			source->SetNormals(self->_normals, self->_tilt);
			source->SetWideLevel(self->_wideLevel);
			source->SetLayers(self->_weights, self->_weightCount);
			source->SetDetails(self->_details, self->_detailKinds);
			source->SetTrees(self->_trees);
			return source;
		}

		TextureAsset* MakeLayerTexture(Vec2I size, bool sRGB, const std::function<Color32(i32 x, i32 y)>& texel) {
			TextureAsset* texture = New<TextureAsset>(MemTag::Asset);
			texture->size = size;
			texture->format = sRGB ? RHI::Format::RGBA8SRGB : RHI::Format::RGBA8Unorm;
			texture->storedMipLevels = 1;
			texture->pixels.resize(static_cast<size_t>(size.x) * size.y * 4);
			for (i32 y = 0; y < size.y; ++y) {
				for (i32 x = 0; x < size.x; ++x) {
					const Color32 value = texel(x, y);
					u8* to = texture->pixels.data() + (static_cast<size_t>(y) * size.x + x) * 4;
					to[0] = value.r;
					to[1] = value.g;
					to[2] = value.b;
					to[3] = value.a;
				}
			}
			_textures.push_back(texture);
			return texture;
		}

		TerrainLayer* AddLayer(const Color32& color, TextureAsset* mask = nullptr) {
			TerrainLayer* layer = New<TerrainLayer>(MemTag::Asset);
			layer->color = Handle<TextureAsset>(MakeLayerTexture({4, 4}, true, [color](i32, i32) { return color; }));
			layer->mask = Handle<TextureAsset>(mask);
			_layers.push_back(layer);
			if (!_asset) {
				_asset = New<TerrainAsset>(MemTag::Asset);
			}
			_asset->layers.push_back(Handle<TerrainLayer>(layer));
			return layer;
		}

		bool SettleLayers(ViewTargetId target, const ViewDesc& desc) {
			for (u32 frame = 0; frame < 400; ++frame) {
				RenderSystem::SubmitView(target, desc);
				RenderSystem::RenderAll();
				TerrainImpl::TerrainRuntime* runtime = Runtime();
				if (frame >= 2 && runtime && runtime->GetPools() && runtime->GetPools()->GetLayers().GetPending() == 0) {
					RenderSystem::SubmitView(target, desc);
					RenderSystem::RenderAll();
					return true;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
			return false;
		}

		static Color32 Read(const Vector<u8>& pixels, Vec2I size, i32 x, i32 y) {
			const size_t index = (static_cast<size_t>(y) * size.x + x) * 4;
			return Color32(pixels[index], pixels[index + 1], pixels[index + 2], pixels[index + 3]);
		}

		static Vec2 PixelOf(const ViewDesc& desc, Vec2I size, const Vec3& point) {
			const Vec4 clip = desc.projection * desc.view * Vec4(point.x, point.y, point.z, 1.0f);
			const f32 x = clip.x / clip.w;
			const f32 y = clip.y / clip.w;
			return Vec2((x * 0.5f + 0.5f) * static_cast<f32>(size.x) - 0.5f, (0.5f - y * 0.5f) * static_cast<f32>(size.y) - 0.5f);
		}

		static Color32 ReadAt(const Vector<u8>& pixels, Vec2I size, const ViewDesc& desc, const Vec3& point) {
			const Vec2 pixel = PixelOf(desc, size, point);
			const i32 x = std::clamp(static_cast<i32>(std::lround(pixel.x)), 0, size.x - 1);
			const i32 y = std::clamp(static_cast<i32>(std::lround(pixel.y)), 0, size.y - 1);
			return Read(pixels, size, x, y);
		}

		static f32 RedBlueCrossing(const Vector<u8>& pixels, Vec2I size, const ViewDesc& desc, f32 fromX, f32 toX, f32 z) {
			f32 previous = 0.0f;
			for (f32 x = fromX; x <= toX; x += 1.0f / 32.0f) {
				const Color32 color = ReadAt(pixels, size, desc, Vec3(x, 0.0f, z));
				const f32 value = static_cast<f32>(color.r) - static_cast<f32>(color.b);
				if (x > fromX && (previous > 0.0f) != (value > 0.0f)) {
					return x;
				}
				previous = value;
			}
			return toX + 1.0f;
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

		MeshRenderer* AddPart(Handle<Scene> scene, Handle<SceneObject> root, const char* name, MaterialAsset* material, const Vec3& size) {
			Asset* cube = AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Cube)));
			if (!cube || !material) {
				return nullptr;
			}
			Handle<SceneObject> part = SceneSystem::CreateObject(name, scene);
			part->SetParent(root);
			part->SetLocalPosition(Vec3(0.0f, size.y * 0.5f, 0.0f));
			part->SetLocalScale(size);
			Handle<MeshRenderer> renderer = part->AddComponent<MeshRenderer>();
			renderer->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(cube)));
			renderer->SetMaterial(0, Handle<MaterialAsset>(material));
			return renderer.Get();
		}

		Guid MakeTreePrefab(Handle<Scene> scene, const char* name, const Color& nearColor, const Color& farColor, const Vec3& size) {
			const str file = str(name) + ".prefab";
			Handle<SceneObject> root = SceneSystem::CreateObject(name, scene);
			MeshRenderer* nearPart = AddPart(scene, root, "Near", LoadUnlitColor((str(name) + "Near.mat").c_str(), nearColor), size);
			MeshRenderer* farPart = AddPart(scene, root, "Far", LoadUnlitColor((str(name) + "Far.mat").c_str(), farColor), size);
			if (!nearPart || !farPart) {
				return {};
			}
			Handle<LODGroup> group = root->AddComponent<LODGroup>();
			group->SetFadeMode(LODFadeMode::None);
			group->AddLevel(0.25f).objects.push_back(nearPart->GetOwner());
			group->AddLevel(0.0f).objects.push_back(farPart->GetOwner());
			const Guid saved = SceneSystem::SavePrefab(root, Path("project://" + file));
			SceneSystem::Destroy(root);
			return saved;
		}

		TerrainTreeKind& AddTreeKind(const Guid& prefab) {
			if (!_asset) {
				_asset = New<TerrainAsset>(MemTag::Asset);
			}
			TerrainTreeKind& kind = _asset->trees.emplace_back();
			kind.prefab = Handle<PrefabAsset>(static_cast<PrefabAsset*>(AssetDatabase::LoadAssetByGuid(prefab)));
			return kind;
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
		LayerWeights _weights;
		u32 _weightCount = 1;
		std::function<u8(u16, i64, i64)> _details;
		u32 _detailKinds = 0;
		std::vector<FixtureTree> _trees;
		TerrainAsset* _asset = nullptr;
		Handle<Terrain> _terrain;
		std::vector<TerrainLayer*> _layers;
		std::vector<TextureAsset*> _textures;
		char _token = 0;
	};

} // namespace TerrainTest

#endif
