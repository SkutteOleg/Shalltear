#pragma once

#include "TestsPCH.h"

#include "DeviceLossHarness.h"

#include "Graphics/WebGPU/WebGPUInternal.h"

#include "Shalltear/Core/Graphics/RHICommandList.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"

#include <cstring>
#include <span>
#include <string_view>
#include <vector>

namespace WebGPUTest {

	using namespace Shalltear;

	inline constexpr std::string_view FullscreenVertex = R"(@vertex fn VSMain(@builtin(vertex_index) index : u32) -> @builtin(position) vec4f {
	let uv = vec2f(f32((index << 1u) & 2u), f32(index & 2u));
	return vec4f(uv * vec2f(2.0, -2.0) + vec2f(-1.0, 1.0), 0.0, 1.0);
}
)";

	inline std::span<const u8> Bytes(std::string_view text) {
		return {reinterpret_cast<const u8*>(text.data()), text.size()};
	}

	template <typename T>
	std::span<const u8> BytesOf(const T& value) {
		return {reinterpret_cast<const u8*>(&value), sizeof(T)};
	}

	class Fixture : public ::testing::Test {
	protected:
		DeviceLossTest::ScopedLog _log;
		RHI::Device* _device = nullptr;

		void SetUp() override {
			RHI::DeviceDesc desc;
			desc.headless = true;
			_device = RHI::Device::Create(desc);
			if (!_device) {
				GTEST_SKIP() << "no WebGPU adapter in this browser";
			}
		}

		void TearDown() override {
			RHI::WebGPUInternal::RequireFeatureForTest(static_cast<WGPUFeatureName>(0));
			if (_device) {
				RHI::Device::Destroy(_device);
			}
		}

		RHI::PipelineHandle MakeDraw(std::string_view pixel, u32 pushSize, std::span<const RHI::DescriptorBindingDesc> bindings = {},
									 RHI::CullMode cull = RHI::CullMode::Off) {
			RHI::GraphicsPipelineDesc desc;
			desc.vertexCode = Bytes(FullscreenVertex);
			desc.pixelCode = Bytes(pixel);
			desc.bindings = bindings;
			desc.pushConstantSize = pushSize;
			desc.depth = RHI::DepthMode::Off;
			desc.cull = cull;
			desc.colorFormats[0] = RHI::Format::RGBA8Unorm;
			desc.colorFormatCount = 1;
			desc.debugName = "WebGPUTestDraw";
			return _device->CreateGraphicsPipeline(desc);
		}

		RHI::PipelineHandle MakeKernel(std::string_view code, u32 pushSize, std::span<const RHI::DescriptorBindingDesc> bindings = {}) {
			RHI::ComputePipelineDesc desc;
			desc.code = Bytes(code);
			desc.bindings = bindings;
			desc.pushConstantSize = pushSize;
			desc.debugName = "WebGPUTestKernel";
			return _device->CreateComputePipeline(desc);
		}

		RHI::TextureHandle MakeTarget(Vec2I size) {
			RHI::TextureDesc desc;
			desc.size = size;
			desc.format = RHI::Format::RGBA8Unorm;
			desc.usage = RHI::TextureUsage::RenderTarget | RHI::TextureUsage::TransferSrc | RHI::TextureUsage::Sampled;
			desc.debugName = "WebGPUTestTarget";
			return _device->CreateTextureResource(desc);
		}

		RHI::BufferHandle MakeBuffer(u64 size, RHI::BufferUsage usage, RHI::MemoryAccess access = RHI::MemoryAccess::GPUOnly) {
			RHI::BufferDesc desc;
			desc.size = size;
			desc.usage = usage;
			desc.access = access;
			desc.debugName = "WebGPUTestBuffer";
			return _device->CreateBufferResource(desc);
		}

		std::vector<u8> ReadTexture(RHI::TextureHandle texture, size_t bytes) {
			std::vector<u8> out(bytes, 0);
			_device->ReadbackTexture(texture, out);
			return out;
		}

		std::vector<u8> ReadBuffer(RHI::BufferHandle buffer, size_t bytes) {
			std::vector<u8> out(bytes, 0);
			_device->ReadbackBuffer(buffer, out);
			return out;
		}

		RHI::CommandList& BeginPass(RHI::TextureHandle target) {
			RHI::CommandList& cmd = *_device->BeginFrame();
			cmd.TransitionTexture(target, RHI::ResourceState::RenderTarget);
			RHI::RenderPassDesc::Attachment color;
			color.texture = target;
			RHI::RenderPassDesc pass;
			pass.colorAttachments = {&color, 1};
			cmd.BeginRenderPass(pass);
			return cmd;
		}

		void EndPass(RHI::CommandList& cmd, RHI::TextureHandle target) {
			cmd.EndRenderPass();
			cmd.TransitionTexture(target, RHI::ResourceState::TransferSrc);
			_device->EndFrame();
			_device->WaitIdle();
		}
	};

} // namespace WebGPUTest
