#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Graphics.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Window.h"

#include <filesystem>
#include <string>

using namespace Shalltear;

namespace {

	Vector<str> LinesOf(const str& text) {
		Vector<str> lines{GetMemoryResource(MemTag::Graphics)};
		size_t start = 0;
		while (start < text.size()) {
			const size_t end = std::min(text.find('\n', start), text.size());
			lines.emplace_back(text.substr(start, end - start));
			start = end + 1;
		}
		return lines;
	}

	bool HasLine(const Vector<str>& lines, const str& line) {
		for (const str& candidate : lines) {
			if (candidate == line) {
				return true;
			}
		}
		return false;
	}

	class HeadlessDevice {
	public:
		RHI::Device* device = nullptr;

		HeadlessDevice() {
			RHI::DeviceDesc desc;
			desc.headless = true;
			device = RHI::Device::Create(desc);
		}
		~HeadlessDevice() {
			if (device) {
				RHI::Device::Destroy(device);
			}
		}

		HeadlessDevice(const HeadlessDevice&) = delete;
		HeadlessDevice& operator=(const HeadlessDevice&) = delete;
	};

} // anonymous namespace

TEST(DeviceReportTest, ListsEachRequiredFeature) {
	HeadlessDevice headless;
	if (!headless.device) {
		GTEST_SKIP() << "no Vulkan ICD available";
	}
	if (!TestPlatform::RendersWithVulkan()) {
		GTEST_SKIP() << "a WebGPU device reports other features";
	}
	const Vector<str> lines = LinesOf(headless.device->BuildReport());
	ASSERT_FALSE(lines.empty());
	EXPECT_EQ(lines[0].rfind("device '", 0), 0u) << lines[0];
	for (const char* feature : {"Vulkan 1.3", "dynamicRendering", "synchronization2", "shaderDemoteToHelperInvocation", "bufferDeviceAddress",
								"timelineSemaphore", "descriptorIndexing", "shaderInt64", "samplerAnisotropy"}) {
		EXPECT_TRUE(HasLine(lines, str("required ") + feature + ": yes")) << feature;
	}
	u32 required = 0;
	for (const str& line : lines) {
		if (line.rfind("required ", 0) == 0) {
			++required;
			EXPECT_TRUE(line.ends_with(": yes")) << line;
		}
	}
	EXPECT_EQ(required, 9u);
}

TEST(DeviceReportTest, NamesEachOptionalFeatureAndTableLimit) {
	HeadlessDevice headless;
	if (!headless.device) {
		GTEST_SKIP() << "no Vulkan ICD available";
	}
	if (!TestPlatform::RendersWithVulkan()) {
		GTEST_SKIP() << "a WebGPU device reports other features";
	}
	const str report = headless.device->BuildReport();
	for (const char* name : {"optional textureCompressionBC: ", "optional textureCompressionASTC_LDR: ", "optional fillModeNonSolid: ",
							 "optional imageCubeArray: ", "optional texture table (runtime arrays updated after bind): ", "limit maxPushConstantsSize: ",
							 "limit texture table 2D textures: ", "limit framebufferColorSampleCounts: "}) {
		EXPECT_NE(report.find(name), str::npos) << name;
	}
}

TEST(DeviceReportTest, ListsThePacingExtensions) {
	HeadlessDevice headless;
	if (!headless.device) {
		GTEST_SKIP() << "no Vulkan ICD available";
	}
	if (!TestPlatform::RendersWithVulkan()) {
		GTEST_SKIP() << "a WebGPU device reports other features";
	}
	const str report = headless.device->BuildReport();
	for (const char* name : {"optional desired present times: ", "listed VK_KHR_present_id: ", "listed VK_KHR_present_wait: ",
							 "listed VK_KHR_present_id2: ", "listed VK_KHR_present_wait2: ", "listed VK_GOOGLE_display_timing: "}) {
		EXPECT_NE(report.find(name), str::npos) << name;
	}
}

TEST(DeviceReportTest, FormatSupportFollowsTheDevice) {
	HeadlessDevice headless;
	if (!headless.device) {
		GTEST_SKIP() << "no Vulkan ICD available";
	}
	EXPECT_TRUE(headless.device->SupportsFormat(RHI::Format::RGBA8Unorm, RHI::TextureUsage::RenderTarget | RHI::TextureUsage::Sampled));
	EXPECT_TRUE(headless.device->SupportsFormat(RHI::Format::D32Float, RHI::TextureUsage::DepthStencil));
	EXPECT_FALSE(headless.device->SupportsFormat(RHI::Format::D32Float, RHI::TextureUsage::RenderTarget));
	EXPECT_FALSE(headless.device->SupportsFormat(RHI::Format::Unknown, RHI::TextureUsage::Sampled));
}

TEST(DeviceReportTest, RendererAddsAFormatLinePerUse) {
	std::error_code ec;
	std::filesystem::path probe = std::filesystem::current_path(ec);
	std::filesystem::path engineAssets;
	for (int depth = 0; depth < 6 && !probe.empty() && engineAssets.empty(); ++depth) {
		if (std::filesystem::exists(probe / "EngineAssets", ec)) {
			engineAssets = probe / "EngineAssets";
		}
		probe = probe.parent_path();
	}
	if (!engineAssets.empty()) {
		FileSystem::Mount("engine", Path(engineAssets.generic_string()));
	}
	AssetDatabase::Initialize();
	WindowSystem::Initialize();
	RenderSystem::Initialize();
	const bool available = RenderSystem::IsRenderingAvailable();
	const str report = RenderSystem::BuildDeviceReport();
	RenderSystem::Terminate();
	WindowSystem::Terminate();
	AssetDatabase::Terminate();
	if (!engineAssets.empty()) {
		FileSystem::Unmount("engine");
	}
	if (!available) {
		EXPECT_EQ(report, "no rendering device\n");
		GTEST_SKIP() << "no Vulkan device available";
	}
	const Vector<str> lines = LinesOf(report);
	EXPECT_TRUE(HasLine(lines, "format scene color (RGBA16Float): yes"));
	EXPECT_TRUE(HasLine(lines, "format scene depth (D32Float): yes"));
	u32 formats = 0;
	for (const str& line : lines) {
		formats += line.rfind("format ", 0) == 0 ? 1u : 0u;
	}
	EXPECT_EQ(formats, 17u);
}
