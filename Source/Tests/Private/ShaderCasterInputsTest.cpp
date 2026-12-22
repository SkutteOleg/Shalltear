#include "TestsPCH.h"

#include "Graphics/SpirvCasterInputs.h"

#include "ShadingHarness.h"

#include <string>

using namespace Shalltear;
using ShadingTest::MaterialReadbackFixture;

namespace {

	class CasterInputsFixture : public MaterialReadbackFixture {
	protected:
		struct Inputs {
			ShaderCasterInputs solid = ShaderCasterInputs::Frame;
			ShaderCasterInputs clipped = ShaderCasterInputs::Frame;
		};

		Inputs Read(const char* path) {
			Inputs inputs;
			auto* shader = static_cast<ShaderAsset*>(AssetDatabase::LoadAsset(Path(path)));
			EXPECT_NE(shader, nullptr) << path;
			if (!shader || shader->variants.empty()) {
				return inputs;
			}
			const str clip[] = {str(ShaderAlphaClipKeyword)};
			const u32 clipped = shader->GetOrCompileVariant({clip, 1});
			EXPECT_NE(clipped, SHADER_BASE_VARIANT);
			inputs.solid = shader->variants[SHADER_BASE_VARIANT].casterInputs;
			inputs.clipped = shader->variants[clipped].casterInputs;
			AssetDatabase::UnloadAsset(shader);
			return inputs;
		}

		Inputs Classify(const std::string& declarations, const std::string& vertex, const std::string& surface) {
			std::string source = "#pragma shalltear_template lit\n" + declarations;
			if (!vertex.empty()) {
				source = "#define SHALLTEAR_VERTEX_FUNCTION\n" + source +
						 "void ShalltearVertexFunction(ShalltearVertexInput input, inout ShalltearVertexOutput vertex) {\n" + vertex + "}\n";
			}
			source += "void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {\n" + surface + "}\n";
			const str name = "Surface" + str(std::to_string(_count++)) + ".hlsl";
			WriteProjectFile(name.c_str(), str(source));
			return Read(("project://" + name).c_str());
		}
	private:
		u32 _count = 0;
	};

	constexpr const char* MATERIAL = "[[vk::binding(0, 1)]] cbuffer ShalltearMaterial { float4 tint; };\n";

} // anonymous namespace

TEST_F(CasterInputsFixture, EngineSurfacesReadOnlyMaterialToClip) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	for (const char* path : {"engine://Shaders/Lit.hlsl", "engine://Shaders/Unlit.hlsl"}) {
		SCOPED_TRACE(path);
		const Inputs inputs = Read(path);
		EXPECT_EQ(inputs.solid, ShaderCasterInputs::None);
		EXPECT_EQ(inputs.clipped, ShaderCasterInputs::Material);
	}
}

TEST_F(CasterInputsFixture, SurfaceReadsSetCasterInputs) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	struct Row {
		const char* name;
		std::string declarations;
		const char* vertex;
		const char* surface;
		ShaderCasterInputs solid;
		ShaderCasterInputs clipped;
	};
	const std::string material = MATERIAL;
	constexpr ShaderCasterInputs moved = ShaderCasterInputs::MovedVertices;
	const Row rows[] = {
		{"color only", material, "", "\tsurface.baseColor = tint.rgb;\n", ShaderCasterInputs::None, ShaderCasterInputs::None},
		{"mesh data", material, "", "\tsurface.alpha = input.color.a * input.uv.x;\n", ShaderCasterInputs::None, ShaderCasterInputs::None},
		{"world position", material, "", "\tsurface.alpha = frac(input.positionWS.x);\n", ShaderCasterInputs::None, ShaderCasterInputs::None},
		{"material alpha", material, "", "\tsurface.alpha = tint.a;\n", ShaderCasterInputs::None, ShaderCasterInputs::Material},
		{"texture alpha",
		 "[[vk::binding(1, 1)]] Texture2D mask;\n[[vk::binding(2, 1)]] SamplerState maskSampler;\n", "",
		 "\tsurface.alpha = mask.Sample(maskSampler, input.uv).a;\n", ShaderCasterInputs::None, ShaderCasterInputs::Material},
		{"material offset", material, "\tvertex.positionOS = input.positionOS + tint.xyz;\n", "", ShaderCasterInputs::Material | moved,
		 ShaderCasterInputs::Material | moved},
		{"world offset", material, "\tvertex.positionOS = input.positionOS + sin(input.positionWS);\n", "", moved, moved},
		{"time offset", material, "\tvertex.positionOS = input.positionOS + sin(ShalltearTimeParameters().x);\n", "", ShaderCasterInputs::Frame | moved,
		 ShaderCasterInputs::Frame | moved},
		{"time color", material, "", "\tsurface.baseColor = ShalltearTimeParameters().xyz;\n", ShaderCasterInputs::None, ShaderCasterInputs::None},
		{"camera alpha", material, "", "\tsurface.alpha = saturate(distance(input.positionWS, sltCameraPosition));\n", ShaderCasterInputs::None,
		 ShaderCasterInputs::Frame},
		{"view direction", material, "", "\tsurface.alpha = input.viewDirectionWS.y;\n", ShaderCasterInputs::None, ShaderCasterInputs::Frame},
		{"global alpha", "[[vk::binding(SHALLTEAR_GLOBALS_BINDING, 0)]] cbuffer ShalltearGlobals { float4 fade; };\n", "", "\tsurface.alpha = fade.x;\n",
		 ShaderCasterInputs::None, ShaderCasterInputs::Frame},
		{"interpolated time", "#define SHALLTEAR_INTERPOLATORS_LINEAR 1\n" + material,
		 "\tvertex.interpolators[0] = ShalltearTimeParameters();\n", "\tsurface.alpha = input.interpolators[0].x;\n", moved,
		 ShaderCasterInputs::Frame | moved},
		{"material address", "[[vk::binding(0, 1)]] cbuffer ShalltearMaterial { uint2 table; };\n",
		 "\tvertex.positionOS = input.positionOS + SHALLTEAR_LOAD(float3, ShalltearAddressFromWords(table.x, table.y), 4);\n", "",
		 ShaderCasterInputs::Material | ShaderCasterInputs::Frame | moved, ShaderCasterInputs::Material | ShaderCasterInputs::Frame | moved},
	};
	for (const Row& row : rows) {
		SCOPED_TRACE(row.name);
		const Inputs inputs = Classify(row.declarations, row.vertex, row.surface);
		EXPECT_EQ(static_cast<u32>(inputs.solid), static_cast<u32>(row.solid));
		EXPECT_EQ(static_cast<u32>(inputs.clipped), static_cast<u32>(row.clipped));
	}
}

TEST_F(CasterInputsFixture, UnreadableCodeCountsAsUnknown) {
	const u8 junk[8] = {1, 2, 3, 4, 5, 6, 7, 8};
	constexpr ShaderCasterInputs unknown = ShaderCasterInputs::Frame | ShaderCasterInputs::MovedVertices;
	EXPECT_EQ(ReadCasterInputs({}, {}), unknown);
	EXPECT_EQ(ReadCasterInputs(junk, {}), unknown);
	EXPECT_EQ(ShaderVariant{}.casterInputs, unknown);
}
