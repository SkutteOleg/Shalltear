#include "TestsPCH.h"

#include "ShadingHarness.h"

#include "Shalltear/Core/Graphics/FramePass.h"
#include "Shalltear/Core/Graphics/InstancedMeshRenderer.h"
#include "Shalltear/Core/Graphics/Light.h"
#include "Shalltear/Core/Graphics/MaterialAsset.h"
#include "Shalltear/Core/Graphics/MeshRenderer.h"
#include "Shalltear/Core/Graphics/ProceduralRenderer.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"
#include "Shalltear/Core/Time.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>

using namespace Shalltear;

namespace {

	using namespace ShadingTest;

	constexpr const char* FULL_SCREEN_SHADER =
		"#pragma shalltear_blend opaque\n"
		"#include \"ShalltearCommon.hlsli\"\n"
		"struct FillPush { float4 color; float4 pad; };\n"
		"[[vk::push_constant]] FillPush gFill;\n"
		"float4 VSMain(uint vertexId : SV_VertexID) : SV_Position { return mul(sltViewProjection, float4(float(vertexId), 0, 0, 1)); }\n"
		"float4 PSMain() : SV_Target { return gFill.color; }\n";

	struct FixtureInstance {
		Vec4 axisX;
		Vec4 axisY;
		Vec4 axisZ;
		Vec4 position;
		Color color;
	};
	static_assert(sizeof(FixtureInstance) == 80);

	struct FixturePush {
		u64 source = 0;
		u64 draws = 0;
		InstanceDrawInfo info;
	};
	static_assert(sizeof(FixturePush) == 32);

	class KernelInstances : public ProceduralRenderer {
	public:
		SLT_REFLECT_COMPONENT(KernelInstances, ProceduralRenderer)
		SLT_END_REFLECT()

		Handle<MaterialAsset> material;
		Handle<MeshAsset> mesh;
		Handle<ShaderAsset> kernel;
		RHI::BufferHandle draws;
		Vector<MeshInstance> instances{GetMemoryResource(MemTag::Scene)};
		Vector<InstanceRange> ranges{GetMemoryResource(MemTag::Scene)};
		bool declared = true;
		bool drew = false;
		f32 viewTime = -1.0f;

		void Declare(ProceduralPlan& plan) override {
			plan.AddItem(material, Vec3{}, ShadowCasting::On);
			if (declared) {
				plan.Read(draws, RHI::ResourceState::ShaderResource);
			}
			plan.AddViewStep();
			plan.Write(draws, RHI::ResourceState::UnorderedAccess);
		}

		void RecordView(ComputeContext& context, const ProceduralView& view) override {
			viewTime = view.time;
			RHI::Device& device = *RenderSystem::GetDevice();
			const RHI::TransientAllocation source = device.AllocateTransient(instances.size() * sizeof(FixtureInstance), 16);
			auto* out = static_cast<FixtureInstance*>(source.cpu);
			for (const MeshInstance& instance : instances) {
				const Mat4 world = instance.ToMatrix();
				*out++ = {world.GetColumn(0), world.GetColumn(1), world.GetColumn(2), world.GetColumn(3), instance.color};
			}
			FixturePush push;
			push.source = device.GetBufferDeviceAddress(source.buffer) + source.offset;
			push.draws = device.GetBufferDeviceAddress(draws);
			push.info = GetInstanceDrawInfo(*mesh.Get(), *material.Get(), true);
			context.Dispatch(kernel, {}, {}, {reinterpret_cast<const u8*>(&push), sizeof(push)}, static_cast<u32>(instances.size()));
		}

		void Record(ProceduralContext& context) override { drew = context.DrawInstances(*mesh.Get(), 0, draws, ranges); }
	};

	SLT_REGISTER_TYPE(KernelInstances)

	struct Frame {
		Vector<u8> pixels;
		Vec2I size{};
		GraphicsStats stats;
	};

	u32 LargestDifference(const Frame& a, const Frame& b) {
		u32 largest = a.pixels.size() == b.pixels.size() ? 0 : 255;
		for (size_t at = 0; at < a.pixels.size() && at < b.pixels.size(); ++at) {
			largest = std::max(largest, static_cast<u32>(std::abs(static_cast<i32>(a.pixels[at]) - static_cast<i32>(b.pixels[at]))));
		}
		return largest;
	}

	u32 Unlike(const Frame& a, const Frame& b) {
		u32 count = 0;
		for (size_t at = 0; at + 3 < a.pixels.size() && at + 3 < b.pixels.size(); at += 4) {
			count += std::memcmp(&a.pixels[at], &b.pixels[at], 3) != 0 ? 1u : 0u;
		}
		return count;
	}

	class InstanceDrawsFixture : public MaterialReadbackFixture {
	protected:
		Handle<Scene> _scene;
		ViewTargetId _target = INVALID_VIEW_TARGET;
		Handle<MeshAsset> _sphere;
		Handle<MeshAsset> _plane;
		RHI::BufferHandle _draws;

		void TearDown() override {
			if (_target != INVALID_VIEW_TARGET) {
				RenderSystem::DestroyViewTarget(_target);
			}
			if (_scene.IsValid()) {
				SceneSystem::UnloadScene(_scene);
				SceneSystem::EndFrame();
			}
			if (_draws.IsValid()) {
				RenderSystem::GetDevice()->DestroyResource(_draws);
			}
			MaterialReadbackFixture::TearDown();
		}

		bool Ready() {
			if (!RenderSystem::IsRenderingAvailable() || !CompilerAvailable()) {
				return false;
			}
			_sphere = Handle<MeshAsset>(static_cast<MeshAsset*>(AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Sphere)))));
			_plane = Handle<MeshAsset>(static_cast<MeshAsset*>(AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Plane)))));
			_scene = SceneSystem::CreateScene("Draws");
			_target = RenderSystem::CreateViewTarget({192, 192});
			RHI::BufferDesc desc;
			desc.size = 16 * INSTANCE_DRAW_STRIDE;
			desc.usage = RHI::BufferUsage::Storage | RHI::BufferUsage::DeviceAddress;
			desc.debugName = "TestInstanceDraws";
			_draws = RenderSystem::GetDevice()->CreateBufferResource(desc);
			return _sphere.IsValid() && _plane.IsValid() && _target != INVALID_VIEW_TARGET && _draws.IsValid();
		}

		MaterialAsset* LitMaterial(const char* file) {
			const Guid lit = AssetDatabase::LookupGuid(Path("engine://Shaders/Lit.hlsl"));
			return lit.IsValid() ? LoadMaterial(file, lit, {}) : nullptr;
		}

		ShaderAsset* Kernel() {
			std::ifstream file(RepoDir("Source/Tests/Fixtures/Graphics/InstanceDrawsFixture.hlsl"));
			WriteProjectFile("InstanceDrawsFixture.hlsl", str((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>()));
			auto* kernel = static_cast<ShaderAsset*>(AssetDatabase::LoadAsset(Path("project://InstanceDrawsFixture.hlsl")));
			return kernel && kernel->IsKernel() ? kernel : nullptr;
		}

		Handle<KernelInstances> AddKernelInstances(MaterialAsset* material, ShaderAsset* kernel, std::span<const MeshInstance> instances) {
			Handle<KernelInstances> renderer = SceneSystem::CreateObject("Kernel", _scene)->AddComponent<KernelInstances>();
			renderer->material = Handle<MaterialAsset>(material);
			renderer->mesh = _sphere;
			renderer->kernel = Handle<ShaderAsset>(kernel);
			renderer->draws = _draws;
			renderer->instances.assign(instances.begin(), instances.end());
			renderer->ranges.push_back({0, static_cast<u32>(instances.size())});
			return renderer;
		}

		void AddGroundAndSun(MaterialAsset* material) {
			Handle<SceneObject> sun = SceneSystem::CreateObject("Sun", _scene);
			sun->SetLocalRotation(Quat::FromEuler(Vec3(60.0f, 20.0f, 0.0f)));
			sun->AddComponent<Light>()->SetIntensity(2.0f);
			Handle<MeshRenderer> ground = SceneSystem::CreateObject("Ground", _scene)->AddComponent<MeshRenderer>();
			ground->SetMesh(_plane);
			ground->SetMaterial(0, Handle<MaterialAsset>(material));
		}

		static Vector<MeshInstance> Stones() {
			Vector<MeshInstance> out{GetMemoryResource(MemTag::Scene)};
			out.push_back({Vec3(-2.5f, 1.0f, 0.0f), Quat::FromEuler(Vec3(20.0f, 35.0f, 10.0f)), Vec3(1.0f, 0.5f, 1.5f), Color(1.0f, 0.4f, 0.2f)});
			out.push_back({Vec3(0.0f, 1.2f, 0.5f), Quat::FromEuler(Vec3(-15.0f, 70.0f, 40.0f)), Vec3(0.6f, 1.7f, 0.8f), Color(0.3f, 0.9f, 0.5f)});
			out.push_back({Vec3(2.4f, 0.8f, -0.4f), Quat::Identity(), Vec3(1.0f, 1.0f, 1.0f), Color(0.2f, 0.5f, 1.0f)});
			out.push_back({Vec3(2.0f, 2.6f, -1.4f), Quat::Identity(), Vec3(0.8f, 0.2f, 0.8f), Color(0.9f, 0.9f, 0.3f)});
			return out;
		}

		static ViewDesc View() {
			ViewDesc desc;
			const Vec3 eye(0.0f, 7.0f, 8.0f);
			desc.view = Mat4::LookAt(eye, Vec3(0.0f, 0.5f, 0.0f));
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
	};

} // namespace

TEST_F(InstanceDrawsFixture, KernelDrawsMatchInstancedRenderer) {
	if (!Ready()) {
		GTEST_SKIP() << "no device, or no compiler";
	}
	MaterialAsset* material = LitMaterial("Shared.mat");
	ShaderAsset* kernel = Kernel();
	ASSERT_NE(material, nullptr);
	ASSERT_NE(kernel, nullptr);
	AddGroundAndSun(material);
	const Vector<MeshInstance> stones = Stones();
	const Frame bare = Render(View());

	Handle<InstancedMeshRenderer> batched = SceneSystem::CreateObject("Batched", _scene)->AddComponent<InstancedMeshRenderer>();
	batched->SetMesh(_sphere);
	batched->SetMaterial(0, Handle<MaterialAsset>(material));
	batched->SetInstances(stones);
	const Frame expected = Render(View());
	batched->GetOwner()->SetActive(false);
	Handle<KernelInstances> renderer = AddKernelInstances(material, kernel, stones);
	const Frame drawn = Render(View());

	EXPECT_TRUE(renderer->drew);
	EXPECT_GT(Unlike(expected, bare), 1000u);
	EXPECT_EQ(expected.stats.shadowMapsRendered, drawn.stats.shadowMapsRendered);
	EXPECT_LE(LargestDifference(expected, drawn), 1u);
}

TEST_F(InstanceDrawsFixture, RangesDrawOnlyTheirInstances) {
	if (!Ready()) {
		GTEST_SKIP() << "no device, or no compiler";
	}
	MaterialAsset* material = LitMaterial("Shared.mat");
	ShaderAsset* kernel = Kernel();
	ASSERT_NE(material, nullptr);
	ASSERT_NE(kernel, nullptr);
	AddGroundAndSun(material);
	const Vector<MeshInstance> stones = Stones();
	Handle<KernelInstances> renderer = AddKernelInstances(material, kernel, stones);
	renderer->ranges = {{0, 1}, {1, 0}, {2, 1}};
	const Frame split = Render(View());
	EXPECT_TRUE(renderer->drew);

	const MeshInstance ends[2] = {stones[0], stones[2]};
	renderer->instances.assign(std::begin(ends), std::end(ends));
	renderer->ranges = {{0, 2}};
	const Frame whole = Render(View());
	EXPECT_TRUE(split.pixels == whole.pixels);
	EXPECT_GT(split.stats.drawCalls, whole.stats.drawCalls);

	renderer->ranges.clear();
	const Frame none = Render(View());
	EXPECT_FALSE(renderer->drew);
	EXPECT_GT(Unlike(none, whole), 500u);
}

TEST_F(InstanceDrawsFixture, RefusesUndeclaredDrawsAndRawShaders) {
	if (!Ready()) {
		GTEST_SKIP() << "no device, or no compiler";
	}
	MaterialAsset* material = LitMaterial("Shared.mat");
	ShaderAsset* kernel = Kernel();
	ASSERT_NE(material, nullptr);
	ASSERT_NE(kernel, nullptr);
	AddGroundAndSun(material);
	const Frame bare = Render(View());
	const Vector<MeshInstance> stones = Stones();
	Handle<KernelInstances> renderer = AddKernelInstances(material, kernel, stones);
	renderer->declared = false;
	const Frame undeclared = Render(View());
	EXPECT_FALSE(renderer->drew);
	EXPECT_TRUE(undeclared.pixels == bare.pixels);

	WriteProjectFile("Fill.hlsl", FULL_SCREEN_SHADER);
	Asset* raw = AssetDatabase::LoadAsset(Path("project://Fill.hlsl"));
	ASSERT_NE(raw, nullptr);
	MaterialAsset* rawMaterial = LoadMaterial("Fill.mat", raw->assetId, {});
	ASSERT_NE(rawMaterial, nullptr);
	renderer->declared = true;
	renderer->material = Handle<MaterialAsset>(rawMaterial);
	const Frame refused = Render(View());
	EXPECT_FALSE(renderer->drew);
	EXPECT_TRUE(refused.pixels == bare.pixels);
}

TEST_F(InstanceDrawsFixture, ViewStepReadsTheViewClock) {
	if (!Ready()) {
		GTEST_SKIP() << "no device, or no compiler";
	}
	MaterialAsset* material = LitMaterial("Shared.mat");
	ShaderAsset* kernel = Kernel();
	ASSERT_NE(material, nullptr);
	ASSERT_NE(kernel, nullptr);
	Handle<KernelInstances> renderer = AddKernelInstances(material, kernel, Stones());
	Render(View());
	EXPECT_EQ(renderer->viewTime, static_cast<f32>(Time::GetTime()));
	const f64 clock = 12.5;
	ViewDesc desc = View();
	desc.time = &clock;
	Render(desc);
	EXPECT_EQ(renderer->viewTime, 12.5f);
}
