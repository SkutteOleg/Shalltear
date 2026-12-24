#include "TestsPCH.h"

#include "Graphics/CameraViewport.h"
#include "Graphics/GraphicsSettings.h"
#include "Graphics/RenderGraph.h"

#include "ShadingHarness.h"
#include "TestPlatform.h"

#include "Shalltear/Core/Graphics/FramePass.h"
#include "Shalltear/Core/Graphics/ObjectShadow.h"
#include "Shalltear/Core/Graphics/ProceduralRenderer.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"

#include <cstring>
#include <string_view>

using namespace Shalltear;
using ShadingTest::MaterialReadbackFixture;

namespace {

	constexpr const char* VIEW_CHECK_SHADER =
		"#pragma shalltear_template unlit\n"
		"#include \"Lights.hlsli\"\n"
		"[[vk::binding(0, 1)]] cbuffer ShalltearMaterial { float4 eye; float4 forward; float4 screen; float4 solid; };\n"
		"void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {\n"
		"\tfloat depth = dot(input.positionWS - eye.xyz, forward.xyz);\n"
		"\tbool known = all(abs(sltRenderExtentInverse * screen.xy - 1.0) < 0.001)\n"
		"\t\t&& all(abs(ShalltearScreenParameters() / screen - 1.0) < 0.001)\n"
		"\t\t&& abs(ShalltearViewDepth(input.positionWS) - depth) < 0.001\n"
		"\t\t&& abs(mul(ShalltearViewMatrix(), float4(input.positionWS, 1.0)).z - depth) < 0.001;\n"
		"\tsurface.baseColor = float3(1.0, 0.0, 0.0);\n"
		"\tsurface.alpha = known || solid.x > 0.5 ? 1.0 : 0.0;\n"
		"}\n";

	constexpr Vec2I TargetSize{320, 192};
	constexpr Vec2I RenderSize{160, 96};
	constexpr Vec3 ViewEye{0.0f, 5.0f, 7.0f};
	constexpr Vec3 CasterPosition{0.0f, 1.0f, 0.0f};

	struct Picture {
		Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
	};

	u32 Differing(const Picture& a, const Picture& b, size_t texelBytes) {
		if (a.size != b.size || a.pixels.size() != b.pixels.size()) {
			return ~0u;
		}
		u32 count = 0;
		for (size_t at = 0; at + texelBytes <= a.pixels.size(); at += texelBytes) {
			count += std::memcmp(a.pixels.data() + at, b.pixels.data() + at, texelBytes) != 0 ? 1u : 0u;
		}
		return count;
	}

	u32 PassesNamed(std::string_view name) {
		const GraphicsInternal::RenderGraph* graph = GraphicsInternal::GetFrameGraph();
		u32 found = 0;
		for (u32 index = 0; graph && index < graph->GetPassCount(); ++index) {
			found += name == graph->GetPass(index).name ? 1u : 0u;
		}
		return found;
	}

	class ViewCheckItem : public ProceduralRenderer {
	public:
		SLT_REFLECT_COMPONENT(ViewCheckItem, ProceduralRenderer)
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

	SLT_REGISTER_TYPE(ViewCheckItem)

	class CameraDepthReader final : public FramePass {
	public:
		Handle<Camera> camera;
		RHI::BufferHandle values;

		void Declare(FramePassPlan& plan) override {
			plan.AddStep();
			plan.ReadCameraDepth(camera);
			plan.Write(values, RHI::ResourceState::UnorderedAccess);
		}

		void Record(ComputeContext&) override {}
	};

	char depthReaderOwner = 0;

	Vector<MeshVertex> SquareFacingViewer(const Vec3& center, f32 half) {
		const Vec3 corners[4] = {center + Vec3(-half, -half, 0.0f), center + Vec3(half, -half, 0.0f), center + Vec3(half, half, 0.0f),
								 center + Vec3(-half, half, 0.0f)};
		Vector<MeshVertex> out{GetMemoryResource(MemTag::Scene)};
		for (const u32 corner : {0u, 1u, 2u, 0u, 2u, 3u}) {
			MeshVertex vertex;
			vertex.position = corners[corner];
			vertex.normal = Vec3(0.0f, 0.0f, 1.0f);
			vertex.tangent = Vec3(1.0f, 0.0f, 0.0f);
			out.push_back(vertex);
		}
		return out;
	}

	class DepthPassViewFixture : public MaterialReadbackFixture {
	protected:
		Handle<Scene> _scene;
		Handle<SceneObject> _caster;
		Handle<MeshRenderer> _casterRenderer;
		MaterialAsset* _solid = nullptr;
		MaterialAsset* _known = nullptr;
		ViewTargetId _target = INVALID_VIEW_TARGET;
		Guid _profileId;

		str ProjectSettingsDocument() const override { return "[Graphics]\n"; }

		void TearDown() override {
			FramePasses::UnregisterOwnedBy(&depthReaderOwner);
			if (_target != INVALID_VIEW_TARGET) {
				RenderSystem::DestroyViewTarget(_target);
			}
			if (_scene.IsValid()) {
				SceneSystem::UnloadScene(_scene);
				SceneSystem::EndFrame();
			}
			MaterialReadbackFixture::TearDown();
		}

		static ViewDesc CheckedView() {
			ViewDesc desc;
			desc.view = Mat4::LookAt(ViewEye, Vec3::Zero());
			desc.projection = Mat4::PerspectiveReverseZ(50.0f, static_cast<f32>(TargetSize.x) / static_cast<f32>(TargetSize.y), 0.1f, 100.0f);
			desc.cameraPosition = ViewEye;
			desc.clearColor = Color::Black();
			return desc;
		}

		void ExpectView(const Mat4& view, const Mat4& projection, const Vec3& eye, Vec2I size) {
			_known->SetColor("eye", Color(eye.x, eye.y, eye.z, 0.0f));
			_known->SetColor("forward", Color(view(2, 0), view(2, 1), view(2, 2), 0.0f));
			_known->SetColor("screen", Color(static_cast<f32>(size.x), static_cast<f32>(size.y), 1.0f / projection(0, 0), 1.0f / projection(1, 1)));
		}

		void UseShadowFilter(ShadowFilter filter) {
			if (!_profileId.IsValid()) {
				_profileId = AssetDatabase::CreateAsset(Path("project://Checked.slprofile"), StringHash("GraphicsProfile"));
				ASSERT_TRUE(_profileId.IsValid());
			}
			auto* profile = static_cast<GraphicsProfile*>(AssetDatabase::LoadAssetByGuid(_profileId));
			ASSERT_NE(profile, nullptr);
			profile->renderScale = 0.5f;
			profile->shadowDistance = 40.0f;
			profile->shadowAtlasSize = 1024;
			profile->shadowFilter = filter;
			GraphicsSettings* settings = Settings::DeclareCategory<GraphicsSettings>("Graphics", SettingScope::Project, true);
			ASSERT_NE(settings, nullptr);
			settings->qualityProfiles = _profileId.ToString();
			settings->qualityLevel = 0;
			Settings::NotifyChanged("Graphics", "qualityLevel");
		}

		void BuildCheckedScene() {
			if (!RenderSystem::IsRenderingAvailable()) {
				GTEST_SKIP() << "no Vulkan device available";
			}
			if (!CompilerAvailable()) {
				GTEST_SKIP() << "dxcompiler.dll unavailable";
			}
			UseShadowFilter(ShadowFilter::PCF);
			WriteProjectFile("ViewCheck.hlsl", VIEW_CHECK_SHADER);
			Asset* shader = AssetDatabase::LoadAsset(Path("project://ViewCheck.hlsl"));
			ASSERT_NE(shader, nullptr);
			_solid = LoadMaterial("Solid.mat", shader->assetId, "\t\"alphaClip\": 0.5,\n\t\"colors\": { \"solid\": [1, 0, 0, 0] }");
			_known = LoadMaterial("Known.mat", shader->assetId, "\t\"alphaClip\": 0.5");
			Asset* ground = AssetDatabase::LoadAsset(Path("engine://Materials/Default.mat"));
			Asset* cube = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
			ASSERT_NE(_solid, nullptr);
			ASSERT_NE(_known, nullptr);
			ASSERT_NE(ground, nullptr);
			ASSERT_NE(cube, nullptr);
			const Handle<MeshAsset> mesh(static_cast<MeshAsset*>(cube));

			_scene = SceneSystem::CreateScene("Checked");
			Handle<SceneObject> slab = SceneSystem::CreateObject("Ground", _scene);
			slab->SetLocalPosition(Vec3(0.0f, -0.25f, 0.0f));
			slab->SetLocalScale(Vec3(30.0f, 0.5f, 30.0f));
			Handle<MeshRenderer> slabRenderer = slab->AddComponent<MeshRenderer>();
			slabRenderer->SetMesh(mesh);
			slabRenderer->SetMaterial(0, Handle<MaterialAsset>(static_cast<MaterialAsset*>(ground)));
			_caster = SceneSystem::CreateObject("Caster", _scene);
			_caster->SetLocalPosition(CasterPosition);
			_casterRenderer = _caster->AddComponent<MeshRenderer>();
			_casterRenderer->SetMesh(mesh);
			UseCaster(_solid);

			_target = RenderSystem::CreateViewTarget(TargetSize);
			ASSERT_NE(_target, INVALID_VIEW_TARGET);
			const ViewDesc view = CheckedView();
			ExpectView(view.view, view.projection, ViewEye, RenderSize);
		}

		void UseCaster(MaterialAsset* material) {
			_casterRenderer->SetMaterial(0, Handle<MaterialAsset>(material));
			SceneSystem::EndFrame();
		}

		Handle<Light> AddLight(LightType type) {
			Handle<SceneObject> object = SceneSystem::CreateObject("Light", _scene);
			const Vec3 position(2.5f, 4.0f, 1.5f);
			object->SetLocalPosition(position);
			object->SetLocalRotation(Quat::LookRotation((CasterPosition - position).Normalized()));
			Handle<Light> light = object->AddComponent<Light>();
			light->SetLightType(type);
			light->SetIntensity(type == LightType::Directional ? 2.0f : 40.0f);
			light->SetRange(20.0f);
			light->SetSpotAngleDeg(70.0f);
			SceneSystem::EndFrame();
			return light;
		}

		void Shoot(const ViewDesc& desc, Picture& out) {
			for (u32 frame = 0; frame < 2; ++frame) {
				RenderSystem::SubmitView(_target, desc);
				RenderSystem::RenderAll();
			}
			ASSERT_TRUE(RenderSystem::ReadbackViewTarget(_target, out.pixels, out.size));
		}
	};

} // anonymous namespace

TEST_F(DepthPassViewFixture, ShadowCastersSeeCameraView) {
	BuildCheckedScene();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	struct Row {
		const char* name;
		LightType type;
		ShadowFilter filter;
		bool objectMap;
	};
	const Row rows[] = {
		{"sun", LightType::Directional, ShadowFilter::PCF, false},
		{"sun moments", LightType::Directional, ShadowFilter::Moments, false},
		{"object map", LightType::Directional, ShadowFilter::PCF, true},
		{"spot", LightType::Spot, ShadowFilter::PCF, false},
		{"point", LightType::Point, ShadowFilter::PCF, false},
	};
	for (const Row& row : rows) {
		SCOPED_TRACE(row.name);
		UseShadowFilter(row.filter);
		Handle<Light> light = AddLight(row.type);
		Handle<ObjectShadow> objectShadow = row.objectMap ? _caster->AddComponent<ObjectShadow>() : Handle<ObjectShadow>{};
		Picture unshadowed;
		Picture solid;
		Picture known;
		_casterRenderer->SetCastShadows(ShadowCasting::Off);
		UseCaster(_solid);
		Shoot(CheckedView(), unshadowed);
		_casterRenderer->SetCastShadows(ShadowCasting::On);
		SceneSystem::EndFrame();
		Shoot(CheckedView(), solid);
		UseCaster(_known);
		Shoot(CheckedView(), known);
		if (HasFatalFailure()) {
			return;
		}
		EXPECT_GT(Differing(unshadowed, solid, 4), 500u);
		EXPECT_EQ(Differing(solid, known, 4), 0u);
		if (objectShadow) {
			SceneSystem::Destroy(Handle<Component>(objectShadow.Get()));
		}
		SceneSystem::Destroy(light->GetOwner());
		SceneSystem::EndFrame();
	}
}

TEST_F(DepthPassViewFixture, PrepassSeesCameraView) {
	BuildCheckedScene();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	for (const DebugView mode : {DebugView::Depth, DebugView::Normals}) {
		SCOPED_TRACE(static_cast<u32>(mode));
		ViewDesc desc = CheckedView();
		desc.debugView = mode;
		Picture empty;
		Picture solid;
		Picture known;
		_casterRenderer->SetEnabled(false);
		SceneSystem::EndFrame();
		Shoot(desc, empty);
		_casterRenderer->SetEnabled(true);
		UseCaster(_solid);
		Shoot(desc, solid);
		UseCaster(_known);
		Shoot(desc, known);
		if (HasFatalFailure()) {
			return;
		}
		EXPECT_GT(Differing(empty, solid, 4), 500u);
		EXPECT_EQ(Differing(solid, known, 4), 0u);
	}
}

TEST_F(DepthPassViewFixture, OutlineMaskSeesCameraView) {
	BuildCheckedScene();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	const ViewOutline outline{_caster, Color32{0, 255, 0, 255}};
	ViewDesc desc = CheckedView();
	desc.outlineWidth = 4.0f;
	Picture plain;
	Picture solid;
	Picture known;
	Shoot(desc, plain);
	desc.outlines = {&outline, 1};
	Shoot(desc, solid);
	UseCaster(_known);
	Shoot(desc, known);
	if (HasFatalFailure()) {
		return;
	}
	EXPECT_GT(Differing(plain, solid, 4), 300u);
	EXPECT_EQ(Differing(solid, known, 4), 0u);
}

TEST_F(DepthPassViewFixture, PickSeesCameraView) {
	BuildCheckedScene();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	const ViewDesc view = CheckedView();
	const Vec4 clip = view.projection * (view.view * Vec4(CasterPosition, 1.0f));
	const Vec2I pixel(static_cast<i32>((clip.x / clip.w * 0.5f + 0.5f) * static_cast<f32>(TargetSize.x)),
					  static_cast<i32>((0.5f - clip.y / clip.w * 0.5f) * static_cast<f32>(TargetSize.y)));
	for (MaterialAsset* material : {_solid, _known}) {
		SCOPED_TRACE(material == _solid ? "solid" : "known");
		UseCaster(material);
		const ViewPick pick{pixel, 7};
		ViewDesc desc = view;
		desc.pick = &pick;
		RenderSystem::SubmitView(_target, desc);
		RenderSystem::RenderAll();
		PickAnswer answer;
		for (u32 frame = 0; !RenderSystem::TakePickAnswer(_target, answer) && frame < 2 * RHI::FRAMES_IN_FLIGHT; ++frame) {
			RenderSystem::SubmitView(_target, view);
			RenderSystem::RenderAll();
		}
		EXPECT_EQ(answer.tag, 7u);
		EXPECT_EQ(answer.object, _caster);
	}
}

TEST_F(DepthPassViewFixture, PrepassItemsOverCopySeeCameraView) {
	BuildCheckedScene();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	Handle<Camera> camera = SceneSystem::CreateObject("Camera", _scene)->AddComponent<Camera>();
	Handle<ViewCheckItem> item = SceneSystem::CreateObject("Item", _scene)->AddComponent<ViewCheckItem>();
	item->triangles = SquareFacingViewer(CasterPosition + Vec3(0.0f, 0.5f, 2.0f), 0.75f);
	RHI::Device& device = *RenderSystem::GetDevice();
	RHI::BufferDesc valuesDesc;
	valuesDesc.size = 16;
	valuesDesc.usage = RHI::BufferUsage::Storage;
	CameraDepthReader reader;
	reader.camera = camera;
	reader.values = device.CreateBufferResource(valuesDesc);
	ASSERT_TRUE(FramePasses::Register(reader, &depthReaderOwner));

	ViewDesc desc = CheckedView();
	desc.camera = camera;
	desc.debugView = DebugView::Depth;
	Picture empty;
	Picture solid;
	Picture known;
	item->SetEnabled(false);
	SceneSystem::EndFrame();
	Shoot(desc, empty);
	item->SetEnabled(true);
	item->material = Handle<MaterialAsset>(_solid);
	SceneSystem::EndFrame();
	Shoot(desc, solid);
	EXPECT_EQ(PassesNamed("Render.View.PrepassItems"), 1u);
	item->material = Handle<MaterialAsset>(_known);
	Shoot(desc, known);
	FramePasses::UnregisterOwnedBy(&depthReaderOwner);
	device.WaitIdle();
	device.DestroyResource(reader.values);
	if (HasFatalFailure()) {
		return;
	}
	EXPECT_GT(Differing(empty, solid, 4), 500u);
	EXPECT_EQ(Differing(solid, known, 4), 0u);
}

TEST_F(DepthPassViewFixture, WindowShadowsSeeCameraView) {
	if (!TestPlatform::HasDisplay()) {
		GTEST_SKIP() << "no display in this process";
	}
	BuildCheckedScene();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	WindowDesc windowDesc;
	windowDesc.title = "DepthPassView";
	windowDesc.clientSize = TargetSize;
	windowDesc.flags = WindowFlags::Hidden;
	Handle<Window> window = WindowSystem::Create(windowDesc);
	ASSERT_TRUE(window.IsValid());
	AddLight(LightType::Directional);
	const RectF half(0.0f, 0.0f, 0.5f, 1.0f);
	Handle<SceneObject> viewer = SceneSystem::CreateObject("Viewer", _scene);
	viewer->SetLocalPosition(ViewEye);
	viewer->SetLocalRotation(Quat::LookRotation((-ViewEye).Normalized()));
	Handle<Camera> camera = viewer->AddComponent<Camera>();
	camera->SetTargetWindow(window);
	camera->SetViewportRect(half);
	camera->SetClearColor(Color::Black());
	SceneSystem::EndFrame();
	const auto shoot = [&](Picture& out) {
		for (u32 frame = 0; frame < 3; ++frame) {
			WindowSystem::PumpEvents();
			RenderSystem::RenderAll();
		}
		ASSERT_TRUE(RenderSystem::ReadbackWindowSceneColor(window, out.pixels, out.size));
	};

	Picture unshadowed;
	Picture solid;
	Picture known;
	_casterRenderer->SetCastShadows(ShadowCasting::Off);
	shoot(unshadowed);
	_casterRenderer->SetCastShadows(ShadowCasting::On);
	shoot(solid);
	if (HasFatalFailure()) {
		return;
	}
	const Vec2I size = GraphicsInternal::ViewportPixels(half, solid.size).size;
	ExpectView(viewer->GetWorldMatrix().Inverse(), camera->BuildProjection(static_cast<f32>(size.x) / static_cast<f32>(size.y)), ViewEye, size);
	UseCaster(_known);
	shoot(known);
	if (HasFatalFailure()) {
		return;
	}
	EXPECT_GT(Differing(unshadowed, solid, 8), 100u);
	EXPECT_EQ(Differing(solid, known, 8), 0u);
}
