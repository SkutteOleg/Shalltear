#include "TestsPCH.h"

#include "WebGPUTestSupport.h"

#include <array>

using namespace Shalltear;

namespace {

	class WebGPUHeapTest : public WebGPUTest::Fixture {};

	constexpr RHI::BufferUsage ADDRESSED = RHI::BufferUsage::Storage | RHI::BufferUsage::DeviceAddress | RHI::BufferUsage::TransferSrc |
										   RHI::BufferUsage::TransferDst;

	constexpr std::string_view HeapColor = R"(struct Push {
	address : vec4u,
}
@group(3) @binding(0) var<uniform> push : Push;
@group(3) @binding(1) var<storage, read> heap : array<u32>;
@fragment fn PSMain() -> @location(0) vec4f {
	return unpack4x8unorm(heap[push.address.x / 4u]);
}
)";

} // namespace

TEST_F(WebGPUHeapTest, AddressesSurviveGrowth) {
	std::vector<u8> pattern(1 << 20);
	for (size_t i = 0; i < pattern.size(); ++i) {
		pattern[i] = static_cast<u8>((i * 2654435761u) >> 24);
	}
	RHI::BufferHandle kept = MakeBuffer(pattern.size(), ADDRESSED);
	ASSERT_TRUE(kept.IsValid());
	_device->UploadBuffer(kept, pattern);
	const u64 address = _device->GetBufferDeviceAddress(kept);
	const u64 before = RHI::WebGPUInternal::GetHeapCapacity(*_device);

	RHI::BufferHandle large = MakeBuffer(before, ADDRESSED);
	ASSERT_TRUE(large.IsValid());
	EXPECT_GT(RHI::WebGPUInternal::GetHeapCapacity(*_device), before);
	EXPECT_EQ(_device->GetBufferDeviceAddress(kept), address);
	EXPECT_EQ(ReadBuffer(kept, pattern.size()), pattern);

	_device->DestroyResource(large);
	_device->DestroyResource(kept);
}

TEST_F(WebGPUHeapTest, NullAddressIsNeverGivenOut) {
	for (int round = 0; round < 2; ++round) {
		std::array<RHI::BufferHandle, 8> buffers{};
		for (RHI::BufferHandle& buffer : buffers) {
			buffer = MakeBuffer(64, ADDRESSED);
			ASSERT_TRUE(buffer.IsValid());
			EXPECT_GE(_device->GetBufferDeviceAddress(buffer), 256u);
		}
		for (RHI::BufferHandle buffer : buffers) {
			_device->DestroyResource(buffer);
		}
		_device->FreeDestroyedResources();
	}
}

TEST_F(WebGPUHeapTest, FreedRangeIsReused) {
	RHI::BufferHandle first = MakeBuffer(1 << 20, ADDRESSED);
	ASSERT_TRUE(first.IsValid());
	const u64 address = _device->GetBufferDeviceAddress(first);
	_device->DestroyResource(first);
	_device->FreeDestroyedResources();

	RHI::BufferHandle second = MakeBuffer(1 << 20, ADDRESSED);
	ASSERT_TRUE(second.IsValid());
	EXPECT_EQ(_device->GetBufferDeviceAddress(second), address);
	_device->DestroyResource(second);
}

TEST_F(WebGPUHeapTest, DirtySpanReachesGPUBeforeDraw) {
	RHI::BufferHandle written = MakeBuffer(256, RHI::BufferUsage::Storage | RHI::BufferUsage::DeviceAddress, RHI::MemoryAccess::CPUToGPU);
	RHI::PipelineHandle pipeline = MakeDraw(HeapColor, 16);
	RHI::TextureHandle target = MakeTarget({4, 4});
	ASSERT_TRUE(written.IsValid());
	ASSERT_TRUE(pipeline.IsValid());
	const std::array<u32, 4> push{static_cast<u32>(_device->GetBufferDeviceAddress(written)), 0u, 0u, 0u};

	RHI::CommandList& cmd = BeginPass(target);
	static_cast<u32*>(_device->GetMappedPointer(written))[0] = 0xFF00FF00u;
	cmd.SetPipeline(pipeline);
	cmd.PushConstants(WebGPUTest::BytesOf(push));
	cmd.Draw(3);
	EndPass(cmd, target);

	const std::vector<u8> pixels = ReadTexture(target, 4 * 4 * 4);
	for (size_t texel = 0; texel < 16; ++texel) {
		EXPECT_EQ(pixels[texel * 4 + 0], 0) << texel;
		EXPECT_EQ(pixels[texel * 4 + 1], 255) << texel;
		EXPECT_EQ(pixels[texel * 4 + 2], 0) << texel;
		EXPECT_EQ(pixels[texel * 4 + 3], 255) << texel;
	}
	_device->DestroyResource(target);
	_device->DestroyResource(pipeline);
	_device->DestroyResource(written);
}
