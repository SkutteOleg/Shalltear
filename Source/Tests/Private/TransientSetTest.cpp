#include "TestsPCH.h"

#include "DeviceLossHarness.h"
#include "GraphicsFixtures.h"
#include "SpirvProbe.h"
#include "TestPlatform.h"

#include "Shalltear/Core/Graphics/RHICommandList.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RHITypes.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"

#include <array>
#include <cstring>
#include <format>
#include <span>
#include <vector>

using namespace Shalltear;

namespace {

	constexpr i32 HEIGHT = 4;
	constexpr u32 STRIPES = 12;
	constexpr u32 SAMPLERS = 8;
	constexpr u32 KERNEL_RAMPS = 8;
	constexpr i32 STRIPE_WIDTH = 4;
	constexpr Color32 Cleared{0, 0, 255, 255};

	u8 ShadeOf(u32 index) {
		return static_cast<u8>(20 * (index + 1));
	}

	class SetBindingFixture : public ::testing::Test {
	protected:
		RHI::Device* _device = nullptr;
		std::array<RHI::TextureHandle, STRIPES> _ramps;
		RHI::SamplerHandle _sampler;

		void SetUp() override {
			RHI::DeviceDesc desc;
			desc.headless = true;
			_device = RHI::Device::Create(desc);
			if (!_device) {
				GTEST_SKIP() << "no Vulkan ICD available";
			}
			_sampler = _device->CreateSamplerResource({});
			for (u32 i = 0; i < STRIPES; ++i) {
				_ramps[i] = MakeRamp(ShadeOf(i));
			}
		}

		void TearDown() override {
			if (!_device) {
				return;
			}
			_device->DestroyResource(_sampler);
			for (const RHI::TextureHandle ramp : _ramps) {
				_device->DestroyResource(ramp);
			}
			if (_pipeline.IsValid()) {
				_device->DestroyResource(_pipeline);
			}
			RHI::Device::Destroy(_device);
		}

		RHI::TextureHandle MakeRamp(u8 shade) {
			RHI::TextureDesc desc;
			desc.size = {1, 1};
			desc.format = RHI::Format::RGBA8Unorm;
			desc.usage = RHI::TextureUsage::Sampled | RHI::TextureUsage::TransferDst;
			const RHI::TextureHandle ramp = _device->CreateTextureResource(desc);
			const u8 texel[] = {shade, shade, shade, 255};
			_device->UploadTexture(ramp, texel);
			return ramp;
		}

		RHI::PipelineHandle MakePipeline(const ShaderAsset& shader, RHI::BlendMode blend = RHI::BlendMode::Opaque) {
			const ShaderVariant& code = shader.variants[SHADER_BASE_VARIANT];
			RHI::GraphicsPipelineDesc desc;
			desc.vertexCode = {code.vertexCode.data(), code.vertexCode.size()};
			desc.pixelCode = {code.pixelCode.data(), code.pixelCode.size()};
			desc.bindings = {shader.bindings.data(), shader.bindings.size()};
			desc.blend = blend;
			desc.depth = RHI::DepthMode::Off;
			desc.cull = RHI::CullMode::Off;
			desc.colorFormats[0] = RHI::Format::RGBA8Unorm;
			desc.colorFormatCount = 1;
			desc.debugName = "SetProbe";
			return _device->CreateGraphicsPipeline(desc);
		}

		RHI::PipelineHandle MakeKernel(std::span<const SpirvProbe::Slot> slots, u32 pushConstantSize, const char* name) {
			const std::vector<u32> code = SpirvProbe::SamplerKernel(slots);
			std::vector<RHI::DescriptorBindingDesc> bindings;
			for (const SpirvProbe::Slot& slot : slots) {
				bindings.push_back({slot.first, slot.second, RHI::DescriptorType::Sampler, RHI::ShaderStage::Compute});
			}
			RHI::ComputePipelineDesc desc;
			desc.code = SpirvProbe::BytesOf(code);
			desc.bindings = bindings;
			desc.pushConstantSize = pushConstantSize;
			desc.debugName = name;
			const RHI::PipelineHandle made = _device->CreateComputePipeline(desc);
			EXPECT_TRUE(made.IsValid()) << name;
			return made;
		}

		static bool CompilerAvailable() {
			ShaderAsset probe;
			return GraphicsFixtures::ImportShader(probe, "MsaaTriangle.hlsl");
		}

		bool LoadPipeline(const char* fileName) {
			ShaderAsset shader;
			_pipeline = GraphicsFixtures::ImportShader(shader, fileName) ? MakePipeline(shader) : RHI::PipelineHandle{};
			return _pipeline.IsValid();
		}

		RHI::PipelineHandle LoadKernel(const char* fileName, const char* name) {
			ShaderAsset kernel;
			if (!GraphicsFixtures::ImportShader(kernel, fileName)) {
				return {};
			}
			const Vector<u8>& code = kernel.variants[SHADER_BASE_VARIANT].computeCode;
			RHI::ComputePipelineDesc desc;
			desc.code = {code.data(), code.size()};
			desc.bindings = {kernel.bindings.data(), kernel.bindings.size()};
			desc.pushConstantSize = kernel.pushConstantSize;
			desc.debugName = name;
			return _device->CreateComputePipeline(desc);
		}

		RHI::BufferHandle MakeValues(std::span<const u32> values) {
			RHI::BufferDesc desc;
			desc.size = values.size_bytes();
			desc.usage = RHI::BufferUsage::Storage | RHI::BufferUsage::TransferSrc | RHI::BufferUsage::TransferDst;
			const RHI::BufferHandle buffer = _device->CreateBufferResource(desc);
			_device->UploadBuffer(buffer, {reinterpret_cast<const u8*>(values.data()), values.size_bytes()});
			return buffer;
		}

		template <typename Record>
		Vector<u8> Draw(i32 width, const Record& record) {
			RHI::TextureDesc desc;
			desc.size = {width, HEIGHT};
			desc.format = RHI::Format::RGBA8Unorm;
			desc.usage = RHI::TextureUsage::RenderTarget | RHI::TextureUsage::TransferSrc;
			const RHI::TextureHandle target = _device->CreateTextureResource(desc);
			RHI::RenderPassDesc::Attachment attachment;
			attachment.texture = target;
			attachment.load = RHI::LoadOp::Clear;
			attachment.clearColor = Color(0.0f, 0.0f, 1.0f, 1.0f);
			RHI::RenderPassDesc pass;
			pass.colorAttachments = {&attachment, 1};
			RHI::CommandList* cmd = _device->BeginFrame();
			cmd->TransitionTexture(target, RHI::ResourceState::RenderTarget);
			cmd->BeginRenderPass(pass);
			record(*cmd);
			cmd->Draw(3);
			cmd->EndRenderPass();
			_device->EndFrame();
			_device->WaitIdle();
			Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
			pixels.assign(static_cast<size_t>(width) * HEIGHT * 4, 0);
			_device->ReadbackTexture(target, {pixels.data(), pixels.size()});
			_device->DestroyResource(target);
			return pixels;
		}

		static Color32 PixelAt(const Vector<u8>& pixels, i32 width, i32 x) {
			const u8* texel = pixels.data() + (static_cast<size_t>(HEIGHT / 2) * width + x) * 4;
			return Color32(texel[0], texel[1], texel[2], texel[3]);
		}

		static u8 StripeOf(const Vector<u8>& pixels, u32 stripe) {
			return PixelAt(pixels, STRIPES * STRIPE_WIDTH, static_cast<i32>(stripe) * STRIPE_WIDTH + 2).r;
		}

		RHI::TransientSet FullSet(RHI::PipelineHandle pipeline) {
			RHI::TransientSetWriter writer = _device->CreateTransientSet(pipeline, 0);
			for (u32 i = 0; i < SAMPLERS; ++i) {
				writer.WriteSampler(i, _sampler);
			}
			for (u32 i = 0; i < STRIPES; ++i) {
				writer.WriteTexture(SAMPLERS + i, _ramps[i]);
			}
			return writer.Commit();
		}

		RHI::PipelineHandle _pipeline;
	};

} // anonymous namespace

TEST_F(SetBindingFixture, SetPastSixteenWritesDraws) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
	}
	ASSERT_TRUE(LoadPipeline("FullSetFixture.hlsl"));
	const Vector<u8> pixels = Draw(STRIPES * STRIPE_WIDTH, [&](RHI::CommandList& cmd) {
		cmd.SetPipeline(_pipeline);
		cmd.BindTransientSet(0, FullSet(_pipeline));
	});
	for (u32 stripe = 0; stripe < STRIPES; ++stripe) {
		EXPECT_EQ(StripeOf(pixels, stripe), ShadeOf(stripe)) << stripe;
	}
}

TEST_F(SetBindingFixture, KernelPastSixteenBindingsRuns) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
	}
	_pipeline = LoadKernel("WideKernelFixture.hlsl", "WideKernel");
	ASSERT_TRUE(_pipeline.IsValid());

	u32 numbers[KERNEL_RAMPS];
	for (u32 i = 0; i < KERNEL_RAMPS; ++i) {
		numbers[i] = 1000 * (i + 1);
	}
	const RHI::BufferHandle addends = MakeValues(numbers);
	const RHI::BufferHandle values = MakeValues(numbers);

	RHI::CommandList* cmd = _device->BeginFrame();
	cmd->TransitionBuffer(addends, RHI::ResourceState::UnorderedAccess);
	cmd->TransitionBuffer(values, RHI::ResourceState::UnorderedAccess);
	cmd->SetPipeline(_pipeline);
	RHI::TransientSetWriter writer = _device->CreateTransientSet(_pipeline, 0);
	for (u32 i = 0; i < KERNEL_RAMPS; ++i) {
		writer.WriteTexture(i, _ramps[i]);
		writer.WriteSampler(KERNEL_RAMPS + i, _sampler);
	}
	writer.WriteStorageBuffer(16, addends, 0, RHI::WHOLE_BUFFER);
	writer.WriteStorageBuffer(17, values, 0, RHI::WHOLE_BUFFER);
	cmd->BindTransientSet(0, writer.Commit());
	cmd->Dispatch(1);
	_device->EndFrame();
	_device->WaitIdle();

	_device->ReadbackBuffer(values, {reinterpret_cast<u8*>(numbers), sizeof(numbers)});
	for (u32 i = 0; i < KERNEL_RAMPS; ++i) {
		EXPECT_EQ(numbers[i], 1000 * (i + 1) + ShadeOf(i)) << i;
	}
	_device->DestroyResource(addends);
	_device->DestroyResource(values);
}

TEST_F(SetBindingFixture, KernelWithoutItsBufferIsSkipped) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
	}
	_pipeline = LoadKernel("ComputeFixture.hlsl", "Doubling");
	ASSERT_TRUE(_pipeline.IsValid());
	u32 numbers[] = {1, 2, 3, 4};
	const RHI::BufferHandle values = MakeValues(numbers);
	struct Push {
		u32 mode = 1;
		u32 count = 4;
		u32 unused[3] = {};
	};
	const Push push;
	DeviceLossTest::ScopedLog log;
	RHI::CommandList* cmd = _device->BeginFrame();
	cmd->TransitionBuffer(values, RHI::ResourceState::UnorderedAccess);
	cmd->SetPipeline(_pipeline);
	cmd->PushConstants({reinterpret_cast<const u8*>(&push), sizeof(push)});
	cmd->BindTransientSet(0, _device->CreateTransientSet(_pipeline, 0).WriteStorageBuffer(0, values, 0, RHI::WHOLE_BUFFER).Commit());
	cmd->Dispatch(1);
	for (u32 i = 0; i < 2; ++i) {
		cmd->BindTransientSet(0, _device->CreateTransientSet(_pipeline, 0).Commit());
		cmd->Dispatch(1);
	}
	_device->EndFrame();
	_device->WaitIdle();
	_device->ReadbackBuffer(values, {reinterpret_cast<u8*>(numbers), sizeof(numbers)});
	for (u32 i = 0; i < std::size(numbers); ++i) {
		EXPECT_EQ(numbers[i], 2 * (i + 1)) << i;
	}
	const DeviceLossTest::LogSink& said = log.Delivered();
	EXPECT_EQ(said.Count("binding 0 of set 0 isn't written ('Doubling')"), 1u) << said.Joined();
	EXPECT_EQ(said.Count("work with 'Doubling' skipped (set 0 isn't bound)"), 1u) << said.Joined();
	EXPECT_EQ(said.CountAtLeast(LogLevel::Warn), 2u) << said.Joined();
	_device->DestroyResource(values);
}

TEST_F(SetBindingFixture, DrawWithoutItsBufferIsSkipped) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
	}
	ASSERT_TRUE(LoadPipeline("BufferDrawFixture.hlsl"));
	auto draw = [&](const auto& write) {
		const Vector<u8> pixels = Draw(STRIPE_WIDTH, [&](RHI::CommandList& cmd) {
			cmd.SetPipeline(_pipeline);
			RHI::TransientSetWriter writer = _device->CreateTransientSet(_pipeline, 0);
			write(writer);
			cmd.BindTransientSet(0, writer.Commit());
		});
		return PixelAt(pixels, STRIPE_WIDTH, 2);
	};
	const Color32 drawn = draw([&](RHI::TransientSetWriter& writer) {
		constexpr f32 White[] = {1.0f, 1.0f, 1.0f, 1.0f};
		const RHI::TransientAllocation shades = _device->AllocateTransient(sizeof(White));
		std::memcpy(shades.cpu, White, sizeof(White));
		writer.WriteStorageBuffer(0, shades.buffer, shades.offset, sizeof(White));
	});
	EXPECT_EQ(drawn, Color32(255, 255, 255, 255));

	DeviceLossTest::ScopedLog log;
	for (u32 frame = 0; frame < 2; ++frame) {
		EXPECT_EQ(draw([](RHI::TransientSetWriter&) {}), Cleared) << frame;
	}
	const DeviceLossTest::LogSink& said = log.Delivered();
	EXPECT_EQ(said.Count("binding 0 of set 0 isn't written ('SetProbe')"), 1u) << said.Joined();
	EXPECT_EQ(said.Count("work with 'SetProbe' skipped (set 0 isn't bound)"), 1u) << said.Joined();
	EXPECT_EQ(said.CountAtLeast(LogLevel::Warn), 2u) << said.Joined();

	const RHI::BufferHandle gone = MakeValues(std::array<u32, 4>{});
	_device->DestroyResource(gone);
	EXPECT_EQ(draw([&](RHI::TransientSetWriter& writer) { writer.WriteStorageBuffer(0, gone, 0, RHI::WHOLE_BUFFER); }), Cleared);
}

TEST_F(SetBindingFixture, UnwrittenBindingsReadZero) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
	}
	ASSERT_TRUE(LoadPipeline("UnwrittenFixture.hlsl"));
	DeviceLossTest::ScopedLog log;
	for (u32 frame = 0; frame < 2; ++frame) {
		const Vector<u8> pixels = Draw(STRIPE_WIDTH, [&](RHI::CommandList& cmd) {
			cmd.SetPipeline(_pipeline);
			cmd.BindTransientSet(0, _device->CreateTransientSet(_pipeline, 0).Commit());
		});
		EXPECT_EQ(PixelAt(pixels, STRIPE_WIDTH, 2), Color32(255, 0, 0, 255)) << frame;
	}
	const DeviceLossTest::LogSink& said = log.Delivered();
	for (u32 binding = 0; binding < 9; ++binding) {
		EXPECT_EQ(said.Count(std::format("binding {} of set 0 isn't written ('SetProbe')", binding).c_str()), 1u) << said.Joined();
	}
	EXPECT_EQ(said.Count("VUID"), 0u) << said.Joined();
}

TEST_F(SetBindingFixture, UnusableWritesReadZero) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
	}
	ASSERT_TRUE(LoadPipeline("FullSetFixture.hlsl"));
	const RHI::TextureHandle gone = MakeRamp(255);
	_device->DestroyResource(gone);
	DeviceLossTest::ScopedLog log;
	const Vector<u8> pixels = Draw(STRIPES * STRIPE_WIDTH, [&](RHI::CommandList& cmd) {
		cmd.SetPipeline(_pipeline);
		RHI::TransientSetWriter writer = _device->CreateTransientSet(_pipeline, 0);
		for (u32 i = 0; i < SAMPLERS + STRIPES; ++i) {
			writer.WriteSampler(i, _sampler);
		}
		for (u32 i = 1; i < STRIPES; ++i) {
			writer.WriteTexture(SAMPLERS + i, i == 1 ? gone : _ramps[i]);
		}
		cmd.BindTransientSet(0, writer.Commit());
	});
	EXPECT_EQ(StripeOf(pixels, 0), 0u);
	EXPECT_EQ(StripeOf(pixels, 1), 0u);
	EXPECT_EQ(StripeOf(pixels, 2), ShadeOf(2));
	const DeviceLossTest::LogSink& said = log.Delivered();
	EXPECT_EQ(said.Count("binding 8 of set 0 is written as another type ('SetProbe')"), 1u) << said.Joined();
	EXPECT_EQ(said.Count("stale texture at binding 9"), 1u) << said.Joined();
	EXPECT_EQ(said.Count("VUID"), 0u) << said.Joined();
}

TEST_F(SetBindingFixture, UnreadBindingsNeedNoWrite) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
	}
	ASSERT_TRUE(LoadPipeline("UnreadFixture.hlsl"));
	DeviceLossTest::ScopedLog log;
	const Vector<u8> pixels = Draw(STRIPE_WIDTH, [&](RHI::CommandList& cmd) {
		cmd.SetPipeline(_pipeline);
		RHI::TransientSetWriter writer = _device->CreateTransientSet(_pipeline, 0);
		EXPECT_FALSE(writer.Reads(0));
		EXPECT_TRUE(writer.Reads(39));
		EXPECT_TRUE(writer.Reads(40));
		for (u32 i = 0; i < 39; ++i) {
			writer.WriteTexture(i, _ramps[0]);
		}
		cmd.BindTransientSet(0, writer.WriteTexture(39, _ramps[5]).WriteSampler(40, _sampler).Commit());
		cmd.BindTransientSet(2, _device->CreateTransientSet(_pipeline, 2).Commit());
	});
	EXPECT_EQ(PixelAt(pixels, STRIPE_WIDTH, 2).r, ShadeOf(5));
	const DeviceLossTest::LogSink& said = log.Delivered();
	EXPECT_EQ(said.CountAtLeast(LogLevel::Warn), 0u) << said.Joined();
}

TEST_F(SetBindingFixture, UnboundSetSkipsDraw) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
	}
	ASSERT_TRUE(LoadPipeline("FullSetFixture.hlsl"));
	DeviceLossTest::ScopedLog log;
	for (u32 frame = 0; frame < 2; ++frame) {
		const Vector<u8> pixels = Draw(STRIPE_WIDTH, [&](RHI::CommandList& cmd) { cmd.SetPipeline(_pipeline); });
		EXPECT_EQ(PixelAt(pixels, STRIPE_WIDTH, 2), Cleared) << frame;
	}
	const DeviceLossTest::LogSink& said = log.Delivered();
	EXPECT_EQ(said.Count("work with 'SetProbe' skipped (set 0 isn't bound)"), 1u) << said.Joined();
	EXPECT_EQ(said.Count("VUID"), 0u) << said.Joined();
}

TEST_F(SetBindingFixture, SetServesPipelinesOfItsLayout) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
	}
	ShaderAsset full;
	ShaderAsset other;
	ASSERT_TRUE(GraphicsFixtures::ImportShader(full, "FullSetFixture.hlsl"));
	ASSERT_TRUE(GraphicsFixtures::ImportShader(other, "UnreadFixture.hlsl"));
	_pipeline = MakePipeline(full);
	const RHI::PipelineHandle blended = MakePipeline(full, RHI::BlendMode::Alpha);
	const RHI::PipelineHandle unlike = MakePipeline(other);
	ASSERT_TRUE(_pipeline.IsValid() && blended.IsValid() && unlike.IsValid());
	constexpr i32 WIDTH = STRIPES * STRIPE_WIDTH;
	const Vector<u8> shared = Draw(WIDTH, [&](RHI::CommandList& cmd) {
		cmd.SetPipeline(_pipeline);
		cmd.BindTransientSet(0, FullSet(_pipeline));
		cmd.SetPipeline(blended);
	});
	EXPECT_EQ(StripeOf(shared, 11), ShadeOf(11));
	const Vector<u8> foreign = Draw(WIDTH, [&](RHI::CommandList& cmd) {
		cmd.SetPipeline(_pipeline);
		cmd.BindTransientSet(0, FullSet(_pipeline));
		cmd.SetPipeline(unlike);
	});
	EXPECT_EQ(PixelAt(foreign, WIDTH, 2), Cleared);
	_device->DestroyResource(blended);
	_device->DestroyResource(unlike);
}

TEST_F(SetBindingFixture, OtherLayoutsUnbindSets) {
	if (!TestPlatform::RendersWithVulkan()) {
		GTEST_SKIP() << "kernels aren't SPIR-V on this platform";
	}
	constexpr SpirvProbe::Slot Slots[] = {{0, 0}, {2, 0}, {1, 0}};
	constexpr SpirvProbe::Slot First[] = {{0, 0}};
	const RHI::PipelineHandle all = MakeKernel(Slots, 0, "All");
	const RHI::PipelineHandle gap = MakeKernel(std::span(Slots).first(2), 0, "Gap");
	const RHI::PipelineHandle bound = MakeKernel(std::span(Slots).first(2), 0, "Bound");
	const RHI::PipelineHandle first = MakeKernel(First, 0, "First");
	const RHI::PipelineHandle pushed = MakeKernel(First, 16, "Pushed");
	DeviceLossTest::ScopedLog log;
	RHI::CommandList* cmd = _device->BeginFrame();
	auto bind = [&](RHI::PipelineHandle pipeline, u32 set) {
		cmd->BindTransientSet(set, _device->CreateTransientSet(pipeline, set).WriteSampler(0, _sampler).Commit());
	};
	auto skips = [&](RHI::PipelineHandle pipeline, const char* message) {
		cmd->SetPipeline(pipeline);
		cmd->Dispatch(1);
		return log.Delivered().Count(message);
	};
	cmd->SetPipeline(all);
	for (u32 set = 0; set < 3; ++set) {
		bind(all, set);
	}
	EXPECT_EQ(skips(all, "skipped"), 0u);
	EXPECT_EQ(skips(first, "skipped"), 0u);
	EXPECT_EQ(skips(pushed, "'Pushed' skipped (set 0 isn't bound)"), 1u);
	EXPECT_EQ(skips(gap, "'Gap' skipped (set 2 isn't bound)"), 1u);
	bind(gap, 2);
	EXPECT_EQ(skips(bound, "'Bound' skipped"), 0u);
	EXPECT_EQ(skips(all, "'All' skipped (set 1 isn't bound)"), 1u);
	_device->EndFrame();
	_device->WaitIdle();
	const DeviceLossTest::LogSink& said = log.Delivered();
	EXPECT_EQ(said.Count("skipped"), 3u) << said.Joined();
	EXPECT_EQ(said.Count("VUID"), 0u) << said.Joined();
	for (const RHI::PipelineHandle pipeline : {all, gap, bound, first, pushed}) {
		_device->DestroyResource(pipeline);
	}
}

TEST_F(SetBindingFixture, RecoveredDeviceReadsZeroAgain) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
	}
	ShaderAsset shader;
	ASSERT_TRUE(GraphicsFixtures::ImportShader(shader, "UnwrittenFixture.hlsl"));
	for (u32 device = 0; device < 2; ++device) {
		_pipeline = MakePipeline(shader);
		ASSERT_TRUE(_pipeline.IsValid());
		const Vector<u8> pixels = Draw(STRIPE_WIDTH, [&](RHI::CommandList& cmd) {
			cmd.SetPipeline(_pipeline);
			cmd.BindTransientSet(0, _device->CreateTransientSet(_pipeline, 0).Commit());
		});
		EXPECT_EQ(PixelAt(pixels, STRIPE_WIDTH, 2), Color32(255, 0, 0, 255)) << device;
		_device->DestroyResource(_pipeline);
		_pipeline = {};
		if (device == 0) {
			_device->SimulateLoss();
			ASSERT_TRUE(_device->Recover());
		}
	}
}
