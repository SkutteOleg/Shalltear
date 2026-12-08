#include "TestsPCH.h"

#include "Checkout.h"
#include "DeviceLossHarness.h"

#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"
#include "Shalltear/Core/Graphics/ShaderTranslators.h"
#include "Shalltear/Editor/CookOps.h"

#include "Metal/MetalShaderTranslator.h"
#include "NodeShaderImporter.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <string_view>
#include <tuple>
#include <vector>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	str BlobText(const Vector<u8>& blob) {
		return str(reinterpret_cast<const char*>(blob.data()), blob.size());
	}

	std::vector<std::tuple<u32, u32, u32>> ExternalBindings(const ShaderAsset& shader) {
		std::vector<std::tuple<u32, u32, u32>> out;
		for (const RHI::DescriptorBindingDesc& binding : shader.bindings) {
			if (binding.set != RHI::TABLE_SET) {
				out.emplace_back(binding.set, binding.binding, static_cast<u32>(binding.type));
			}
		}
		std::sort(out.begin(), out.end());
		return out;
	}

	class MetalShaderTranslatorFixture : public ::testing::Test {
	protected:
		DeviceLossTest::ScopedLog _log;
		fs::path _root;
		fs::path _engineAssets;
		bool _restoreTranslator = false;

		void SetUp() override {
			_engineAssets = Checkout::Find("EngineAssets");
			if (_engineAssets.empty()) {
				GTEST_SKIP() << "EngineAssets not found";
			}
			_restoreTranslator = ShaderTranslators::IsRegistered(ShaderTarget::MSL);
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = fs::temp_directory_path() / ("shalltear_msl_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			fs::create_directories(_root);
			FileSystem::Mount("project", Path(_root.generic_string()));
			FileSystem::Mount("engine", Path(_engineAssets.generic_string()));
			AssetDatabase::Initialize();
		}

		void TearDown() override {
			if (_restoreTranslator) {
				MetalShaderTranslator::Install();
			} else {
				MetalShaderTranslator::Uninstall();
			}
			if (_root.empty()) {
				return;
			}
			AssetDatabase::Terminate();
			FileSystem::Unmount("engine");
			FileSystem::Unmount("project");
			std::error_code ec;
			fs::remove_all(_root, ec);
		}

		bool EnsureTranslator() { return ShaderTranslators::IsRegistered(ShaderTarget::MSL) || MetalShaderTranslator::Install(); }

		ShaderAsset* LoadForTarget(const Guid& guid, ShaderTarget target, bool& outOwned) {
			outOwned = false;
			if (AssetDatabase::GetDefaultShaderTarget() == target) {
				Asset* asset = AssetDatabase::LoadAssetByGuid(guid);
				return asset && asset->GetAssetTypeId() == StringHash("ShaderAsset") ? static_cast<ShaderAsset*>(asset) : nullptr;
			}
			Asset* asset = AssetDatabase::ImportForShaderTarget(guid, target);
			if (!asset || asset->GetAssetTypeId() != StringHash("ShaderAsset")) {
				if (asset) {
					Delete(asset);
				}
				return nullptr;
			}
			outOwned = true;
			return static_cast<ShaderAsset*>(asset);
		}

		Guid WriteShader(const char* name, std::string_view text) {
			FileSystem::WriteTextFile(Path((_root / name).generic_string()), str(text));
			return AssetDatabase::EnsureAssetIdentity(Path(str("project://") + name));
		}

		std::vector<str> EngineShaderPaths() const {
			std::vector<str> out;
			std::error_code ec;
			const fs::path root = _engineAssets / "Shaders";
			for (const auto& entry : fs::recursive_directory_iterator(root, ec)) {
				if (entry.path().extension() == ".hlsl") {
					out.push_back("engine://Shaders/" + entry.path().lexically_relative(root).generic_string());
				}
			}
			std::sort(out.begin(), out.end());
			return out;
		}
	};

} // anonymous namespace

TEST_F(MetalShaderTranslatorFixture, RejectsMalformedSpirv) {
	if (!EnsureTranslator()) {
		GTEST_SKIP() << "SPIRV-Cross MSL translator not enabled";
	}
	Vector<u8> out{GetMemoryResource(MemTag::Asset)};
	str error;

	EXPECT_FALSE(MetalShaderTranslator::Translate({}, out, error));
	EXPECT_TRUE(out.empty());
	EXPECT_FALSE(error.empty());

	const u8 misaligned[21] = {};
	EXPECT_FALSE(MetalShaderTranslator::Translate(misaligned, out, error));
	EXPECT_TRUE(out.empty());
	EXPECT_FALSE(error.empty());

	const u8 badMagic[24] = {1, 2, 3, 4};
	EXPECT_FALSE(MetalShaderTranslator::Translate(badMagic, out, error));
	EXPECT_TRUE(out.empty());
	EXPECT_FALSE(error.empty());
}

TEST_F(MetalShaderTranslatorFixture, EngineShadersTranslateWithMatchingInterfaces) {
	if (!EnsureTranslator()) {
		GTEST_SKIP() << "SPIRV-Cross MSL translator not enabled";
	}
	u32 checked = 0;
	for (const str& path : EngineShaderPaths()) {
		Asset* loaded = AssetDatabase::LoadAsset(Path(path));
		if (!loaded) {
			if (checked == 0) {
				GTEST_SKIP() << "dxcompiler unavailable";
			}
			ADD_FAILURE() << "LoadAsset failed for " << path;
			continue;
		}
		ASSERT_EQ(loaded->GetAssetTypeId(), StringHash("ShaderAsset")) << path;
		ShaderAsset* defaultShader = static_cast<ShaderAsset*>(loaded);
		const ShaderTarget otherTarget =
			defaultShader->target == ShaderTarget::MSL ? ShaderTarget::Spirv : ShaderTarget::MSL;
		Asset* otherAsset = AssetDatabase::ImportForShaderTarget(defaultShader->assetId, otherTarget);
		EXPECT_NE(otherAsset, nullptr) << path << "\n"
									   << _log.Delivered().Joined();
		if (otherAsset && otherAsset->GetAssetTypeId() == StringHash("ShaderAsset")) {
			ShaderAsset* otherShader = static_cast<ShaderAsset*>(otherAsset);
			ShaderAsset* msl = defaultShader->target == ShaderTarget::MSL ? defaultShader : otherShader;
			ShaderAsset* spirv = defaultShader->target == ShaderTarget::Spirv ? defaultShader : otherShader;
			EXPECT_EQ(msl->target, ShaderTarget::MSL) << path;
			EXPECT_EQ(spirv->target, ShaderTarget::Spirv) << path;
			EXPECT_EQ(ExternalBindings(*msl), ExternalBindings(*spirv)) << path;
			EXPECT_EQ(msl->pushConstantSize, spirv->pushConstantSize) << path;
			const ShaderVariant& base = msl->variants[SHADER_BASE_VARIANT];
			if (msl->IsKernel()) {
				const str compute = BlobText(base.computeCode);
				EXPECT_TRUE(compute.starts_with("// slt-msl entry=")) << path;
				EXPECT_NE(compute.find("kernel void "), str::npos) << path;
			} else {
				const str vertex = BlobText(base.vertexCode);
				const str pixel = BlobText(base.pixelCode);
				EXPECT_TRUE(vertex.starts_with("// slt-msl entry=")) << path;
				EXPECT_TRUE(pixel.starts_with("// slt-msl entry=")) << path;
				EXPECT_NE(vertex.find("vertex "), str::npos) << path;
				EXPECT_NE(pixel.find("fragment "), str::npos) << path;
			}
			++checked;
		}
		if (otherAsset) {
			Delete(otherAsset);
		}
		AssetDatabase::UnloadAsset(defaultShader);
	}
	EXPECT_GE(checked, 28u);
}

TEST_F(MetalShaderTranslatorFixture, PreservesSpecConstantsAndPushConstantSlot) {
	if (!EnsureTranslator()) {
		GTEST_SKIP() << "SPIRV-Cross MSL translator not enabled";
	}
	const Guid guid = AssetDatabase::EnsureAssetIdentity(Path("engine://Shaders/Lit.hlsl"));
	ASSERT_TRUE(guid.IsValid());
	bool mslOwned = false;
	ShaderAsset* msl = LoadForTarget(guid, ShaderTarget::MSL, mslOwned);
	if (!msl) {
		GTEST_SKIP() << "dxcompiler unavailable";
	}
	const ShaderVariant& base = msl->variants[SHADER_BASE_VARIANT];
	const str vertex = BlobText(base.vertexCode);
	const str pixel = BlobText(base.pixelCode);

	EXPECT_NE(vertex.find("[[buffer(4)]]"), str::npos);
	EXPECT_NE(vertex.find("[[instance_id]]"), str::npos);
	EXPECT_NE(pixel.find("[[buffer(3)]]"), str::npos);
	EXPECT_NE(pixel.find("spec="), str::npos);
	EXPECT_NE(pixel.find(std::format("[[function_constant({})]]", SHADER_LOD_FADE_CONSTANT_ID)), str::npos);
	EXPECT_NE(pixel.find(std::format("[[function_constant({})]]", SHADER_SHADOW_MOMENTS_CONSTANT_ID)), str::npos);

	if (mslOwned) {
		Delete(msl);
	}
}

TEST_F(MetalShaderTranslatorFixture, ComputeKernelHeaderCarriesThreadGroupSize) {
	if (!EnsureTranslator()) {
		GTEST_SKIP() << "SPIRV-Cross MSL translator not enabled";
	}
	const Guid guid = AssetDatabase::EnsureAssetIdentity(Path("engine://Shaders/VisualEffects/ParticleReset.hlsl"));
	ASSERT_TRUE(guid.IsValid());
	bool mslOwned = false;
	ShaderAsset* msl = LoadForTarget(guid, ShaderTarget::MSL, mslOwned);
	if (!msl) {
		GTEST_SKIP() << "dxcompiler unavailable";
	}
	ASSERT_TRUE(msl->IsKernel());
	const str compute = BlobText(msl->variants[SHADER_BASE_VARIANT].computeCode);
	const str expectedTg = std::format("tg={},{},{}", msl->threadGroupSize.x, msl->threadGroupSize.y, msl->threadGroupSize.z);
	EXPECT_NE(compute.find(expectedTg), str::npos) << compute.substr(0, 128);
	if (mslOwned) {
		Delete(msl);
	}
}

TEST_F(MetalShaderTranslatorFixture, NodeShaderImportsAndCooksForMSL) {
	if (!EnsureTranslator()) {
		GTEST_SKIP() << "SPIRV-Cross MSL translator not enabled";
	}
	const Guid guid = WriteShader("Graph.slshader", NodeShaderImporter::TemplateDocument(0));
	ASSERT_TRUE(guid.IsValid());
	bool mslOwned = false;
	ShaderAsset* msl = LoadForTarget(guid, ShaderTarget::MSL, mslOwned);
	if (!msl) {
		GTEST_SKIP() << "dxcompiler unavailable";
	}
	EXPECT_EQ(msl->target, ShaderTarget::MSL);
	EXPECT_TRUE(BlobText(msl->variants[SHADER_BASE_VARIANT].pixelCode).starts_with("// slt-msl entry="));
	if (mslOwned) {
		Delete(msl);
	}

	Vector<Guid> assets{GetMemoryResource(MemTag::Editor)};
	assets.push_back(guid);
	const CookOps::CookClosure closure = CookOps::CookClosure::Of(assets);
	CookOps::PakWriteDesc desc;
	desc.shaderTarget = ShaderTarget::MSL;
	Vector<u8> package{GetMemoryResource(MemTag::Editor)};
	str error;
	ASSERT_TRUE(CookOps::CookPackage(closure, desc, package, error)) << error;
	constexpr std::string_view marker = "// slt-msl entry=";
	const bool hasHeader = std::search(package.begin(), package.end(), marker.begin(), marker.end()) != package.end();
	EXPECT_TRUE(hasHeader);
}
