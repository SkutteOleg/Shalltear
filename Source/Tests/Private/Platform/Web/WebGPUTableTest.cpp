#include "TestsPCH.h"

#include "WebGPUTestSupport.h"

#include <array>

using namespace Shalltear;

namespace {

	constexpr std::string_view SampleFlat = R"(struct Push {
	entry : vec4u,
	at : vec4f,
}
@group(3) @binding(0) var<uniform> push : Push;
@group(3) @binding(3) var tableRepeat : sampler;
@group(3) @binding(4) var tableClamp : sampler;
@group(3) @binding(5) var tableColor : texture_2d_array<f32>;
@group(3) @binding(6) var tableData : texture_2d_array<f32>;
@fragment fn PSMain() -> @location(0) vec4f {
	let entry = push.entry.x;
	let layer = i32(entry & 0x7FFFFu);
	let clamp = (entry >> 20u) != 0u;
	if ((entry & 0x80000u) != 0u) {
		if (clamp) {
			return textureSampleLevel(tableData, tableClamp, push.at.xy, layer, 0.0);
		}
		return textureSampleLevel(tableData, tableRepeat, push.at.xy, layer, 0.0);
	}
	if (clamp) {
		return textureSampleLevel(tableColor, tableClamp, push.at.xy, layer, 0.0);
	}
	return textureSampleLevel(tableColor, tableRepeat, push.at.xy, layer, 0.0);
}
)";

	constexpr std::string_view SampleCube = R"(struct Push {
	entry : vec4u,
	at : vec4f,
}
@group(3) @binding(0) var<uniform> push : Push;
@group(3) @binding(3) var tableRepeat : sampler;
@group(3) @binding(7) var tableCube : texture_cube_array<f32>;
@fragment fn PSMain() -> @location(0) vec4f {
	return textureSampleLevel(tableCube, tableRepeat, push.at.xyz, i32(push.entry.x & 0x7FFFFu), 0.0);
}
)";

	struct Push {
		std::array<u32, 4> entry{};
		std::array<f32, 4> at{};
	};

	using RGBA = std::array<u8, 4>;

	class WebGPUTableTest : public WebGPUTest::Fixture {
	protected:
		RHI::TextureHandle MakeTexture(Vec2I size, RHI::Format format, std::span<const RGBA> texels) {
			RHI::TextureDesc desc;
			desc.size = size;
			desc.format = format;
			desc.usage = RHI::TextureUsage::Sampled | RHI::TextureUsage::TransferDst;
			desc.debugName = "WebGPUTableTestTexture";
			RHI::TextureHandle texture = _device->CreateTextureResource(desc);
			_device->UploadTexture(texture, {reinterpret_cast<const u8*>(texels.data()), texels.size() * sizeof(RGBA)});
			return texture;
		}

		RHI::TextureHandle MakeFlat(RHI::Format format, RGBA color) {
			std::array<RGBA, 16> texels;
			texels.fill(color);
			return MakeTexture({4, 4}, format, texels);
		}

		u32 Entry(RHI::TextureHandle texture, RHI::SamplerHandle sampler) {
			const u32 image = _device->GetTableIndex(texture);
			const u32 slot = _device->GetTableIndex(sampler);
			return image == RHI::TABLE_NONE || slot == RHI::TABLE_NONE ? RHI::TABLE_NONE : image | (slot << 20);
		}

		std::vector<RGBA> Sample(std::string_view shader, std::span<const Push> pushes) {
			RHI::PipelineHandle pipeline = MakeDraw(shader, sizeof(Push));
			RHI::TextureHandle target = MakeTarget({static_cast<i32>(pushes.size()), 1});
			std::vector<RGBA> out(pushes.size());
			if (!pipeline.IsValid() || !target.IsValid()) {
				ADD_FAILURE() << "no pipeline or target";
				return out;
			}
			RHI::CommandList& cmd = BeginPass(target);
			cmd.SetPipeline(pipeline);
			for (size_t index = 0; index < pushes.size(); ++index) {
				cmd.SetScissor({static_cast<i32>(index), 0, 1, 1});
				cmd.PushConstants(WebGPUTest::BytesOf(pushes[index]));
				cmd.Draw(3);
			}
			EndPass(cmd, target);
			const std::vector<u8> pixels = ReadTexture(target, pushes.size() * 4);
			std::memcpy(out.data(), pixels.data(), pixels.size());
			_device->DestroyResource(target);
			_device->DestroyResource(pipeline);
			return out;
		}

		void Clear(RHI::TextureHandle target, Color color) {
			RHI::CommandList& cmd = *_device->BeginFrame();
			ClearInFrame(cmd, target, color);
			_device->EndFrame();
			_device->WaitIdle();
		}

		static void ClearInFrame(RHI::CommandList& cmd, RHI::TextureHandle target, Color color) {
			cmd.TransitionTexture(target, RHI::ResourceState::RenderTarget);
			RHI::RenderPassDesc::Attachment attachment;
			attachment.texture = target;
			attachment.clearColor = color;
			RHI::RenderPassDesc pass;
			pass.colorAttachments = {&attachment, 1};
			cmd.BeginRenderPass(pass);
			cmd.EndRenderPass();
			cmd.TransitionTexture(target, RHI::ResourceState::ShaderResource);
		}

		static Push At(u32 entry, f32 u, f32 v, f32 w = 0.0f) {
			Push push;
			push.entry[0] = entry;
			push.at = {u, v, w, 0.0f};
			return push;
		}
	};

	constexpr RGBA Red{255, 0, 0, 255};
	constexpr RGBA Green{0, 255, 0, 255};
	constexpr RGBA Blue{0, 0, 255, 255};
	constexpr RGBA Black{0, 0, 0, 255};
	constexpr RGBA White{255, 255, 255, 255};

	void ExpectColor(const RGBA& measured, const RGBA& expected, size_t index) {
		for (u32 channel = 0; channel < 3; ++channel) {
			EXPECT_NEAR(measured[channel], expected[channel], 2) << "pixel " << index << " channel " << channel;
		}
	}

} // namespace

TEST_F(WebGPUTableTest, EntrySamplesItsTexture) {
	RHI::TextureHandle color = MakeFlat(RHI::Format::RGBA8SRGB, Red);
	RHI::TextureHandle data = MakeFlat(RHI::Format::RGBA8Unorm, Green);
	RHI::SamplerHandle sampler = _device->CreateSamplerResource(RHI::SamplerDesc{});
	const u32 colorEntry = Entry(color, sampler);
	const u32 dataEntry = Entry(data, sampler);
	ASSERT_NE(colorEntry, RHI::TABLE_NONE);
	ASSERT_NE(dataEntry, RHI::TABLE_NONE);
	EXPECT_EQ(colorEntry & RHI::TABLE_DATA_BIT, 0u);
	EXPECT_NE(dataEntry & RHI::TABLE_DATA_BIT, 0u);
	EXPECT_EQ(_device->GetTableIndex(color), colorEntry);

	const Push pushes[] = {At(colorEntry, 0.5f, 0.5f), At(dataEntry, 0.5f, 0.5f)};
	const std::vector<RGBA> pixels = Sample(SampleFlat, pushes);
	ExpectColor(pixels[0], Red, 0);
	ExpectColor(pixels[1], Green, 1);

	_device->DestroyResource(color);
	_device->DestroyResource(data);
	_device->DestroyResource(sampler);
}

TEST_F(WebGPUTableTest, DestroyedTextureFreesItsLayer) {
	RHI::TextureHandle first = MakeFlat(RHI::Format::RGBA8Unorm, Red);
	const u32 index = _device->GetTableIndex(first);
	ASSERT_NE(index, RHI::TABLE_NONE);
	_device->DestroyResource(first);
	EXPECT_EQ(_device->GetTableIndex(first), RHI::TABLE_NONE);

	RHI::TextureHandle during = MakeFlat(RHI::Format::RGBA8Unorm, Green);
	EXPECT_NE(_device->GetTableIndex(during), index);
	for (u32 frame = 0; frame < RHI::FRAMES_IN_FLIGHT; ++frame) {
		_device->BeginFrame();
		_device->EndFrame();
	}
	RHI::TextureHandle reused = MakeFlat(RHI::Format::RGBA8Unorm, Blue);
	EXPECT_EQ(_device->GetTableIndex(reused), index);
	EXPECT_EQ(RHI::WebGPUInternal::GetTableCapacity(*_device, RHI::TABLE_DATA), 2u);

	RHI::SamplerHandle sampler = _device->CreateSamplerResource(RHI::SamplerDesc{});
	const Push pushes[] = {At(Entry(reused, sampler), 0.5f, 0.5f)};
	ExpectColor(Sample(SampleFlat, pushes)[0], Blue, 0);

	_device->DestroyResource(during);
	_device->DestroyResource(reused);
	_device->DestroyResource(sampler);
}

TEST_F(WebGPUTableTest, GrowthKeepsEarlierLayers) {
	const RGBA colors[] = {Red, Green, Blue};
	RHI::SamplerHandle sampler = _device->CreateSamplerResource(RHI::SamplerDesc{});
	std::vector<RHI::TextureHandle> textures;
	std::vector<Push> pushes;
	for (const RGBA& color : colors) {
		textures.push_back(MakeFlat(RHI::Format::RGBA8Unorm, color));
		const u32 entry = Entry(textures.back(), sampler);
		ASSERT_NE(entry, RHI::TABLE_NONE);
		pushes.push_back(At(entry, 0.5f, 0.5f));
	}
	EXPECT_EQ(RHI::WebGPUInternal::GetTableCapacity(*_device, RHI::TABLE_DATA), 4u);

	const std::vector<RGBA> pixels = Sample(SampleFlat, pushes);
	for (size_t index = 0; index < std::size(colors); ++index) {
		ExpectColor(pixels[index], colors[index], index);
	}
	for (RHI::TextureHandle texture : textures) {
		_device->DestroyResource(texture);
	}
	_device->DestroyResource(sampler);
}

TEST_F(WebGPUTableTest, WrapAndClampDiffer) {
	const RGBA halves[] = {Black, White};
	RHI::TextureHandle texture = MakeTexture({2, 1}, RHI::Format::RGBA8Unorm, halves);
	RHI::SamplerDesc clampDesc;
	clampDesc.addressMode = RHI::AddressMode::ClampToEdge;
	RHI::SamplerHandle repeat = _device->CreateSamplerResource(RHI::SamplerDesc{});
	RHI::SamplerHandle clamp = _device->CreateSamplerResource(clampDesc);
	EXPECT_EQ(_device->GetTableIndex(repeat), 0u);
	EXPECT_EQ(_device->GetTableIndex(clamp), 1u);

	const Push pushes[] = {At(Entry(texture, repeat), 1.1f, 0.5f), At(Entry(texture, clamp), 1.1f, 0.5f)};
	const std::vector<RGBA> pixels = Sample(SampleFlat, pushes);
	ExpectColor(pixels[0], Black, 0);
	ExpectColor(pixels[1], White, 1);

	_device->DestroyResource(texture);
	_device->DestroyResource(repeat);
	_device->DestroyResource(clamp);
}

TEST_F(WebGPUTableTest, CubeEntrySamplesItsFace) {
	const RGBA faces[6] = {Red, Green, Blue, RGBA{255, 255, 0, 255}, RGBA{255, 0, 255, 255}, RGBA{0, 255, 255, 255}};
	RHI::TextureDesc desc;
	desc.size = {4, 4};
	desc.format = RHI::Format::RGBA8SRGB;
	desc.cube = true;
	desc.arrayLayers = 6;
	desc.usage = RHI::TextureUsage::Sampled | RHI::TextureUsage::TransferDst;
	desc.debugName = "WebGPUTableTestCube";
	RHI::TextureHandle cube = _device->CreateTextureResource(desc);
	for (u32 face = 0; face < 6; ++face) {
		std::array<RGBA, 16> texels;
		texels.fill(faces[face]);
		_device->UploadTexture(cube, {reinterpret_cast<const u8*>(texels.data()), sizeof(texels)}, 0, face);
	}
	RHI::SamplerHandle sampler = _device->CreateSamplerResource(RHI::SamplerDesc{});
	const u32 entry = Entry(cube, sampler);
	ASSERT_NE(entry, RHI::TABLE_NONE);

	const Push pushes[] = {At(entry, 1.0f, 0.0f, 0.0f), At(entry, -1.0f, 0.0f, 0.0f), At(entry, 0.0f, 1.0f, 0.0f),
						   At(entry, 0.0f, -1.0f, 0.0f), At(entry, 0.0f, 0.0f, 1.0f), At(entry, 0.0f, 0.0f, -1.0f)};
	const std::vector<RGBA> pixels = Sample(SampleCube, pushes);
	for (size_t face = 0; face < 6; ++face) {
		ExpectColor(pixels[face], faces[face], face);
	}
	_device->DestroyResource(cube);
	_device->DestroyResource(sampler);
}

TEST_F(WebGPUTableTest, UploadAfterEntryRefillsItsLayer) {
	RHI::TextureHandle texture = MakeFlat(RHI::Format::RGBA8Unorm, Red);
	RHI::SamplerHandle sampler = _device->CreateSamplerResource(RHI::SamplerDesc{});
	const u32 entry = Entry(texture, sampler);
	ASSERT_NE(entry, RHI::TABLE_NONE);
	const Push pushes[] = {At(entry, 0.5f, 0.5f)};
	ExpectColor(Sample(SampleFlat, pushes)[0], Red, 0);

	std::array<RGBA, 16> texels;
	texels.fill(Green);
	_device->UploadTexture(texture, {reinterpret_cast<const u8*>(texels.data()), sizeof(texels)});
	EXPECT_EQ(Entry(texture, sampler), entry);
	ExpectColor(Sample(SampleFlat, pushes)[0], Green, 0);

	_device->DestroyResource(texture);
	_device->DestroyResource(sampler);
}

TEST_F(WebGPUTableTest, GreenFromAlphaReachesItsLayer) {
	RHI::TextureDesc desc;
	desc.size = {4, 4};
	desc.format = RHI::Format::RGBA8Unorm;
	desc.swizzle = RHI::TextureSwizzle::GreenFromAlpha;
	desc.usage = RHI::TextureUsage::Sampled | RHI::TextureUsage::TransferDst;
	desc.debugName = "WebGPUTableTestSwizzled";
	RHI::TextureHandle texture = _device->CreateTextureResource(desc);
	std::array<RGBA, 16> texels;
	texels.fill(RGBA{200, 30, 60, 100});
	_device->UploadTexture(texture, {reinterpret_cast<const u8*>(texels.data()), sizeof(texels)});
	RHI::SamplerHandle sampler = _device->CreateSamplerResource(RHI::SamplerDesc{});
	const u32 entry = Entry(texture, sampler);
	ASSERT_NE(entry, RHI::TABLE_NONE);

	const Push pushes[] = {At(entry, 0.5f, 0.5f)};
	ExpectColor(Sample(SampleFlat, pushes)[0], RGBA{200, 100, 0, 255}, 0);

	_device->DestroyResource(texture);
	_device->DestroyResource(sampler);
}

TEST_F(WebGPUTableTest, SetAfterGrowthSeesTheNewArray) {
	RHI::SamplerHandle sampler = _device->CreateSamplerResource(RHI::SamplerDesc{});
	RHI::TextureHandle first = MakeFlat(RHI::Format::RGBA8Unorm, Red);
	RHI::TextureHandle second = MakeFlat(RHI::Format::RGBA8Unorm, Green);
	const u32 firstEntry = Entry(first, sampler);
	ASSERT_NE(firstEntry, RHI::TABLE_NONE);
	ASSERT_EQ(RHI::WebGPUInternal::GetTableCapacity(*_device, RHI::TABLE_DATA), 1u);
	RHI::PipelineHandle pipeline = MakeDraw(SampleFlat, sizeof(Push));
	RHI::TextureHandle target = MakeTarget({2, 1});
	ASSERT_TRUE(pipeline.IsValid() && target.IsValid());

	RHI::CommandList& cmd = BeginPass(target);
	cmd.SetPipeline(pipeline);
	cmd.SetScissor({0, 0, 1, 1});
	const Push firstPush = At(firstEntry, 0.5f, 0.5f);
	cmd.PushConstants(WebGPUTest::BytesOf(firstPush));
	cmd.Draw(3);
	cmd.EndRenderPass();
	const u32 secondEntry = Entry(second, sampler);
	ASSERT_NE(secondEntry, RHI::TABLE_NONE);
	EXPECT_EQ(RHI::WebGPUInternal::GetTableCapacity(*_device, RHI::TABLE_DATA), 2u);
	RHI::RenderPassDesc::Attachment color;
	color.texture = target;
	color.load = RHI::LoadOp::Load;
	RHI::RenderPassDesc pass;
	pass.colorAttachments = {&color, 1};
	cmd.BeginRenderPass(pass);
	cmd.SetPipeline(pipeline);
	cmd.SetScissor({1, 0, 1, 1});
	const Push secondPush = At(secondEntry, 0.5f, 0.5f);
	cmd.PushConstants(WebGPUTest::BytesOf(secondPush));
	cmd.Draw(3);
	EndPass(cmd, target);

	const std::vector<u8> pixels = ReadTexture(target, 8);
	ExpectColor(RGBA{pixels[0], pixels[1], pixels[2], pixels[3]}, Red, 0);
	ExpectColor(RGBA{pixels[4], pixels[5], pixels[6], pixels[7]}, Green, 1);

	_device->DestroyResource(target);
	_device->DestroyResource(pipeline);
	_device->DestroyResource(first);
	_device->DestroyResource(second);
	_device->DestroyResource(sampler);
}

TEST_F(WebGPUTableTest, PassAfterEntryRefillsItsLayer) {
	RHI::TextureHandle texture = MakeTarget({4, 4});
	Clear(texture, Color::Red());
	RHI::SamplerHandle sampler = _device->CreateSamplerResource(RHI::SamplerDesc{});
	const u32 entry = Entry(texture, sampler);
	ASSERT_NE(entry, RHI::TABLE_NONE);
	const Push pushes[] = {At(entry, 0.5f, 0.5f)};
	ExpectColor(Sample(SampleFlat, pushes)[0], Red, 0);

	Clear(texture, Color::Green());
	EXPECT_EQ(Entry(texture, sampler), entry);
	ExpectColor(Sample(SampleFlat, pushes)[0], Green, 0);

	_device->DestroyResource(texture);
	_device->DestroyResource(sampler);
}

TEST_F(WebGPUTableTest, EntryInsideAPassRefillsAfterIt) {
	RHI::TextureHandle texture = MakeTarget({4, 4});
	RHI::TextureHandle other = MakeTarget({4, 4});
	Clear(texture, Color::Red());
	RHI::SamplerHandle sampler = _device->CreateSamplerResource(RHI::SamplerDesc{});
	const u32 entry = Entry(texture, sampler);
	ASSERT_NE(entry, RHI::TABLE_NONE);

	RHI::CommandList& cmd = *_device->BeginFrame();
	ClearInFrame(cmd, texture, Color::Green());
	cmd.TransitionTexture(other, RHI::ResourceState::RenderTarget);
	RHI::RenderPassDesc::Attachment attachment;
	attachment.texture = other;
	RHI::RenderPassDesc pass;
	pass.colorAttachments = {&attachment, 1};
	cmd.BeginRenderPass(pass);
	EXPECT_EQ(Entry(texture, sampler), entry);
	cmd.EndRenderPass();
	_device->EndFrame();
	_device->WaitIdle();

	EXPECT_EQ(Entry(texture, sampler), entry);
	const Push pushes[] = {At(entry, 0.5f, 0.5f)};
	ExpectColor(Sample(SampleFlat, pushes)[0], Green, 0);

	_device->DestroyResource(texture);
	_device->DestroyResource(other);
	_device->DestroyResource(sampler);
}
