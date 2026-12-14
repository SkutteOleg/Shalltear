#include "TestsPCH.h"

#include "ShadingHarness.h"

#include "Shalltear/Core/Graphics/InstancedMeshRenderer.h"
#include "Shalltear/Core/Graphics/Light.h"
#include "Shalltear/Core/Graphics/LODGroup.h"
#include "Shalltear/Core/Graphics/MaterialAsset.h"
#include "Shalltear/Core/Graphics/MeshRenderer.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"
#include "Shalltear/Core/Jobs/JobSystem.h"

#include <string>

using namespace Shalltear;

namespace {

	using namespace ShadingTest;

	constexpr const char* POSITION_SURFACE =
		"#pragma shalltear_template unlit\n"
		"#pragma shalltear_blend opaque\n"
		"#pragma shalltear_depth test_write\n"
		"#pragma shalltear_cull back\n"
		"#pragma shalltear_default tint 1 1 1 1\n"
		"[[vk::binding(0, 1)]] cbuffer ShalltearMaterial { float4 tint; };\n"
		"void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {\n"
		"\tsurface.baseColor = saturate(float3(input.objectToWorld._m03 * 0.1 + 0.5, input.objectToWorld._m23 * 0.1 + 0.5,\n"
		"\t\t\t\t\t\t\t\t\t\t  0.5 + input.positionWS.z + input.objectToWorld._m23 * -1.0)) * tint.rgb;\n"
		"\tsurface.alpha = tint.a;\n"
		"}\n";

	constexpr const char* COLOR_SURFACE =
		"#pragma shalltear_template unlit\n"
		"#pragma shalltear_blend opaque\n"
		"#pragma shalltear_depth test_write\n"
		"#pragma shalltear_cull back\n"
		"void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {\n"
		"\tsurface.baseColor = input.color.rgb;\n"
		"\tsurface.alpha = 1.0;\n"
		"}\n";

	constexpr f32 ROW_X[] = {-3.0f, -1.5f, 0.0f, 1.5f, 3.0f};
	constexpr bool ROW_MIRRORED[] = {false, true, false, true, false};
	constexpr u32 ROW_COUNT = static_cast<u32>(std::size(ROW_X));

	struct Frame {
		Vector<u8> pixels;
		Vec2I size{};
		GraphicsStats stats;
	};

	MeshInstance At(const Vec3& position, const Vec3& scale = Vec3(1.0f, 1.0f, 1.0f), const Color& color = Color::White()) {
		MeshInstance instance;
		instance.position = position;
		instance.scale = scale;
		instance.color = color;
		return instance;
	}

	class InstancedRendererFixture : public MaterialReadbackFixture {
	protected:
		Handle<Scene> _scene;
		ViewTargetId _target = INVALID_VIEW_TARGET;
		Handle<MeshAsset> _cube;
		Handle<MeshAsset> _plane;
		bool _jobs = false;

		void TearDown() override {
			if (_target != INVALID_VIEW_TARGET) {
				RenderSystem::DestroyViewTarget(_target);
			}
			if (_scene.IsValid()) {
				SceneSystem::UnloadScene(_scene);
				SceneSystem::EndFrame();
			}
			MaterialReadbackFixture::TearDown();
			if (_jobs) {
				JobSystem::Terminate();
			}
		}

		bool Ready() {
			if (!RenderSystem::IsRenderingAvailable() || !CompilerAvailable()) {
				return false;
			}
			_cube = Handle<MeshAsset>(static_cast<MeshAsset*>(AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Cube)))));
			_plane = Handle<MeshAsset>(static_cast<MeshAsset*>(AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Plane)))));
			_scene = SceneSystem::CreateScene("Instanced");
			_target = RenderSystem::CreateViewTarget({128, 128});
			return _cube.IsValid() && _plane.IsValid() && _target != INVALID_VIEW_TARGET;
		}

		MaterialAsset* Material(const char* shaderFile, const char* source, const char* materialFile) {
			WriteProjectFile(shaderFile, str(source));
			auto* shader = static_cast<ShaderAsset*>(AssetDatabase::LoadAsset(Path(str("project://") + shaderFile)));
			if (!shader || shader->variants.empty()) {
				return nullptr;
			}
			return LoadMaterial(materialFile, shader->assetId, {});
		}

		Handle<InstancedMeshRenderer> AddInstanced(const Handle<MeshAsset>& mesh, MaterialAsset* material, std::span<const MeshInstance> instances,
												   const Vec3& position = Vec3::Zero()) {
			Handle<SceneObject> object = SceneSystem::CreateObject("Instanced", _scene);
			object->SetLocalPosition(position);
			Handle<InstancedMeshRenderer> renderer = object->AddComponent<InstancedMeshRenderer>();
			renderer->SetMesh(mesh);
			renderer->SetMaterial(0, Handle<MaterialAsset>(material));
			renderer->SetInstances(instances);
			return renderer;
		}

		Handle<MeshRenderer> AddRenderer(const Handle<MeshAsset>& mesh, MaterialAsset* material, const Vec3& position, const Vec3& scale) {
			Handle<SceneObject> object = SceneSystem::CreateObject("Object", _scene);
			object->SetLocalPosition(position);
			object->SetLocalScale(scale);
			Handle<MeshRenderer> renderer = object->AddComponent<MeshRenderer>();
			renderer->SetMesh(mesh);
			renderer->SetMaterial(0, Handle<MaterialAsset>(material));
			return renderer;
		}

		static ViewDesc RowView() {
			ViewDesc desc;
			const Vec3 eye(0.0f, 0.0f, 10.0f);
			desc.view = Mat4::LookAt(eye, Vec3::Zero());
			desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
			desc.cameraPosition = eye;
			desc.clearColor = Color::Black();
			desc.tonemap = false;
			return desc;
		}

		Frame Render(const ViewDesc& desc) {
			SceneSystem::EndFrame();
			Frame frame;
			RenderSystem::SubmitView(_target, desc);
			RenderSystem::RenderAll();
			frame.stats = RenderSystem::GetStats();
			EXPECT_TRUE(RenderSystem::ReadbackViewTarget(_target, frame.pixels, frame.size));
			return frame;
		}

		static Vec2I Project(const ViewDesc& desc, const Vec3& world, Vec2I size) {
			const Vec4 clip = (desc.projection * desc.view) * Vec4(world, 1.0f);
			return Vec2I{static_cast<i32>((clip.x / clip.w + 1.0f) * 0.5f * static_cast<f32>(size.x)),
						 static_cast<i32>((1.0f - clip.y / clip.w) * 0.5f * static_cast<f32>(size.y))};
		}

		static Vec3 Texel(const Frame& frame, Vec2I at) {
			const size_t index = (static_cast<size_t>(at.y) * frame.size.x + at.x) * 4;
			return Vec3(static_cast<f32>(frame.pixels[index]), static_cast<f32>(frame.pixels[index + 1]), static_cast<f32>(frame.pixels[index + 2]));
		}

		static u32 Lit(const Frame& frame) {
			u32 count = 0;
			for (size_t at = 0; at + 3 < frame.pixels.size(); at += 4) {
				count += frame.pixels[at] + frame.pixels[at + 1] + frame.pixels[at + 2] > 0 ? 1u : 0u;
			}
			return count;
		}
	};

} // namespace

TEST(InstancedMeshRendererTest, RangeStopsAtTheEnd) {
	InstanceBatch batch;
	const MeshInstance three[3] = {At(Vec3(1.0f, 0.0f, 0.0f)), At(Vec3(2.0f, 0.0f, 0.0f)), At(Vec3(3.0f, 0.0f, 0.0f))};
	batch.SetInstances(three);
	const MeshInstance two[2] = {At(Vec3(7.0f, 0.0f, 0.0f)), At(Vec3(8.0f, 0.0f, 0.0f))};
	EXPECT_TRUE(batch.SetInstanceRange(1, two));
	EXPECT_EQ(batch.GetInstance(2).position.x, 8.0f);
	EXPECT_FALSE(batch.SetInstanceRange(2, two));
	EXPECT_FALSE(batch.SetInstanceRange(4, {}));
	EXPECT_EQ(batch.GetInstance(2).position.x, 8.0f);
	batch.ResizeInstances(1);
	EXPECT_EQ(batch.GetInstanceCount(), 1u);
	EXPECT_FALSE(batch.GetBounds().IsValid());
}

TEST_F(InstancedRendererFixture, ThousandInstancesDrawInOneDraw) {
	if (!Ready()) {
		GTEST_SKIP() << "no device, or no compiler";
	}
	MaterialAsset* material = Material("Position.hlsl", POSITION_SURFACE, "Shared.mat");
	ASSERT_NE(material, nullptr);
	Vector<MeshInstance> grid{GetMemoryResource(MemTag::Scene)};
	for (u32 row = 0; row < 25; ++row) {
		for (u32 column = 0; column < 40; ++column) {
			grid.push_back(At(Vec3(-3.9f + 0.2f * static_cast<f32>(column), -2.4f + 0.2f * static_cast<f32>(row), 0.0f), Vec3(0.1f, 0.1f, 0.1f)));
		}
	}
	ASSERT_EQ(grid.size(), 1000u);
	const Frame empty = Render(RowView());
	Handle<MeshRenderer> single = AddRenderer(_cube, material, Vec3::Zero(), Vec3(1.0f, 1.0f, 1.0f));
	const Frame one = Render(RowView());
	single->GetOwner()->SetActive(false);
	Handle<InstancedMeshRenderer> renderer = AddInstanced(_cube, material, grid);
	const Frame thousand = Render(RowView());

	EXPECT_EQ(thousand.stats.drawCalls - empty.stats.drawCalls, one.stats.drawCalls - empty.stats.drawCalls);
	EXPECT_GE(thousand.stats.drawCallsSaved - empty.stats.drawCallsSaved, 999u);
	EXPECT_GT(Lit(thousand), Lit(one) / 4);
	EXPECT_EQ(renderer->GetInstanceCount(), 1000u);
}

TEST_F(InstancedRendererFixture, UntintedBatchMatchesMeshRenderers) {
	if (!Ready()) {
		GTEST_SKIP() << "no device, or no compiler";
	}
	MaterialAsset* material = Material("Position.hlsl", POSITION_SURFACE, "Shared.mat");
	ASSERT_NE(material, nullptr);
	Vector<Handle<MeshRenderer>> renderers{GetMemoryResource(MemTag::Scene)};
	Vector<MeshInstance> row{GetMemoryResource(MemTag::Scene)};
	for (u32 i = 0; i < ROW_COUNT; ++i) {
		const Vec3 scale(ROW_MIRRORED[i] ? -1.0f : 1.0f, 1.0f, 1.0f);
		renderers.push_back(AddRenderer(_cube, material, Vec3(ROW_X[i], 0.0f, 0.0f), scale));
		row.push_back(At(Vec3(ROW_X[i], 0.0f, 0.0f), scale));
	}
	const Frame separate = Render(RowView());
	for (const Handle<MeshRenderer>& renderer : renderers) {
		renderer->GetOwner()->SetActive(false);
	}
	AddInstanced(_cube, material, row);
	const Frame batched = Render(RowView());

	ASSERT_EQ(separate.pixels.size(), batched.pixels.size());
	EXPECT_TRUE(separate.pixels == batched.pixels);
	EXPECT_GT(Lit(batched), 0u);
	EXPECT_EQ(batched.stats.triangles, separate.stats.triangles);
}

TEST_F(InstancedRendererFixture, InstancesDrawWithTheirTransformsAndTints) {
	if (!Ready()) {
		GTEST_SKIP() << "no device, or no compiler";
	}
	MaterialAsset* material = Material("Color.hlsl", COLOR_SURFACE, "Color.mat");
	ASSERT_NE(material, nullptr);
	const MeshInstance pair[2] = {At(Vec3(-2.0f, 0.0f, 0.0f), Vec3(1.0f, 1.0f, 1.0f), Color(1.0f, 0.0f, 0.0f, 1.0f)),
								  At(Vec3(2.0f, 1.0f, 0.0f), Vec3(1.0f, 1.0f, 1.0f), Color(0.0f, 1.0f, 0.0f, 1.0f))};
	AddInstanced(_cube, material, pair);
	const ViewDesc desc = RowView();
	const Frame frame = Render(desc);
	const Vec3 left = Texel(frame, Project(desc, Vec3(-2.0f, 0.0f, 0.5f), frame.size));
	const Vec3 right = Texel(frame, Project(desc, Vec3(2.0f, 1.0f, 0.5f), frame.size));
	EXPECT_GT(left.x, 200.0f);
	EXPECT_LT(left.y, 30.0f);
	EXPECT_LT(right.x, 30.0f);
	EXPECT_GT(right.y, 200.0f);
	const Vec3 between = Texel(frame, Project(desc, Vec3(0.0f, -1.5f, 0.5f), frame.size));
	EXPECT_EQ(between, Vec3::Zero());
}

TEST_F(InstancedRendererFixture, OwnerMoveMovesEveryInstance) {
	if (!Ready()) {
		GTEST_SKIP() << "no device, or no compiler";
	}
	MaterialAsset* material = Material("Color.hlsl", COLOR_SURFACE, "Color.mat");
	ASSERT_NE(material, nullptr);
	const MeshInstance pair[2] = {At(Vec3(-1.0f, 0.0f, 0.0f), Vec3(0.5f, 0.5f, 0.5f)), At(Vec3(1.0f, 0.0f, 0.0f), Vec3(0.5f, 0.5f, 0.5f))};
	Handle<InstancedMeshRenderer> renderer = AddInstanced(_cube, material, pair);
	const ViewDesc desc = RowView();
	const Frame before = Render(desc);
	EXPECT_GT(Texel(before, Project(desc, Vec3(-1.0f, 0.0f, 0.25f), before.size)).x, 200.0f);
	renderer->GetOwner()->SetLocalPosition(Vec3(0.0f, 2.0f, 0.0f));
	const Frame after = Render(desc);
	EXPECT_EQ(Texel(after, Project(desc, Vec3(-1.0f, 0.0f, 0.25f), after.size)), Vec3::Zero());
	EXPECT_GT(Texel(after, Project(desc, Vec3(-1.0f, 2.0f, 0.25f), after.size)).x, 200.0f);
	EXPECT_GT(Texel(after, Project(desc, Vec3(1.0f, 2.0f, 0.25f), after.size)).x, 200.0f);

	MeshInstance moved = pair[1];
	moved.position = Vec3(1.0f, -2.0f, 0.0f);
	ASSERT_TRUE(renderer->SetInstance(1, moved));
	const Frame edited = Render(desc);
	EXPECT_GT(Texel(edited, Project(desc, Vec3(1.0f, 0.0f, 0.25f), edited.size)).x, 200.0f);
	EXPECT_EQ(Texel(edited, Project(desc, Vec3(1.0f, 2.0f, 0.25f), edited.size)), Vec3::Zero());
}

TEST_F(InstancedRendererFixture, BatchIsCulledAsOne) {
	if (!Ready()) {
		GTEST_SKIP() << "no device, or no compiler";
	}
	MaterialAsset* material = Material("Color.hlsl", COLOR_SURFACE, "Color.mat");
	ASSERT_NE(material, nullptr);
	const Frame empty = Render(RowView());
	const MeshInstance away[2] = {At(Vec3(40.0f, 0.0f, 0.0f)), At(Vec3(50.0f, 0.0f, 0.0f))};
	Handle<InstancedMeshRenderer> outside = AddInstanced(_cube, material, away);
	const Frame culled = Render(RowView());
	EXPECT_EQ(culled.stats.drawCalls, empty.stats.drawCalls);
	EXPECT_EQ(culled.stats.triangles, empty.stats.triangles);
	outside->GetOwner()->SetActive(false);

	const MeshInstance spread[2] = {At(Vec3(0.0f, 0.0f, 0.0f)), At(Vec3(60.0f, 0.0f, 0.0f))};
	AddInstanced(_cube, material, spread);
	const Frame partly = Render(RowView());
	EXPECT_GT(partly.stats.drawCalls, empty.stats.drawCalls);
	EXPECT_GE(partly.stats.drawCallsSaved - empty.stats.drawCallsSaved, 1u);
}

TEST_F(InstancedRendererFixture, BatchCastsShadowsPerSetting) {
	if (!Ready()) {
		GTEST_SKIP() << "no device, or no compiler";
	}
	const Guid lit = AssetDatabase::LookupGuid(Path("engine://Shaders/Lit.hlsl"));
	ASSERT_TRUE(lit.IsValid());
	MaterialAsset* shared = LoadMaterial("Shared.mat", lit, {});
	ASSERT_NE(shared, nullptr);
	Handle<SceneObject> sunObject = SceneSystem::CreateObject("Sun", _scene);
	sunObject->SetLocalRotation(Quat::FromEuler(Vec3(60.0f, 20.0f, 0.0f)));
	Handle<Light> sun = sunObject->AddComponent<Light>();
	sun->SetIntensity(2.0f);
	AddRenderer(_plane, shared, Vec3::Zero(), Vec3(1.0f, 1.0f, 1.0f));
	ViewDesc desc = RowView();
	const Vec3 eye(0.0f, 9.0f, 9.0f);
	desc.view = Mat4::LookAt(eye, Vec3::Zero());
	desc.cameraPosition = eye;
	const Frame bare = Render(desc);
	if (bare.stats.shadowMapsRendered == 0) {
		GTEST_SKIP() << "no shadowing light extracted";
	}
	const MeshInstance columns[3] = {At(Vec3(-2.0f, 1.5f, 0.0f)), At(Vec3(0.0f, 1.5f, 0.0f)), At(Vec3(2.0f, 1.5f, 0.0f))};
	Handle<InstancedMeshRenderer> renderer = AddInstanced(_cube, shared, columns);
	renderer->SetCastShadows(ShadowCasting::ShadowsOnly);
	const Frame shadowed = Render(desc);
	renderer->SetCastShadows(ShadowCasting::Off);
	renderer->GetOwner()->SetActive(false);
	const Frame gone = Render(desc);

	u32 darker = 0;
	for (size_t at = 0; at + 3 < bare.pixels.size() && at + 3 < shadowed.pixels.size(); at += 4) {
		darker += shadowed.pixels[at + 1] + 8 < bare.pixels[at + 1] ? 1u : 0u;
	}
	EXPECT_GT(darker, 200u);
	EXPECT_TRUE(gone.pixels == bare.pixels);
}

TEST_F(InstancedRendererFixture, PickAndOutlineFindTheOwner) {
	if (!Ready()) {
		GTEST_SKIP() << "no device, or no compiler";
	}
	MaterialAsset* material = Material("Color.hlsl", COLOR_SURFACE, "Color.mat");
	ASSERT_NE(material, nullptr);
	const MeshInstance pair[2] = {At(Vec3(-2.0f, 0.0f, 0.0f)), At(Vec3(2.0f, 0.0f, 0.0f))};
	Handle<InstancedMeshRenderer> renderer = AddInstanced(_cube, material, pair);
	const ViewDesc base = RowView();
	const Vec2I right = Project(base, Vec3(2.0f, 0.0f, 0.5f), Vec2I(128, 128));
	const ViewPick hit{right, 1};
	const ViewPick miss{Vec2I(64, 120), 2};
	const auto render = [&](const ViewPick* pick) {
		ViewDesc desc = base;
		desc.pick = pick;
		return Render(desc);
	};
	render(&hit);
	render(&miss);
	PickAnswer answers[2];
	u32 taken = 0;
	for (u32 frame = 0; frame < 2 * RHI::FRAMES_IN_FLIGHT && taken < 2; ++frame) {
		while (taken < 2 && RenderSystem::TakePickAnswer(_target, answers[taken])) {
			++taken;
		}
		if (taken < 2) {
			render(nullptr);
		}
	}
	ASSERT_EQ(taken, 2u);
	EXPECT_EQ(answers[0].object, renderer->GetOwner());
	EXPECT_FALSE(answers[1].object.IsValid());

	const ViewOutline outline{renderer->GetOwner(), Color32(255, 0, 255, 255)};
	ViewDesc outlined = base;
	outlined.outlines = {&outline, 1};
	outlined.outlineWidth = 3.0f;
	const Frame frame = Render(outlined);
	u32 magenta = 0;
	for (size_t at = 0; at + 3 < frame.pixels.size(); at += 4) {
		magenta += frame.pixels[at] > 200 && frame.pixels[at + 1] < 60 && frame.pixels[at + 2] > 200 ? 1u : 0u;
	}
	EXPECT_GT(magenta, 40u);
}

TEST_F(InstancedRendererFixture, PackageBatchDrawsWithoutComponent) {
	if (!Ready()) {
		GTEST_SKIP() << "no device, or no compiler";
	}
	MaterialAsset* material = Material("Color.hlsl", COLOR_SURFACE, "Color.mat");
	ASSERT_NE(material, nullptr);
	Handle<SceneObject> owner = SceneSystem::CreateObject("Owner", _scene);
	const Frame empty = Render(RowView());
	{
		InstanceBatch batch;
		batch.SetOwner(owner);
		batch.SetMesh(_cube);
		batch.SetMaterial(0, Handle<MaterialAsset>(material));
		const MeshInstance pair[2] = {At(Vec3(-2.0f, 0.0f, 0.0f)), At(Vec3(2.0f, 0.0f, 0.0f))};
		batch.SetInstances(pair);
		const Frame hidden = Render(RowView());
		EXPECT_EQ(Lit(hidden), 0u);
		batch.SetDrawn(true);
		const Frame drawn = Render(RowView());
		EXPECT_GT(Lit(drawn), 100u);
		EXPECT_EQ(owner->GetComponentCount(), 0u);
	}
	const Frame gone = Render(RowView());
	EXPECT_EQ(Lit(gone), 0u);
	EXPECT_EQ(gone.stats.drawCalls, empty.stats.drawCalls);
}

TEST_F(InstancedRendererFixture, CrossFadeHalvesMeetWithoutOverlap) {
	if (!Ready()) {
		GTEST_SKIP() << "no device, or no compiler";
	}
	MaterialAsset* material = Material("Color.hlsl", COLOR_SURFACE, "Color.mat");
	ASSERT_NE(material, nullptr);
	Handle<SceneObject> owner = SceneSystem::CreateObject("Owner", _scene);
	InstanceBatch batch;
	batch.SetOwner(owner);
	batch.SetMesh(_cube);
	batch.SetMaterial(0, Handle<MaterialAsset>(material));
	const MeshInstance one[1] = {At(Vec3::Zero(), Vec3(4.0f, 4.0f, 4.0f))};
	batch.SetInstances(one);
	batch.SetDrawn(true);
	const Frame whole = Render(RowView());
	batch.SetLODFade(128, false);
	const Frame leaving = Render(RowView());
	batch.SetLODFade(128, true);
	const Frame arriving = Render(RowView());
	batch.SetLODFade(255, false);
	const Frame hidden = Render(RowView());
	const u32 all = Lit(whole);
	ASSERT_GT(all, 1000u);
	EXPECT_GT(Lit(leaving), all / 4);
	EXPECT_LT(Lit(leaving), all * 3 / 4);
	u32 both = 0;
	for (size_t at = 0; at + 3 < whole.pixels.size(); at += 4) {
		const bool left = leaving.pixels[at] + leaving.pixels[at + 1] + leaving.pixels[at + 2] > 0;
		const bool came = arriving.pixels[at] + arriving.pixels[at + 1] + arriving.pixels[at + 2] > 0;
		both += left && came ? 1u : 0u;
	}
	EXPECT_EQ(both, 0u);
	EXPECT_EQ(Lit(leaving) + Lit(arriving), all);
	EXPECT_EQ(Lit(hidden), 0u);
}

TEST_F(InstancedRendererFixture, SceneMemoryKeepsInstances) {
	Handle<Scene> scene = SceneSystem::CreateScene("Saved");
	Handle<SceneObject> object = SceneSystem::CreateObject("Grove", scene);
	Handle<InstancedMeshRenderer> renderer = object->AddComponent<InstancedMeshRenderer>();
	const MeshInstance pair[2] = {At(Vec3(1.0f, 2.0f, 3.0f), Vec3(2.0f, 2.0f, 2.0f), Color(0.5f, 0.25f, 1.0f, 1.0f)), At(Vec3(-4.0f, 0.0f, 0.0f))};
	renderer->SetInstances(pair);
	renderer->SetCastShadows(ShadowCasting::TwoSided);
	Buffer snapshot;
	ASSERT_TRUE(SceneSystem::SaveSceneToMemory(scene, snapshot));
	Handle<Scene> loaded = SceneSystem::LoadSceneFromMemory(snapshot);
	ASSERT_TRUE(loaded.IsValid());
	Handle<SceneObject> copy = loaded->FindObjectByName("Grove");
	ASSERT_TRUE(copy.IsValid());
	Handle<InstancedMeshRenderer> restored = copy->GetComponent<InstancedMeshRenderer>();
	ASSERT_TRUE(restored.IsValid());
	ASSERT_EQ(restored->GetInstanceCount(), 2u);
	EXPECT_EQ(restored->GetInstance(0).position, Vec3(1.0f, 2.0f, 3.0f));
	EXPECT_EQ(restored->GetInstance(0).scale, Vec3(2.0f, 2.0f, 2.0f));
	EXPECT_EQ(restored->GetInstance(0).color, Color(0.5f, 0.25f, 1.0f, 1.0f));
	EXPECT_EQ(restored->GetInstance(1).position, Vec3(-4.0f, 0.0f, 0.0f));
	EXPECT_EQ(restored->GetCastShadows(), ShadowCasting::TwoSided);
	SceneSystem::UnloadScene(loaded);
	SceneSystem::UnloadScene(scene);
	SceneSystem::EndFrame();
}

TEST_F(InstancedRendererFixture, LanesKeepEachBatchRecord) {
	if (!Ready()) {
		GTEST_SKIP() << "no device, or no compiler";
	}
	MaterialAsset* material = Material("Position.hlsl", POSITION_SURFACE, "Shared.mat");
	ASSERT_NE(material, nullptr);
	JobSystem::Initialize();
	_jobs = true;
	for (u32 i = 0; i < 600; ++i) {
		AddRenderer(_cube, material, Vec3(-3.84f + 0.32f * static_cast<f32>(i % 25), 1.2f + 0.32f * static_cast<f32>(i / 25), -6.0f), Vec3(0.25f, 0.25f, 0.25f));
	}
	Vector<Handle<MeshRenderer>> renderers{GetMemoryResource(MemTag::Scene)};
	Vector<MeshInstance> row{GetMemoryResource(MemTag::Scene)};
	for (u32 i = 0; i < ROW_COUNT; ++i) {
		const Vec3 scale(ROW_MIRRORED[i] ? -1.0f : 1.0f, 1.0f, 1.0f);
		renderers.push_back(AddRenderer(_cube, material, Vec3(ROW_X[i], 0.0f, 0.0f), scale));
		row.push_back(At(Vec3(ROW_X[i], 0.0f, 0.0f), scale));
	}
	const Frame separate = Render(RowView());
	for (const Handle<MeshRenderer>& renderer : renderers) {
		renderer->GetOwner()->SetActive(false);
	}
	AddInstanced(_cube, material, row);
	const Frame batched = Render(RowView());
	EXPECT_GE(batched.stats.extractionLanes, 2u);
	ASSERT_EQ(separate.pixels.size(), batched.pixels.size());
	EXPECT_TRUE(separate.pixels == batched.pixels);
}

TEST_F(InstancedRendererFixture, LODGroupPicksTheBatchLevel) {
	if (!Ready()) {
		GTEST_SKIP() << "no device, or no compiler";
	}
	MaterialAsset* material = Material("Color.hlsl", COLOR_SURFACE, "Color.mat");
	ASSERT_NE(material, nullptr);
	Handle<SceneObject> root = SceneSystem::CreateObject("Group", _scene);
	Handle<SceneObject> nearObject = SceneSystem::CreateObject("Near", _scene);
	nearObject->SetParent(root);
	Handle<MeshRenderer> nearRenderer = nearObject->AddComponent<MeshRenderer>();
	nearRenderer->SetMesh(_cube);
	nearRenderer->SetMaterial(0, Handle<MaterialAsset>(material));
	Handle<SceneObject> farObject = SceneSystem::CreateObject("Far", _scene);
	farObject->SetParent(root);
	Handle<InstancedMeshRenderer> farRenderer = farObject->AddComponent<InstancedMeshRenderer>();
	farRenderer->SetMesh(_cube);
	farRenderer->SetMaterial(0, Handle<MaterialAsset>(material));
	const MeshInstance pair[2] = {At(Vec3(-0.6f, 0.0f, 0.0f), Vec3(0.5f, 0.5f, 0.5f), Color(0.0f, 1.0f, 0.0f, 1.0f)),
								  At(Vec3(0.6f, 0.0f, 0.0f), Vec3(0.5f, 0.5f, 0.5f), Color(0.0f, 1.0f, 0.0f, 1.0f))};
	farRenderer->SetInstances(pair);
	Handle<LODGroup> group = root->AddComponent<LODGroup>();
	group->AddLevel(0.5f).objects.push_back(nearObject);
	group->AddLevel(0.01f).objects.push_back(farObject);

	auto at = [](f32 distance) {
		ViewDesc desc = RowView();
		const Vec3 eye(0.0f, 0.0f, distance);
		desc.view = Mat4::LookAt(eye, Vec3::Zero());
		desc.cameraPosition = eye;
		return desc;
	};
	const ViewDesc nearView = at(2.5f);
	const Frame close = Render(nearView);
	const Vec3 closeCenter = Texel(close, Project(nearView, Vec3(0.0f, 0.0f, 0.5f), close.size));
	EXPECT_GT(closeCenter.x, 200.0f);
	EXPECT_GT(closeCenter.z, 200.0f);
	EXPECT_LT(Texel(close, Project(nearView, Vec3(0.7f, 0.0f, 0.25f), close.size)).y, 30.0f);
	const ViewDesc farView = at(40.0f);
	const Frame distant = Render(farView);
	const Vec3 farTexel = Texel(distant, Project(farView, Vec3(0.6f, 0.0f, 0.25f), distant.size));
	EXPECT_LT(farTexel.x, 30.0f);
	EXPECT_GT(farTexel.y, 200.0f);
}
