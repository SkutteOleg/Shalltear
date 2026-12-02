#include "TestsPCH.h"

#include "ShadingHarness.h"
#include "TestImages.h"

#include "Asset/EngineBuiltins.h"
#include "Graphics/CameraRelative.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Graphics/Decal.h"
#include "Shalltear/Core/Graphics/Light.h"
#include "Shalltear/Core/Graphics/MeshRenderer.h"
#include "Shalltear/Core/Graphics/PrimitiveMesh.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/Serialization/JSON.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <vector>

using namespace Shalltear;
using ShadingTest::MaterialReadbackFixture;

namespace {

	constexpr const char* WRAP_SHADER =
		"#define SHALLTEAR_CUSTOM_LIGHTING\n"
		"#pragma shalltear_template lit\n"
		"[[vk::binding(0, 1)]] cbuffer ShalltearMaterial { float4 baseColor; };\n"
		"float3 ShalltearLightingFunction(ShalltearSurfaceInput input, ShalltearSurface surface, float3 normalWS, ShalltearLightSample light) {\n"
		"\tfloat wrap = dot(normalWS, light.direction) * 0.5 + 0.5;\n"
		"\treturn surface.baseColor * light.color * light.attenuation * wrap * wrap;\n"
		"}\n"
		"void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {\n"
		"\tsurface.baseColor = baseColor.rgb;\n"
		"\tsurface.metallic = 0.0;\n"
		"}\n";

	constexpr Vec3 FarAway{-1024.0f, 0.0f, -256.0f};
	constexpr f32 EYE_DISTANCE = 1.0f / 64.0f;
	constexpr i32 PICTURE_SIZE = 256;
	constexpr u16 QUADRANT_SIZE = 8;

	struct Picture {
		Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
	};

	u8 Channel(const Picture& picture, i32 x, i32 y, i32 channel) {
		return picture.pixels[(static_cast<size_t>(y) * picture.size.x + x) * 4 + channel];
	}

	u32 Speckles(const Picture& picture) {
		u32 count = 0;
		for (i32 y = 1; y + 1 < picture.size.y; ++y) {
			for (i32 x = 1; x + 1 < picture.size.x; ++x) {
				for (i32 channel = 0; channel < 3; ++channel) {
					std::array<i32, 9> window{};
					size_t slot = 0;
					for (i32 dy = -1; dy <= 1; ++dy) {
						for (i32 dx = -1; dx <= 1; ++dx) {
							window[slot++] = Channel(picture, x + dx, y + dy, channel);
						}
					}
					std::nth_element(window.begin(), window.begin() + 4, window.end());
					if (std::abs(Channel(picture, x, y, channel) - window[4]) > 12) {
						++count;
						break;
					}
				}
			}
		}
		return count;
	}

	u32 Differing(const Picture& a, const Picture& b, i32 levels) {
		u32 count = 0;
		for (i32 y = 0; y < a.size.y; ++y) {
			for (i32 x = 0; x < a.size.x; ++x) {
				for (i32 channel = 0; channel < 3; ++channel) {
					if (std::abs(Channel(a, x, y, channel) - Channel(b, x, y, channel)) > levels) {
						++count;
						break;
					}
				}
			}
		}
		return count;
	}

	u32 Lit(const Picture& picture) {
		u32 count = 0;
		for (i32 y = 0; y < picture.size.y; ++y) {
			for (i32 x = 0; x < picture.size.x; ++x) {
				count += Channel(picture, x, y, 1) > 40 ? 1u : 0u;
			}
		}
		return count;
	}

	class FarOriginFixture : public MaterialReadbackFixture {
	protected:
		MaterialAsset* _wrap = nullptr;
		Handle<MeshAsset> _sphere;
		Handle<MeshAsset> _cube;
		ViewTargetId _target = INVALID_VIEW_TARGET;

		void TearDown() override {
			if (_target != INVALID_VIEW_TARGET) {
				RenderSystem::DestroyViewTarget(_target);
			}
			MaterialReadbackFixture::TearDown();
		}

		bool Prepare() {
			WriteProjectFile("Wrap.hlsl", WRAP_SHADER);
			Asset* shader = AssetDatabase::LoadAsset(Path("project://Wrap.hlsl"));
			if (!shader) {
				return false;
			}
			_wrap = LoadMaterial("Wrap.mat", shader->assetId, "\t\"colors\": { \"baseColor\": [1, 1, 1, 1] }");
			_sphere = Handle<MeshAsset>(static_cast<MeshAsset*>(AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Sphere)))));
			_cube = Handle<MeshAsset>(static_cast<MeshAsset*>(AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Cube)))));
			_target = RenderSystem::CreateViewTarget({PICTURE_SIZE, PICTURE_SIZE});
			return _wrap && _sphere.Get() && _cube.Get() && _target != INVALID_VIEW_TARGET;
		}

		TextureAsset* QuadrantTexture() {
			std::vector<u8> rgba(static_cast<size_t>(QUADRANT_SIZE) * QUADRANT_SIZE * 4, 255);
			for (i32 y = 0; y < QUADRANT_SIZE / 2; ++y) {
				for (i32 x = 0; x < QUADRANT_SIZE / 2; ++x) {
					u8* texel = &rgba[(static_cast<size_t>(y) * QUADRANT_SIZE + x) * 4];
					texel[0] = texel[1] = texel[2] = 0;
				}
			}
			TestImages::WriteTGA(_root / "Quadrants.tga", QUADRANT_SIZE, QUADRANT_SIZE, rgba.data());
			const Path path("project://Quadrants.tga");
			AssetDatabase::EnsureAssetIdentity(path);
			JSONValue settings = JSONValue::MakeObject();
			settings.AddMember("sRGB", JSONValue::MakeBool(false));
			settings.AddMember("compression", JSONValue::MakeString("none"));
			settings.AddMember("generateMips", JSONValue::MakeBool(false));
			settings.AddMember("filter", JSONValue::MakeString("point"));
			if (!AssetDatabase::WriteImporterSettings(path, settings) || !AssetDatabase::ReimportAsset(path)) {
				return nullptr;
			}
			return static_cast<TextureAsset*>(AssetDatabase::LoadAsset(path));
		}

		Handle<SceneObject> AddMesh(Handle<Scene> scene, Handle<MeshAsset> mesh, const Vec3& position, const Vec3& scale) {
			Handle<SceneObject> object = SceneSystem::CreateObject("Mesh", scene);
			object->SetLocalPosition(position);
			object->SetLocalScale(scale);
			Handle<MeshRenderer> renderer = object->AddComponent<MeshRenderer>();
			renderer->SetMesh(mesh);
			renderer->SetMaterial(0, Handle<MaterialAsset>(_wrap));
			return object;
		}

		Handle<Light> AddLight(Handle<Scene> scene, LightType type, const Vec3& position, const Vec3& forward, f32 intensity, bool shadows) {
			Handle<SceneObject> object = SceneSystem::CreateObject("Light", scene);
			object->SetLocalPosition(position);
			object->SetLocalRotation(Quat::LookRotation(forward.Normalized()));
			Handle<Light> light = object->AddComponent<Light>();
			light->SetLightType(type);
			light->SetIntensity(intensity);
			light->SetRange(10.0f);
			light->SetCastShadows(shadows);
			return light;
		}

		void Render(const Vec3& offset, Picture& out) {
			const Vec3 surface = offset + Vec3(0.0f, 0.0f, 0.5f);
			const Vec3 eye = surface + Vec3(0.0f, 0.0f, EYE_DISTANCE);
			ViewDesc desc;
			desc.view = Mat4::LookAt(eye, surface);
			desc.projection = Mat4::PerspectiveReverseZ(75.0f, 1.0f, 1.0f / 1024.0f, 64.0f);
			desc.cameraPosition = eye;
			desc.clearColor = Color::Black();
			RenderSystem::SubmitView(_target, desc);
			RenderSystem::RenderAll();
			ASSERT_TRUE(RenderSystem::ReadbackViewTarget(_target, out.pixels, out.size));
		}
	};

} // anonymous namespace

TEST_F(FarOriginFixture, CloseUpMatchesOrigin) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	ASSERT_TRUE(Prepare());

	Picture pictures[2];
	const Vec3 offsets[2] = {Vec3::Zero(), FarAway};
	for (u32 i = 0; i < 2; ++i) {
		Handle<Scene> scene = SceneSystem::CreateScene("CloseUp");
		AddMesh(scene, _sphere, offsets[i], Vec3::One());
		AddLight(scene, LightType::Directional, offsets[i], Vec3(-1.0f, -0.25f, -0.5f), 0.5f, false);
		AddLight(scene, LightType::Point, offsets[i] + Vec3(0.75f, 0.25f, 1.0f), Vec3(0.0f, 0.0f, -1.0f), 0.5f, false);
		SceneSystem::EndFrame();
		Render(offsets[i], pictures[i]);
		SceneSystem::UnloadScene(scene);
		SceneSystem::EndFrame();
	}

	EXPECT_GT(Lit(pictures[0]), 1000u);
	EXPECT_EQ(Differing(pictures[0], pictures[1], 0), 0u);
}

TEST_F(FarOriginFixture, PointShadowHasNoSpeckles) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	ASSERT_TRUE(Prepare());

	Picture pictures[2];
	const Vec3 offsets[2] = {Vec3::Zero(), FarAway};
	for (u32 i = 0; i < 2; ++i) {
		const Vec3 surface = offsets[i] + Vec3(0.0f, 0.0f, 0.5f);
		Handle<Scene> scene = SceneSystem::CreateScene("PointShadow");
		AddMesh(scene, _sphere, offsets[i], Vec3::One());
		AddMesh(scene, _cube, surface + Vec3(0.625f, -0.25f, 0.0f), Vec3(0.03125f, 0.5f, 0.5f));
		AddLight(scene, LightType::Point, surface + Vec3(1.25f, 0.0f, 0.0f), Vec3(-1.0f, 0.0f, 0.0f), 3.0f, true);
		SceneSystem::EndFrame();
		Render(offsets[i], pictures[i]);
		SceneSystem::UnloadScene(scene);
		SceneSystem::EndFrame();
	}

	const u32 originSpeckles = Speckles(pictures[0]);
	const u32 farSpeckles = Speckles(pictures[1]);
	EXPECT_GT(Lit(pictures[0]), 1000u);
	EXPECT_LE(farSpeckles, originSpeckles * 2 + 64) << originSpeckles << " at origin";
	EXPECT_LE(Differing(pictures[0], pictures[1], 12), 256u);
}

TEST_F(FarOriginFixture, SunShadowHasNoSpeckles) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	ASSERT_TRUE(Prepare());

	Picture pictures[2];
	const Vec3 offsets[2] = {Vec3::Zero(), FarAway};
	for (u32 i = 0; i < 2; ++i) {
		const Vec3 surface = offsets[i] + Vec3(0.0f, 0.0f, 0.5f);
		Handle<Scene> scene = SceneSystem::CreateScene("SunShadow");
		AddMesh(scene, _sphere, offsets[i], Vec3::One());
		AddMesh(scene, _cube, surface + Vec3(0.5f, -0.125f, 0.0f), Vec3(0.03125f, 0.5f, 0.5f));
		AddLight(scene, LightType::Directional, offsets[i], Vec3(-1.0f, -0.25f, 0.0f), 2.0f, true);
		SceneSystem::EndFrame();
		Render(offsets[i], pictures[i]);
		SceneSystem::UnloadScene(scene);
		SceneSystem::EndFrame();
	}

	const u32 originSpeckles = Speckles(pictures[0]);
	const u32 farSpeckles = Speckles(pictures[1]);
	EXPECT_GT(Lit(pictures[0]), 1000u);
	EXPECT_LE(farSpeckles, originSpeckles * 2 + 64) << originSpeckles << " at origin";
}

TEST_F(FarOriginFixture, DecalAndCookieMatchOrigin) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	ASSERT_TRUE(Prepare());
	TextureAsset* quadrants = QuadrantTexture();
	ASSERT_NE(quadrants, nullptr);
	const str body = "\t\"colors\": { \"baseColor\": [1, 0, 0, 1] },\n\t\"textures\": { \"baseColorTexture\": \"" + quadrants->assetId.ToString() + "\" }";
	MaterialAsset* decalMaterial = LoadMaterial("Decal.mat", EngineBuiltins::DecalShader, body);
	ASSERT_NE(decalMaterial, nullptr);

	Picture pictures[2];
	const Vec3 offsets[2] = {Vec3::Zero(), FarAway};
	for (u32 i = 0; i < 2; ++i) {
		const Vec3 surface = offsets[i] + Vec3(0.0f, 0.0f, 0.5f);
		Handle<Scene> scene = SceneSystem::CreateScene("DecalAndCookie");
		AddMesh(scene, _sphere, offsets[i], Vec3::One());
		Handle<SceneObject> decalObject = SceneSystem::CreateObject("Decal", scene);
		decalObject->SetLocalPosition(surface);
		decalObject->SetLocalRotation(Quat::AngleAxis(180.0f, Vec3::Up()));
		Handle<Decal> decal = decalObject->AddComponent<Decal>();
		decal->SetMaterial(Handle<MaterialAsset>(decalMaterial));
		decal->SetSize(Vec3(1.0f / 32.0f, 1.0f / 32.0f, 1.0f / 16.0f));
		decal->SetPivot(Vec3::Zero());
		Handle<Light> spot =
			AddLight(scene, LightType::Spot, surface + Vec3(-1.0f / 256.0f, -1.0f / 256.0f, 0.25f), Vec3(0.0f, 0.0f, -1.0f), 1.0f / 32.0f, false);
		spot->SetSpotAngleDeg(90.0f);
		spot->SetCookie(Handle<TextureAsset>(quadrants));
		SceneSystem::EndFrame();
		Render(offsets[i], pictures[i]);
		SceneSystem::UnloadScene(scene);
		SceneSystem::EndFrame();
	}

	u32 red = 0;
	u32 dark = 0;
	for (i32 y = 0; y < PICTURE_SIZE; ++y) {
		for (i32 x = 0; x < PICTURE_SIZE; ++x) {
			red += Channel(pictures[0], x, y, 0) > 150 && Channel(pictures[0], x, y, 1) < 8 ? 1u : 0u;
			dark += Channel(pictures[0], x, y, 0) < 100 ? 1u : 0u;
		}
	}
	EXPECT_GT(red, 1000u);
	EXPECT_GT(dark, static_cast<u32>(PICTURE_SIZE * PICTURE_SIZE) / 4 + 4096);
	EXPECT_EQ(Differing(pictures[0], pictures[1], 0), 0u);
}

TEST(CameraRelativeTest, FarClipMatchesDoublePrecision) {
	const Vec3 eye(-1024.3f, 2.7f, -255.9f);
	const Mat4 view = Mat4::LookAt(eye, eye + Vec3(0.3f, -0.2f, -1.0f));
	const Mat4 projection = Mat4::PerspectiveReverseZ(60.0f, 1.5f, 0.01f, 100.0f);
	const Mat4 relative = GraphicsInternal::RelativeViewProjection(view, projection, eye);
	f32 worst = 0.0f;
	for (i32 i = 0; i < 64; ++i) {
		const Vec3 point = eye + Vec3(0.01f * static_cast<f32>(i % 4) - 0.015f, 0.01f * static_cast<f32>((i / 4) % 4) - 0.015f,
									  -0.05f - 0.01f * static_cast<f32>(i / 16));
		f64 viewSpace[4] = {};
		f64 expected[4] = {};
		for (size_t row = 0; row < 4; ++row) {
			viewSpace[row] = static_cast<f64>(view(row, 0)) * point.x + static_cast<f64>(view(row, 1)) * point.y +
							 static_cast<f64>(view(row, 2)) * point.z + static_cast<f64>(view(row, 3));
		}
		for (size_t row = 0; row < 4; ++row) {
			for (size_t k = 0; k < 4; ++k) {
				expected[row] += static_cast<f64>(projection(row, k)) * viewSpace[k];
			}
		}
		const Vec3 offset = point - eye;
		const Vec4 clip = relative * Vec4(offset.x, offset.y, offset.z, 1.0f);
		for (size_t axis = 0; axis < 3; ++axis) {
			const f64 actual = static_cast<f64>(clip[axis]) / static_cast<f64>(clip.w);
			worst = std::max(worst, static_cast<f32>(std::abs(actual - expected[axis] / expected[3])));
		}
	}
	EXPECT_LT(worst, 1e-5f);
}
