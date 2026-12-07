#include "TestsPCH.h"

#include "Checkout.h"
#include "DeviceLossHarness.h"
#include "TestPlatform.h"

#include "Graphics/PrebuiltShaders.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>

using namespace Shalltear;

namespace {

	constexpr const char* PROBE_SOURCE = "#include \"ProbeInclude.hlsli\"\n"
										 "float4 VSMain(uint id : SV_VertexID) : SV_Position { return float4(PROBE_SCALE * float(id & 1u), 0.0, 0.0, 1.0); }\n"
										 "float4 PSMain() : SV_Target { return float4(1.0, 0.0, 0.0, 1.0); }\n";
	constexpr float MARKER_BIAS = 1234.5f;

	class PrebuiltShaderTest : public ::testing::Test {
	protected:
		DeviceLossTest::ScopedLog _log;
		std::filesystem::path _root;
		bool _mounted = false;
		bool _mountedFolders = false;

		void SetUp() override {
			if (!TestPlatform::CompilesShaders()) {
				GTEST_SKIP() << "no shader compiler on this platform";
			}
			static std::atomic<u32> counter{0};
			_root = std::filesystem::temp_directory_path() /
					("shalltear_prebuilt_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "_" +
					 std::to_string(counter.fetch_add(1)));
			std::filesystem::create_directories(_root / "Copy");
			FileSystem::Mount("project", Path(_root.generic_string()));
			FileSystem::Mount("engine", Path(Checkout::Find("EngineAssets").generic_string()));
			_mountedFolders = true;
			Write("Probe.hlsl", PROBE_SOURCE);
			Write("Copy/Probe.hlsl", PROBE_SOURCE);
			Write("ProbeInclude.hlsli", "#define PROBE_SCALE 0.5\n");
		}

		void TearDown() override {
			if (_mounted) {
				PrebuiltShaders::Unmount();
			}
			if (_mountedFolders) {
				FileSystem::Unmount("engine");
				FileSystem::Unmount("project");
			}
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		void Write(const char* relative, std::string_view text) {
			std::ofstream file(_root / relative, std::ios::binary | std::ios::trunc);
			file.write(text.data(), static_cast<std::streamsize>(text.size()));
		}

		Vector<u8> WriteSet(const ShaderAsset& shader) {
			const ShaderAsset* shaders[] = {&shader};
			Vector<u8> bytes{GetMemoryResource(MemTag::Graphics)};
			str error;
			EXPECT_TRUE(PrebuiltShaders::Write(shaders, bytes, error)) << error;
			return bytes;
		}

		bool MountBytes(const Vector<u8>& bytes, str& error) {
			const std::filesystem::path file = _root / "Probe.slprebuilt";
			Write("Probe.slprebuilt", std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
			_mounted = PrebuiltShaders::Mount(Path(file.generic_string()), error);
			return _mounted;
		}

		void ImportMarked(ShaderAsset& out) {
			ASSERT_TRUE(out.Import(Path("project://Probe.hlsl")));
			out.renderState.depthBiasConstant = MARKER_BIAS;
		}
	};

} // anonymous namespace

TEST_F(PrebuiltShaderTest, ImportTakesTheRecord) {
	ShaderAsset compiled;
	ImportMarked(compiled);
	str error;
	ASSERT_TRUE(MountBytes(WriteSet(compiled), error)) << error;

	ShaderAsset served;
	ASSERT_TRUE(served.Import(Path("project://Copy/Probe.hlsl")));
	EXPECT_EQ(served.renderState.depthBiasConstant, MARKER_BIAS);
	EXPECT_EQ(served.variants[SHADER_BASE_VARIANT].pixelCode, compiled.variants[SHADER_BASE_VARIANT].pixelCode);
	ASSERT_EQ(served.dependencies.size(), 2u);
	EXPECT_EQ(served.dependencies[0].physicalPath, FileSystem::Resolve(Path("project://Copy/Probe.hlsl")).ToString());
	EXPECT_EQ(served.dependencies[1].physicalPath, FileSystem::Resolve(Path("project://ProbeInclude.hlsli")).ToString());
}

TEST_F(PrebuiltShaderTest, ChangedIncludeImportsFromSource) {
	ShaderAsset compiled;
	ImportMarked(compiled);
	str error;
	ASSERT_TRUE(MountBytes(WriteSet(compiled), error)) << error;
	Write("ProbeInclude.hlsli", "#define PROBE_SCALE 0.25\n");

	ShaderAsset fresh;
	ASSERT_TRUE(fresh.Import(Path("project://Probe.hlsl")));
	EXPECT_NE(fresh.renderState.depthBiasConstant, MARKER_BIAS);
	const str logged = _log.Delivered().Joined();
	EXPECT_NE(logged.find("has a prebuilt form made from another 'project://ProbeInclude.hlsli'"), str::npos) << logged;
}

TEST_F(PrebuiltShaderTest, RefusesAnotherImporterOrATruncatedFile) {
	ShaderAsset compiled;
	ImportMarked(compiled);
	const Vector<u8> bytes = WriteSet(compiled);
	ASSERT_GT(bytes.size(), 16u);

	Vector<u8> otherImporter = bytes;
	u32 version = 0;
	std::memcpy(&version, otherImporter.data() + 12, sizeof(version));
	++version;
	std::memcpy(otherImporter.data() + 12, &version, sizeof(version));
	str error;
	EXPECT_FALSE(MountBytes(otherImporter, error));
	EXPECT_NE(error.find("came from shader importer"), str::npos) << error;

	Vector<u8> truncated = bytes;
	truncated.pop_back();
	error.clear();
	EXPECT_FALSE(MountBytes(truncated, error));
	EXPECT_NE(error.find("is damaged (its records)"), str::npos) << error;
}

TEST_F(PrebuiltShaderTest, WriteRefusesAFileOutsideMounts) {
	FileSystem::Unmount("project");
	FileSystem::Mount("project", Path((_root / "Copy").generic_string()));
	ShaderAsset compiled;
	ASSERT_TRUE(compiled.Import(Path((_root / "Probe.hlsl").generic_string())));

	const ShaderAsset* shaders[] = {&compiled};
	Vector<u8> bytes{GetMemoryResource(MemTag::Graphics)};
	str error;
	EXPECT_FALSE(PrebuiltShaders::Write(shaders, bytes, error));
	EXPECT_NE(error.find("ProbeInclude.hlsli', outside all mounts"), str::npos) << error;
}
