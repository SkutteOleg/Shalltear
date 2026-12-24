#include "TestsPCH.h"

#include "Checkout.h"
#include "DeviceLossHarness.h"
#include "ScopedImportCostThreshold.h"
#include "TestPlatform.h"

#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Graphics/RHICommandList.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"
#include "Shalltear/Core/Graphics/ShaderCompileQueue.h"
#include "Shalltear/Core/Graphics/ShaderTranslators.h"
#include "Shalltear/Editor/CookOps.h"

#include "NodeShaderImporter.h"
#include "Web/WebShaderTranslator.h"

#ifndef SHALLTEAR_SHARED
#include "Graphics/ShaderCompiler.h"
#include "Graphics/SpirvFloatChecks.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <map>
#include <set>
#include <span>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	constexpr u64 PASS_THROUGH_STAMP = 0x7e57000000000001ull;
	constexpr u64 SECOND_STAMP = 0x7e57000000000002ull;
	constexpr std::string_view CookMarker = "@fragment fn shalltearCookMarker() {}";

	char _testOwner = 0;
	std::atomic<u32> _translations{0};

	bool PassThrough(std::span<const u8> spirv, Vector<u8>& outBlob, str&) {
		_translations.fetch_add(1, std::memory_order_relaxed);
		outBlob.assign(spirv.begin(), spirv.end());
		return true;
	}

	bool MarkerTranslation(std::span<const u8>, Vector<u8>& outBlob, str&) {
		outBlob.assign(CookMarker.begin(), CookMarker.end());
		return true;
	}

	class SpirvLayout {
	public:
		explicit SpirvLayout(std::span<const u8> blob) {
			if (blob.size() < 20 || blob.size() % 4 != 0) {
				return;
			}
			std::vector<u32> words(blob.size() / 4);
			std::memcpy(words.data(), blob.data(), blob.size());
			for (size_t at = 5; at < words.size();) {
				const u32 count = words[at] >> 16;
				const u32 op = words[at] & 0xFFFFu;
				if (count == 0 || at + count > words.size()) {
					return;
				}
				const u32* w = words.data() + at;
				if (op >= 20 && op <= 32 && count >= 2) {
					_types[w[1]] = Type{op, std::vector<u32>(w + 2, w + count)};
				} else if (op == 43 && count >= 4) {
					_constants[w[2]] = w[3];
				} else if (op == 59 && count >= 4) {
					_variables.push_back({w[2], w[1], w[3]});
				} else if (op == 71 && count >= 4) {
					_decorations[{w[1], w[2]}] = w[3];
				} else if (op == 71 && count == 3) {
					_decorations[{w[1], w[2]}] = 1;
				} else if (op == 72 && count >= 4) {
					_memberDecorations[{w[1], w[2], w[3]}] = count >= 5 ? w[4] : 1;
				}
				at += count;
			}
		}

		std::vector<u32> PushBlockWords() const {
			std::vector<u32> out;
			for (const Variable& variable : _variables) {
				const bool push = variable.storage == 9;
				const bool block = variable.storage == 2 && Decoration(variable.id, 34) == 3 && Decoration(variable.id, 33) == 0 &&
								   _decorations.contains({variable.id, 34});
				if (!push && !block) {
					continue;
				}
				const auto pointer = _types.find(variable.type);
				if (pointer != _types.end() && pointer->second.operands.size() >= 2) {
					Walk(pointer->second.operands[1], 0, 0, false, out);
				}
			}
			std::sort(out.begin(), out.end());
			return out;
		}

		std::set<u32> SpecIds() const {
			std::set<u32> ids;
			for (const auto& [key, value] : _decorations) {
				if (key.second == 1) {
					ids.insert(value);
				}
			}
			return ids;
		}
	private:
		struct Type {
			u32 op = 0;
			std::vector<u32> operands;
		};

		struct Variable {
			u32 id = 0;
			u32 type = 0;
			u32 storage = 0;
		};

		std::unordered_map<u32, Type> _types;
		std::unordered_map<u32, u32> _constants;
		std::vector<Variable> _variables;
		std::map<std::pair<u32, u32>, u32> _decorations;
		std::map<std::tuple<u32, u32, u32>, u32> _memberDecorations;

		u32 Decoration(u32 id, u32 decoration) const {
			const auto found = _decorations.find({id, decoration});
			return found == _decorations.end() ? 0 : found->second;
		}

		u32 MemberDecoration(u32 type, u32 member, u32 decoration) const {
			const auto found = _memberDecorations.find({type, member, decoration});
			return found == _memberDecorations.end() ? 0 : found->second;
		}

		u32 ScalarBytes(u32 typeId) const {
			const auto found = _types.find(typeId);
			if (found == _types.end()) {
				return 4;
			}
			if (found->second.op == 23 && !found->second.operands.empty()) {
				return ScalarBytes(found->second.operands[0]);
			}
			return (found->second.op == 21 || found->second.op == 22) && !found->second.operands.empty() ? found->second.operands[0] / 8 : 4;
		}

		void Walk(u32 typeId, u32 at, u32 matrixStride, bool rowMajor, std::vector<u32>& out) const {
			const auto found = _types.find(typeId);
			if (found == _types.end()) {
				return;
			}
			const Type& type = found->second;
			switch (type.op) {
			case 20:
			case 21:
			case 22:
				for (u32 word = 0; word < std::max(1u, ScalarBytes(typeId) / 4); ++word) {
					out.push_back(at + word * 4);
				}
				break;
			case 23:
				for (u32 index = 0; index < type.operands[1]; ++index) {
					Walk(type.operands[0], at + index * ScalarBytes(type.operands[0]), 0, false, out);
				}
				break;
			case 24: {
				const auto column = _types.find(type.operands[0]);
				const u32 rows = column != _types.end() && column->second.operands.size() >= 2 ? column->second.operands[1] : 0;
				const u32 scalar = column != _types.end() ? column->second.operands[0] : 0;
				const u32 bytes = ScalarBytes(scalar);
				for (u32 c = 0; c < type.operands[1]; ++c) {
					for (u32 r = 0; r < rows; ++r) {
						Walk(scalar, at + (rowMajor ? r * matrixStride + c * bytes : c * matrixStride + r * bytes), 0, false, out);
					}
				}
				break;
			}
			case 28: {
				const auto length = _constants.find(type.operands[1]);
				const u32 stride = Decoration(typeId, 6);
				for (u32 index = 0; length != _constants.end() && index < length->second; ++index) {
					Walk(type.operands[0], at + index * stride, matrixStride, rowMajor, out);
				}
				break;
			}
			case 30:
				for (u32 member = 0; member < type.operands.size(); ++member) {
					Walk(type.operands[member], at + MemberDecoration(typeId, member, 35), MemberDecoration(typeId, member, 7),
						 MemberDecoration(typeId, member, 4) != 0, out);
				}
				break;
			default:
				break;
			}
		}
	};

	std::vector<const Vector<u8>*> Programs(const ShaderVariant& variant) {
		return {&variant.vertexCode, &variant.pixelCode, &variant.depthVertexCode, &variant.depthPixelCode,
				&variant.depthClipPixelCode, &variant.depthValuePixelCode, &variant.computeCode};
	}

	std::vector<std::tuple<u32, u32, u32>> BindingsOutsideTheTable(const ShaderAsset& shader) {
		std::vector<std::tuple<u32, u32, u32>> out;
		for (const RHI::DescriptorBindingDesc& binding : shader.bindings) {
			if (binding.set != RHI::TABLE_SET) {
				out.emplace_back(binding.set, binding.binding, static_cast<u32>(binding.type));
			}
		}
		std::sort(out.begin(), out.end());
		return out;
	}

	str Text(const Vector<u8>& blob) {
		return str(reinterpret_cast<const char*>(blob.data()), blob.size());
	}

	u32 Occurrences(const str& text, std::string_view needle) {
		u32 count = 0;
		for (size_t at = text.find(needle); at != str::npos; at = text.find(needle, at + needle.size())) {
			++count;
		}
		return count;
	}

	constexpr u16 OP_TYPE_FLOAT = 22;
	constexpr u16 OP_IS_NAN = 156;
	constexpr u16 OP_IS_INF = 157;

	u32 CountOps(std::span<const u8> blob, u16 op) {
		if (blob.size() < 20 || blob.size() % 4 != 0) {
			return 0;
		}
		std::vector<u32> words(blob.size() / 4);
		std::memcpy(words.data(), blob.data(), blob.size());
		u32 found = 0;
		for (size_t at = 5; at < words.size();) {
			const u32 length = words[at] >> 16;
			if (length == 0) {
				break;
			}
			found += (words[at] & 0xFFFF) == op ? 1u : 0u;
			at += length;
		}
		return found;
	}

	str FixtureText(const char* name) {
		const fs::path fixtures = Checkout::Find("Source/Tests/Fixtures/Graphics");
		return fixtures.empty() ? str() : FileSystem::ReadTextFile(Path((fixtures / name).generic_string()), MemTag::Graphics);
	}

	class ShaderTargetFixture : public ::testing::Test {
	protected:
		DeviceLossTest::ScopedLog _log;
		fs::path _root;
		fs::path _engineAssets;

		void SetUp() override {
			_engineAssets = Checkout::Find("EngineAssets");
			if (_engineAssets.empty()) {
				GTEST_SKIP() << "EngineAssets not found";
			}
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = fs::temp_directory_path() / ("shalltear_target_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			fs::create_directories(_root);
			FileSystem::Mount("project", Path(_root.generic_string()));
			FileSystem::Mount("engine", Path(_engineAssets.generic_string()));
			AssetDatabase::Initialize();
		}

		void TearDown() override {
			WebShaderTranslator::Uninstall();
			ShaderTranslators::UnregisterOwnedBy(&_testOwner);
			if (_root.empty()) {
				return;
			}
			AssetDatabase::Terminate();
			FileSystem::Unmount("engine");
			FileSystem::Unmount("project");
			std::error_code ec;
			fs::remove_all(_root, ec);
		}

		bool UseTint() { return WebShaderTranslator::Install(); }

		void UseTranslator(ShaderTranslators::TranslateFn translate, u64 stamp) {
			ShaderTranslators::UnregisterOwnedBy(&_testOwner);
			ASSERT_TRUE(ShaderTranslators::Register(ShaderTarget::WGSL, translate, stamp, &_testOwner));
		}

		Guid WriteShader(const char* name, std::string_view text) {
			FileSystem::WriteTextFile(Path((_root / name).generic_string()), str(text));
			return AssetDatabase::EnsureAssetIdentity(Path(str("project://") + name));
		}

		std::vector<str> EngineShaders() const {
			std::vector<str> out;
			std::error_code ec;
			const fs::path root = _engineAssets / "Shaders";
			for (const auto& entry : fs::recursive_directory_iterator(root, ec)) {
				if (entry.path().extension() == ".hlsl") {
					out.push_back("engine://Shaders/" + entry.path().lexically_relative(root).generic_string());
				}
			}
			std::sort(out.begin(), out.end());
			return out;
		}

		ShaderAsset* Load(const str& path) {
			Asset* asset = AssetDatabase::LoadAsset(Path(path));
			return asset && asset->GetAssetTypeId() == StringHash("ShaderAsset") ? static_cast<ShaderAsset*>(asset) : nullptr;
		}

		ShaderAsset* ImportWGSL(const Guid& guid) {
			Asset* asset = AssetDatabase::ImportForShaderTarget(guid, ShaderTarget::WGSL);
			return asset && asset->GetAssetTypeId() == StringHash("ShaderAsset") ? static_cast<ShaderAsset*>(asset) : nullptr;
		}
	};

	class PortableShaderTest : public ShaderTargetFixture {};

	class ShaderTranslatorsTest : public ShaderTargetFixture {};

	class ShaderCacheTest : public ShaderTargetFixture {};

	class ShaderTargetCookTest : public ShaderTargetFixture {};

	constexpr std::string_view SmallProgram = "#include \"ShalltearAddress.hlsli\"\n"
											  "struct SmallPush { float4 tint; uint mode; };\n"
											  "SHALLTEAR_PUSH_BLOCK(SmallPush, gSmall)\n"
											  "struct VSOutput { float4 positionCS : SV_Position; };\n"
											  "VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
											  "\tVSOutput output;\n"
											  "\toutput.positionCS = float4(float(vertexId), float(gSmall.mode), 0, 1);\n"
											  "\treturn output;\n"
											  "}\n"
											  "float4 PSMain(VSOutput input) : SV_Target { return gSmall.tint; }\n";

	constexpr std::string_view RawLoadKernel = "#pragma shalltear_kernel\n"
											   "[[vk::binding(0, 0)]] cbuffer Source { uint64_t source; };\n"
											   "[[vk::binding(1, 0)]] RWByteAddressBuffer values;\n"
											   "[numthreads(1, 1, 1)]\n"
											   "void CSMain() {\n"
											   "\tvalues.Store(0, vk::RawBufferLoad<uint>(source, 4));\n"
											   "}\n";

	constexpr std::string_view PushConstantKernel = "#pragma shalltear_kernel\n"
													"struct CountPush { uint count; };\n"
													"[[vk::push_constant]] CountPush push;\n"
													"[[vk::binding(0, 0)]] RWByteAddressBuffer values;\n"
													"[numthreads(1, 1, 1)]\n"
													"void CSMain() {\n"
													"\tvalues.Store(0, push.count);\n"
													"}\n";

	constexpr std::string_view RecordKernel = "#pragma shalltear_kernel\n"
											  "#include \"Shadows.hlsli\"\n"
											  "#include \"Decals.hlsli\"\n"
											  "struct ProbePush { uint64_t source; };\n"
											  "[[vk::push_constant]] ProbePush probe;\n"
											  "[[vk::binding(0, 2)]] ByteAddressBuffer raw;\n"
											  "[[vk::binding(1, 2)]] RWByteAddressBuffer result;\n"
											  "[numthreads(1, 1, 1)]\n"
											  "void CSMain() {\n"
											  "\tPROBE_TYPE loaded = vk::RawBufferLoad<PROBE_TYPE>(probe.source, 16);\n"
											  "\tPROBE_TYPE read = raw.Load<PROBE_TYPE>(0);\n"
											  "\tresult.Store<PROBE_TYPE>(0, loaded);\n"
											  "\tresult.Store<PROBE_TYPE>(1024, read);\n"
											  "}\n";

	constexpr std::string_view NaNCheckGraph = R"({"_type":"NodeShader","version":1,"nextId":20,"settings":{"target":"unlit"},
"nodes":[
	{"id":10,"def":"Input/Time"},
	{"id":11,"def":"Utility/IsNaN","in":{"In":{"from":[10,"Time"]}}},
	{"id":12,"def":"Utility/IsInfinite","in":{"In":{"from":[10,"Sine Time"]}}},
	{"id":13,"def":"Utility/Branch","in":{"Predicate":{"from":[11,"Out"]},"True":{"value":[1,0,0,1]},"False":{"value":[0,1,0,1]}}},
	{"id":14,"def":"Utility/Branch","in":{"Predicate":{"from":[12,"Out"]},"True":{"value":[0,0,1,1]},"False":{"from":[13,"Out"]}}}
],
"contexts":[
	{"id":2,"def":"Context/Fragment","blocks":[{"id":3,"def":"Block/BaseColor","in":{"Value":{"from":[14,"Out"]}}},{"id":4,"def":"Block/Alpha"}]},
	{"id":5,"def":"Context/Vertex","blocks":[]}
],
"groups":[],"notes":[]})";

	constexpr std::string_view WideNaNKernel = "#pragma shalltear_kernel\n"
											   "#include \"ShalltearAddress.hlsli\"\n"
											   "SHALLTEAR_RW_BUFFER(values, 0, 0)\n"
											   "[numthreads(1, 1, 1)]\n"
											   "void CSMain() {\n"
											   "\tdouble wide = asdouble(values.Load(0), values.Load(4));\n"
											   "\tvalues.Store(8, isnan(wide) ? 1u : 0u);\n"
											   "}\n";

} // namespace

TEST_F(PortableShaderTest, EngineShadersImportForBothTargets) {
	if (!UseTint()) {
		GTEST_SKIP() << "Tint not found (python Scripts/fetch_prebuilt.py --web)";
	}
	u32 shaders = 0;
	for (const str& path : EngineShaders()) {
		ShaderAsset* spirv = Load(path);
		if (!spirv && shaders == 0) {
			GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
		}
		ASSERT_NE(spirv, nullptr) << path;
		ShaderAsset* wgsl = ImportWGSL(spirv->assetId);
		ASSERT_NE(wgsl, nullptr) << path << "\n"
								 << _log.Delivered().Joined();
		EXPECT_EQ(wgsl->target, ShaderTarget::WGSL) << path;
		EXPECT_EQ(BindingsOutsideTheTable(*wgsl), BindingsOutsideTheTable(*spirv)) << path;
		EXPECT_EQ(wgsl->pushConstantSize, spirv->pushConstantSize) << path;
		for (const str& keyword : wgsl->keywords) {
			if (spirv->GetOrCompileVariant({&keyword, 1}) != SHADER_BASE_VARIANT) {
				EXPECT_NE(wgsl->GetOrCompileVariant({&keyword, 1}), SHADER_BASE_VARIANT) << path << " " << keyword;
			}
		}
		for (const ShaderVariant& variant : wgsl->variants) {
			const std::vector<const Vector<u8>*> programs = Programs(variant);
			for (size_t index = 0; index < programs.size(); ++index) {
				if (programs[index]->empty()) {
					continue;
				}
				const str text = Text(*programs[index]);
				const std::string_view entry = index == 0 || index == 2 ? "@vertex" : index == 6 ? "@compute"
																								 : "@fragment";
				EXPECT_NE(text.find(entry), str::npos) << path << " program " << index;
				EXPECT_EQ(text.find("immediate"), str::npos) << path << " program " << index;
			}
		}
		Delete(wgsl);
		AssetDatabase::UnloadAsset(spirv);
		++shaders;
	}
	EXPECT_GE(shaders, 28u);
}

TEST_F(PortableShaderTest, BlockOffsetsMatchBetweenTargets) {
	if (!TestPlatform::CompilesShaders()) {
		GTEST_SKIP() << "no shader compiler on this platform";
	}
	UseTranslator(&PassThrough, PASS_THROUGH_STAMP);
	u32 blocks = 0;
	u32 shaders = 0;
	for (const str& path : EngineShaders()) {
		ShaderAsset* loaded = Load(path);
		if (!loaded && shaders == 0) {
			GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
		}
		ASSERT_NE(loaded, nullptr) << path;
		Asset* spirvOwned = loaded->target == ShaderTarget::Spirv ? nullptr
																  : AssetDatabase::ImportForShaderTarget(loaded->assetId, ShaderTarget::Spirv);
		ShaderAsset* spirv = spirvOwned ? static_cast<ShaderAsset*>(spirvOwned) : loaded;
		ASSERT_NE(spirv, nullptr) << path << "\n"
								  << _log.Delivered().Joined();
		ShaderAsset* wgsl = ImportWGSL(loaded->assetId);
		ASSERT_NE(wgsl, nullptr) << path << "\n"
								 << _log.Delivered().Joined();
		const std::vector<const Vector<u8>*> vulkan = Programs(spirv->variants[SHADER_BASE_VARIANT]);
		const std::vector<const Vector<u8>*> web = Programs(wgsl->variants[SHADER_BASE_VARIANT]);
		for (size_t index = 0; index < vulkan.size(); ++index) {
			ASSERT_EQ(vulkan[index]->empty(), web[index]->empty()) << path << " program " << index;
			if (vulkan[index]->empty()) {
				continue;
			}
			const std::vector<u32> pushed = SpirvLayout({vulkan[index]->data(), vulkan[index]->size()}).PushBlockWords();
			const std::vector<u32> bound = SpirvLayout({web[index]->data(), web[index]->size()}).PushBlockWords();
			if (!pushed.empty()) {
				EXPECT_EQ(pushed, bound) << path << " program " << index;
				++blocks;
			}
		}
		Delete(wgsl);
		if (spirvOwned) {
			Delete(spirvOwned);
		}
		AssetDatabase::UnloadAsset(loaded);
		++shaders;
	}
	EXPECT_GE(blocks, 40u);
}

TEST_F(PortableShaderTest, RecordLoadsMatchBetweenTargets) {
	if (!TestPlatform::CompilesShaders()) {
		GTEST_SKIP() << "no shader compiler on this platform";
	}
	RHI::DeviceDesc desc;
	desc.headless = true;
	RHI::Device* device = RHI::Device::Create(desc);
	if (!device) {
		GTEST_SKIP() << "no Vulkan ICD available";
	}
	constexpr u32 WINDOW = 1024;
	Vector<u32> pattern{GetMemoryResource(MemTag::Graphics)};
	for (u32 word = 0; word < WINDOW / 4; ++word) {
		pattern.push_back(0x3F800000u + word * 7u);
	}
	Vector<u32> zeros{GetMemoryResource(MemTag::Graphics)};
	zeros.assign(WINDOW / 2, 0u);
	u32 compared = 0;
	for (const char* type : {"ShalltearVertex", "ShalltearPerDraw", "ShalltearDrawHeader", "ShalltearLight", "ShalltearLightCookie",
							 "ShalltearShadowMap", "ShalltearDecal"}) {
		const str name = str(type) + ".hlsl";
		const str text = "#define PROBE_TYPE " + str(type) + "\n" + str(RecordKernel);
		FileSystem::WriteTextFile(Path((_root / name.c_str()).generic_string()), text);
		ShaderAsset kernel;
		if (!kernel.Import(Path((_root / name.c_str()).generic_string()))) {
			ADD_FAILURE() << type << " didn't compile\n"
						  << _log.Delivered().Joined();
			continue;
		}
		RHI::ComputePipelineDesc pipelineDesc;
		const Vector<u8>& code = kernel.variants[SHADER_BASE_VARIANT].computeCode;
		pipelineDesc.code = {code.data(), code.size()};
		pipelineDesc.bindings = {kernel.bindings.data(), kernel.bindings.size()};
		pipelineDesc.pushConstantSize = kernel.pushConstantSize;
		pipelineDesc.debugName = "RecordProbe";
		RHI::PipelineHandle pipeline = device->CreateComputePipeline(pipelineDesc);
		ASSERT_TRUE(pipeline.IsValid()) << type << "\n"
										<< _log.Delivered().Joined();

		auto make = [&](u64 size, RHI::BufferUsage usage, std::span<const u32> words) {
			RHI::BufferDesc bufferDesc;
			bufferDesc.size = size;
			bufferDesc.usage = RHI::BufferUsage::Storage | RHI::BufferUsage::TransferSrc | RHI::BufferUsage::TransferDst | usage;
			RHI::BufferHandle buffer = device->CreateBufferResource(bufferDesc);
			device->UploadBuffer(buffer, {reinterpret_cast<const u8*>(words.data()), words.size_bytes()});
			return buffer;
		};
		RHI::BufferHandle source = make(WINDOW, RHI::BufferUsage::DeviceAddress, pattern);
		RHI::BufferHandle raw = make(WINDOW, RHI::BufferUsage::None, pattern);
		RHI::BufferHandle result = make(WINDOW * 2, RHI::BufferUsage::None, zeros);

		RHI::CommandList* cmd = device->BeginFrame();
		cmd->TransitionBuffer(source, RHI::ResourceState::UnorderedAccess);
		cmd->TransitionBuffer(raw, RHI::ResourceState::UnorderedAccess);
		cmd->TransitionBuffer(result, RHI::ResourceState::UnorderedAccess);
		cmd->SetPipeline(pipeline);
		cmd->BindTransientSet(
			2, device->CreateTransientSet(pipeline, 2).WriteStorageBuffer(0, raw, 0, WINDOW).WriteStorageBuffer(1, result, 0, WINDOW * 2).Commit());
		const u64 address = device->GetBufferDeviceAddress(source);
		cmd->PushConstants({reinterpret_cast<const u8*>(&address), sizeof(address)});
		cmd->Dispatch(1);
		device->EndFrame();
		device->WaitIdle();

		Vector<u32> words{GetMemoryResource(MemTag::Graphics)};
		words.assign(WINDOW / 2, 0u);
		device->ReadbackBuffer(result, {reinterpret_cast<u8*>(words.data()), static_cast<size_t>(WINDOW * 2)});
		u32 written = 0;
		for (u32 word = 0; word < WINDOW / 4; ++word) {
			EXPECT_EQ(words[word], words[WINDOW / 4 + word]) << type << " word " << word;
			written += words[word] != 0u ? 1u : 0u;
		}
		EXPECT_GT(written, 0u) << type << "\n"
							   << _log.Delivered().Joined();
		compared += written > 0 ? 1u : 0u;
		device->DestroyResource(pipeline);
		device->DestroyResource(source);
		device->DestroyResource(raw);
		device->DestroyResource(result);
	}
	for (int i = 0; i < 2; ++i) {
		device->BeginFrame();
		device->EndFrame();
	}
	device->WaitIdle();
	RHI::Device::Destroy(device);
	EXPECT_EQ(compared, 7u);
}

TEST_F(PortableShaderTest, RawLoadFailsWGSLImportWithFix) {
	if (!UseTint()) {
		GTEST_SKIP() << "Tint not found (python Scripts/fetch_prebuilt.py --web)";
	}
	const Guid guid = WriteShader("RawLoad.hlsl", RawLoadKernel);
	ASSERT_TRUE(guid.IsValid());
	ShaderAsset* spirv = Load("project://RawLoad.hlsl");
	if (!spirv) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	EXPECT_TRUE(spirv->IsKernel());
	EXPECT_EQ(ImportWGSL(guid), nullptr);
	const str said = _log.Delivered().Joined();
	EXPECT_NE(said.find("RawLoad.hlsl' uses a form the Web target can't translate ("), str::npos) << said;
	EXPECT_NE(said.find("Fix: use SHALLTEAR_LOAD/SHALLTEAR_PUSH_BLOCK/SHALLTEAR_RW_BUFFER from ShalltearAddress.hlsli."), str::npos) << said;
}

TEST_F(PortableShaderTest, PushConstantFailsTheWGSLImport) {
	UseTranslator(&PassThrough, PASS_THROUGH_STAMP);
	const Guid guid = WriteShader("Pushed.hlsl", PushConstantKernel);
	ASSERT_TRUE(guid.IsValid());
	ShaderAsset* spirv = Load("project://Pushed.hlsl");
	if (!spirv) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	EXPECT_EQ(spirv->pushConstantSize, 4u);
	EXPECT_EQ(ImportWGSL(guid), nullptr);
	const str said = _log.Delivered().Joined();
	EXPECT_NE(said.find("Pushed.hlsl' uses a form the Web target can't translate (a [[vk::push_constant]] block)."), str::npos) << said;
}

TEST_F(PortableShaderTest, StagePastABrowsersRoomWarns) {
	UseTranslator(&PassThrough, PASS_THROUGH_STAMP);
	for (const u32 pairs : {16u, 17u}) {
		str declared;
		str sum;
		for (u32 i = 0; i < pairs; ++i) {
			declared += std::format("[[vk::binding({0}, 0)]] Texture2D ramp{0};\n[[vk::binding({0}, 2)]] SamplerState ramp{0}Sampler;\n", i);
			sum += std::format("\tsum += ramp{0}.SampleLevel(ramp{0}Sampler, float2(0.5, 0.5), 0.0);\n", i);
		}
		const str name = std::format("Room{}.hlsl", pairs);
		const Guid guid = WriteShader(name.c_str(), declared +
														"float4 VSMain(uint vertexId : SV_VertexID) : SV_Position { return float4(float(vertexId), 0.0, 0.0, 1.0); }\n"
														"float4 PSMain() : SV_Target {\n\tfloat4 sum = 0.0;\n" +
														sum + "\treturn sum;\n}\n");
		if (!Load("project://" + name)) {
			GTEST_SKIP() << "dxcompiler.dll unavailable";
		}
		EXPECT_NE(ImportWGSL(guid), nullptr) << _log.Delivered().Joined();
	}
	const DeviceLossTest::LogSink& said = _log.Delivered();
	EXPECT_EQ(said.Count("Room17.hlsl' reads 17 textures in 1 stage (16 allowed in some browsers)"), 1u) << said.Joined();
	EXPECT_EQ(said.Count("Room17.hlsl' reads 17 samplers in 1 stage (16 allowed in some browsers)"), 1u) << said.Joined();
	EXPECT_EQ(said.Count("allowed in some browsers"), 2u) << said.Joined();
}

TEST_F(PortableShaderTest, SpecializationConstantKeepsItsId) {
	if (!UseTint()) {
		GTEST_SKIP() << "Tint not found (python Scripts/fetch_prebuilt.py --web)";
	}
	ShaderAsset* loaded = Load("engine://Shaders/Lit.hlsl");
	if (!loaded) {
		GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
	}
	Asset* spirvOwned = loaded->target == ShaderTarget::Spirv ? nullptr
															  : AssetDatabase::ImportForShaderTarget(loaded->assetId, ShaderTarget::Spirv);
	ShaderAsset* spirv = spirvOwned ? static_cast<ShaderAsset*>(spirvOwned) : loaded;
	ASSERT_NE(spirv, nullptr) << _log.Delivered().Joined();
	ShaderAsset* wgsl = ImportWGSL(loaded->assetId);
	ASSERT_NE(wgsl, nullptr) << _log.Delivered().Joined();
	std::set<u32> seen;
	const std::vector<const Vector<u8>*> vulkan = Programs(spirv->variants[SHADER_BASE_VARIANT]);
	const std::vector<const Vector<u8>*> web = Programs(wgsl->variants[SHADER_BASE_VARIANT]);
	for (size_t index = 0; index < vulkan.size(); ++index) {
		if (vulkan[index]->empty()) {
			continue;
		}
		const str text = Text(*web[index]);
		for (u32 id : SpirvLayout({vulkan[index]->data(), vulkan[index]->size()}).SpecIds()) {
			EXPECT_NE(text.find(std::format("@id({}) override", id)), str::npos) << "program " << index << " id " << id;
			seen.insert(id);
		}
	}
	EXPECT_TRUE(seen.contains(SHADER_LOD_FADE_CONSTANT_ID));
	EXPECT_TRUE(seen.contains(SHADER_SHADOW_MOMENTS_CONSTANT_ID));
	EXPECT_TRUE(seen.contains(SHADER_SHADOW_PCF_TAPS_CONSTANT_ID));
	Delete(wgsl);
	if (spirvOwned) {
		Delete(spirvOwned);
	}
}

TEST_F(PortableShaderTest, KernelBuffersBecomeBases) {
	if (!UseTint()) {
		GTEST_SKIP() << "Tint not found (python Scripts/fetch_prebuilt.py --web)";
	}
	ShaderAsset* spirv = Load("engine://Shaders/VisualEffects/ParticleReset.hlsl");
	if (!spirv) {
		GTEST_SKIP() << "dxcompiler.dll unavailable and shader cache cold";
	}
	ASSERT_TRUE(spirv->IsKernel());
	ShaderAsset* wgsl = ImportWGSL(spirv->assetId);
	ASSERT_NE(wgsl, nullptr) << _log.Delivered().Joined();
	EXPECT_EQ(BindingsOutsideTheTable(*wgsl), BindingsOutsideTheTable(*spirv));
	EXPECT_EQ(wgsl->pushConstantSize, spirv->pushConstantSize);
	const str text = Text(wgsl->variants[SHADER_BASE_VARIANT].computeCode);
	EXPECT_NE(text.find("@group(3u) @binding(1u) var<storage, read_write>"), str::npos) << text;
	EXPECT_NE(text.find("@group(3u) @binding(2u) var<uniform>"), str::npos) << text;
	u32 used = 0;
	for (size_t at = text.find("var<storage"); at != str::npos; at = text.find("var<storage", at + 1)) {
		const size_t nameBegin = text.find("> ", at) + 2;
		const size_t nameEnd = text.find(" :", nameBegin);
		const str name = text.substr(nameBegin, nameEnd - nameBegin);
		const size_t lineBegin = text.rfind('\n', at);
		const str line = text.substr(lineBegin == str::npos ? 0 : lineBegin + 1, nameEnd - (lineBegin == str::npos ? 0 : lineBegin + 1));
		const bool heap = line.find("@group(3u) @binding(1u)") != str::npos;
		if (Occurrences(text, name + ".") + Occurrences(text, name + "[") + Occurrences(text, "&" + name) > 0) {
			++used;
			EXPECT_TRUE(heap) << name;
		}
	}
	EXPECT_EQ(used, 1u) << text;
	Delete(wgsl);
}

TEST_F(PortableShaderTest, NodeShaderImportsForWGSL) {
	if (!UseTint()) {
		GTEST_SKIP() << "Tint not found (python Scripts/fetch_prebuilt.py --web)";
	}
	const Guid guid = WriteShader("Graph.slshader", NodeShaderImporter::TemplateDocument(0));
	ASSERT_TRUE(guid.IsValid());
	ShaderAsset* spirv = Load("project://Graph.slshader");
	if (!spirv) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	ShaderAsset* wgsl = ImportWGSL(guid);
	ASSERT_NE(wgsl, nullptr) << _log.Delivered().Joined();
	EXPECT_EQ(wgsl->target, ShaderTarget::WGSL);
	EXPECT_NE(Text(wgsl->variants[SHADER_BASE_VARIANT].pixelCode).find("@fragment"), str::npos);
	EXPECT_EQ(BindingsOutsideTheTable(*wgsl), BindingsOutsideTheTable(*spirv));
	Delete(wgsl);
}

TEST_F(PortableShaderTest, NaNChecksReachTranslatorAsBits) {
	if (!TestPlatform::CompilesShaders()) {
		GTEST_SKIP() << "no shader compiler on this platform";
	}
	UseTranslator(&PassThrough, PASS_THROUGH_STAMP);
	const Guid guid = WriteShader("Checks.hlsl", FixtureText("FloatCheckFixture.hlsl"));
	ASSERT_TRUE(guid.IsValid());
	ShaderAsset* spirv = Load("project://Checks.hlsl");
	if (!spirv) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	const Vector<u8>& vulkan = spirv->variants[SHADER_BASE_VARIANT].computeCode;
	EXPECT_GT(CountOps({vulkan.data(), vulkan.size()}, OP_IS_NAN), 0u);
	EXPECT_GT(CountOps({vulkan.data(), vulkan.size()}, OP_IS_INF), 0u);
	ShaderAsset* wgsl = ImportWGSL(guid);
	ASSERT_NE(wgsl, nullptr) << _log.Delivered().Joined();
	const Vector<u8>& given = wgsl->variants[SHADER_BASE_VARIANT].computeCode;
	EXPECT_EQ(CountOps({given.data(), given.size()}, OP_IS_NAN), 0u);
	EXPECT_EQ(CountOps({given.data(), given.size()}, OP_IS_INF), 0u);
	EXPECT_GT(CountOps({given.data(), given.size()}, OP_TYPE_FLOAT), 0u);
	Delete(wgsl);
}

TEST_F(PortableShaderTest, NaNChecksTranslateForWeb) {
	if (!UseTint()) {
		GTEST_SKIP() << "Tint not found (python Scripts/fetch_prebuilt.py --web)";
	}
	const Guid guid = WriteShader("Checks.hlsl", FixtureText("FloatCheckFixture.hlsl"));
	ASSERT_TRUE(guid.IsValid());
	ShaderAsset* spirv = Load("project://Checks.hlsl");
	if (!spirv) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	ShaderAsset* wgsl = ImportWGSL(guid);
	ASSERT_NE(wgsl, nullptr) << _log.Delivered().Joined();
	const str text = Text(wgsl->variants[SHADER_BASE_VARIANT].computeCode);
	EXPECT_NE(text.find("@compute"), str::npos) << text;
	EXPECT_NE(text.find("2139095040u"), str::npos) << text;
	Delete(wgsl);
}

TEST_F(PortableShaderTest, NaNNodesTranslateForWeb) {
	if (!UseTint()) {
		GTEST_SKIP() << "Tint not found (python Scripts/fetch_prebuilt.py --web)";
	}
	const Guid guid = WriteShader("Checks.slshader", NaNCheckGraph);
	ASSERT_TRUE(guid.IsValid());
	ShaderAsset* spirv = Load("project://Checks.slshader");
	if (!spirv) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	const Vector<u8>& vulkan = spirv->variants[SHADER_BASE_VARIANT].pixelCode;
	EXPECT_GT(CountOps({vulkan.data(), vulkan.size()}, OP_IS_NAN), 0u);
	ShaderAsset* wgsl = ImportWGSL(guid);
	ASSERT_NE(wgsl, nullptr) << _log.Delivered().Joined();
	EXPECT_NE(Text(wgsl->variants[SHADER_BASE_VARIANT].pixelCode).find("@fragment"), str::npos);
	Delete(wgsl);
}

TEST_F(ShaderTranslatorsTest, UnregisterOwnedBySweeps) {
	const char other = 0;
	EXPECT_FALSE(ShaderTranslators::IsRegistered(ShaderTarget::WGSL));
	EXPECT_FALSE(ShaderTranslators::Register(ShaderTarget::Spirv, &PassThrough, PASS_THROUGH_STAMP, &_testOwner));
	EXPECT_FALSE(ShaderTranslators::Register(ShaderTarget::WGSL, nullptr, PASS_THROUGH_STAMP, &_testOwner));
	EXPECT_TRUE(ShaderTranslators::Register(ShaderTarget::WGSL, &PassThrough, PASS_THROUGH_STAMP, &_testOwner));
	EXPECT_TRUE(ShaderTranslators::IsRegistered(ShaderTarget::WGSL));
	EXPECT_FALSE(ShaderTranslators::Register(ShaderTarget::WGSL, &MarkerTranslation, SECOND_STAMP, &other));
	EXPECT_EQ(ShaderTranslators::UnregisterOwnedBy(&other), 0u);
	EXPECT_TRUE(ShaderTranslators::IsRegistered(ShaderTarget::WGSL));
	EXPECT_EQ(ShaderTranslators::UnregisterOwnedBy(&_testOwner), 1u);
	EXPECT_FALSE(ShaderTranslators::IsRegistered(ShaderTarget::WGSL));
	EXPECT_FALSE(ShaderTranslators::IsRegistered(ShaderTarget::Spirv));
}

TEST_F(ShaderTranslatorsTest, MissingTranslatorFailsWithTheFetchCommand) {
	ASSERT_FALSE(ShaderTranslators::IsRegistered(ShaderTarget::WGSL));
	const Guid guid = WriteShader("Small.hlsl", SmallProgram);
	ASSERT_TRUE(guid.IsValid());
	if (!Load("project://Small.hlsl")) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	EXPECT_EQ(ImportWGSL(guid), nullptr);
	const str said = _log.Delivered().Joined();
	EXPECT_NE(said.find("Small.hlsl': no translator is registered for WGSL shaders.\n"
						"Fix: python Scripts/fetch_prebuilt.py --web"),
			  str::npos)
		<< said;
}

TEST_F(ShaderCacheTest, TargetIsPartOfTheKey) {
	UseTranslator(&PassThrough, PASS_THROUGH_STAMP);
	ScopedImportCostThreshold uncached{ScopedImportCostThreshold::CACHE_NOTHING};
	const Guid guid = WriteShader("Small.hlsl", SmallProgram);
	ASSERT_TRUE(guid.IsValid());
	auto compiles = [] { return ShaderCompileQueue::GetStats().compilesElsewhere; };
	const u64 cold = compiles();
	ShaderAsset* spirv = Load("project://Small.hlsl");
	if (!spirv) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	EXPECT_EQ(compiles() - cold, 2u);
	AssetDatabase::UnloadAsset(spirv);

	const u32 translatedBefore = _translations.load();
	u64 before = compiles();
	ShaderAsset* wgsl = ImportWGSL(guid);
	ASSERT_NE(wgsl, nullptr) << _log.Delivered().Joined();
	Delete(wgsl);
	EXPECT_EQ(compiles() - before, 2u);
	EXPECT_EQ(_translations.load() - translatedBefore, 2u);

	before = compiles();
	wgsl = ImportWGSL(guid);
	ASSERT_NE(wgsl, nullptr) << _log.Delivered().Joined();
	Delete(wgsl);
	EXPECT_EQ(compiles() - before, 0u);
	EXPECT_EQ(_translations.load() - translatedBefore, 2u);

	UseTranslator(&PassThrough, SECOND_STAMP);
	before = compiles();
	wgsl = ImportWGSL(guid);
	ASSERT_NE(wgsl, nullptr) << _log.Delivered().Joined();
	Delete(wgsl);
	EXPECT_EQ(compiles() - before, 0u);
	EXPECT_EQ(_translations.load() - translatedBefore, 4u);

	before = compiles();
	spirv = Load("project://Small.hlsl");
	ASSERT_NE(spirv, nullptr);
	EXPECT_EQ(compiles() - before, 0u);
	EXPECT_EQ(_translations.load() - translatedBefore, 4u);
}

TEST_F(ShaderCacheTest, StampKeysTheImportArtifact) {
	UseTranslator(&PassThrough, PASS_THROUGH_STAMP);
	ScopedImportCostThreshold cached{ScopedImportCostThreshold::CACHE_EVERYTHING};
	const Guid guid = WriteShader("Small.hlsl", SmallProgram);
	ASSERT_TRUE(guid.IsValid());
	if (!Load("project://Small.hlsl")) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	const u32 before = _translations.load();
	ShaderAsset* wgsl = ImportWGSL(guid);
	ASSERT_NE(wgsl, nullptr) << _log.Delivered().Joined();
	Delete(wgsl);
	EXPECT_EQ(_translations.load() - before, 2u);
	wgsl = ImportWGSL(guid);
	ASSERT_NE(wgsl, nullptr) << _log.Delivered().Joined();
	Delete(wgsl);
	EXPECT_EQ(_translations.load() - before, 2u);

	UseTranslator(&MarkerTranslation, SECOND_STAMP);
	wgsl = ImportWGSL(guid);
	ASSERT_NE(wgsl, nullptr) << _log.Delivered().Joined();
	EXPECT_EQ(Text(wgsl->variants[SHADER_BASE_VARIANT].vertexCode), str(CookMarker));
	Delete(wgsl);
}

TEST_F(ShaderTargetCookTest, CookAsksTheTargetsShaders) {
	UseTranslator(&MarkerTranslation, SECOND_STAMP);
	const Guid guid = WriteShader("Small.hlsl", SmallProgram);
	ASSERT_TRUE(guid.IsValid());
	ShaderAsset* spirv = Load("project://Small.hlsl");
	if (!spirv) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	const Vector<u8> desktop = spirv->variants[SHADER_BASE_VARIANT].vertexCode;
	ASSERT_GE(desktop.size(), 64u);
	AssetDatabase::UnloadAsset(spirv);

	Vector<Guid> assets{GetMemoryResource(MemTag::Editor)};
	assets.push_back(guid);
	const CookOps::CookClosure closure = CookOps::CookClosure::Of(assets);
	CookOps::PakWriteDesc desc;
	desc.shaderTarget = ShaderTarget::WGSL;
	Vector<u8> package{GetMemoryResource(MemTag::Editor)};
	str error;
	CookOps::CookReport report;
	ASSERT_TRUE(CookOps::CookPackage(closure, desc, package, error, &report)) << error;
	EXPECT_EQ(report.targetAssets, 1u);
	const auto contains = [&](std::span<const u8> needle) {
		return std::search(package.begin(), package.end(), needle.begin(), needle.end()) != package.end();
	};
	EXPECT_TRUE(contains({reinterpret_cast<const u8*>(CookMarker.data()), CookMarker.size()}));
	EXPECT_FALSE(contains({desktop.data() + 20, 44}));

	desc.shaderTarget = AssetDatabase::GetDefaultShaderTarget();
	report = {};
	package.clear();
	ASSERT_TRUE(CookOps::CookPackage(closure, desc, package, error, &report)) << error;
	EXPECT_EQ(report.targetAssets, 0u);
	EXPECT_FALSE(contains({reinterpret_cast<const u8*>(CookMarker.data()), CookMarker.size()}));
	EXPECT_TRUE(contains({desktop.data() + 20, 44}));
}

#ifndef SHALLTEAR_SHARED

TEST_F(PortableShaderTest, OnlyWGSLCompilesCheckBits) {
	if (!ShaderCompiler::IsAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	const str source = FixtureText("FloatCheckFixture.hlsl");
	ASSERT_FALSE(source.empty());
	const Path path((Checkout::Find("Source/Tests/Fixtures/Graphics") / "FloatCheckFixture.hlsl").generic_string());
	for (ShaderCompileMode mode : {ShaderCompileMode::Optimized, ShaderCompileMode::Debug, ShaderCompileMode::Unoptimized}) {
		ShaderCompileResult vulkan = ShaderCompiler::Compile(source, path, ShaderStageKind::Compute, {}, mode, ShaderTarget::Spirv);
		ShaderCompileResult web = ShaderCompiler::Compile(source, path, ShaderStageKind::Compute, {}, mode, ShaderTarget::WGSL);
		ASSERT_TRUE(vulkan.success) << vulkan.errors;
		ASSERT_TRUE(web.success) << web.errors;
		EXPECT_GT(CountOps(vulkan.spirv, OP_IS_NAN) + CountOps(vulkan.spirv, OP_IS_INF), 0u) << static_cast<u32>(mode);
		EXPECT_EQ(CountOps(web.spirv, OP_IS_NAN) + CountOps(web.spirv, OP_IS_INF), 0u) << static_cast<u32>(mode);
		EXPECT_GT(CountOps(web.spirv, OP_TYPE_FLOAT), 0u) << static_cast<u32>(mode);
		const Vector<u8> once = web.spirv;
		EXPECT_EQ(CheckFloatsByBits(web.spirv), 0u) << static_cast<u32>(mode);
		EXPECT_TRUE(web.spirv == once) << static_cast<u32>(mode);
	}
}

TEST_F(PortableShaderTest, WideFloatChecksLeftAlone) {
	if (!ShaderCompiler::IsAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	ShaderCompileResult web = ShaderCompiler::Compile(WideNaNKernel, Path((_root / "Wide.hlsl").generic_string()), ShaderStageKind::Compute, {},
													  ShaderCompileMode::Optimized, ShaderTarget::WGSL);
	ASSERT_TRUE(web.success) << web.errors;
	EXPECT_GT(CountOps(web.spirv, OP_IS_NAN), 0u);
	const Vector<u8> once = web.spirv;
	EXPECT_EQ(CheckFloatsByBits(web.spirv), 0u);
	EXPECT_TRUE(web.spirv == once);
}

TEST(FloatCheckTest, MalformedModulesLeftAlone) {
	const std::array<u32, 7> truncated{0x07230203, 0x00010300, 0, 100, 0, (0xFFFFu << 16) | 156, 0};
	const std::array<u32, 5> wrongMagic{0x03022307, 0x00010300, 0, 100, 0};
	const std::array<u32, 9> outsideFunction{0x07230203, 0x00010300, 0, 100, 0, (2u << 16) | 20, 3, (4u << 16) | 156, 3};
	for (std::span<const u32> words : {std::span<const u32>(truncated), std::span<const u32>(wrongMagic), std::span<const u32>(outsideFunction)}) {
		Vector<u8> spirv{GetMemoryResource(MemTag::Asset)};
		spirv.resize(words.size_bytes());
		std::memcpy(spirv.data(), words.data(), spirv.size());
		const Vector<u8> before = spirv;
		EXPECT_EQ(CheckFloatsByBits(spirv), 0u);
		EXPECT_TRUE(spirv == before);
	}
	Vector<u8> odd{GetMemoryResource(MemTag::Asset)};
	odd.assign(22, 7);
	EXPECT_EQ(CheckFloatsByBits(odd), 0u);
	EXPECT_EQ(odd.size(), 22u);
}

#endif
