#include "TestsPCH.h"

#include "Checkout.h"
#include "ThreadAllocationWatch.h"
#include "WebGPUTestSupport.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iterator>
#include <thread>

using namespace Shalltear;

namespace {

	class WebGPUDeviceTest : public WebGPUTest::Fixture {};

	constexpr std::string_view PushColor = R"(struct Push {
	color : vec4f,
}
@group(3) @binding(0) var<uniform> push : Push;
@fragment fn PSMain() -> @location(0) vec4f {
	return push.color;
}
)";

	constexpr std::string_view DoublingKernel = R"(struct Push {
	source : vec4u,
}
@group(3) @binding(0) var<uniform> push : Push;
@group(3) @binding(1) var<storage, read_write> heap : array<u32>;
@group(3) @binding(2) var<uniform> bases : array<vec4u, 16>;
@compute @workgroup_size(4) fn CSMain(@builtin(global_invocation_id) id : vec3u) {
	let written = bases[0].x / 4u;
	heap[written + id.x] = heap[push.source.x / 4u + id.x] * 2u;
}
)";

	constexpr std::string_view ArgumentKernel = R"(@group(3) @binding(1) var<storage, read_write> heap : array<u32>;
@group(3) @binding(2) var<uniform> bases : array<vec4u, 16>;
@compute @workgroup_size(1) fn CSMain() {
	let at = bases[0].x / 4u;
	heap[at] = 2u;
	heap[at + 1u] = 1u;
	heap[at + 2u] = 1u;
}
)";

	constexpr std::string_view CountingKernel = R"(@group(3) @binding(1) var<storage, read_write> heap : array<atomic<u32>>;
@group(3) @binding(2) var<uniform> bases : array<vec4u, 16>;
@compute @workgroup_size(1) fn CSMain() {
	atomicAdd(&heap[bases[0].x / 4u], 1u);
}
)";

	constexpr std::string_view DepthAndId = R"(@group(0) @binding(0) var depthTexture : texture_depth_2d;
@group(0) @binding(1) var idTexture : texture_2d<u32>;
@fragment fn PSMain(@builtin(position) position : vec4f) -> @location(0) vec4f {
	let coord = vec2i(position.xy);
	let depth = textureLoad(depthTexture, coord, 0);
	let id = textureLoad(idTexture, coord, 0).x;
	return vec4f(depth, f32(id) / 255.0, 0.0, 1.0);
}
)";

	constexpr std::string_view SampleImage = R"(@group(0) @binding(0) var image : texture_2d<f32>;
@group(0) @binding(1) var imageSampler : sampler;
@fragment fn PSMain(@builtin(position) position : vec4f) -> @location(0) vec4f {
	return textureSampleLevel(image, imageSampler, position.xy / 4.0, 0.0);
}
)";

	constexpr std::string_view GatherDepth = R"(@group(0) @binding(0) var atlas : texture_2d<f32>;
@group(0) @binding(1) var nearest : sampler;
@fragment fn PSMain() -> @location(0) vec4f {
	let stored = textureGather(0, atlas, nearest, vec2f(0.5, 0.5));
	return vec4f(stored.x, stored.w, 0.0, 1.0);
}
)";

	constexpr RHI::DescriptorBindingDesc KernelBuffer[] = {{0, 0, RHI::DescriptorType::StorageBuffer, RHI::ShaderStage::Compute}};

	std::vector<u8> ReadFixture(const char* name) {
		const std::filesystem::path path = Checkout::Find("Source/Tests/Fixtures/Graphics") / name;
		std::ifstream file(path, std::ios::binary);
		return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	}

} // namespace

TEST_F(WebGPUDeviceTest, ReportListsTheFeatureContract) {
	const str report = _device->BuildReport();
	EXPECT_EQ(report.rfind("device '", 0), 0u) << report;
	for (const char* line : {"required float32-filterable: yes\n", "required indirect-first-instance: yes\n",
							 "required texture-compression-bc or texture-compression-astc: yes\n"}) {
		EXPECT_NE(report.find(line), str::npos) << line;
	}
	for (const char* name : {"optional texture-component-swizzle: ", "listed depth-clip-control: ", "limit maxStorageBufferBindingSize: ",
							 "limit heap capacity: "}) {
		EXPECT_NE(report.find(name), str::npos) << name;
	}
}

TEST_F(WebGPUDeviceTest, ReadbackRingIsReadyTwoFramesLater) {
	const std::array<u32, 4> pattern{0x11223344u, 0x55667788u, 0x99AABBCCu, 0xDDEEFF00u};
	RHI::BufferHandle source = MakeBuffer(256, RHI::BufferUsage::Storage | RHI::BufferUsage::TransferSrc | RHI::BufferUsage::TransferDst);
	RHI::BufferHandle ring = MakeBuffer(64, RHI::BufferUsage::TransferDst, RHI::MemoryAccess::Readback);
	ASSERT_TRUE(source.IsValid());
	ASSERT_TRUE(ring.IsValid());
	_device->UploadBuffer(source, WebGPUTest::BytesOf(pattern));

	RHI::CommandList* cmd = _device->BeginFrame();
	cmd->CopyBufferRegion(source, ring, 0, 0, sizeof(pattern));
	_device->EndFrame();

	_device->BeginFrame();
	std::array<u32, 4> seen{};
	std::memcpy(seen.data(), _device->GetMappedPointer(ring), sizeof(seen));
	EXPECT_EQ(seen, (std::array<u32, 4>{}));
	_device->EndFrame();

	_device->BeginFrame();
	std::memcpy(seen.data(), _device->GetMappedPointer(ring), sizeof(seen));
	EXPECT_EQ(seen, pattern);
	_device->EndFrame();
	_device->WaitIdle();

	_device->DestroyResource(ring);
	_device->DestroyResource(source);
}

TEST_F(WebGPUDeviceTest, FramesQueueToTheLimitWithoutWaits) {
	size_t most = 0;
	for (size_t frame = 0; frame < RHI::QUEUED_FRAMES_LIMIT * 2; ++frame) {
		_device->BeginFrame();
		_device->EndFrame();
		most = std::max(most, RHI::WebGPUInternal::GetQueuedFrameCount(*_device));
	}
	EXPECT_GT(most, 2u);
	EXPECT_LE(most, RHI::QUEUED_FRAMES_LIMIT);
	_device->WaitIdle();
	EXPECT_EQ(RHI::WebGPUInternal::GetQueuedFrameCount(*_device), 0u);
}

TEST_F(WebGPUDeviceTest, BeginFrameWaitsOnlyForOldFrames) {
	_device->BeginFrame();
	_device->EndFrame();
	_device->BeginFrame();
	EXPECT_EQ(RHI::WebGPUInternal::GetQueuedFrameCount(*_device), 1u);
	_device->EndFrame();
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	_device->BeginFrame();
	EXPECT_EQ(RHI::WebGPUInternal::GetQueuedFrameCount(*_device), 0u);
	_device->EndFrame();
	_device->WaitIdle();
}

TEST_F(WebGPUDeviceTest, RowPaddingIsStripped) {
	RHI::TextureDesc desc;
	desc.size = {3, 2};
	desc.format = RHI::Format::RGBA8Unorm;
	desc.usage = RHI::TextureUsage::Sampled | RHI::TextureUsage::TransferSrc | RHI::TextureUsage::TransferDst;
	RHI::TextureHandle texture = _device->CreateTextureResource(desc);
	ASSERT_TRUE(texture.IsValid());
	std::vector<u8> pixels(3 * 2 * 4);
	for (size_t i = 0; i < pixels.size(); ++i) {
		pixels[i] = static_cast<u8>(i * 7 + 3);
	}
	_device->UploadTexture(texture, pixels);
	EXPECT_EQ(ReadTexture(texture, pixels.size()), pixels);

	RHI::BufferHandle ring = MakeBuffer(pixels.size(), RHI::BufferUsage::TransferDst, RHI::MemoryAccess::Readback);
	RHI::BufferHandle copy = MakeBuffer(256, RHI::BufferUsage::Storage | RHI::BufferUsage::TransferSrc | RHI::BufferUsage::TransferDst);
	RHI::CommandList* cmd = _device->BeginFrame();
	cmd->TransitionTexture(texture, RHI::ResourceState::TransferSrc);
	cmd->CopyTextureToBuffer(texture, ring);
	cmd->CopyTextureToBuffer(texture, copy);
	_device->EndFrame();
	_device->WaitIdle();

	std::vector<u8> fromRing(pixels.size());
	std::memcpy(fromRing.data(), _device->GetMappedPointer(ring), fromRing.size());
	EXPECT_EQ(fromRing, pixels);
	EXPECT_EQ(ReadBuffer(copy, pixels.size()), pixels);

	_device->DestroyResource(copy);
	_device->DestroyResource(ring);
	_device->DestroyResource(texture);
}

TEST_F(WebGPUDeviceTest, MissingFeatureIsNamed) {
	RHI::WebGPUInternal::RequireFeatureForTest(WGPUFeatureName_TextureCompressionETC2);
	RHI::DeviceDesc desc;
	desc.headless = true;
	RHI::Device* refused = RHI::Device::Create(desc);
	if (refused) {
		RHI::Device::Destroy(refused);
		GTEST_SKIP() << "this adapter has texture-compression-etc2";
	}
	EXPECT_NE(_log.Delivered().Joined().find("texture-compression-etc2 missing"), str::npos) << _log.Delivered().Joined();
}

TEST_F(WebGPUDeviceTest, PushBlockChangesPerDraw) {
	RHI::PipelineHandle pipeline = MakeDraw(PushColor, 16);
	RHI::TextureHandle target = MakeTarget({4, 2});
	ASSERT_TRUE(pipeline.IsValid());
	ASSERT_TRUE(target.IsValid());

	RHI::CommandList& cmd = BeginPass(target);
	cmd.SetPipeline(pipeline);
	const std::array<f32, 4> red{1.0f, 0.0f, 0.0f, 1.0f};
	const std::array<f32, 4> blue{0.0f, 0.0f, 1.0f, 1.0f};
	cmd.SetScissor({0, 0, 2, 2});
	cmd.PushConstants(WebGPUTest::BytesOf(red));
	cmd.Draw(3);
	cmd.SetScissor({2, 0, 2, 2});
	cmd.PushConstants(WebGPUTest::BytesOf(blue));
	cmd.Draw(3);
	EndPass(cmd, target);

	const std::vector<u8> pixels = ReadTexture(target, 4 * 2 * 4);
	for (i32 y = 0; y < 2; ++y) {
		for (i32 x = 0; x < 4; ++x) {
			const u8* texel = &pixels[static_cast<size_t>(y * 4 + x) * 4];
			EXPECT_EQ(texel[0], x < 2 ? 255 : 0) << x << "," << y;
			EXPECT_EQ(texel[2], x < 2 ? 0 : 255) << x << "," << y;
		}
	}
	_device->DestroyResource(target);
	_device->DestroyResource(pipeline);
}

TEST_F(WebGPUDeviceTest, RepeatedSetsAllocateNothing) {
	RHI::SamplerDesc samplerDesc;
	samplerDesc.filter = RHI::FilterMode::Nearest;
	RHI::SamplerHandle nearest = _device->CreateSamplerResource(samplerDesc);
	RHI::TextureHandle image = MakeTarget({4, 4});
	RHI::TextureHandle target = MakeTarget({4, 4});
	constexpr RHI::DescriptorBindingDesc bindings[] = {{0, 0, RHI::DescriptorType::SampledTexture, RHI::ShaderStage::Pixel},
													   {0, 1, RHI::DescriptorType::Sampler, RHI::ShaderStage::Pixel}};
	RHI::PipelineHandle pipeline = MakeDraw(SampleImage, 0, bindings);
	ASSERT_TRUE(nearest.IsValid());
	ASSERT_TRUE(pipeline.IsValid());

	for (u32 frame = 0; frame <= RHI::FRAMES_IN_FLIGHT; ++frame) {
		RHI::CommandList* cmd = _device->BeginFrame();
		cmd->TransitionTexture(image, RHI::ResourceState::ShaderResource);
		cmd->TransitionTexture(target, RHI::ResourceState::RenderTarget);
		RHI::RenderPassDesc::Attachment color;
		color.texture = target;
		RHI::RenderPassDesc pass;
		pass.colorAttachments = {&color, 1};
		cmd->BeginRenderPass(pass);
		cmd->SetPipeline(pipeline);
		RHI::TransientSet sets[8];
		if (frame == RHI::FRAMES_IN_FLIGHT) {
			ThreadAllocationWatch::Watch(std::this_thread::get_id());
		}
		for (RHI::TransientSet& set : sets) {
			set = _device->CreateTransientSet(pipeline, 0).WriteTexture(0, image).WriteSampler(1, nearest).Commit();
		}
		if (frame == RHI::FRAMES_IN_FLIGHT) {
			ThreadAllocationWatch::Stop();
		}
		for (const RHI::TransientSet& set : sets) {
			ASSERT_TRUE(set.IsValid());
			cmd->BindTransientSet(0, set);
			cmd->Draw(3);
		}
		cmd->EndRenderPass();
		_device->EndFrame();
		_device->WaitIdle();
	}
	EXPECT_EQ(ThreadAllocationWatch::GetCount(), 0u);
	EXPECT_EQ(_log.Delivered().CountAtLeast(LogLevel::Error), 0u) << _log.Delivered().Joined();
	_device->DestroyResource(target);
	_device->DestroyResource(image);
	_device->DestroyResource(pipeline);
	_device->DestroyResource(nearest);
}

TEST_F(WebGPUDeviceTest, FrontFaceVariantIsMadeOnce) {
	RHI::PipelineHandle pipeline = MakeDraw(PushColor, 16, {}, RHI::CullMode::Back);
	RHI::TextureHandle target = MakeTarget({2, 2});
	ASSERT_TRUE(pipeline.IsValid());
	ASSERT_EQ(RHI::WebGPUInternal::GetPipelineVariantCount(*_device, pipeline), 1u);

	RHI::CommandList& cmd = BeginPass(target);
	cmd.SetPipeline(pipeline);
	cmd.SetFrontFace(RHI::FrontFace::CounterClockwise);
	cmd.Draw(3);
	cmd.SetFrontFace(RHI::FrontFace::CounterClockwise);
	cmd.Draw(3);
	cmd.SetPipeline(pipeline);
	cmd.Draw(3);
	cmd.SetFrontFace(RHI::FrontFace::CounterClockwise);
	cmd.Draw(3);
	EndPass(cmd, target);

	EXPECT_EQ(RHI::WebGPUInternal::GetPipelineVariantCount(*_device, pipeline), 2u);
	_device->DestroyResource(target);
	_device->DestroyResource(pipeline);
}

TEST_F(WebGPUDeviceTest, OtherTargetsBlobsAreRefused) {
	const std::vector<u8> vertex = ReadFixture("fixture_vs.spv");
	const std::vector<u8> pixel = ReadFixture("fixture_ps.spv");
	ASSERT_FALSE(vertex.empty());
	ASSERT_FALSE(pixel.empty());

	RHI::GraphicsPipelineDesc desc;
	desc.vertexCode = vertex;
	desc.pixelCode = pixel;
	desc.colorFormats[0] = RHI::Format::RGBA8Unorm;
	desc.colorFormatCount = 1;
	desc.debugName = "SpirvStages";
	EXPECT_FALSE(_device->CreateGraphicsPipeline(desc).IsValid());

	RHI::ComputePipelineDesc kernel;
	kernel.code = vertex;
	kernel.debugName = "SpirvKernel";
	EXPECT_FALSE(_device->CreateComputePipeline(kernel).IsValid());

	const str logged = _log.Delivered().Joined();
	EXPECT_NE(logged.find("'SpirvStages' has SPIR-V stages"), str::npos) << logged;
	EXPECT_NE(logged.find("'SpirvKernel' is SPIR-V"), str::npos) << logged;
}

TEST_F(WebGPUDeviceTest, KernelWritesBufferAndLoadsByAddress) {
	const std::array<u32, 4> values{1u, 2u, 3u, 4u};
	RHI::BufferHandle source = MakeBuffer(256, RHI::BufferUsage::Storage | RHI::BufferUsage::DeviceAddress | RHI::BufferUsage::TransferDst);
	RHI::BufferHandle target = MakeBuffer(256, RHI::BufferUsage::Storage | RHI::BufferUsage::TransferSrc);
	RHI::PipelineHandle kernel = MakeKernel(DoublingKernel, 16, KernelBuffer);
	ASSERT_TRUE(kernel.IsValid());
	_device->UploadBuffer(source, WebGPUTest::BytesOf(values));
	const std::array<u32, 4> push{static_cast<u32>(_device->GetBufferDeviceAddress(source)), 0u, 0u, 0u};

	RHI::CommandList* cmd = _device->BeginFrame();
	cmd->SetPipeline(kernel);
	RHI::TransientSet set = _device->CreateTransientSet(kernel, 0).WriteStorageBuffer(0, target, 0, 256).Commit();
	ASSERT_TRUE(set.IsValid());
	cmd->BindTransientSet(0, set);
	cmd->PushConstants(WebGPUTest::BytesOf(push));
	cmd->Dispatch(1);
	_device->EndFrame();
	_device->WaitIdle();

	std::array<u32, 4> doubled{};
	_device->ReadbackBuffer(target, {reinterpret_cast<u8*>(doubled.data()), sizeof(doubled)});
	EXPECT_EQ(doubled, (std::array<u32, 4>{2u, 4u, 6u, 8u}));
	_device->DestroyResource(kernel);
	_device->DestroyResource(target);
	_device->DestroyResource(source);
}

TEST_F(WebGPUDeviceTest, IndirectDispatchReadsArgumentsAKernelWrote) {
	RHI::BufferHandle arguments = MakeBuffer(256, RHI::BufferUsage::Storage | RHI::BufferUsage::Indirect);
	RHI::BufferHandle counter = MakeBuffer(256, RHI::BufferUsage::Storage | RHI::BufferUsage::TransferSrc | RHI::BufferUsage::TransferDst);
	RHI::PipelineHandle writer = MakeKernel(ArgumentKernel, 0, KernelBuffer);
	RHI::PipelineHandle counting = MakeKernel(CountingKernel, 0, KernelBuffer);
	ASSERT_TRUE(writer.IsValid());
	ASSERT_TRUE(counting.IsValid());
	const u32 zero = 0;
	_device->UploadBuffer(counter, WebGPUTest::BytesOf(zero));

	RHI::CommandList* cmd = _device->BeginFrame();
	cmd->SetPipeline(writer);
	cmd->BindTransientSet(0, _device->CreateTransientSet(writer, 0).WriteStorageBuffer(0, arguments, 0, 256).Commit());
	cmd->Dispatch(1);
	cmd->TransitionBuffer(arguments, RHI::ResourceState::IndirectArgument);
	cmd->SetPipeline(counting);
	cmd->BindTransientSet(0, _device->CreateTransientSet(counting, 0).WriteStorageBuffer(0, counter, 0, 256).Commit());
	cmd->DispatchIndirect(arguments, 0);
	_device->EndFrame();
	_device->WaitIdle();

	u32 groups = 0;
	_device->ReadbackBuffer(counter, {reinterpret_cast<u8*>(&groups), sizeof(groups)});
	EXPECT_EQ(groups, 2u);
	_device->DestroyResource(counting);
	_device->DestroyResource(writer);
	_device->DestroyResource(counter);
	_device->DestroyResource(arguments);
}

TEST_F(WebGPUDeviceTest, CopyInsideTheHeapMovesTheBytes) {
	std::vector<u8> pattern(1024);
	for (size_t i = 0; i < pattern.size(); ++i) {
		pattern[i] = static_cast<u8>(i * 13 + 5);
	}
	const RHI::BufferUsage usage = RHI::BufferUsage::Storage | RHI::BufferUsage::TransferSrc | RHI::BufferUsage::TransferDst;
	RHI::BufferHandle from = MakeBuffer(pattern.size(), usage);
	RHI::BufferHandle to = MakeBuffer(pattern.size(), usage);
	ASSERT_TRUE(from.IsValid());
	ASSERT_TRUE(to.IsValid());
	_device->UploadBuffer(from, pattern);

	RHI::CommandList* cmd = _device->BeginFrame();
	cmd->CopyBufferRegion(from, to, 0, 0, pattern.size());
	_device->EndFrame();
	_device->WaitIdle();

	EXPECT_EQ(ReadBuffer(to, pattern.size()), pattern);
	_device->DestroyResource(to);
	_device->DestroyResource(from);
}

TEST_F(WebGPUDeviceTest, LayoutComesFromTheWGSL) {
	RHI::TextureDesc depthDesc;
	depthDesc.size = {4, 4};
	depthDesc.format = RHI::Format::D32Float;
	depthDesc.usage = RHI::TextureUsage::DepthStencil | RHI::TextureUsage::Sampled;
	RHI::TextureHandle depth = _device->CreateTextureResource(depthDesc);
	RHI::TextureDesc idDesc;
	idDesc.size = {4, 4};
	idDesc.format = RHI::Format::R32Uint;
	idDesc.usage = RHI::TextureUsage::Sampled | RHI::TextureUsage::TransferDst;
	RHI::TextureHandle ids = _device->CreateTextureResource(idDesc);
	ASSERT_TRUE(depth.IsValid());
	ASSERT_TRUE(ids.IsValid());
	const std::vector<u32> idTexels(16, 7u);
	_device->UploadTexture(ids, {reinterpret_cast<const u8*>(idTexels.data()), idTexels.size() * 4});

	constexpr RHI::DescriptorBindingDesc bindings[] = {{0, 0, RHI::DescriptorType::SampledTexture, RHI::ShaderStage::Pixel},
													   {0, 1, RHI::DescriptorType::SampledTexture, RHI::ShaderStage::Pixel}};
	RHI::PipelineHandle pipeline = MakeDraw(DepthAndId, 0, bindings);
	RHI::TextureHandle target = MakeTarget({4, 4});
	ASSERT_TRUE(pipeline.IsValid());

	RHI::CommandList* cmd = _device->BeginFrame();
	cmd->TransitionTexture(depth, RHI::ResourceState::DepthWrite);
	RHI::RenderPassDesc::DepthAttachment depthClear;
	depthClear.texture = depth;
	depthClear.clearDepth = 0.25f;
	RHI::RenderPassDesc clearPass;
	clearPass.depth = &depthClear;
	cmd->BeginRenderPass(clearPass);
	cmd->EndRenderPass();
	cmd->TransitionTexture(depth, RHI::ResourceState::ShaderResource);
	cmd->TransitionTexture(target, RHI::ResourceState::RenderTarget);
	RHI::RenderPassDesc::Attachment color;
	color.texture = target;
	RHI::RenderPassDesc drawPass;
	drawPass.colorAttachments = {&color, 1};
	cmd->BeginRenderPass(drawPass);
	cmd->SetPipeline(pipeline);
	RHI::TransientSet set = _device->CreateTransientSet(pipeline, 0).WriteTexture(0, depth).WriteTexture(1, ids).Commit();
	ASSERT_TRUE(set.IsValid());
	cmd->BindTransientSet(0, set);
	cmd->Draw(3);
	cmd->EndRenderPass();
	cmd->TransitionTexture(target, RHI::ResourceState::TransferSrc);
	_device->EndFrame();
	_device->WaitIdle();

	const std::vector<u8> pixels = ReadTexture(target, 4 * 4 * 4);
	EXPECT_NEAR(pixels[0], 64, 1);
	EXPECT_EQ(pixels[1], 7);
	_device->DestroyResource(target);
	_device->DestroyResource(pipeline);
	_device->DestroyResource(ids);
	_device->DestroyResource(depth);
}

TEST_F(WebGPUDeviceTest, GatherReadsADepthTexture) {
	RHI::TextureDesc depthDesc;
	depthDesc.size = {4, 4};
	depthDesc.format = RHI::Format::D32Float;
	depthDesc.usage = RHI::TextureUsage::DepthStencil | RHI::TextureUsage::Sampled;
	RHI::TextureHandle depth = _device->CreateTextureResource(depthDesc);
	RHI::SamplerDesc samplerDesc;
	samplerDesc.filter = RHI::FilterMode::Nearest;
	samplerDesc.mipFilter = RHI::FilterMode::Nearest;
	samplerDesc.addressMode = RHI::AddressMode::ClampToEdge;
	RHI::SamplerHandle nearest = _device->CreateSamplerResource(samplerDesc);
	ASSERT_TRUE(depth.IsValid());
	ASSERT_TRUE(nearest.IsValid());

	constexpr RHI::DescriptorBindingDesc bindings[] = {{0, 0, RHI::DescriptorType::SampledTexture, RHI::ShaderStage::Pixel},
													   {0, 1, RHI::DescriptorType::Sampler, RHI::ShaderStage::Pixel}};
	RHI::PipelineHandle pipeline = MakeDraw(GatherDepth, 0, bindings);
	RHI::TextureHandle target = MakeTarget({4, 4});
	ASSERT_TRUE(pipeline.IsValid());

	RHI::CommandList* cmd = _device->BeginFrame();
	cmd->TransitionTexture(depth, RHI::ResourceState::DepthWrite);
	RHI::RenderPassDesc::DepthAttachment depthClear;
	depthClear.texture = depth;
	depthClear.clearDepth = 0.5f;
	RHI::RenderPassDesc clearPass;
	clearPass.depth = &depthClear;
	cmd->BeginRenderPass(clearPass);
	cmd->EndRenderPass();
	cmd->TransitionTexture(depth, RHI::ResourceState::ShaderResource);
	cmd->TransitionTexture(target, RHI::ResourceState::RenderTarget);
	RHI::RenderPassDesc::Attachment color;
	color.texture = target;
	RHI::RenderPassDesc drawPass;
	drawPass.colorAttachments = {&color, 1};
	cmd->BeginRenderPass(drawPass);
	cmd->SetPipeline(pipeline);
	RHI::TransientSet set = _device->CreateTransientSet(pipeline, 0).WriteTexture(0, depth).WriteSampler(1, nearest).Commit();
	ASSERT_TRUE(set.IsValid());
	cmd->BindTransientSet(0, set);
	cmd->Draw(3);
	cmd->EndRenderPass();
	cmd->TransitionTexture(target, RHI::ResourceState::TransferSrc);
	_device->EndFrame();
	_device->WaitIdle();

	const std::vector<u8> pixels = ReadTexture(target, 4 * 4 * 4);
	EXPECT_NEAR(pixels[0], 128, 1);
	EXPECT_NEAR(pixels[1], 128, 1);
	EXPECT_EQ(_log.Delivered().CountAtLeast(LogLevel::Error), 0u) << _log.Delivered().Joined();
	_device->DestroyResource(target);
	_device->DestroyResource(pipeline);
	_device->DestroyResource(nearest);
	_device->DestroyResource(depth);
}
