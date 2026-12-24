#include "TestsPCH.h"

#include "DeviceLossHarness.h"
#include "PassProbes.h"
#include "ShadingHarness.h"
#include "TestImages.h"

#include "Shalltear/Core/Graphics/ShaderGlobals.h"

#include <format>
#include <string>

using namespace Shalltear;
using DeviceLossTest::ScopedLog;
using ShadingTest::MaterialReadbackFixture;
using ShadingTest::ShadingStage;

namespace {

	constexpr const char* FULL_SCREEN_VERTEX =
		"struct VSOutput { float4 positionCS : SV_Position; };\n"
		"VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
		"\tVSOutput output;\n"
		"\toutput.positionCS = float4(float2((vertexId << 1) & 2, vertexId & 2) * 2.0 - 1.0, 0.0, 1.0);\n"
		"\treturn output;\n"
		"}\n";

	constexpr const char* PASS_STATE =
		"#pragma shalltear_blend opaque\n"
		"#pragma shalltear_depth off\n"
		"#pragma shalltear_cull off\n";

	std::string Textures(u32 count, u32 set) {
		std::string text;
		for (u32 i = 0; i < count; ++i) {
			text += std::format("[[vk::binding({}, {})]] Texture2D ramp{};\n", i, set, i);
		}
		return text + std::format("[[vk::binding({}, {})]] SamplerState linearSampler;\n", count, set);
	}

	std::string Globals(u32 count) {
		std::string text = "#include \"ShalltearGlobals.hlsli\"\n";
		for (u32 i = 0; i < count; ++i) {
			text += std::format("[[vk::binding(SHALLTEAR_GLOBAL_RESOURCE_BINDING + {}, 0)]] Texture2D ramp{};\n", i, i);
		}
		return text + std::format("[[vk::binding(SHALLTEAR_GLOBAL_RESOURCE_BINDING + {}, 0)]] SamplerState linearSampler;\n", count);
	}

	std::string Sum(u32 count) {
		std::string text = "\tfloat4 sum = 0.0;\n";
		for (u32 i = 0; i < count; ++i) {
			text += std::format("\tsum += ramp{}.SampleLevel(linearSampler, float2(0.5, 0.5), 0.0);\n", i);
		}
		return text;
	}

	std::string PassShader(const std::string& declarations, const std::string& body) {
		return PASS_STATE + declarations + FULL_SCREEN_VERTEX + "float4 PSMain(VSOutput input) : SV_Target {\n" + body + "}\n";
	}

	class ShaderSetLimitFixture : public MaterialReadbackFixture {
	protected:
		Handle<ShaderAsset> LoadShader(const std::string& source) {
			const str name = std::format("Shader{}.hlsl", _count++);
			WriteProjectFile(name.c_str(), source);
			return Handle<ShaderAsset>(static_cast<ShaderAsset*>(AssetDatabase::LoadAsset(Path("project://" + name))));
		}

		Handle<TextureAsset> LoadRamp(u32 index, const Color32& color) {
			const str name = std::format("Ramp{}.tga", index);
			const u8 texel[] = {color.r, color.g, color.b, color.a};
			TestImages::WriteTGA(_root / name, texel);
			return Handle<TextureAsset>(static_cast<TextureAsset*>(AssetDatabase::LoadAsset(Path("project://" + name))));
		}

		bool RenderPass(const Handle<ShaderAsset>& shader, Vector<u8>& pixels, Vec2I& size) {
			PassProbes::DrawingProbePass pass;
			pass.shader = shader;
			pass.point = PassPoint::AfterOpaque;
			const Handle<Shalltear::RenderPass> rows[] = {Handle<Shalltear::RenderPass>(&pass)};
			ViewDesc desc = ShadingTest::QuadView();
			desc.clearColor = Color(0.0f, 0.0f, 1.0f, 1.0f);
			desc.passes = rows;
			const ViewTargetId target = RenderSystem::CreateViewTarget({16, 16});
			RenderSystem::SubmitView(target, desc);
			RenderSystem::RenderAll();
			const bool read = RenderSystem::ReadbackViewTarget(target, pixels, size);
			RenderSystem::DestroyViewTarget(target);
			return read;
		}
	private:
		u32 _count = 0;
	};

	constexpr u32 ROOM = RHI::TransientSetWriter::MAX_WRITES;

} // anonymous namespace

TEST_F(ShaderSetLimitFixture, SetPastItsRoomFailsImport) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	ScopedLog log;
	EXPECT_TRUE(LoadShader(PassShader(Textures(ROOM - 1, 0), Sum(ROOM - 1) + "\treturn sum;\n")).IsValid());
	EXPECT_EQ(log.Delivered().CountAtLeast(LogLevel::Error), 0u) << log.Delivered().Joined();
	for (const u32 set : {0u, 2u}) {
		EXPECT_FALSE(LoadShader(PassShader(Textures(ROOM, set), Sum(ROOM) + "\treturn sum;\n")).IsValid()) << set;
		const std::string expected = std::format("reads {} set-{} resources, {} allowed", ROOM + 1, set, ROOM);
		EXPECT_EQ(log.Delivered().Count(expected.c_str()), 1u) << log.Delivered().Joined();
	}
	EXPECT_TRUE(LoadShader(PassShader(Textures(ROOM + 8, 0), Sum(1) + "\treturn sum;\n")).IsValid());
}

TEST_F(ShaderSetLimitFixture, KernelPastItsRoomFailsImport) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	auto kernel = [](u32 textures) {
		return "#pragma shalltear_kernel\n" + Textures(textures, 0) + std::format("[[vk::binding({}, 0)]] RWStructuredBuffer<float4> values;\n", textures + 1) +
			   "[numthreads(1, 1, 1)]\nvoid CSMain(uint3 id : SV_DispatchThreadID) {\n" + Sum(textures) + "\tvalues[0] = sum;\n}\n";
	};
	ScopedLog log;
	EXPECT_TRUE(LoadShader(kernel(ROOM - 2)).IsValid());
	EXPECT_FALSE(LoadShader(kernel(ROOM - 1)).IsValid());
	EXPECT_EQ(log.Delivered().Count(std::format("reads {} set-0 resources", ROOM + 1).c_str()), 1u) << log.Delivered().Joined();
}

TEST_F(ShaderSetLimitFixture, KeywordPastItsRoomDrawsBase) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	const Handle<ShaderAsset> shader = LoadShader(
		"#pragma shalltear_keyword WIDE\n" +
		PassShader(Textures(ROOM, 0), "#if WIDE\n" + Sum(ROOM) + "#else\n" + Sum(1) + "#endif\n\treturn sum;\n"));
	ASSERT_TRUE(shader.IsValid());
	ScopedLog log;
	const str wide[] = {"WIDE"};
	EXPECT_EQ(shader->GetOrCompileVariant({wide, 1}), SHADER_BASE_VARIANT);
	EXPECT_EQ(log.Delivered().Count(std::format("keyword set 'WIDE' reads {} set-0 resources", ROOM + 1).c_str()), 1u) << log.Delivered().Joined();
}

TEST_F(ShaderSetLimitFixture, DepthProgramPastItsRoomIsDropped) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	ScopedLog log;
	const Handle<ShaderAsset> shader = LoadShader(
		"#pragma shalltear_depth_program\n" +
		PassShader(Textures(ROOM, 0), "#ifdef SHALLTEAR_DEPTH_PROGRAM\n" + Sum(ROOM) + "#else\n" + Sum(1) + "#endif\n\treturn sum;\n"));
	ASSERT_TRUE(shader.IsValid());
	EXPECT_FALSE(shader->variants[SHADER_BASE_VARIANT].HasProgram(ShaderProgramKind::Depth));
	EXPECT_EQ(log.Delivered().Count(std::format("its depth only program reads {} set-0 resources", ROOM + 1).c_str()), 1u) << log.Delivered().Joined();
}

TEST_F(ShaderSetLimitFixture, LitSurfaceReadsTwentyGlobals) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no device";
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	constexpr u32 GLOBALS = 20;
	const Handle<ShaderAsset> shader = LoadShader(
		"#pragma shalltear_template lit\n" + Globals(GLOBALS) +
		"[[vk::binding(SHALLTEAR_GLOBALS_BINDING, 0)]] cbuffer ShalltearGlobals { float4 wind; };\n"
		"void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {\n" +
		Sum(GLOBALS) + "\tsurface.baseColor = 0.0;\n\tsurface.reflectance = 0.0;\n\tsurface.emissive = sum.rgb + wind.rgb;\n}\n");
	ASSERT_TRUE(shader.IsValid());
	for (u32 i = 0; i < GLOBALS; ++i) {
		const Handle<TextureAsset> ramp = LoadRamp(i, i == GLOBALS - 1 ? Color32(255, 0, 0, 255) : Color32(0, 0, 0, 255));
		ASSERT_TRUE(ramp.IsValid());
		ShaderGlobals::SetTexture(std::format("ramp{}", i), ramp);
	}
	ShaderGlobals::SetColor("wind", Color(0.0f, 1.0f, 0.0f, 0.0f));

	ShadingStage stage;
	ASSERT_TRUE(BuildStage(LoadMaterial("Globals.mat", shader->assetId, {}), stage));
	ScopedLog log;
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderStage(stage, pixels, size));
	const Vec3 center = ShadingTest::CenterTexel(pixels, size);
	EXPECT_GT(center.x, 250.0f);
	EXPECT_GT(center.y, 250.0f);
	EXPECT_LT(center.z, 5.0f);
	EXPECT_EQ(log.Delivered().Count("TransientSetWriter"), 0u) << log.Delivered().Joined();
	EXPECT_EQ(log.Delivered().Count("VUID"), 0u) << log.Delivered().Joined();
	TearDownStage(stage);
	ShaderGlobals::ClearAll();
}

TEST_F(ShaderSetLimitFixture, PassReadingTheViewIsSkipped) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no device";
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	const std::string common = "#include \"ShalltearCommon.hlsli\"\n#include \"ShalltearGlobals.hlsli\"\n"
							   "[[vk::binding(SHALLTEAR_GLOBALS_BINDING, 0)]] cbuffer ShalltearGlobals { float4 tint; };\n";
	const Handle<ShaderAsset> reading = LoadShader(PassShader(common, "\treturn float4(sltCameraPosition + tint.rgb, 1.0);\n"));
	const Handle<ShaderAsset> declaring = LoadShader(PassShader(common, "\treturn float4(tint.rgb, 1.0);\n"));
	ASSERT_TRUE(reading.IsValid());
	ASSERT_TRUE(declaring.IsValid());
	ShaderGlobals::SetColor("tint", Color(1.0f, 0.0f, 0.0f, 1.0f));

	ScopedLog log;
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderPass(reading, pixels, size));
	EXPECT_EQ(ShadingTest::CenterTexel(pixels, size), Vec3(0.0f, 0.0f, 255.0f));
	EXPECT_EQ(log.Delivered().Count("skipped (set 0 isn't bound)"), 1u) << log.Delivered().Joined();
	ASSERT_TRUE(RenderPass(declaring, pixels, size));
	EXPECT_EQ(ShadingTest::CenterTexel(pixels, size), Vec3(255.0f, 0.0f, 0.0f));
	EXPECT_EQ(log.Delivered().Count("skipped"), 1u) << log.Delivered().Joined();
	EXPECT_EQ(log.Delivered().Count("VUID"), 0u) << log.Delivered().Joined();
	ShaderGlobals::ClearAll();
}

TEST_F(ShaderSetLimitFixture, RefusedPipelineIsReportedOnce) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no device";
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	const Handle<ShaderAsset> shader = LoadShader(PassShader(Globals(1), Sum(1) + "\treturn sum;\n"));
	ASSERT_TRUE(shader.IsValid());
	shader->bindings.clear();
	ScopedLog log;
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	for (u32 frame = 0; frame < 3; ++frame) {
		ASSERT_TRUE(RenderPass(shader, pixels, size));
	}
	EXPECT_EQ(log.Delivered().Count("reads set 0 binding 11 (not in its bindings)"), 1u) << log.Delivered().Joined();
	++shader->version;
	ASSERT_TRUE(RenderPass(shader, pixels, size));
	EXPECT_EQ(log.Delivered().Count("reads set 0 binding 11 (not in its bindings)"), 2u) << log.Delivered().Joined();
}
