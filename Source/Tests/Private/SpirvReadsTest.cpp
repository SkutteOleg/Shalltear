#include "TestsPCH.h"

#include "Checkout.h"
#include "GraphicsFixtures.h"
#include "SpirvProbe.h"
#include "TestPlatform.h"

#include "Graphics/PipelineBindings.h"
#include "Graphics/SpirvReads.h"

#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"
#include "Shalltear/Core/Graphics/ShaderReflection.h"

#ifndef SHALLTEAR_SHARED
#include "Graphics/ShaderCompiler.h"
#endif

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <set>
#include <span>
#include <vector>

using namespace Shalltear;

namespace {

	using SpirvProbe::Put;
	using SpirvProbe::Slot;

	bool CompilerAvailable() {
		ShaderAsset probe;
		return TestPlatform::CompilesShaders() && GraphicsFixtures::ImportShader(probe, "MsaaTriangle.hlsl");
	}

	std::span<const u8> CodeOf(const Vector<u8>& code) {
		return {code.data(), code.size()};
	}

	std::set<Slot> ReadsOf(std::span<const u8> code) {
		Vector<RHI::SpirvRead> reads{GetMemoryResource(MemTag::Graphics)};
		EXPECT_TRUE(RHI::FindSpirvReads(code, reads));
		std::set<Slot> slots;
		for (const RHI::SpirvRead& read : reads) {
			EXPECT_TRUE(slots.emplace(read.set, read.binding).second);
		}
		return slots;
	}

	std::set<Slot> SlotsIn(u32 set, u32 first, u32 count) {
		std::set<Slot> slots;
		for (u32 i = 0; i < count; ++i) {
			slots.emplace(set, first + i);
		}
		return slots;
	}

	std::set<Slot> ReadsOfBody(u32 op, std::initializer_list<u32> operands) {
		std::vector<u32> words{SpirvProbe::SPIRV_MAGIC, SpirvProbe::SPIRV_VERSION, 0, 64, 0};
		for (const u32 id : {2u, 3u}) {
			Put(words, 71, {id, 34, 0});
			Put(words, 71, {id, 33, id});
			Put(words, 59, {7, id, 0});
		}
		Put(words, 54, {4, 1, 0, 5});
		Put(words, op, operands);
		Put(words, 56, {});
		return ReadsOf(SpirvProbe::BytesOf(words));
	}

	RHI::PipelineBinding Binding(u32 set, u32 binding, RHI::DescriptorType type = RHI::DescriptorType::Sampler,
								 RHI::ShaderStage stages = RHI::ShaderStage::Pixel) {
		RHI::PipelineBinding made;
		made.set = set;
		made.binding = binding;
		made.type = type;
		made.stages = stages;
		return made;
	}

	void AddSamplers(RHI::PipelineBindings& bindings, u32 set, u32 count, RHI::ShaderStage stage, u32 first = 0) {
		for (u32 i = 0; i < count; ++i) {
			bindings.Add(Binding(set, first + i, RHI::DescriptorType::Sampler, stage));
		}
	}

} // anonymous namespace

TEST(SpirvReadsTest, UnreadDeclarationsStayOut) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	ShaderAsset shader;
	ASSERT_TRUE(GraphicsFixtures::ImportShader(shader, "UnreadFixture.hlsl"));
	EXPECT_EQ(shader.bindings.size(), 42u);
	const ShaderVariant& code = shader.variants[SHADER_BASE_VARIANT];
	EXPECT_EQ(ReadsOf(CodeOf(code.pixelCode)), SlotsIn(0, 39, 2));
	EXPECT_TRUE(ReadsOf(CodeOf(code.vertexCode)).empty());

	const SpirvReflection reflection = ReflectSpirv(CodeOf(code.pixelCode));
	ASSERT_EQ(reflection.reads.size(), 2u);
	EXPECT_EQ(reflection.reads[0].binding, 39u);
	EXPECT_EQ(reflection.reads[0].type, RHI::DescriptorType::SampledTexture);
	EXPECT_EQ(reflection.reads[1].type, RHI::DescriptorType::Sampler);
}

TEST(SpirvReadsTest, LiteralsAreNoReads) {
	const std::set<Slot> second{{0, 3}};
	EXPECT_EQ(ReadsOfBody(61, {6, 9, 3, 2}), second);
	EXPECT_EQ(ReadsOfBody(62, {3, 9, 2}), second);
	EXPECT_EQ(ReadsOfBody(63, {9, 3, 2}), second);
	EXPECT_EQ(ReadsOfBody(68, {6, 9, 3, 2}), second);
	EXPECT_EQ(ReadsOfBody(12, {6, 9, 10, 2, 3}), second);
	EXPECT_EQ(ReadsOfBody(65, {7, 9, 3, 10}), second);
	EXPECT_EQ(ReadsOfBody(57, {4, 9, 10, 3}), second);
	EXPECT_EQ(ReadsOfBody(234, {6, 9, 3, 10, 11, 12}), second);
	EXPECT_TRUE(ReadsOfBody(79, {6, 9, 10, 11, 2, 3}).empty());
	EXPECT_TRUE(ReadsOfBody(81, {6, 9, 10, 3}).empty());
	EXPECT_TRUE(ReadsOfBody(82, {6, 9, 10, 11, 3}).empty());
	EXPECT_TRUE(ReadsOfBody(88, {6, 9, 10, 11, 2, 12}).empty());
	EXPECT_TRUE(ReadsOfBody(247, {9, 2}).empty());
	EXPECT_TRUE(ReadsOfBody(251, {9, 10, 3, 11}).empty());
	EXPECT_TRUE(ReadsOfBody(8, {9, 3, 2}).empty());
}

TEST(SpirvReadsTest, ImageShapesAreFound) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	ShaderAsset shader;
	ASSERT_TRUE(GraphicsFixtures::ImportShader(shader, "UnwrittenFixture.hlsl"));
	Vector<RHI::SpirvRead> reads{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(RHI::FindSpirvReads(CodeOf(shader.variants[SHADER_BASE_VARIANT].pixelCode), reads));
	ASSERT_EQ(reads.size(), 9u);
	std::sort(reads.begin(), reads.end(), [](const RHI::SpirvRead& a, const RHI::SpirvRead& b) { return a.binding < b.binding; });
	constexpr RHI::TextureDimension Shapes[] = {RHI::TextureDimension::Texture2D, RHI::TextureDimension::Texture2DArray, RHI::TextureDimension::Cube,
												RHI::TextureDimension::CubeArray, RHI::TextureDimension::Texture3D, RHI::TextureDimension::Texture2D,
												RHI::TextureDimension::Texture2D};
	for (u32 i = 0; i < std::size(Shapes); ++i) {
		EXPECT_EQ(reads[i].dimension, Shapes[i]) << i;
		EXPECT_EQ(reads[i].integer, i == 5) << i;
		EXPECT_EQ(reads[i].multisampled, i == 6) << i;
	}
}

TEST(SpirvReadsTest, KernelBuffersAreReads) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	ShaderAsset plain;
	ShaderAsset wide;
	ASSERT_TRUE(GraphicsFixtures::ImportShader(plain, "ComputeFixture.hlsl"));
	ASSERT_TRUE(GraphicsFixtures::ImportShader(wide, "WideKernelFixture.hlsl"));
	EXPECT_EQ(ReadsOf(CodeOf(plain.variants[SHADER_BASE_VARIANT].computeCode)), SlotsIn(0, 0, 1));
	EXPECT_EQ(ReadsOf(CodeOf(wide.variants[SHADER_BASE_VARIANT].computeCode)), SlotsIn(0, 0, 18));
}

TEST(SpirvReadsTest, LitDepthReadsOnlyTheView) {
	const std::filesystem::path assets = Checkout::Find("EngineAssets");
	if (!CompilerAvailable() || assets.empty()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	FileSystem::Mount("engine", Path(assets.generic_string()));
	ShaderAsset lit;
	const bool imported = lit.Import(Path((assets / "Shaders/Lit.hlsl").generic_string()));
	FileSystem::Unmount("engine");
	ASSERT_TRUE(imported);
	const ShaderVariant& code = lit.variants[SHADER_BASE_VARIANT];
	EXPECT_EQ(ReadsOf(CodeOf(code.depthVertexCode)), SlotsIn(0, 0, 1));
	EXPECT_TRUE(ReadsOf(CodeOf(code.depthClipPixelCode)).empty());
	std::set<Slot> shaded = ReadsOf(CodeOf(code.pixelCode));
	shaded.merge(ReadsOf(CodeOf(code.vertexCode)));
	const std::set<Slot> view = SlotsIn(0, 0, 10);
	EXPECT_TRUE(std::includes(shaded.begin(), shaded.end(), view.begin(), view.end()));
}

TEST(SpirvReadsTest, MalformedCodeIsRefused) {
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	ShaderAsset shader;
	ASSERT_TRUE(GraphicsFixtures::ImportShader(shader, "UnreadFixture.hlsl"));
	Vector<u8> code = shader.variants[SHADER_BASE_VARIANT].pixelCode;
	Vector<RHI::SpirvRead> reads{GetMemoryResource(MemTag::Graphics)};
	EXPECT_FALSE(RHI::FindSpirvReads({}, reads));
	EXPECT_FALSE(RHI::FindSpirvReads(CodeOf(code).first(code.size() - 1), reads));
	EXPECT_FALSE(RHI::FindSpirvReads(CodeOf(code).first(24), reads));
	const u32 endless = 0;
	std::memcpy(code.data() + 20, &endless, sizeof(endless));
	EXPECT_FALSE(RHI::FindSpirvReads(CodeOf(code), reads));
	code[0] = 0;
	EXPECT_FALSE(RHI::FindSpirvReads(CodeOf(code), reads));
}

#ifndef SHALLTEAR_SHARED
TEST(SpirvReadsTest, WebKernelReadsItsHeapRanges) {
	const std::filesystem::path source = Checkout::Find("Source/Tests/Fixtures/Graphics/WideKernelFixture.hlsl");
	const std::filesystem::path assets = Checkout::Find("EngineAssets");
	if (!ShaderCompiler::IsAvailable() || source.empty() || assets.empty()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	FileSystem::Mount("engine", Path(assets.generic_string()));
	const Path path(source.generic_string());
	const str text = FileSystem::ReadTextFile(path, MemTag::Asset);
	const ShaderCompileResult compiled = ShaderCompiler::Compile(text, path, ShaderStageKind::Compute, {}, ShaderCompileMode::Optimized, ShaderTarget::WGSL);
	FileSystem::Unmount("engine");
	ASSERT_TRUE(compiled.success) << compiled.errors;
	const SpirvReflection reflection = ReflectSpirv(CodeOf(compiled.spirv), ShaderTarget::WGSL);
	ASSERT_TRUE(reflection.valid) << reflection.error;
	EXPECT_EQ(reflection.reads.size(), 18u);
	EXPECT_FALSE(ReadsOf(CodeOf(compiled.spirv)).contains(Slot{0, 17}));
}
#endif

TEST(PipelineBindingsTest, SlotsFollowBindingOrder) {
	RHI::PipelineBindings bindings;
	EXPECT_EQ(bindings.CountSets(), 0u);
	bindings.Add(Binding(1, 3));
	bindings.Add(Binding(0, 7, RHI::DescriptorType::SampledTexture, RHI::ShaderStage::Vertex));
	bindings.Add(Binding(0, 2));
	bindings.Add(Binding(0, 7, RHI::DescriptorType::SampledTexture, RHI::ShaderStage::Pixel));
	ASSERT_TRUE(bindings.Index("Create", "Probe"));
	ASSERT_EQ(bindings.OfSet(0).size(), 2u);
	EXPECT_EQ(bindings.OfSet(1).size(), 1u);
	EXPECT_TRUE(bindings.OfSet(2).empty());
	EXPECT_EQ(bindings.SlotOf(0, 2), 0u);
	EXPECT_EQ(bindings.SlotOf(0, 7), 1u);
	EXPECT_EQ(bindings.SlotOf(1, 3), 0u);
	EXPECT_EQ(bindings.SlotOf(0, 3), RHI::NO_BINDING_SLOT);
	EXPECT_EQ(bindings.CountSets(), 2u);
	EXPECT_EQ(bindings.OfSet(0)[1].stages, RHI::ShaderStage::Vertex | RHI::ShaderStage::Pixel);
}

TEST(PipelineBindingsTest, FullSetTakesNoMore) {
	RHI::PipelineBindings full;
	AddSamplers(full, 0, RHI::TransientSetWriter::MAX_WRITES, RHI::ShaderStage::Pixel);
	AddSamplers(full, RHI::TABLE_SET, 2 * RHI::TransientSetWriter::MAX_WRITES, RHI::ShaderStage::Pixel);
	EXPECT_TRUE(full.Index("Create", "Probe"));
	full.Add(Binding(0, RHI::TransientSetWriter::MAX_WRITES));
	EXPECT_FALSE(full.Index("Create", "Probe"));

	RHI::PipelineBindings far;
	far.Add(Binding(RHI::MAX_DESCRIPTOR_SETS, 0));
	EXPECT_FALSE(far.Index("Create", "Probe"));
}

TEST(PipelineBindingsTest, LimitsCountEachStage) {
	const RHI::StageLimits limits{8, 8, 16, 16};
	RHI::PipelineBindings split;
	AddSamplers(split, 0, 10, RHI::ShaderStage::Vertex);
	AddSamplers(split, 1, 16, RHI::ShaderStage::Pixel);
	AddSamplers(split, RHI::TABLE_SET, 20, RHI::ShaderStage::Pixel);
	ASSERT_TRUE(split.Index("Create", "Probe"));
	EXPECT_TRUE(RHI::CheckStageLimits(split, limits, "Create", "Probe"));
	split.Add(Binding(0, 0, RHI::DescriptorType::Sampler, RHI::ShaderStage::Pixel));
	EXPECT_FALSE(RHI::CheckStageLimits(split, limits, "Create", "Probe"));

	RHI::PipelineBindings blocks;
	for (u32 i = 0; i < 9; ++i) {
		blocks.Add(Binding(0, i, RHI::DescriptorType::UniformBuffer, RHI::ShaderStage::Vertex));
	}
	ASSERT_TRUE(blocks.Index("Create", "Probe"));
	EXPECT_FALSE(RHI::CheckStageLimits(blocks, limits, "Create", "Probe"));
	EXPECT_TRUE(RHI::CheckStageLimits(blocks, {~0u, ~0u, ~0u, ~0u}, "Create", "Probe"));
}
