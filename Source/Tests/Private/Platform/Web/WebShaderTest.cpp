#include "TestsPCH.h"

#include "Checkout.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"

using namespace Shalltear;

TEST(WebShaderTest, EngineShadersImportFromThePrebuiltFile) {
	FileSystem::Mount("engine", Path(Checkout::Find("EngineAssets").generic_string()));
	ShaderAsset lit;
	const bool imported = lit.Import(Path("engine://Shaders/Lit.hlsl"));
	FileSystem::Unmount("engine");
	ASSERT_TRUE(imported);
	EXPECT_EQ(lit.target, ShaderTarget::WGSL);
	ASSERT_FALSE(lit.variants.empty());
	EXPECT_FALSE(lit.variants[SHADER_BASE_VARIANT].pixelCode.empty());
}
