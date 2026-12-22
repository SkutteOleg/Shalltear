#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "CSharpRuntimeFixture.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/ProceduralRenderer.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"
#include "Shalltear/Core/Graphics/ShaderCompileQueue.h"
#include "Shalltear/Core/Reflection.h"
#include "Shalltear/Core/Scene.h"
#include "Shalltear/Core/Window/WindowSystem.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <vector>

using namespace Shalltear;
using namespace Shalltear::CSharpTests;

namespace {

	constexpr const char* PATCH_SHADER =
		"#pragma shalltear_blend opaque\n"
		"#pragma shalltear_depth test_write\n"
		"#pragma shalltear_cull off\n"
		"#include \"ViewData.hlsli\"\n"
		"[[vk::binding(0, 2)]] cbuffer sltViewRecord { ShalltearViewData sltPassView; };\n"
		"struct PatchPush { float3 center; float halfSize; float4 color; };\n"
		"[[vk::push_constant]] PatchPush gPatch;\n"
		"struct VSOutput { float4 positionCS : SV_Position; };\n"
		"VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
		"\tfloat x = (vertexId & 1u) != 0u ? 1.0 : -1.0;\n"
		"\tfloat y = (vertexId & 2u) != 0u ? 1.0 : -1.0;\n"
		"\tfloat4x4 view = ShalltearViewDataMatrix(sltPassView.view[0], sltPassView.view[1], sltPassView.view[2], sltPassView.view[3]);\n"
		"\tfloat4x4 projection = ShalltearViewDataMatrix(sltPassView.projection[0], sltPassView.projection[1],\n"
		"\t\tsltPassView.projection[2], sltPassView.projection[3]);\n"
		"\tfloat3 world = gPatch.center + float3(x, y, 0.0) * gPatch.halfSize;\n"
		"\tVSOutput output;\n"
		"\toutput.positionCS = mul(projection, mul(view, float4(world, 1.0)));\n"
		"\treturn output;\n"
		"}\n"
		"float4 PSMain(VSOutput input) : SV_Target { return gPatch.color; }\n";

	const Vec3 PatchEye{0.0f, 0.0f, 3.0f};

	class PatchStage {
	public:
		PatchStage() {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() / ("shalltear_csharp_patch_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			std::filesystem::create_directories(_root);
			FileSystem::Mount("project", Path(_root.generic_string()));
			const std::filesystem::path engineAssets = DeviceLossTest::RepoDir("EngineAssets");
			if (!engineAssets.empty()) {
				FileSystem::Mount("engine", Path(engineAssets.generic_string()));
			}
			AssetDatabase::Initialize();
			WindowSystem::Initialize();
			RenderSystem::Initialize();
			SceneSystem::Initialize();
		}

		~PatchStage() {
			SceneSystem::Terminate();
			ShaderCompileQueue::Terminate();
			AssetDatabase::Terminate();
			RenderSystem::Terminate();
			WindowSystem::Terminate();
			FileSystem::Unmount("engine");
			FileSystem::Unmount("project");
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		PatchStage(const PatchStage&) = delete;
		PatchStage& operator=(const PatchStage&) = delete;

		bool Write(const char* name, const str& content) { return FileSystem::WriteTextFile(Path((_root / name).generic_string()), content); }

		bool CompilerAvailable() {
			if (!Write("CompilerProbe.hlsl", "struct VSOutput { float4 positionCS : SV_Position; };\n"
											 "VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
											 "\tVSOutput output; output.positionCS = float4(float(vertexId), 0, 0, 1); return output;\n"
											 "}\n"
											 "float4 PSMain(VSOutput input) : SV_Target { return float4(1, 0, 1, 1); }\n")) {
				return false;
			}
			ShaderAsset probe;
			return probe.Import(FileSystem::Resolve(Path("project://CompilerProbe.hlsl")));
		}
	private:
		std::filesystem::path _root;
	};

} // anonymous namespace

TEST_F(CSharpRuntimeFixture, ProceduralViewCrosses) {
	PatchStage stage;
	if (!RenderSystem::IsRenderingAvailable() || !stage.CompilerAvailable()) {
		GTEST_SKIP() << "no Vulkan device or no shader compiler";
	}
	ASSERT_TRUE(stage.Write("Patch.hlsl", PATCH_SHADER));
	Asset* shader = AssetDatabase::LoadAsset(Path("project://Patch.hlsl"));
	ASSERT_NE(shader, nullptr);
	ASSERT_TRUE(stage.Write("Patch.mat", "{\n\t\"shader\": \"" + shader->assetId.ToString() + "\"\n}\n"));
	ASSERT_TRUE(Attach()) << _error;
	ASSERT_TRUE(LoadConformance()) << _log.Delivered().Joined();
	_hooks->takeRecords();
	str message;
	ASSERT_EQ(Run("RenderingProbe.DrawsIndexedPatches", message), SLT_OK) << message;
	const TypeInfo* drawer = TypeRegistry::FindType(StringHash("Conformance.PatchDrawer"));
	ASSERT_NE(drawer, nullptr);
	Handle<Scene> scene = SceneSystem::CreateScene("Patch");
	Handle<SceneObject> owner = SceneSystem::CreateObject("Drawer", scene);
	ASSERT_TRUE(owner->AddComponent(drawer).IsValid());
	SceneSystem::EndFrame();

	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc view;
	view.view = Mat4::LookAt(PatchEye, Vec3(0.0f, 0.0f, 0.0f));
	view.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	view.cameraPosition = PatchEye;
	view.clearColor = Color::Black();
	RenderSystem::SubmitView(target, view);
	RenderSystem::RenderAll();
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	const size_t center = (static_cast<size_t>(size.y / 2) * size.x + size.x / 2) * 4;
	EXPECT_GT(pixels[center + 1], 200u);
	EXPECT_LT(pixels[center], 40u);
	const long scale = std::lround(static_cast<f64>(size.y) * std::abs(view.projection(1, 1)) * 0.5);
	EXPECT_EQ(_hooks->takeRecords(), (std::vector<str>{"lod 0 0 3 scale " + std::to_string(scale) + " perspective True drew True"}));
	const Handle<ProceduralRenderer> patch = owner->GetComponent<ProceduralRenderer>();
	ASSERT_TRUE(patch.IsValid());
	ProceduralLODView lod;
	EXPECT_EQ(patch->GetCasterRevision(lod, 0.5f), 7u);
	EXPECT_EQ(patch->GetCasterRevision(lod, 0.25f), 8u);
	lod.perspective = false;
	EXPECT_EQ(patch->GetCasterRevision(lod, 0.5f), 8u);

	EXPECT_EQ(Run("RenderingProbe.ReleasesPatchIndices", message), SLT_OK) << message;
	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	SceneSystem::EndFrame();
}

TEST_F(CSharpRuntimeFixture, InstanceDrawsCross) {
	PatchStage stage;
	if (!RenderSystem::IsRenderingAvailable() || !stage.CompilerAvailable()) {
		GTEST_SKIP() << "no Vulkan device or no shader compiler";
	}
	const Guid unlit = AssetDatabase::LookupGuid(Path("engine://Shaders/Unlit.hlsl"));
	ASSERT_TRUE(unlit.IsValid());
	ASSERT_TRUE(stage.Write("Flat.mat", "{\n\t\"shader\": \"" + unlit.ToString() + "\",\n\t\"colors\": { \"baseColor\": [0, 1, 0, 1] }\n}\n"));
	ASSERT_TRUE(Attach()) << _error;
	ASSERT_TRUE(LoadConformance()) << _log.Delivered().Joined();
	_hooks->takeRecords();
	str message;
	ASSERT_EQ(Run("RenderingProbe.DrawsInstances", message), SLT_OK) << message;
	const TypeInfo* drawer = TypeRegistry::FindType(StringHash("Conformance.InstanceDrawer"));
	ASSERT_NE(drawer, nullptr);
	Handle<Scene> scene = SceneSystem::CreateScene("Instances");
	Handle<SceneObject> owner = SceneSystem::CreateObject("Drawer", scene);
	ASSERT_TRUE(owner->AddComponent(drawer).IsValid());
	SceneSystem::EndFrame();

	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const f64 clock = 7.0;
	ViewDesc view;
	view.view = Mat4::LookAt(PatchEye, Vec3(0.0f, 0.0f, 0.0f));
	view.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	view.cameraPosition = PatchEye;
	view.clearColor = Color::Black();
	view.time = &clock;
	RenderSystem::SubmitView(target, view);
	RenderSystem::RenderAll();
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	const size_t center = (static_cast<size_t>(size.y / 2) * size.x + size.x / 2) * 4;
	EXPECT_GT(pixels[center + 1], 200u);
	EXPECT_LT(pixels[center], 40u);
	EXPECT_EQ(_hooks->takeRecords(), (std::vector<str>{"surface True False", "time 7", "drew True True False"}));

	EXPECT_EQ(Run("RenderingProbe.ReleasesInstanceDraws", message), SLT_OK) << message;
	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	SceneSystem::EndFrame();
}

#endif
