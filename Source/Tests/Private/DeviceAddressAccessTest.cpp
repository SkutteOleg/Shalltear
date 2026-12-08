#include "TestsPCH.h"

#include "TestPlatform.h"

#ifndef SHALLTEAR_SHARED
#include "Graphics/ShaderCompiler.h"
#include "Graphics/SpirvSplitAccess.h"
#endif

#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Graphics/RHICommandList.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"

#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <optional>
#include <span>
#include <unordered_map>

using namespace Shalltear;

namespace {

	std::filesystem::path RepoDir(const char* relative) {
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

	constexpr const char* STRUCT_FIXTURE = "Source/Tests/Fixtures/Graphics/ComputeStructFixture.hlsl";
	constexpr u32 RECORD_WORDS = 60;
	constexpr u32 RECORD_COUNT = 70;
	constexpr u32 SENTINEL_WORD = 0xA5A5A5A5u;

	struct RecordPush {
		u64 source = 0;
		u64 target = 0;
		u32 count = 0;
		u32 padding = 0;
	};

	struct AddressAccesses {
		u32 whole = 0;
		u32 loads = 0;
		u32 stores = 0;
	};

	AddressAccesses CountAddressAccesses(std::span<const u8> blob) {
		constexpr u32 PHYSICAL_STORAGE_BUFFER = 5349;
		AddressAccesses counts;
		if (blob.size() < 20 || blob.size() % 4 != 0) {
			return counts;
		}
		Vector<u32> words{GetMemoryResource(MemTag::Graphics)};
		words.resize(blob.size() / 4);
		std::memcpy(words.data(), blob.data(), blob.size());
		std::unordered_map<u32, u16> typeOps;
		std::unordered_map<u32, std::pair<u32, u32>> pointerTypes;
		std::unordered_map<u32, u32> resultTypes;
		auto forEach = [&](auto&& visit) {
			for (size_t at = 5; at < words.size();) {
				const u16 op = static_cast<u16>(words[at] & 0xFFFF);
				const u32 length = words[at] >> 16;
				if (length == 0 || at + length > words.size()) {
					return;
				}
				visit(op, &words[at + 1], length - 1);
				at += length;
			}
		};
		forEach([&](u16 op, const u32* operands, u32 count) {
			if (op >= 19 && op <= 39 && count >= 1) {
				typeOps[operands[0]] = op;
			}
			if (op == 32 && count >= 3) {
				pointerTypes[operands[0]] = {operands[1], operands[2]};
			}
			switch (op) {
			case 1:
			case 55:
			case 57:
			case 59:
			case 61:
			case 65:
			case 66:
			case 67:
			case 70:
			case 81:
			case 83:
			case 120:
			case 124:
			case 169:
			case 245:
			case 400:
				if (count >= 2) {
					resultTypes[operands[1]] = operands[0];
				}
				break;
			default:
				break;
			}
		});
		auto addressPointee = [&](u32 pointer) -> std::optional<u16> {
			const auto type = resultTypes.find(pointer);
			const auto pointerType = type != resultTypes.end() ? pointerTypes.find(type->second) : pointerTypes.end();
			if (pointerType == pointerTypes.end() || pointerType->second.first != PHYSICAL_STORAGE_BUFFER) {
				return std::nullopt;
			}
			const auto pointee = typeOps.find(pointerType->second.second);
			return pointee != typeOps.end() ? pointee->second : u16{0};
		};
		auto whole = [](u16 op) { return op == 24 || op == 28 || op == 30; };
		forEach([&](u16 op, const u32* operands, u32 count) {
			if (op == 61 && count >= 3) {
				if (const auto pointee = addressPointee(operands[2])) {
					whole(*pointee) ? ++counts.whole : ++counts.loads;
				}
			} else if (op == 62 && count >= 2) {
				if (const auto pointee = addressPointee(operands[0])) {
					whole(*pointee) ? ++counts.whole : ++counts.stores;
				}
			} else if ((op == 63 || op == 64) && count >= 2) {
				counts.whole += addressPointee(operands[0]) || addressPointee(operands[1]) ? 1u : 0u;
			}
		});
		return counts;
	}

	u32 RecordWord(u32 record, u32 word) {
		return std::bit_cast<u32>(static_cast<f32>(1 + record * 64 + word));
	}

	u32 SerializedWord(u32 record, u32 word) {
		if (word >= 24 && word < 40) {
			const u32 row = (word - 24) / 4;
			const u32 column = (word - 24) % 4;
			return RecordWord(record, 24 + column * 4 + row);
		}
		return RecordWord(record, word);
	}

	class DeviceAddressAccessFixture : public ::testing::Test {
	protected:
		RHI::Device* _device = nullptr;

		void SetUp() override {
			RHI::DeviceDesc desc;
			desc.headless = true;
			_device = RHI::Device::Create(desc);
			if (!_device) {
				GTEST_SKIP() << "no Vulkan ICD available";
			}
		}

		void TearDown() override {
			if (_device) {
				RHI::Device::Destroy(_device);
			}
		}

		RHI::BufferHandle MakeBuffer(u64 size, RHI::BufferUsage usage, std::span<const u32> words) {
			RHI::BufferDesc desc;
			desc.size = size;
			desc.usage = RHI::BufferUsage::Storage | RHI::BufferUsage::TransferSrc | RHI::BufferUsage::TransferDst | usage;
			RHI::BufferHandle buffer = _device->CreateBufferResource(desc);
			_device->UploadBuffer(buffer, {reinterpret_cast<const u8*>(words.data()), words.size_bytes()});
			return buffer;
		}

		Vector<u32> Read(RHI::BufferHandle buffer, u64 size) {
			Vector<u32> words{GetMemoryResource(MemTag::Graphics)};
			words.assign(size / 4, 0);
			_device->ReadbackBuffer(buffer, {reinterpret_cast<u8*>(words.data()), static_cast<size_t>(size)});
			return words;
		}

		void Flush() {
			for (int i = 0; i < 2; ++i) {
				_device->BeginFrame();
				_device->EndFrame();
			}
			_device->WaitIdle();
		}
	};

	class EngineShaderSplitFixture : public ::testing::Test {
	protected:
		std::filesystem::path _root;
		std::filesystem::path _engineAssets;

		void SetUp() override {
			_engineAssets = RepoDir("EngineAssets");
			if (_engineAssets.empty()) {
				GTEST_SKIP() << "EngineAssets not found";
			}
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() /
					("shalltear_split_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			std::filesystem::create_directories(_root);
			FileSystem::Mount("project", Path(_root.generic_string()));
			FileSystem::Mount("engine", Path(_engineAssets.generic_string()));
			AssetDatabase::Initialize();
		}

		void TearDown() override {
			if (_root.empty()) {
				return;
			}
			AssetDatabase::Terminate();
			FileSystem::Unmount("engine");
			FileSystem::Unmount("project");
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}
	};

} // namespace

TEST_F(DeviceAddressAccessFixture, KernelLoadsAndStoresWholeRecords) {
	const std::filesystem::path source = RepoDir(STRUCT_FIXTURE);
	ShaderAsset kernel;
	if (source.empty() || !kernel.Import(Path(source.generic_string()))) {
		GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
	}
	ASSERT_EQ(kernel.pushConstantSize, sizeof(RecordPush));
	const Vector<u8>& spirv = kernel.variants[SHADER_BASE_VARIANT].computeCode;
	RHI::ComputePipelineDesc pipelineDesc;
	pipelineDesc.code = {spirv.data(), spirv.size()};
	pipelineDesc.bindings = {kernel.bindings.data(), kernel.bindings.size()};
	pipelineDesc.pushConstantSize = kernel.pushConstantSize;
	pipelineDesc.debugName = "ComputeStructFixture";
	RHI::PipelineHandle pipeline = _device->CreateComputePipeline(pipelineDesc);
	EXPECT_TRUE(pipeline.IsValid());

	constexpr u64 RECORD_BYTES = static_cast<u64>(RECORD_COUNT) * RECORD_WORDS * 4;
	Vector<u32> recordWords{GetMemoryResource(MemTag::Graphics)};
	for (u32 record = 0; record < RECORD_COUNT; ++record) {
		for (u32 word = 0; word < RECORD_WORDS; ++word) {
			recordWords.push_back(RecordWord(record, word));
		}
	}
	Vector<u32> sentinels{GetMemoryResource(MemTag::Graphics)};
	sentinels.assign(RECORD_BYTES / 4, SENTINEL_WORD);
	Vector<u32> zeros{GetMemoryResource(MemTag::Graphics)};
	zeros.assign(RECORD_BYTES / 2, 0);
	RHI::BufferHandle records = MakeBuffer(RECORD_BYTES, RHI::BufferUsage::DeviceAddress, recordWords);
	RHI::BufferHandle target = MakeBuffer(RECORD_BYTES, RHI::BufferUsage::DeviceAddress, sentinels);
	RHI::BufferHandle values = MakeBuffer(RECORD_BYTES * 2, RHI::BufferUsage::None, zeros);

	RHI::CommandList* cmd = _device->BeginFrame();
	cmd->TransitionBuffer(values, RHI::ResourceState::UnorderedAccess);
	cmd->TransitionBuffer(records, RHI::ResourceState::UnorderedAccess);
	cmd->TransitionBuffer(target, RHI::ResourceState::UnorderedAccess);
	cmd->SetPipeline(pipeline);
	cmd->BindTransientSet(0, _device->CreateTransientSet(pipeline, 0)
								 .WriteStorageBuffer(0, values, 0, RECORD_BYTES * 2)
								 .WriteStorageBuffer(1, records, 0, RECORD_BYTES)
								 .Commit());
	const RecordPush push{_device->GetBufferDeviceAddress(records), _device->GetBufferDeviceAddress(target), RECORD_COUNT, 0};
	cmd->PushConstants({reinterpret_cast<const u8*>(&push), sizeof(push)});
	cmd->Dispatch((RECORD_COUNT + 63) / 64);
	_device->EndFrame();
	_device->WaitIdle();

	const Vector<u32> written = Read(values, RECORD_BYTES * 2);
	const Vector<u32> stored = Read(target, RECORD_BYTES);
	u32 wrongLoaded = 0;
	u32 wrongBound = 0;
	u32 wrongStored = 0;
	for (u32 record = 0; record < RECORD_COUNT; ++record) {
		for (u32 word = 0; word < RECORD_WORDS; ++word) {
			const u32 expected = SerializedWord(record, word);
			wrongLoaded += written[record * RECORD_WORDS * 2 + word] == expected ? 0u : 1u;
			wrongBound += written[record * RECORD_WORDS * 2 + RECORD_WORDS + word] == expected ? 0u : 1u;
			wrongStored += stored[record * RECORD_WORDS + word] == RecordWord(record, word) ? 0u : 1u;
		}
	}
	EXPECT_EQ(wrongLoaded, 0u) << written[0];
	EXPECT_EQ(wrongBound, 0u) << written[RECORD_WORDS];
	EXPECT_EQ(wrongStored, 0u) << stored[0];

	_device->DestroyResource(pipeline);
	_device->DestroyResource(records);
	_device->DestroyResource(target);
	_device->DestroyResource(values);
	Flush();
}

TEST(DeviceAddressAccessTest, FixtureKernelAccessesMembersOnly) {
	const std::filesystem::path source = RepoDir(STRUCT_FIXTURE);
	if (source.empty()) {
		GTEST_SKIP() << "fixture shader unavailable";
	}
	if (AssetDatabase::GetDefaultShaderTarget() == ShaderTarget::Spirv) {
		ShaderAsset kernel;
		if (!kernel.Import(Path(source.generic_string()))) {
			GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
		}
		const AddressAccesses counts = CountAddressAccesses(kernel.variants[SHADER_BASE_VARIANT].computeCode);
		EXPECT_EQ(counts.whole, 0u);
		EXPECT_GT(counts.loads, 0u);
		EXPECT_GT(counts.stores, 0u);
		return;
	}
	const std::filesystem::path engineAssets = RepoDir("EngineAssets");
	const std::filesystem::path tempDir =
		std::filesystem::temp_directory_path() / "shalltear_device_address_access_test";
	std::error_code ec;
	std::filesystem::remove_all(tempDir, ec);
	std::filesystem::create_directories(tempDir, ec);
	const std::filesystem::path tempSource = tempDir / source.filename();
	std::filesystem::copy_file(source, tempSource, std::filesystem::copy_options::overwrite_existing, ec);
	FileSystem::Mount("project", Path(tempDir.generic_string()));
	if (!engineAssets.empty()) {
		FileSystem::Mount("engine", Path(engineAssets.generic_string()));
	}
	AssetDatabase::Initialize();
	Asset* loaded = AssetDatabase::LoadAsset(Path("project://" + source.filename().generic_string()));
	Asset* spirv = loaded ? AssetDatabase::ImportForShaderTarget(loaded->assetId, ShaderTarget::Spirv) : nullptr;
	if (!spirv) {
		if (loaded) {
			AssetDatabase::UnloadAsset(loaded);
		}
		AssetDatabase::Terminate();
		if (!engineAssets.empty()) {
			FileSystem::Unmount("engine");
		}
		FileSystem::Unmount("project");
		std::filesystem::remove_all(tempDir, ec);
		GTEST_SKIP() << "dxcompiler unavailable";
	}
	const auto* kernel = static_cast<const ShaderAsset*>(spirv);
	const AddressAccesses counts = CountAddressAccesses(kernel->variants[SHADER_BASE_VARIANT].computeCode);
	EXPECT_EQ(counts.whole, 0u);
	EXPECT_GT(counts.loads, 0u);
	EXPECT_GT(counts.stores, 0u);
	Delete(spirv);
	AssetDatabase::UnloadAsset(loaded);
	AssetDatabase::Terminate();
	if (!engineAssets.empty()) {
		FileSystem::Unmount("engine");
	}
	FileSystem::Unmount("project");
	std::filesystem::remove_all(tempDir, ec);
}

TEST_F(EngineShaderSplitFixture, EngineShadersAccessMembersOnly) {
	if (!TestPlatform::CompilesShaders()) {
		GTEST_SKIP() << "no shader compiler on this platform";
	}
	u32 shaders = 0;
	u32 uiLoads = 0;
	std::error_code ec;
	const std::filesystem::path root = _engineAssets / "Shaders";
	for (const auto& entry : std::filesystem::recursive_directory_iterator(root, ec)) {
		if (entry.path().extension() != ".hlsl") {
			continue;
		}
		const str relative = entry.path().lexically_relative(root).generic_string();
		Asset* asset = AssetDatabase::LoadAsset(Path("engine://Shaders/" + relative));
		if (!asset && shaders == 0) {
			GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
		}
		ASSERT_NE(asset, nullptr) << relative;
		ShaderAsset* loaded = static_cast<ShaderAsset*>(asset);
		Asset* spirvOwned = loaded->target == ShaderTarget::Spirv
								? nullptr
								: AssetDatabase::ImportForShaderTarget(loaded->assetId, ShaderTarget::Spirv);
		ASSERT_TRUE(loaded->target == ShaderTarget::Spirv || spirvOwned != nullptr) << relative;
		ShaderAsset* shader = spirvOwned ? static_cast<ShaderAsset*>(spirvOwned) : loaded;
		for (size_t index = 0; index < shader->keywords.size(); ++index) {
			const str keyword = shader->keywords[index];
			shader->GetOrCompileVariant({&keyword, 1});
		}
		for (const ShaderVariant& variant : shader->variants) {
			for (const Vector<u8>* program : {&variant.vertexCode, &variant.pixelCode, &variant.depthVertexCode, &variant.depthPixelCode,
											  &variant.depthClipPixelCode, &variant.depthValuePixelCode, &variant.computeCode}) {
				const AddressAccesses counts = CountAddressAccesses(*program);
				EXPECT_EQ(counts.whole, 0u) << relative;
				uiLoads += relative == "UI.hlsl" && program == &variant.vertexCode ? counts.loads : 0u;
			}
		}
		if (spirvOwned) {
			Delete(spirvOwned);
		}
		++shaders;
		AssetDatabase::UnloadAsset(asset);
	}
	EXPECT_GE(shaders, 28u);
	EXPECT_GT(uiLoads, 0u);
}

#ifndef SHALLTEAR_SHARED

TEST(DeviceAddressAccessTest, CompilerSplitsInEachMode) {
	if (!ShaderCompiler::IsAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	const std::filesystem::path path = RepoDir(STRUCT_FIXTURE);
	ASSERT_FALSE(path.empty());
	const str source = FileSystem::ReadTextFile(Path(path.generic_string()), MemTag::Asset);
	for (ShaderCompileMode mode : {ShaderCompileMode::Optimized, ShaderCompileMode::Debug, ShaderCompileMode::Unoptimized}) {
		ShaderCompileResult compiled = ShaderCompiler::Compile(source, Path(path.generic_string()), ShaderStageKind::Compute, {}, mode);
		ASSERT_TRUE(compiled.success) << compiled.errors;
		const AddressAccesses counts = CountAddressAccesses(compiled.spirv);
		EXPECT_EQ(counts.whole, 0u) << static_cast<u32>(mode);
		EXPECT_GT(counts.loads, 0u) << static_cast<u32>(mode);
		EXPECT_GT(counts.stores, 0u) << static_cast<u32>(mode);

		const Vector<u8> once = compiled.spirv;
		EXPECT_EQ(SplitDeviceAddressAccesses(compiled.spirv), 0u);
		EXPECT_TRUE(compiled.spirv == once);
	}
}

TEST(DeviceAddressAccessTest, SplitIgnoresMalformedModules) {
	const std::array<u32, 7> truncated{0x07230203, 0x00010600, 0, 100, 0, (0xFFFFu << 16) | 61, 0};
	const std::array<u32, 5> wrongMagic{0x03022307, 0x00010600, 0, 100, 0};
	for (std::span<const u32> words : {std::span<const u32>(truncated), std::span<const u32>(wrongMagic)}) {
		Vector<u8> spirv{GetMemoryResource(MemTag::Asset)};
		spirv.resize(words.size_bytes());
		std::memcpy(spirv.data(), words.data(), spirv.size());
		const Vector<u8> before = spirv;
		EXPECT_EQ(SplitDeviceAddressAccesses(spirv), 0u);
		EXPECT_TRUE(spirv == before);
	}
	Vector<u8> odd{GetMemoryResource(MemTag::Asset)};
	odd.assign(22, 7);
	EXPECT_EQ(SplitDeviceAddressAccesses(odd), 0u);
	EXPECT_EQ(odd.size(), 22u);
}

#endif
