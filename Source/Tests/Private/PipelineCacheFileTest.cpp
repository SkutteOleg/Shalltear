#include "TestsPCH.h"

#include "GraphicsFixtures.h"

#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Graphics.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"
#include "Shalltear/Core/Window.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

using namespace Shalltear;

namespace {

	std::filesystem::path FindRepoDir(const char* relative) {
		std::error_code ec;
		std::filesystem::path probe = std::filesystem::current_path(ec);
		for (int depth = 0; depth < 6 && !probe.empty(); ++depth) {
			std::filesystem::path candidate = probe / relative;
			if (std::filesystem::exists(candidate, ec)) {
				return candidate;
			}
			std::filesystem::path parent = probe.parent_path();
			if (parent == probe) {
				break;
			}
			probe = parent;
		}
		return {};
	}

	class PipelineCacheFileTest : public ::testing::Test {
	protected:
		std::filesystem::path _root;
		std::filesystem::path _file;
		bool _mounted = false;
		bool _running = false;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() /
					("shalltear_pipelines_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			_file = _root / "Game" / "PipelineCache.bin";
			const std::filesystem::path engineAssets = FindRepoDir("EngineAssets");
			if (!engineAssets.empty()) {
				FileSystem::Mount("engine", Path(engineAssets.generic_string()));
				_mounted = true;
			}
		}

		void TearDown() override {
			Stop();
			RenderSystem::SetPipelineCacheFile(Path());
			if (_mounted) {
				FileSystem::Unmount("engine");
			}
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		bool Start(const std::filesystem::path& file) {
			RenderSystem::SetPipelineCacheFile(file.empty() ? Path() : Path(file.generic_string()));
			AssetDatabase::Initialize();
			WindowSystem::Initialize();
			RenderSystem::Initialize();
			_running = true;
			return RenderSystem::IsRenderingAvailable();
		}

		void Stop() {
			if (!_running) {
				return;
			}
			_running = false;
			RenderSystem::Terminate();
			WindowSystem::Terminate();
			AssetDatabase::Terminate();
		}

		size_t CacheBytes() const { return RenderSystem::GetDevice()->SavePipelineCache({}); }

		void DrawAView() {
			const ViewTargetId target = RenderSystem::CreateViewTarget({32, 32});
			ASSERT_NE(target, INVALID_VIEW_TARGET);
			for (int frame = 0; frame < 2; ++frame) {
				ViewDesc desc;
				desc.view = Mat4::LookAt(Vec3(0.0f, 1.0f, -4.0f), Vec3::Zero());
				desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
				desc.cameraPosition = Vec3(0.0f, 1.0f, -4.0f);
				RenderSystem::SubmitView(target, desc);
				RenderSystem::RenderAll();
			}
			RenderSystem::DestroyViewTarget(target);
		}
	};

} // anonymous namespace

TEST_F(PipelineCacheFileTest, SecondStartReadsWhatTheFirstWrote) {
	if (!Start({})) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	const size_t empty = CacheBytes();
	Stop();

	ASSERT_TRUE(Start(_file));
	DrawAView();
	const size_t drawn = CacheBytes();
	Stop();
	if (drawn <= empty) {
		GTEST_SKIP() << "driver cache has no pipeline data";
	}
	std::error_code ec;
	ASSERT_TRUE(std::filesystem::exists(_file, ec));
	EXPECT_GT(std::filesystem::file_size(_file, ec), drawn);

	ASSERT_TRUE(Start(_file));
	EXPECT_GT(CacheBytes(), empty);
}

TEST_F(PipelineCacheFileTest, DamagedFileStartsEmpty) {
	if (!Start({})) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	const size_t empty = CacheBytes();
	Stop();

	std::filesystem::create_directories(_file.parent_path());
	{
		std::ofstream damaged(_file, std::ios::binary);
		const str junk(200, 'x');
		damaged.write(junk.data(), static_cast<std::streamsize>(junk.size()));
	}
	ASSERT_TRUE(Start(_file));
	EXPECT_EQ(CacheBytes(), empty);
}

TEST_F(PipelineCacheFileTest, NoFileNamedWritesNothing) {
	if (!Start({})) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	DrawAView();
	Stop();
	std::error_code ec;
	EXPECT_FALSE(std::filesystem::exists(_root, ec));
}

TEST(PipelineCacheBlobTest, AnotherDevicesBlobIsRefused) {
	RHI::DeviceDesc deviceDesc;
	deviceDesc.headless = true;
	RHI::Device* device = RHI::Device::Create(deviceDesc);
	if (!device) {
		GTEST_SKIP() << "no Vulkan ICD available";
	}
	ShaderAsset kernel;
	if (!GraphicsFixtures::ImportShader(kernel, "ComputeFixture.hlsl")) {
		RHI::Device::Destroy(device);
		GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
	}
	const Vector<u8>& spirv = kernel.variants[SHADER_BASE_VARIANT].computeCode;
	RHI::ComputePipelineDesc pipelineDesc;
	pipelineDesc.code = {spirv.data(), spirv.size()};
	pipelineDesc.bindings = {kernel.bindings.data(), kernel.bindings.size()};
	pipelineDesc.pushConstantSize = kernel.pushConstantSize;
	RHI::PipelineHandle pipeline = device->CreateComputePipeline(pipelineDesc);
	ASSERT_TRUE(pipeline.IsValid());

	const size_t held = device->SavePipelineCache({});
	Vector<u8> blob{GetMemoryResource(MemTag::Graphics)};
	blob.resize(held);
	ASSERT_EQ(device->SavePipelineCache({blob.data(), blob.size()}), held);
	if (held <= 32) {
		device->DestroyResource(pipeline);
		RHI::Device::Destroy(device);
		GTEST_SKIP() << "driver cache has no pipeline data";
	}
	Vector<u8> foreign = blob;
	foreign[8] = static_cast<u8>(foreign[8] ^ 0x5Au);
	device->LoadPipelineCache({foreign.data(), foreign.size()});
	EXPECT_EQ(device->SavePipelineCache({}), held);
	device->LoadPipelineCache({blob.data(), 16});
	EXPECT_EQ(device->SavePipelineCache({}), held);

	device->DestroyResource(pipeline);
	for (int i = 0; i < 2; ++i) {
		device->BeginFrame();
		device->EndFrame();
	}
	device->WaitIdle();
	RHI::Device::Destroy(device);
}

TEST(PipelineCacheBlobTest, OutdatedVersionBlobIsRefused) {
	RHI::DeviceDesc deviceDesc;
	deviceDesc.headless = true;
	RHI::Device* device = RHI::Device::Create(deviceDesc);
	if (!device) {
		GTEST_SKIP() << "no Vulkan ICD available";
	}
	ShaderAsset kernel;
	if (!GraphicsFixtures::ImportShader(kernel, "ComputeFixture.hlsl")) {
		RHI::Device::Destroy(device);
		GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
	}
	const Vector<u8>& spirv = kernel.variants[SHADER_BASE_VARIANT].computeCode;
	RHI::ComputePipelineDesc pipelineDesc;
	pipelineDesc.code = {spirv.data(), spirv.size()};
	pipelineDesc.bindings = {kernel.bindings.data(), kernel.bindings.size()};
	pipelineDesc.pushConstantSize = kernel.pushConstantSize;
	RHI::PipelineHandle pipeline = device->CreateComputePipeline(pipelineDesc);
	ASSERT_TRUE(pipeline.IsValid());

	const size_t held = device->SavePipelineCache({});
	Vector<u8> blob{GetMemoryResource(MemTag::Graphics)};
	blob.resize(held);
	ASSERT_EQ(device->SavePipelineCache({blob.data(), blob.size()}), held);
	if (held <= 32) {
		device->DestroyResource(pipeline);
		RHI::Device::Destroy(device);
		GTEST_SKIP() << "driver cache has no pipeline data";
	}

	Vector<u8> older = blob;
	constexpr u32 METAL_CACHE_MAGIC = 0x434D4C53u;
	u32 magic = 0;
	u32 version = 0;
	std::memcpy(&magic, blob.data(), sizeof(magic));
	std::memcpy(&version, blob.data() + sizeof(magic), sizeof(version));
	if (magic == METAL_CACHE_MAGIC) {
		EXPECT_GE(version, 1u);
		const u32 staleVersion = version - 1u;
		std::memcpy(older.data() + sizeof(magic), &staleVersion, sizeof(staleVersion));
	} else {
		older[4] = static_cast<u8>(older[4] - 1);
	}

	device->LoadPipelineCache({older.data(), older.size()});
	EXPECT_EQ(device->SavePipelineCache({}), held);

	RHI::Device* fresh = RHI::Device::Create(deviceDesc);
	ASSERT_NE(fresh, nullptr);
	const size_t empty = fresh->SavePipelineCache({});
	fresh->LoadPipelineCache({older.data(), older.size()});
	EXPECT_EQ(fresh->SavePipelineCache({}), empty);
	RHI::Device::Destroy(fresh);

	device->DestroyResource(pipeline);
	for (int i = 0; i < 2; ++i) {
		device->BeginFrame();
		device->EndFrame();
	}
	device->WaitIdle();
	RHI::Device::Destroy(device);
}
