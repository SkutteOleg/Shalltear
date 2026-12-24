#include "TestsPCH.h"

#include "Graphics/CommandAudit.h"
#include "Graphics/GraphicsSettings.h"

#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics.h"
#include "Shalltear/Core/Graphics/MeshRenderer.h"
#include "Shalltear/Core/Graphics/PrimitiveMesh.h"
#include "Shalltear/Core/Module/ModuleAPI.h"
#include "Shalltear/Core/Scene.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/Window/WindowSystem.h"

#include "Shalltear/Editor/EditorViewportOps.h"

#include "EngineShaders.h"
#include "PassProbes.h"
#include "ZoneProbe.h"

#ifndef SHALLTEAR_SHARED
#include "Shalltear/PostProcessing/PostProcessPass.h"
#include "Shalltear/PostProcessing/PostProcessProfile.h"
#include "Shalltear/PostProcessing/PostProcessVolume.h"

#include "PostProcessGrade.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>

using namespace Shalltear;

namespace Ops = Shalltear::EditorViewportOps;

#ifndef SHALLTEAR_SHARED

SLT_DECLARE_LINKED_PACKAGE(PostProcessing)

namespace {

	std::filesystem::path FindRepoDir(const char* relative) {
		std::error_code ec;
		std::filesystem::path probe = std::filesystem::current_path(ec);
		for (int depth = 0; depth < 8 && !probe.empty(); ++depth) {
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

	f32 ByteToLinear(u8 value) {
		const f32 encoded = static_cast<f32>(value) / 255.0f;
		return encoded <= 0.04045f ? encoded / 12.92f : std::pow((encoded + 0.055f) / 1.055f, 2.4f);
	}

	f32 LinearToByte(f32 linear) {
		linear = linear < 0.0f ? 0.0f : (linear > 1.0f ? 1.0f : linear);
		const f32 encoded = linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
		return encoded * 255.0f;
	}

	class PostProcessRenderFixture : public ::testing::Test {
	protected:
		std::filesystem::path _root;
		bool _mounted = false;
		bool _projectMounted = false;
		ViewTargetId _target = INVALID_VIEW_TARGET;
		Vec2I _size{128, 128};
		Handle<Scene> _scene;
		char _token = 0;

		virtual str ProjectSettingsDocument() const { return {}; }

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() /
					("shalltear_pprender_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			std::filesystem::create_directories(_root / "Assets");

			SettingsPaths paths;
			paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			if (const str document = ProjectSettingsDocument(); !document.empty()) {
				std::ofstream(_root / "ProjectSettings.ini", std::ios::binary) << document;
			}
			Settings::Initialize(paths);

			std::filesystem::path engineAssets = FindRepoDir("EngineAssets");
			if (!engineAssets.empty()) {
				FileSystem::Mount("engine", Path(engineAssets.generic_string()));
				_mounted = true;
			}
			FileSystem::Mount("project", Path(_root.generic_string()));
			_projectMounted = true;

			AssetDatabase::Initialize();
			SLT_CALL_LINKED_PACKAGE(PostProcessing, &_token);
			WindowSystem::Initialize();
			RenderSystem::Initialize();
			SceneSystem::Initialize();
			if (!RenderSystem::IsRenderingAvailable()) {
				return;
			}
			_target = RenderSystem::CreateViewTarget(_size);
			_scene = SceneSystem::CreateScene("PostProcessRender");
		}

		void TearDown() override {
			if (_scene.IsValid()) {
				SceneSystem::UnloadScene(_scene);
				SceneSystem::EndFrame();
			}
			if (_target != INVALID_VIEW_TARGET) {
				RenderSystem::DestroyViewTarget(_target);
			}
			SceneSystem::Terminate();
			AssetDatabase::Terminate();
			RenderSystem::Terminate();
			WindowSystem::Terminate();
			if (_mounted) {
				FileSystem::Unmount("engine");
			}
			if (_projectMounted) {
				FileSystem::Unmount("project");
			}
			Settings::Terminate();
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		bool Ready() const { return RenderSystem::IsRenderingAvailable() && _target != INVALID_VIEW_TARGET; }

		bool CompilerAvailable() {
			FileSystem::WriteTextFile(Path((_root / "CompilerProbe.hlsl").generic_string()),
									  "struct VSOutput { float4 positionCS : SV_Position; };\n"
									  "VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
									  "\tVSOutput output; output.positionCS = float4(float(vertexId), 0, 0, 1); return output;\n"
									  "}\n"
									  "float4 PSMain(VSOutput input) : SV_Target { return float4(1, 0, 1, 1); }\n");
			ShaderAsset probe;
			return probe.Import(FileSystem::Resolve(Path("project://CompilerProbe.hlsl")));
		}

		PostProcessProfile* MakeProfile(const char* fileName) {
			const Guid id = AssetDatabase::CreateAsset(Path(str("project://Assets/") + fileName),
													   StringHash("PostProcessProfile"));
			if (!id.IsValid()) {
				return nullptr;
			}
			return static_cast<PostProcessProfile*>(AssetDatabase::LoadAssetByGuid(id));
		}

		Handle<PostProcessVolume> AddVolume(PostProcessProfile* profile) {
			Handle<SceneObject> object = SceneSystem::CreateObject("Volume", _scene);
			Handle<PostProcessVolume> volume = object->AddComponent<PostProcessVolume>();
			volume->profile = Handle<PostProcessProfile>(profile);
			SceneSystem::EndFrame();
			return volume;
		}

		bool AddBrightQuad(f32 intensity, const Vec3& position = Vec3(), const char* name = "Bright", f32 scale = 0.6f) {
			Asset* unlitShader = AssetDatabase::LoadAsset(Path("engine://Shaders/Unlit.hlsl"));
			Asset* quadMesh = AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Quad)));
			if (!unlitShader || !quadMesh) {
				return false;
			}
			const str fileName = str(name) + ".mat";
			FileSystem::WriteTextFile(Path((_root / fileName.c_str()).generic_string()),
									  str("{\n\t\"shader\": \"") + unlitShader->assetId.ToString() + "\"\n}\n");
			auto* material = static_cast<MaterialAsset*>(AssetDatabase::LoadAsset(Path(str("project://") + fileName)));
			if (!material) {
				return false;
			}
			material->SetColor("baseColor", Color(intensity, intensity, intensity, 1.0f));
			Handle<SceneObject> object = SceneSystem::CreateObject(name, _scene);
			object->SetLocalPosition(position);
			object->SetLocalScale(Vec3(scale, scale, scale));
			Handle<MeshRenderer> renderer = object->AddComponent<MeshRenderer>();
			renderer->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(quadMesh)));
			renderer->SetMaterial(0, Handle<MaterialAsset>(material));
			SceneSystem::EndFrame();
			return true;
		}

		f32 BloomShare(f32 scale) {
			if (_scene.IsValid()) {
				SceneSystem::UnloadScene(_scene);
				SceneSystem::EndFrame();
			}
			_scene = SceneSystem::CreateScene("Share");
			const str name = std::format("Source{}", static_cast<i32>(scale * 100.0f));
			Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
			Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
			Vec2I size{};
			if (!AddBrightQuad(12.0f, Vec3(), name.c_str(), scale) || !Render({}, reference, size, Color(0.0f, 0.0f, 0.0f))) {
				return -1.0f;
			}
			PostProcessProfile* profile = MakeProfile((name + ".slpp").c_str());
			if (!profile) {
				return -1.0f;
			}
			profile->bloom = true;
			profile->bloomIntensity = 1.0f;
			profile->bloomThreshold = 0.9f;
			AddVolume(profile);
			PostProcessPass row;
			const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
			if (!Render(rows, pixels, size, Color(0.0f, 0.0f, 0.0f))) {
				return -1.0f;
			}
			f32 source = 0.0f;
			f32 spread = 0.0f;
			for (i32 y = 0; y < size.y; ++y) {
				for (i32 x = 0; x < size.x; ++x) {
					const u8 before = Texel(reference, size, x, y)[0];
					if (before > 200) {
						source += 1.0f;
					} else {
						spread += ByteToLinear(Texel(pixels, size, x, y)[0]) - ByteToLinear(before);
					}
				}
			}
			return source > 0.0f ? spread / source : -1.0f;
		}

		bool Render(std::span<const Handle<RenderPass>> rows, Vector<u8>& outPixels, Vec2I& outSize,
					Color clear = Color(0.6f, 0.3f, 0.1f)) {
			ViewDesc desc;
			desc.cameraPosition = Vec3(0.0f, 3.0f, 6.0f);
			desc.view = Mat4::LookAt(desc.cameraPosition, Vec3(0.0f, 0.0f, 0.0f));
			desc.projection = Mat4::PerspectiveReverseZ(60.0f, static_cast<f32>(_size.x) / static_cast<f32>(_size.y),
														Ops::EDITOR_NEAR_PLANE, Ops::EDITOR_FAR_PLANE);
			desc.clearColor = clear;
			desc.passes = rows;
			RenderSystem::SubmitView(_target, desc);
			RenderSystem::RenderAll();
			return RenderSystem::ReadbackViewTarget(_target, outPixels, outSize);
		}

		static const u8* Texel(const Vector<u8>& pixels, Vec2I size, i32 x, i32 y) {
			return pixels.data() + (static_cast<size_t>(y) * size.x + x) * 4;
		}

		static bool IsColor(const u8* texel, const Vec3& bytes) {
			return std::abs(texel[0] - bytes.x) <= 1.0f && std::abs(texel[1] - bytes.y) <= 1.0f && std::abs(texel[2] - bytes.z) <= 1.0f;
		}

		static bool FindColorTexel(const Vector<u8>& pixels, Vec2I size, const Vec3& bytes, Vec2I& out) {
			for (i32 y = 1; y + 1 < size.y; ++y) {
				for (i32 x = 1; x + 1 < size.x; ++x) {
					bool inside = true;
					for (i32 dy = -1; dy <= 1 && inside; ++dy) {
						for (i32 dx = -1; dx <= 1 && inside; ++dx) {
							inside = IsColor(Texel(pixels, size, x + dx, y + dy), bytes);
						}
					}
					if (inside) {
						out = Vec2I(x, y);
						return true;
					}
				}
			}
			return false;
		}

		static bool FindGrayTexel(const Vector<u8>& pixels, Vec2I size, f32 value, Vec2I& out) {
			return FindColorTexel(pixels, size, Vec3(value, value, value), out);
		}

		static Vec2 SourceCenter(const Vector<u8>& pixels, Vec2I size) {
			f32 sumX = 0.0f;
			f32 sumY = 0.0f;
			f32 count = 0.0f;
			for (i32 y = 0; y < size.y; ++y) {
				for (i32 x = 0; x < size.x; ++x) {
					if (Texel(pixels, size, x, y)[0] > 200) {
						sumX += static_cast<f32>(x);
						sumY += static_cast<f32>(y);
						count += 1.0f;
					}
				}
			}
			return count > 0.0f ? Vec2(sumX / count, sumY / count) : Vec2(0.5f * static_cast<f32>(size.x), 0.5f * static_cast<f32>(size.y));
		}

		static f32 AddedLight(const Vector<u8>& before, const Vector<u8>& after, Vec2I size, const Vec2& center, f32 inner, f32 outer) {
			f32 sum = 0.0f;
			u32 count = 0;
			for (i32 y = 0; y < size.y; ++y) {
				for (i32 x = 0; x < size.x; ++x) {
					const f32 distance = std::hypot(static_cast<f32>(x) - center.x, static_cast<f32>(y) - center.y);
					if (Texel(before, size, x, y)[0] > 200 || distance < inner || distance >= outer) {
						continue;
					}
					sum += ByteToLinear(Texel(after, size, x, y)[0]) - ByteToLinear(Texel(before, size, x, y)[0]);
					++count;
				}
			}
			return count > 0 ? sum / static_cast<f32>(count) : 0.0f;
		}

		static Vec3 ColorBytes(const Color& linear) {
			return Vec3(LinearToByte(linear.r), LinearToByte(linear.g), LinearToByte(linear.b));
		}

		bool AddSkinnedMesh(const Color& color) {
			return PassProbes::AddSkinnedMesh(FindRepoDir("Source/Tests/Fixtures/Graphics"), _root, _scene, color).IsValid();
		}

		static void ExpectScaled(const u8* before, const u8* after, const Vec3& scale) {
			const f32 factors[3] = {scale.x, scale.y, scale.z};
			for (i32 channel = 0; channel < 3; ++channel) {
				const f32 expected = LinearToByte(ByteToLinear(before[channel]) * factors[channel]);
				EXPECT_NEAR(static_cast<f32>(after[channel]), expected, 2.0f) << channel << ' ' << static_cast<i32>(before[channel]);
			}
		}

		static f32 VignetteFactor(Vec2I size, Vec2I texel, f32 intensity, f32 smoothness) {
			const f32 dx = std::abs((static_cast<f32>(texel.x) + 0.5f) / static_cast<f32>(size.x) - 0.5f) * intensity * 3.0f;
			const f32 dy = std::abs((static_cast<f32>(texel.y) + 0.5f) / static_cast<f32>(size.y) - 0.5f) * intensity * 3.0f;
			return std::pow(std::clamp(1.0f - dx * dx - dy * dy, 0.0f, 1.0f), smoothness * 5.0f);
		}

		static std::array<Vec2I, 5> VignetteProbes(Vec2I size) {
			return {Vec2I(0, 0), Vec2I(0, size.y / 2), Vec2I(size.x / 8, size.y / 2), Vec2I(size.x / 4, size.y / 4),
					Vec2I(size.x / 2, size.y / 2)};
		}
	};

} // namespace

TEST_F(PostProcessRenderFixture, GlobalVolumesColorFilterMultipliesFrame) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}

	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize));

	PostProcessProfile* profile = MakeProfile("Filter.slpp");
	ASSERT_NE(profile, nullptr);
	profile->colorGrading = true;
	profile->colorFilter = Color(1.0f, 0.5f, 0.0f);
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size));
	ASSERT_EQ(size, referenceSize);

	const u8* before = Texel(reference, referenceSize, size.x / 2, size.y / 2);
	const u8* after = Texel(pixels, size, size.x / 2, size.y / 2);
	const f32 filter[3] = {1.0f, 0.5f, 0.0f};
	for (i32 channel = 0; channel < 3; ++channel) {
		const f32 expected = LinearToByte(ByteToLinear(before[channel]) * filter[channel]);
		EXPECT_NEAR(static_cast<f32>(after[channel]), expected, 2.0f) << "channel " << channel << ' ' << static_cast<i32>(before[channel]) << " and wrote " << static_cast<i32>(after[channel]) << ", predicted " << expected;
	}

	EXPECT_LE(after[2], 2);
	EXPECT_GT(before[2], 10);
}

TEST_F(PostProcessRenderFixture, PostExposureScalesFrameByStops) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize));

	PostProcessProfile* profile = MakeProfile("Exposure.slpp");
	ASSERT_NE(profile, nullptr);
	profile->colorGrading = true;
	profile->postExposure = -1.0f;
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size));
	ASSERT_EQ(size, referenceSize);

	const u8* before = Texel(reference, referenceSize, size.x / 2, size.y / 2);
	const u8* after = Texel(pixels, size, size.x / 2, size.y / 2);
	for (i32 channel = 0; channel < 3; ++channel) {
		const f32 expected = LinearToByte(ByteToLinear(before[channel]) * 0.5f);
		EXPECT_NEAR(static_cast<f32>(after[channel]), expected, 2.0f) << "channel " << channel;
	}
	EXPECT_GT(before[0] - after[0], 20);
}

TEST_F(PostProcessRenderFixture, WhiteBalanceRunsBeforeColorFilter) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize));

	PostProcessProfile* profile = MakeProfile("Balance.slpp");
	ASSERT_NE(profile, nullptr);
	profile->whiteBalance = true;
	profile->temperature = -60.0f;
	profile->tint = 20.0f;
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size));
	ASSERT_EQ(size, referenceSize);

	const u8* before = Texel(reference, referenceSize, size.x / 2, size.y / 2);
	const Vec3 linear(ByteToLinear(before[0]), ByteToLinear(before[1]), ByteToLinear(before[2]));
	const Vec3 balanced = PostProcessOps::WhiteBalanceMatrix(-60.0f, 20.0f) * linear;
	const u8* cooled = Texel(pixels, size, size.x / 2, size.y / 2);
	EXPECT_NEAR(static_cast<f32>(cooled[0]), LinearToByte(balanced.x), 2.0f);
	EXPECT_NEAR(static_cast<f32>(cooled[1]), LinearToByte(balanced.y), 2.0f);
	EXPECT_NEAR(static_cast<f32>(cooled[2]), LinearToByte(balanced.z), 2.0f);
	EXPECT_GT(cooled[2], before[2] + 10);
	EXPECT_LT(cooled[0], before[0]);

	profile->colorGrading = true;
	profile->colorFilter = Color(1.0f, 0.5f, 0.25f);
	Vector<u8> filtered{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(Render(rows, filtered, size));
	const u8* both = Texel(filtered, size, size.x / 2, size.y / 2);
	EXPECT_NEAR(static_cast<f32>(both[0]), LinearToByte(balanced.x * 1.0f), 2.0f);
	EXPECT_NEAR(static_cast<f32>(both[1]), LinearToByte(balanced.y * 0.5f), 2.0f);
	EXPECT_NEAR(static_cast<f32>(both[2]), LinearToByte(balanced.z * 0.25f), 2.0f);
}

TEST_F(PostProcessRenderFixture, TonesFollowLuminance) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	ASSERT_TRUE(AddBrightQuad(0.6f, Vec3(-1.2f, 0.0f, 0.0f), "Mid"));
	ASSERT_TRUE(AddBrightQuad(0.9f, Vec3(1.2f, 0.0f, 0.0f), "High"));
	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize));

	Vec2I mid{};
	Vec2I high{};
	ASSERT_TRUE(FindGrayTexel(reference, referenceSize, LinearToByte(0.6f), mid));
	ASSERT_TRUE(FindGrayTexel(reference, referenceSize, LinearToByte(0.9f), high));
	const Vec2I clear(referenceSize.x / 2, referenceSize.y / 2);
	const u8* clearBefore = Texel(reference, referenceSize, clear.x, clear.y);
	const f32 clearLuma = 0.2126f * ByteToLinear(clearBefore[0]) + 0.7152f * ByteToLinear(clearBefore[1]) + 0.0722f * ByteToLinear(clearBefore[2]);
	ASSERT_LT(clearLuma, 0.45f);

	PostProcessProfile* profile = MakeProfile("Tones.slpp");
	ASSERT_NE(profile, nullptr);
	profile->shadowsMidtonesHighlights = true;
	profile->shadows = Color(0.5f, 1.0f, 0.5f);
	profile->shadowsOffset = 0.1f;
	profile->midtonesOffset = -0.25f;
	profile->highlights = Color(1.0f, 1.0f, 0.5f);
	profile->shadowsStart = 0.45f;
	profile->shadowsEnd = 0.5f;
	profile->highlightsStart = 0.7f;
	profile->highlightsEnd = 0.75f;
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size));
	ASSERT_EQ(size, referenceSize);

	ExpectScaled(clearBefore, Texel(pixels, size, clear.x, clear.y), Vec3(0.9f, 1.4f, 0.9f));
	ExpectScaled(Texel(reference, referenceSize, mid.x, mid.y), Texel(pixels, size, mid.x, mid.y), Vec3(0.75f, 0.75f, 0.75f));
	ExpectScaled(Texel(reference, referenceSize, high.x, high.y), Texel(pixels, size, high.x, high.y), Vec3(1.0f, 1.0f, 0.5f));
}

TEST_F(PostProcessRenderFixture, LeftVolumeLeavesFrame) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}

	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize));

	PostProcessProfile* profile = MakeProfile("Distant.slpp");
	ASSERT_NE(profile, nullptr);
	profile->colorGrading = true;
	profile->colorFilter = Color(0.0f, 0.0f, 0.0f);
	Handle<PostProcessVolume> volume = AddVolume(profile);
	volume->isGlobal = false;
	volume->size = Vec3(2.0f, 2.0f, 2.0f);
	volume->blendDistance = 1.0f;
	volume->GetOwner()->SetLocalPosition(Vec3(0.0f, 0.0f, -500.0f));
	SceneSystem::EndFrame();

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size));
	ASSERT_EQ(size, referenceSize);

	const u8* before = Texel(reference, referenceSize, size.x / 2, size.y / 2);
	const u8* after = Texel(pixels, size, size.x / 2, size.y / 2);
	EXPECT_EQ(after[0], before[0]);
	EXPECT_EQ(after[1], before[1]);
	EXPECT_EQ(after[2], before[2]);
	EXPECT_GT(before[0], 10);

	volume->GetOwner()->SetLocalPosition(Vec3(0.0f, 3.0f, 6.0f));
	SceneSystem::EndFrame();
	Vector<u8> inside{GetMemoryResource(MemTag::Graphics)};
	Vec2I insideSize{};
	ASSERT_TRUE(Render(rows, inside, insideSize));
	const u8* within = Texel(inside, insideSize, size.x / 2, size.y / 2);
	EXPECT_LE(within[0], 2);
	EXPECT_LE(within[1], 2);
	EXPECT_LE(within[2], 2);
}

TEST_F(PostProcessRenderFixture, TheVignetteDarkensOutwardFromItsCentre) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}

	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize));

	PostProcessProfile* profile = MakeProfile("Vignette.slpp");
	ASSERT_NE(profile, nullptr);
	profile->vignette = true;
	profile->vignetteIntensity = 1.0f;
	profile->vignetteSmoothness = 1.0f;
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size));
	ASSERT_EQ(size, referenceSize);

	const u8* centreBefore = Texel(reference, referenceSize, size.x / 2, size.y / 2);
	const u8* centre = Texel(pixels, size, size.x / 2, size.y / 2);
	const u8* corner = Texel(pixels, size, 1, 1);

	EXPECT_NEAR(static_cast<f32>(centre[0]), static_cast<f32>(centreBefore[0]), 2.0f);
	EXPECT_LT(corner[0], centre[0] - 10);
}

TEST_F(PostProcessRenderFixture, VignetteFalloffFollowsSmoothness) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}

	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize));

	PostProcessProfile* profile = MakeProfile("Falloff.slpp");
	ASSERT_NE(profile, nullptr);
	profile->vignette = true;
	profile->vignetteIntensity = 0.4f;
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	u8 cornerRed[2] = {};
	const f32 smoothnesses[2] = {0.05f, 1.0f};
	for (i32 pass = 0; pass < 2; ++pass) {
		profile->vignetteSmoothness = smoothnesses[pass];
		Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
		ASSERT_TRUE(Render(rows, pixels, size));
		ASSERT_EQ(size, referenceSize);
		for (const Vec2I& probe : VignetteProbes(size)) {
			const f32 factor = VignetteFactor(size, probe, 0.4f, smoothnesses[pass]);
			SCOPED_TRACE(::testing::Message() << "smoothness " << smoothnesses[pass] << " at " << probe.x << ',' << probe.y);
			ExpectScaled(Texel(reference, referenceSize, probe.x, probe.y), Texel(pixels, size, probe.x, probe.y),
						 Vec3(factor, factor, factor));
		}
		cornerRed[pass] = Texel(pixels, size, 0, 0)[0];
	}
	EXPECT_GT(cornerRed[0], cornerRed[1] + 100);
}

TEST_F(PostProcessRenderFixture, VignetteColorMultipliesFrame) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}

	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize));
	const Color black(0.0f, 0.0f, 0.0f);
	Vector<u8> dark{GetMemoryResource(MemTag::Graphics)};
	Vec2I darkSize{};
	ASSERT_TRUE(Render({}, dark, darkSize, black));

	PostProcessProfile* profile = MakeProfile("Tinted.slpp");
	ASSERT_NE(profile, nullptr);
	profile->vignette = true;
	profile->vignetteIntensity = 0.5f;
	profile->vignetteSmoothness = 0.2f;
	profile->vignetteColor = Color(1.0f, 0.25f, 0.0f);
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size));
	ASSERT_EQ(size, referenceSize);
	for (const Vec2I& probe : VignetteProbes(size)) {
		const f32 factor = VignetteFactor(size, probe, 0.5f, 0.2f);
		SCOPED_TRACE(::testing::Message() << "at " << probe.x << ',' << probe.y);
		ExpectScaled(Texel(reference, referenceSize, probe.x, probe.y), Texel(pixels, size, probe.x, probe.y),
					 Vec3(1.0f, 0.25f + 0.75f * factor, factor));
	}
	EXPECT_EQ(Texel(pixels, size, 0, 0)[0], Texel(reference, referenceSize, 0, 0)[0]);
	EXPECT_LT(Texel(pixels, size, 0, 0)[1] + 40, Texel(reference, referenceSize, 0, 0)[1]);

	Vector<u8> darkTinted{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(Render(rows, darkTinted, size, black));
	EXPECT_EQ(Texel(dark, darkSize, 0, 0)[0], 0);
	EXPECT_EQ(darkTinted, dark);
}

TEST_F(PostProcessRenderFixture, VignetteRunsBeforeGrade) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}

	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize));

	PostProcessProfile* profile = MakeProfile("VignetteGraded.slpp");
	ASSERT_NE(profile, nullptr);
	profile->vignette = true;
	profile->vignetteIntensity = 0.4f;
	profile->vignetteSmoothness = 0.2f;
	profile->colorGrading = true;
	profile->contrast = 50.0f;
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size));
	ASSERT_EQ(size, referenceSize);

	const std::array<Vec2I, 5> probes = VignetteProbes(size);
	for (const Vec2I& probe : {probes[0], probes[2], probes[3], probes[4]}) {
		const f32 factor = VignetteFactor(size, probe, 0.4f, 0.2f);
		const u8* before = Texel(reference, referenceSize, probe.x, probe.y);
		const u8* after = Texel(pixels, size, probe.x, probe.y);
		for (i32 channel = 0; channel < 3; ++channel) {
			const f32 graded = std::max((ByteToLinear(before[channel]) * factor - 0.18f) * 1.5f + 0.18f, 0.0f);
			EXPECT_NEAR(static_cast<f32>(after[channel]), LinearToByte(graded), 2.0f)
				<< probe.x << ',' << probe.y << " channel " << channel;
		}
	}
	EXPECT_EQ(Texel(pixels, size, 0, 0)[2], 0);
	EXPECT_GT(Texel(reference, referenceSize, 0, 0)[2], 40);
}

TEST_F(PostProcessRenderFixture, VignetteOverSkinnedMesh) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	const Color green(0.1f, 0.8f, 0.2f);
	ASSERT_TRUE(AddSkinnedMesh(green));

	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize));
	Vec2I mesh{};
	ASSERT_TRUE(FindColorTexel(reference, referenceSize, ColorBytes(green), mesh));

	PostProcessProfile* profile = MakeProfile("SkinnedVignette.slpp");
	ASSERT_NE(profile, nullptr);
	profile->vignette = true;
	profile->vignetteIntensity = 0.4f;
	profile->vignetteSmoothness = 0.2f;
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size));
	ASSERT_EQ(size, referenceSize);

	const std::array<Vec2I, 5> probes = VignetteProbes(size);
	for (const Vec2I& probe : {probes[0], probes[1], probes[2], probes[3], probes[4], mesh}) {
		const f32 factor = VignetteFactor(size, probe, 0.4f, 0.2f);
		SCOPED_TRACE(::testing::Message() << "at " << probe.x << ',' << probe.y);
		ExpectScaled(Texel(reference, referenceSize, probe.x, probe.y), Texel(pixels, size, probe.x, probe.y),
					 Vec3(factor, factor, factor));
	}
	EXPECT_LT(Texel(pixels, size, 0, 0)[0] + 40, Texel(reference, referenceSize, 0, 0)[0]);
}

namespace {

	class BloomFilterFixture : public PostProcessRenderFixture, public ::testing::WithParamInterface<BloomFilter> {};

} // anonymous namespace

TEST_P(BloomFilterFixture, BloomSpreadsLocally) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	const Color clear = Color(0.0f, 0.0f, 0.0f);
	ASSERT_TRUE(AddBrightQuad(12.0f));

	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize, clear));

	PostProcessProfile* profile = MakeProfile("Bloom.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomIntensity = 1.0f;
	profile->bloomThreshold = 0.9f;
	profile->bloomFilter = GetParam();
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size, clear));
	ASSERT_EQ(size, referenceSize);

	i32 edgeY = -1;
	for (i32 y = 0; y < size.y; ++y) {
		if (Texel(reference, referenceSize, size.x / 2, y)[0] > 200) {
			edgeY = y;
		}
	}
	ASSERT_GT(edgeY, 0);
	ASSERT_LT(edgeY + 6, size.y);

	const i32 nearY = edgeY + 4;
	const u8 nearBefore = Texel(reference, referenceSize, size.x / 2, nearY)[0];
	const u8 nearAfter = Texel(pixels, size, size.x / 2, nearY)[0];
	const u8 cornerBefore = Texel(reference, referenceSize, 1, size.y - 2)[0];
	const u8 cornerAfter = Texel(pixels, size, 1, size.y - 2)[0];

	ASSERT_LT(nearBefore, 40);
	EXPECT_GT(nearAfter, nearBefore + 12) << static_cast<i32>(nearBefore) << " -> " << static_cast<i32>(nearAfter);
	EXPECT_LT(cornerAfter - cornerBefore, nearAfter - nearBefore);
}

TEST_P(BloomFilterFixture, FlatFrameGainsThresholdedLight) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	const f32 value = 0.3f;
	const f32 threshold = ByteToLinear(51);
	const f32 lit = value + 0.5f * (value - threshold);

	Vector<u8> expected{GetMemoryResource(MemTag::Graphics)};
	Vec2I expectedSize{};
	ASSERT_TRUE(Render({}, expected, expectedSize, Color(lit, lit, lit)));

	PostProcessProfile* profile = MakeProfile("Flat.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomIntensity = 0.5f;
	profile->bloomThreshold = 0.2f;
	profile->bloomFilter = GetParam();
	AddVolume(profile);
	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size, Color(value, value, value)));
	ASSERT_EQ(size, expectedSize);

	i32 worst = 0;
	for (size_t index = 0; index < pixels.size(); index += 4) {
		worst = std::max(worst, std::abs(static_cast<i32>(pixels[index]) - static_cast<i32>(expected[index])));
	}
	EXPECT_LE(worst, 1) << static_cast<i32>(expected[0]) << " -> " << static_cast<i32>(pixels[0]);
}

TEST_P(BloomFilterFixture, SkipIterationsShortenReach) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	const Color clear = Color(0.0f, 0.0f, 0.0f);
	ASSERT_TRUE(AddBrightQuad(12.0f));
	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize, clear));
	const Vec2 center = SourceCenter(reference, referenceSize);

	PostProcessProfile* profile = MakeProfile("Reach.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomIntensity = 1.0f;
	profile->bloomThreshold = 0.9f;
	profile->bloomFilter = GetParam();
	AddVolume(profile);
	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	const auto farLight = [&](i32 skip) {
		profile->bloomSkipIterations = skip;
		Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
		if (!Render(rows, pixels, size, clear) || size != referenceSize) {
			return -1.0f;
		}
		return AddedLight(reference, pixels, size, center, 48.0f, 1000.0f);
	};
	const f32 full = farLight(0);
	const f32 skipped = farLight(2);
	EXPECT_GT(full, 0.002f);
	EXPECT_LT(skipped, 0.25f * full) << skipped << " -> " << full;
}

TEST_P(BloomFilterFixture, HaloIsRound) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	const Color clear = Color(0.0f, 0.0f, 0.0f);
	ASSERT_TRUE(AddBrightQuad(12.0f, Vec3(), "Glint", 0.12f));
	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize, clear));
	const Vec2 center = SourceCenter(reference, referenceSize);

	PostProcessProfile* profile = MakeProfile("Round.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomIntensity = 1.0f;
	profile->bloomThreshold = 0.9f;
	profile->bloomFilter = GetParam();
	AddVolume(profile);
	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size, clear));
	ASSERT_EQ(size, referenceSize);

	f32 across = 0.0f;
	f32 down = 0.0f;
	for (i32 y = 0; y < size.y; ++y) {
		for (i32 x = 0; x < size.x; ++x) {
			const f32 dx = std::abs(static_cast<f32>(x) - center.x);
			const f32 dy = std::abs(static_cast<f32>(y) - center.y);
			const f32 distance = std::hypot(dx, dy);
			if (dx == dy || distance < 2.5f || distance >= 23.5f) {
				continue;
			}
			const f32 added = ByteToLinear(Texel(pixels, size, x, y)[0]) - ByteToLinear(Texel(reference, size, x, y)[0]);
			if (dx > dy) {
				across += added;
			} else {
				down += added;
			}
		}
	}
	ASSERT_GT(down, 0.0f);
	EXPECT_NEAR(across / down, 1.0f, 0.05f);
}

INSTANTIATE_TEST_SUITE_P(Filters, BloomFilterFixture, ::testing::Values(BloomFilter::Tent, BloomFilter::Gaussian),
						 [](const ::testing::TestParamInfo<BloomFilter>& info) {
							 return info.param == BloomFilter::Gaussian ? "Gaussian" : "Tent";
						 });

TEST_F(PostProcessRenderFixture, GaussianGlintFallsOffFaster) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	const Color clear = Color(0.0f, 0.0f, 0.0f);
	ASSERT_TRUE(AddBrightQuad(12.0f, Vec3(), "Glint", 0.12f));
	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize, clear));
	const Vec2 center = SourceCenter(reference, referenceSize);

	PostProcessProfile* profile = MakeProfile("Glint.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomIntensity = 1.0f;
	profile->bloomThreshold = 0.9f;
	AddVolume(profile);
	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	const auto falloff = [&](BloomFilter filter) {
		profile->bloomFilter = filter;
		Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
		if (!Render(rows, pixels, size, clear) || size != referenceSize) {
			return -1.0f;
		}
		const f32 adjacent = AddedLight(reference, pixels, size, center, 1.5f, 2.5f);
		return adjacent > 0.0f ? AddedLight(reference, pixels, size, center, 3.5f, 4.5f) / adjacent : -1.0f;
	};
	const f32 tent = falloff(BloomFilter::Tent);
	const f32 gaussian = falloff(BloomFilter::Gaussian);
	ASSERT_GT(tent, 0.0f);
	ASSERT_GT(gaussian, 0.0f);
	EXPECT_LT(gaussian, 0.5f * tent) << gaussian << " -> " << tent;
}

TEST_F(PostProcessRenderFixture, OneGaussianLevelReachesTwoPixels) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	const Color clear = Color(0.0f, 0.0f, 0.0f);
	ASSERT_TRUE(AddBrightQuad(12.0f, Vec3(), "Glint", 0.12f));
	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize, clear));
	Vec2I low = referenceSize;
	Vec2I high{-1, -1};
	for (i32 y = 0; y < referenceSize.y; ++y) {
		for (i32 x = 0; x < referenceSize.x; ++x) {
			if (Texel(reference, referenceSize, x, y)[0] > 200) {
				low = Vec2I(std::min(low.x, x), std::min(low.y, y));
				high = Vec2I(std::max(high.x, x), std::max(high.y, y));
			}
		}
	}
	ASSERT_GE(high.x, low.x);

	PostProcessProfile* profile = MakeProfile("OneLevel.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomIntensity = 1.0f;
	profile->bloomThreshold = 0.0f;
	profile->bloomMaxIterations = 1;
	AddVolume(profile);
	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	const auto reach = [&](BloomFilter filter) {
		profile->bloomFilter = filter;
		Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
		if (!Render(rows, pixels, size, clear) || size != referenceSize) {
			return -1;
		}
		i32 farthest = 0;
		for (i32 y = 0; y < size.y; ++y) {
			for (i32 x = 0; x < size.x; ++x) {
				if (Texel(pixels, size, x, y)[0] > Texel(reference, size, x, y)[0]) {
					const i32 dx = std::max({0, low.x - x, x - high.x});
					const i32 dy = std::max({0, low.y - y, y - high.y});
					farthest = std::max(farthest, std::max(dx, dy));
				}
			}
		}
		return farthest;
	};
	EXPECT_EQ(reach(BloomFilter::Gaussian), 2);
	EXPECT_GE(reach(BloomFilter::Tent), 4);
}

TEST_F(PostProcessRenderFixture, BloomSpreadsFromSkinnedMesh) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	const Color clear = Color(0.0f, 0.0f, 0.0f);
	ASSERT_TRUE(AddSkinnedMesh(Color(12.0f, 12.0f, 12.0f)));

	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize, clear));

	PostProcessProfile* profile = MakeProfile("SkinnedBloom.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomIntensity = 1.0f;
	profile->bloomThreshold = 0.9f;
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size, clear));
	ASSERT_EQ(size, referenceSize);

	i32 edgeY = -1;
	for (i32 y = 0; y < size.y; ++y) {
		if (Texel(reference, referenceSize, size.x / 2, y)[0] > 200) {
			edgeY = y;
		}
	}
	ASSERT_GT(edgeY, 0);
	ASSERT_LT(edgeY + 6, size.y);

	const i32 nearY = edgeY + 4;
	const u8 nearBefore = Texel(reference, referenceSize, size.x / 2, nearY)[0];
	const u8 nearAfter = Texel(pixels, size, size.x / 2, nearY)[0];
	const u8 cornerBefore = Texel(reference, referenceSize, 1, size.y - 2)[0];
	const u8 cornerAfter = Texel(pixels, size, 1, size.y - 2)[0];

	ASSERT_LT(nearBefore, 40);
	EXPECT_GT(nearAfter, nearBefore + 12) << static_cast<i32>(nearBefore) << " -> " << static_cast<i32>(nearAfter);
	EXPECT_LT(cornerAfter - cornerBefore, nearAfter - nearBefore);
	EXPECT_GE(Texel(pixels, size, size.x / 2, edgeY)[0], Texel(reference, referenceSize, size.x / 2, edgeY)[0]);
}

TEST_F(PostProcessRenderFixture, ZeroBloomLeavesFrame) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	const Color clear = Color(0.0f, 0.0f, 0.0f);
	ASSERT_TRUE(AddBrightQuad(12.0f));

	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize, clear));

	PostProcessProfile* profile = MakeProfile("BloomOff.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomIntensity = 0.0f;
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size, clear));
	ASSERT_EQ(size, referenceSize);
	EXPECT_EQ(pixels, reference);
}

TEST_F(PostProcessRenderFixture, ThresholdAboveEverythingLeavesSurroundDark) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	const Color clear = Color(0.0f, 0.0f, 0.0f);
	ASSERT_TRUE(AddBrightQuad(4.0f));

	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize, clear));

	PostProcessProfile* profile = MakeProfile("BloomHigh.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomIntensity = 1.0f;
	profile->bloomThreshold = 2.8f;
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size, clear));
	ASSERT_EQ(size, referenceSize);

	i32 edgeY = -1;
	for (i32 y = 0; y < size.y; ++y) {
		if (Texel(reference, referenceSize, size.x / 2, y)[0] > 200) {
			edgeY = y;
		}
	}
	ASSERT_GT(edgeY, 0);
	ASSERT_LT(edgeY + 6, size.y);
	const u8 before = Texel(reference, referenceSize, size.x / 2, edgeY + 4)[0];
	const u8 after = Texel(pixels, size, size.x / 2, edgeY + 4)[0];
	EXPECT_LE(after, before + 2) << static_cast<i32>(before) << " -> " << static_cast<i32>(after);
}

namespace {

	class GammaPostProcessFixture : public PostProcessRenderFixture {
	protected:
		str ProjectSettingsDocument() const override { return "[Graphics]\ncolorSpace = Gamma\n"; }
	};

} // anonymous namespace

TEST_F(GammaPostProcessFixture, GammaThresholdReadsSceneValues) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	const Color clear = Color(0.0f, 0.0f, 0.0f);
	ASSERT_TRUE(AddBrightQuad(4.0f));
	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize, clear));

	PostProcessProfile* profile = MakeProfile("BloomHigh.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomIntensity = 1.0f;
	profile->bloomThreshold = 2.8f;
	AddVolume(profile);
	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size, clear));
	ASSERT_EQ(size, referenceSize);

	u32 spread = 0;
	for (i32 y = 0; y < size.y; ++y) {
		for (i32 x = 0; x < size.x; ++x) {
			const u8 before = Texel(reference, referenceSize, x, y)[0];
			const u8 after = Texel(pixels, size, x, y)[0];
			spread += before < 200 && after > before ? static_cast<u32>(after - before) : 0u;
		}
	}
	EXPECT_GT(spread, 100u);
}

TEST_F(PostProcessRenderFixture, BloomShareIgnoresSourceSize) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	const f32 lamp = BloomShare(0.6f);
	const f32 glint = BloomShare(0.12f);
	ASSERT_GT(lamp, 0.0f);
	EXPECT_NEAR(glint, lamp, 0.25f * lamp) << glint << " -> " << lamp;
}

TEST_F(GammaPostProcessFixture, GammaBloomKeepsGlintsSmall) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	const f32 lamp = BloomShare(0.6f);
	const f32 glint = BloomShare(0.12f);
	ASSERT_GT(lamp, 0.0f);
	EXPECT_LT(glint, 0.75f * lamp) << glint << " -> " << lamp;
}

TEST_F(GammaPostProcessFixture, GammaBloomAddsInLinearLight) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	const Color gray(0.25f, 0.25f, 0.25f);
	ASSERT_TRUE(AddBrightQuad(12.0f));
	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize, gray));
	const u8 surround = Texel(reference, referenceSize, 0, 0)[0];
	EXPECT_NEAR(static_cast<f32>(surround), 64.0f, 1.0f);

	PostProcessProfile* profile = MakeProfile("LinearAdd.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomIntensity = 1.0f;
	profile->bloomThreshold = 0.9f;
	AddVolume(profile);
	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> full{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> half{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, full, size, gray));
	profile->bloomIntensity = 0.5f;
	ASSERT_TRUE(Render(rows, half, size, gray));
	ASSERT_EQ(size, referenceSize);

	u32 checked = 0;
	f32 worst = 0.0f;
	for (i32 y = 0; y < size.y; ++y) {
		for (i32 x = 0; x < size.x; ++x) {
			const u8 lit = Texel(full, size, x, y)[0];
			if (Texel(reference, referenceSize, x, y)[0] != surround || lit < surround + 60 || lit > 230) {
				continue;
			}
			const f32 added = ByteToLinear(lit) - ByteToLinear(surround);
			const f32 expected = LinearToByte(ByteToLinear(surround) + 0.5f * added);
			worst = std::max(worst, std::abs(static_cast<f32>(Texel(half, size, x, y)[0]) - expected));
			++checked;
		}
	}
	EXPECT_GT(checked, 50u);
	EXPECT_LT(worst, 2.5f) << checked;
}

TEST_F(GammaPostProcessFixture, GammaBloomLevelsFilterLinearLight) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	const Color clear = Color(0.0f, 0.0f, 0.0f);
	ASSERT_TRUE(AddBrightQuad(0.8f, Vec3(), "Lamp", 1.2f));
	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize, clear));

	PostProcessProfile* profile = MakeProfile("LevelEnergy.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomIntensity = 0.5f;
	profile->bloomThreshold = 0.4f;
	profile->bloomScatter = 0.0f;
	AddVolume(profile);
	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> tight{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> wide{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, tight, size, clear));
	profile->bloomScatter = 1.0f;
	ASSERT_TRUE(Render(rows, wide, size, clear));
	ASSERT_EQ(size, referenceSize);

	f32 source = 0.0f;
	f32 tightLight = 0.0f;
	f32 wideLight = 0.0f;
	u8 peak = 0;
	for (i32 y = 0; y < size.y; ++y) {
		for (i32 x = 0; x < size.x; ++x) {
			const f32 before = ByteToLinear(Texel(reference, referenceSize, x, y)[0]);
			source += Texel(reference, referenceSize, x, y)[0] > 100 ? 1.0f : 0.0f;
			tightLight += ByteToLinear(Texel(tight, size, x, y)[0]) - before;
			wideLight += ByteToLinear(Texel(wide, size, x, y)[0]) - before;
			peak = std::max(peak, Texel(tight, size, x, y)[0]);
		}
	}
	ASSERT_GT(source, 300.0f);
	ASSERT_LT(peak, 250);
	const f32 passed = (0.8f - 0.4f) * 0.5f * source;
	EXPECT_GT(tightLight, 0.5f * passed) << tightLight << " -> " << passed;
	EXPECT_GT(wideLight, 0.4f * tightLight) << wideLight << " -> " << tightLight;
}

TEST_F(GammaPostProcessFixture, GammaFlatFrameGainsThresholdedLight) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	const f32 value = 102.0f / 255.0f;
	const f32 threshold = 51.0f / 255.0f;
	const f32 lit = LinearToByte(ByteToLinear(102) + 0.5f * (value - threshold)) / 255.0f;

	Vector<u8> expected{GetMemoryResource(MemTag::Graphics)};
	Vec2I expectedSize{};
	ASSERT_TRUE(Render({}, expected, expectedSize, Color(lit, lit, lit)));

	PostProcessProfile* profile = MakeProfile("GammaFlat.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomIntensity = 0.5f;
	profile->bloomThreshold = threshold;
	AddVolume(profile);
	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	for (const BloomFilter filter : {BloomFilter::Tent, BloomFilter::Gaussian}) {
		profile->bloomFilter = filter;
		Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
		ASSERT_TRUE(Render(rows, pixels, size, Color(value, value, value)));
		ASSERT_EQ(size, expectedSize);
		i32 worst = 0;
		for (size_t index = 0; index < pixels.size(); index += 4) {
			worst = std::max(worst, std::abs(static_cast<i32>(pixels[index]) - static_cast<i32>(expected[index])));
		}
		EXPECT_LE(worst, 1) << static_cast<i32>(filter) << ' ' << static_cast<i32>(expected[0]) << " -> " << static_cast<i32>(pixels[0]);
	}
}

TEST_F(GammaPostProcessFixture, GammaVignetteAndGradeUseLinearLight) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	Vector<u8> reference{GetMemoryResource(MemTag::Graphics)};
	Vec2I referenceSize{};
	ASSERT_TRUE(Render({}, reference, referenceSize));

	PostProcessProfile* profile = MakeProfile("GammaGraded.slpp");
	ASSERT_NE(profile, nullptr);
	profile->vignette = true;
	profile->vignetteIntensity = 0.4f;
	profile->vignetteSmoothness = 0.2f;
	profile->colorGrading = true;
	profile->postExposure = -1.0f;
	AddVolume(profile);
	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size));
	ASSERT_EQ(size, referenceSize);

	const std::array<Vec2I, 5> probes = VignetteProbes(size);
	for (const Vec2I& probe : {probes[0], probes[2], probes[3], probes[4]}) {
		const f32 scale = 0.5f * VignetteFactor(size, probe, 0.4f, 0.2f);
		SCOPED_TRACE(::testing::Message() << "at " << probe.x << ',' << probe.y);
		ExpectScaled(Texel(reference, referenceSize, probe.x, probe.y), Texel(pixels, size, probe.x, probe.y), Vec3(scale, scale, scale));
	}
	const u8 before = Texel(reference, referenceSize, size.x / 2, size.y / 2)[0];
	const u8 after = Texel(pixels, size, size.x / 2, size.y / 2)[0];
	EXPECT_NEAR(static_cast<f32>(before), 153.0f, 1.0f);
	EXPECT_GT(after, before / 2 + 20);
}

TEST_F(PostProcessRenderFixture, ViewsResolveOwnVolumes) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	const ViewTargetId second = RenderSystem::CreateViewTarget(_size);
	ASSERT_NE(second, INVALID_VIEW_TARGET);

	PostProcessProfile* profile = MakeProfile("TwoViews.slpp");
	ASSERT_NE(profile, nullptr);
	profile->colorGrading = true;
	profile->colorFilter = Color(1.0f, 0.0f, 0.0f);
	Handle<PostProcessVolume> volume = AddVolume(profile);
	volume->isGlobal = false;
	volume->size = Vec3(2.0f, 2.0f, 2.0f);
	volume->blendDistance = 0.0f;
	volume->GetOwner()->SetLocalPosition(Vec3(0.0f, 3.0f, 6.0f));
	SceneSystem::EndFrame();

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	const Mat4 projection = Mat4::PerspectiveReverseZ(60.0f, static_cast<f32>(_size.x) / static_cast<f32>(_size.y),
													  Ops::EDITOR_NEAR_PLANE, Ops::EDITOR_FAR_PLANE);
	const auto submit = [&](ViewTargetId target, const Vec3& eye) {
		ViewDesc desc;
		desc.cameraPosition = eye;
		desc.view = Mat4::LookAt(eye, Vec3(0.0f, 0.0f, 0.0f));
		desc.projection = projection;
		desc.clearColor = Color(0.6f, 0.3f, 0.1f);
		desc.passes = rows;
		RenderSystem::SubmitView(target, desc);
	};
	submit(_target, Vec3(0.0f, 3.0f, 6.0f));
	submit(second, Vec3(0.0f, 60.0f, 120.0f));
	RenderSystem::RenderAll();

	Vector<u8> inside{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> outside{GetMemoryResource(MemTag::Graphics)};
	Vec2I insideSize{}, outsideSize{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(_target, inside, insideSize));
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(second, outside, outsideSize));
	RenderSystem::DestroyViewTarget(second);
	ASSERT_EQ(insideSize, outsideSize);

	const u8* graded = Texel(inside, insideSize, insideSize.x / 2, insideSize.y / 2);
	const u8* plain = Texel(outside, outsideSize, outsideSize.x / 2, outsideSize.y / 2);
	EXPECT_LE(graded[1], 2);
	EXPECT_GT(plain[1], 10);
}

TEST_F(PostProcessRenderFixture, PyramidLevelsPooled) {
#if defined(SHALLTEAR_CONFIG_RELEASE)
	GTEST_SKIP() << "zones compiled out in Release";
#else
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	const Color clear = Color(0.0f, 0.0f, 0.0f);
	ASSERT_TRUE(AddBrightQuad(12.0f));

	PostProcessProfile* profile = MakeProfile("Levels.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomIntensity = 1.0f;
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};

	{
		ZoneProbe::ZoneScope zones;
		ASSERT_TRUE(Render(rows, pixels, size, clear));
		Profiler::NextFrame();
		EXPECT_EQ(ZoneProbe::ZoneCalls("Render.View.Row"), 10u);
		EXPECT_EQ(ZoneProbe::ZoneCalls("Render.View.Scene"), 1u);
	}

	profile->bloomFilter = BloomFilter::Gaussian;
	{
		ZoneProbe::ZoneScope zones;
		ASSERT_TRUE(Render(rows, pixels, size, clear));
		Profiler::NextFrame();
		EXPECT_EQ(ZoneProbe::ZoneCalls("Render.View.Row"), 14u);
	}

	profile->bloomSkipIterations = 2;
	{
		ZoneProbe::ZoneScope zones;
		ASSERT_TRUE(Render(rows, pixels, size, clear));
		Profiler::NextFrame();
		EXPECT_EQ(ZoneProbe::ZoneCalls("Render.View.Row"), 8u);
	}
	profile->bloomFilter = BloomFilter::Tent;
	profile->bloomSkipIterations = 0;

	profile->bloomIntensity = 0.0f;
	{
		ZoneProbe::ZoneScope zones;
		ASSERT_TRUE(Render(rows, pixels, size, clear));
		Profiler::NextFrame();
		EXPECT_EQ(ZoneProbe::ZoneCalls("Render.View.Row"), 1u);
		EXPECT_EQ(ZoneProbe::ZoneCalls("Render.View.Scene"), 1u);
	}

	profile->bloomIntensity = 1.0f;
	ASSERT_TRUE(Render(rows, pixels, size, clear));
	const u32 settled = RenderSystem::GetStats().liveTextures;
	for (i32 frame = 0; frame < 8; ++frame) {
		ASSERT_TRUE(Render(rows, pixels, size, clear));
	}
	EXPECT_EQ(RenderSystem::GetStats().liveTextures, settled);
#endif
}

TEST_F(PostProcessRenderFixture, NegativeBaseSquarePowAndNaNDoNotBlowUpBloom) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler unavailable";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	Asset* quadMesh = AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Quad)));
	ASSERT_NE(quadMesh, nullptr);

	auto addCustomQuad = [&](const char* name, const char* hlsl, const Vec3& position) -> bool {
		const str shaderFile = str(name) + ".hlsl";
		FileSystem::WriteTextFile(Path((_root / shaderFile.c_str()).generic_string()), hlsl);
		Asset* shader = AssetDatabase::LoadAsset(Path(str("project://") + shaderFile));
		if (!shader) {
			return false;
		}
		const str matFile = str(name) + ".mat";
		FileSystem::WriteTextFile(Path((_root / matFile.c_str()).generic_string()),
								  str("{\n\t\"shader\": \"") + shader->assetId.ToString() + "\"\n}\n");
		auto* material = static_cast<MaterialAsset*>(AssetDatabase::LoadAsset(Path(str("project://") + matFile)));
		if (!material) {
			return false;
		}
		material->SetColor("tint", Color(0.0f, 0.0f, 0.0f, 0.0f));
		Handle<SceneObject> object = SceneSystem::CreateObject(name, _scene);
		object->SetLocalPosition(position);
		object->SetLocalScale(Vec3(0.75f, 0.75f, 0.75f));
		Handle<MeshRenderer> renderer = object->AddComponent<MeshRenderer>();
		renderer->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(quadMesh)));
		renderer->SetMaterial(0, Handle<MaterialAsset>(material));
		SceneSystem::EndFrame();
		return true;
	};

	// negative base raised to power 2.0 must evaluate finitely without NaN-to-HALF_MAX bloom blowout
	ASSERT_TRUE(addCustomQuad(
		"NegPowSquare",
		"#pragma shalltear_template unlit\n"
		"#pragma shalltear_blend opaque\n"
		"#pragma shalltear_depth test_write\n"
		"#pragma shalltear_cull off\n"
		"[[vk::binding(0, 1)]] cbuffer ShalltearMaterial { float4 tint; };\n"
		"void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {\n"
		"\tfloat delta = input.uv.x * 0.01 - 0.115;\n"
		"\tfloat ring = exp(-pow(delta / 0.016, 2.0));\n"
		"\tsurface.baseColor = float3(0.0, 0.25 + ring, 0.0);\n"
		"\tsurface.alpha = 1.0;\n"
		"}\n",
		Vec3(-1.1f, 0.0f, 0.0f)));

	// genuine runtime NaN radiance (two distinct cbuffer zeroes defeat -O3 a/a -> 1 folding) must clamp to 0
	ASSERT_TRUE(addCustomQuad(
		"NaNRadiance",
		"#pragma shalltear_template unlit\n"
		"#pragma shalltear_blend opaque\n"
		"#pragma shalltear_depth test_write\n"
		"#pragma shalltear_cull off\n"
		"[[vk::binding(0, 1)]] cbuffer ShalltearMaterial { float4 tint; };\n"
		"void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {\n"
		"\tfloat bad = tint.x / tint.y;\n"
		"\tsurface.baseColor = float3(bad, bad, bad);\n"
		"\tsurface.alpha = 1.0;\n"
		"}\n",
		Vec3(1.1f, 0.0f, 0.0f)));

	PostProcessProfile* profile = MakeProfile("NaNGuardBloom.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomThreshold = 0.86f;
	profile->bloomIntensity = 0.5f;
	profile->bloomScatter = 0.72f;
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size, Color(0.0f, 0.0f, 0.0f)));

	// left quad stays green (linear ~0.25 -> sRGB ~137), no nuclear white blowout anywhere in frame
	Vec2I greenHit{};
	ASSERT_TRUE(FindColorTexel(pixels, size, ColorBytes(Color(0.0f, 0.25f, 0.0f)), greenHit));
	u8 maxRed = 0;
	u8 maxBlue = 0;
	for (i32 y = 0; y < size.y; ++y) {
		for (i32 x = 0; x < size.x; ++x) {
			const u8* px = Texel(pixels, size, x, y);
			maxRed = std::max(maxRed, px[0]);
			maxBlue = std::max(maxBlue, px[2]);
		}
	}
	EXPECT_LE(maxRed, 4);
	EXPECT_LE(maxBlue, 4);
}

TEST_F(PostProcessRenderFixture, MSAABloomFoldsColorCopyAndResolve) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler unavailable";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}

	const Guid profileId = AssetDatabase::CreateAsset(Path("project://Assets/MSAA.slprofile"), StringHash("GraphicsProfile"));
	ASSERT_TRUE(profileId.IsValid());
	auto* graphicsProfile = static_cast<GraphicsProfile*>(AssetDatabase::LoadAssetByGuid(profileId));
	ASSERT_NE(graphicsProfile, nullptr);
	graphicsProfile->msaa = 4;
	GraphicsSettings* settings = Settings::DeclareCategory<GraphicsSettings>("Graphics", SettingScope::Project, true);
	ASSERT_NE(settings, nullptr);
	settings->qualityProfiles = profileId.ToString();
	settings->qualityLevel = 0;
	Settings::NotifyChanged("Graphics", "qualityLevel");

	ASSERT_TRUE(AddBrightQuad(12.0f));
	PostProcessProfile* profile = MakeProfile("MSAABloom.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomIntensity = 1.0f;
	profile->bloomThreshold = 0.9f;
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size, Color(0.0f, 0.0f, 0.0f)));
	if (RenderSystem::GetSampleCount() != 4) {
		GTEST_SKIP() << "adapter doesn't offer 4x on the scene chain";
	}

	class BloomResolveProbe : public RHI::CommandAudit {
	public:
		u32 resolves = 0;
		u32 attachedResolves = 0;
		u32 depthlessResolvePasses = 0;

		BloomResolveProbe() { RHI::SetCommandAudit(this); }
		~BloomResolveProbe() override { RHI::SetCommandAudit(nullptr); }

		BloomResolveProbe(const BloomResolveProbe&) = delete;
		BloomResolveProbe& operator=(const BloomResolveProbe&) = delete;

		void Breadcrumb(const char*) override {}

		void BeginRenderPass(const RHI::RenderPassDesc& desc) override {
			bool hasResolve = false;
			for (const RHI::RenderPassDesc::Attachment& attachment : desc.colorAttachments) {
				if (attachment.resolve.IsValid()) {
					++attachedResolves;
					hasResolve = true;
				}
			}
			if (hasResolve && desc.depth == nullptr) {
				++depthlessResolvePasses;
			}
		}

		void Resolve(RHI::TextureHandle, RHI::TextureHandle) override { ++resolves; }
	};

	BloomResolveProbe probe;
	ASSERT_TRUE(Render(rows, pixels, size, Color(0.0f, 0.0f, 0.0f)));

	EXPECT_EQ(probe.resolves, 0u);
	// scene pass resolves MSAA once; full-screen post-processing then writes directly to 1x HDR
	EXPECT_EQ(probe.attachedResolves, 1u);
	EXPECT_EQ(probe.depthlessResolvePasses, 0u);

	u32 brightPixels = 0;
	for (i32 y = 0; y < size.y; ++y) {
		for (i32 x = 0; x < size.x; ++x) {
			if (Texel(pixels, size, x, y)[0] > 40) {
				++brightPixels;
			}
		}
	}
	EXPECT_GT(brightPixels, 50u);
}

TEST_F(PostProcessRenderFixture, MSAABloomUsesDontCareLoadAndStore) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler unavailable";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}

	const Guid profileId = AssetDatabase::CreateAsset(Path("project://Assets/MSAADontCare.slprofile"), StringHash("GraphicsProfile"));
	ASSERT_TRUE(profileId.IsValid());
	auto* graphicsProfile = static_cast<GraphicsProfile*>(AssetDatabase::LoadAssetByGuid(profileId));
	ASSERT_NE(graphicsProfile, nullptr);
	graphicsProfile->msaa = 4;
	GraphicsSettings* settings = Settings::DeclareCategory<GraphicsSettings>("Graphics", SettingScope::Project, true);
	ASSERT_NE(settings, nullptr);
	settings->qualityProfiles = profileId.ToString();
	settings->qualityLevel = 0;
	Settings::NotifyChanged("Graphics", "qualityLevel");

	ASSERT_TRUE(AddBrightQuad(12.0f));
	PostProcessProfile* profile = MakeProfile("MSAADontCare.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomIntensity = 1.0f;
	profile->bloomThreshold = 0.9f;
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size, Color(0.0f, 0.0f, 0.0f)));
	if (RenderSystem::GetSampleCount() != 4) {
		GTEST_SKIP() << "adapter doesn't offer 4x on the scene chain";
	}

	class LoadStoreProbe : public RHI::CommandAudit {
	public:
		bool inRow = false;
		u32 rowPasses = 0;
		u32 rowLoads = 0;
		u32 rowResolves = 0;
		u32 dontCareResolves = 0;

		LoadStoreProbe() { RHI::SetCommandAudit(this); }
		~LoadStoreProbe() override { RHI::SetCommandAudit(nullptr); }

		LoadStoreProbe(const LoadStoreProbe&) = delete;
		LoadStoreProbe& operator=(const LoadStoreProbe&) = delete;

		void Breadcrumb(const char* name) override {
			inRow = name && std::string_view(name) == "Render.View.Row";
		}

		void BeginRenderPass(const RHI::RenderPassDesc& desc) override {
			for (const RHI::RenderPassDesc::Attachment& attachment : desc.colorAttachments) {
				if (inRow) {
					++rowPasses;
					if (attachment.load == RHI::LoadOp::Load) {
						++rowLoads;
					}
					if (attachment.resolve.IsValid()) {
						++rowResolves;
					}
				}
				if (attachment.resolve.IsValid() && attachment.store == RHI::StoreOp::DontCare) {
					++dontCareResolves;
				}
			}
		}

		void Resolve(RHI::TextureHandle, RHI::TextureHandle) override {}
	};

	LoadStoreProbe probe;
	ASSERT_TRUE(Render(rows, pixels, size, Color(0.0f, 0.0f, 0.0f)));

	EXPECT_GE(probe.rowPasses, 2u);
	EXPECT_EQ(probe.rowLoads, 0u);
	EXPECT_EQ(probe.rowResolves, 0u);
	EXPECT_EQ(probe.dontCareResolves, 1u);

	u32 brightPixels = 0;
	for (i32 y = 0; y < size.y; ++y) {
		for (i32 x = 0; x < size.x; ++x) {
			if (Texel(pixels, size, x, y)[0] > 40) {
				++brightPixels;
			}
		}
	}
	EXPECT_GT(brightPixels, 50u);
}

TEST_F(PostProcessRenderFixture, SingleSampleBloomSkipsSceneColorCopy) {
#if defined(SHALLTEAR_CONFIG_RELEASE)
	GTEST_SKIP() << "zones compiled out in Release";
#else
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler unavailable";
	}
	ASSERT_TRUE(AddBrightQuad(12.0f));
	PostProcessProfile* profile = MakeProfile("SingleSampleBloom.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomIntensity = 1.0f;
	profile->bloomThreshold = 0.9f;
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(rows, pixels, size, Color(0.0f, 0.0f, 0.0f)));
	{
		ZoneProbe::ZoneScope zones;
		ASSERT_TRUE(Render(rows, pixels, size, Color(0.0f, 0.0f, 0.0f)));
		Profiler::NextFrame();
		EXPECT_EQ(ZoneProbe::ZoneCalls("Render.View.ColorCopy"), 0u);
	}

	u32 brightPixels = 0;
	for (i32 y = 0; y < size.y; ++y) {
		for (i32 x = 0; x < size.x; ++x) {
			if (Texel(pixels, size, x, y)[0] > 40) {
				++brightPixels;
			}
		}
	}
	EXPECT_GT(brightPixels, 50u);
#endif
}

TEST_F(PostProcessRenderFixture, BloomUpsampleMatchesNineTapTent) {
	if (!Ready()) {
		GTEST_SKIP() << "no device";
	}
	if (!EngineShaders::Import()) {
		GTEST_SKIP() << "engine shaders don't import here";
	}
	ASSERT_TRUE(AddBrightQuad(1.0f, Vec3(), "TentSource", 0.55f));
	Vector<u8> base{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render({}, base, size, Color(0.0f, 0.0f, 0.0f)));
	ASSERT_EQ(size.x, 128);
	ASSERT_EQ(size.y, 128);

	PostProcessProfile* profile = MakeProfile("TentMatch.slpp");
	ASSERT_NE(profile, nullptr);
	profile->bloom = true;
	profile->bloomIntensity = 1.0f;
	profile->bloomThreshold = 0.0f;
	profile->bloomScatter = 1.0f;
	profile->bloomMaxIterations = 5;
	AddVolume(profile);

	PostProcessPass row;
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I bloomSize{};
	ASSERT_TRUE(Render(rows, pixels, bloomSize, Color(0.0f, 0.0f, 0.0f)));
	ASSERT_EQ(bloomSize, size);

	auto sampleLinear = [](const Vector<f32>& img, i32 width, i32 height, f32 u, f32 v) -> f32 {
		const f32 x = u * static_cast<f32>(width) - 0.5f;
		const f32 y = v * static_cast<f32>(height) - 0.5f;
		const i32 ix = static_cast<i32>(std::floor(x));
		const i32 iy = static_cast<i32>(std::floor(y));
		const i32 x0 = std::clamp(ix, 0, width - 1);
		const i32 y0 = std::clamp(iy, 0, height - 1);
		const i32 x1 = std::clamp(ix + 1, 0, width - 1);
		const i32 y1 = std::clamp(iy + 1, 0, height - 1);
		const f32 fx = std::clamp(x - static_cast<f32>(ix), 0.0f, 1.0f);
		const f32 fy = std::clamp(y - static_cast<f32>(iy), 0.0f, 1.0f);
		const f32 c00 = img[static_cast<size_t>(y0) * width + x0];
		const f32 c10 = img[static_cast<size_t>(y0) * width + x1];
		const f32 c01 = img[static_cast<size_t>(y1) * width + x0];
		const f32 c11 = img[static_cast<size_t>(y1) * width + x1];
		return (c00 * (1.0f - fx) + c10 * fx) * (1.0f - fy) + (c01 * (1.0f - fx) + c11 * fx) * fy;
	};
	auto downsample = [&](const Vector<f32>& src, i32 srcWidth, i32 srcHeight, i32 dstWidth, i32 dstHeight) {
		Vector<f32> dst(static_cast<size_t>(dstWidth) * dstHeight, 0.0f, GetMemoryResource(MemTag::Graphics));
		const f32 tx = 0.5f / static_cast<f32>(dstWidth);
		const f32 ty = 0.5f / static_cast<f32>(dstHeight);
		for (i32 y = 0; y < dstHeight; ++y) {
			const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(dstHeight);
			for (i32 x = 0; x < dstWidth; ++x) {
				const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(dstWidth);
				auto tap = [&](f32 ox, f32 oy) { return sampleLinear(src, srcWidth, srcHeight, u + tx * ox, v + ty * oy); };
				const f32 a = tap(-2.0f, -2.0f);
				const f32 b = tap(0.0f, -2.0f);
				const f32 c = tap(2.0f, -2.0f);
				const f32 d = tap(-1.0f, -1.0f);
				const f32 e = tap(1.0f, -1.0f);
				const f32 f = tap(-2.0f, 0.0f);
				const f32 g = tap(0.0f, 0.0f);
				const f32 h = tap(2.0f, 0.0f);
				const f32 i = tap(-1.0f, 1.0f);
				const f32 j = tap(1.0f, 1.0f);
				const f32 k = tap(-2.0f, 2.0f);
				const f32 l = tap(0.0f, 2.0f);
				const f32 m = tap(2.0f, 2.0f);
				dst[static_cast<size_t>(y) * dstWidth + x] = (d + e + i + j) * 0.125f + (a + b + g + f) * 0.03125f + (b + c + h + g) * 0.03125f +
															 (f + g + l + k) * 0.03125f + (g + h + m + l) * 0.03125f;
			}
		}
		return dst;
	};
	auto upsampleTent = [&](const Vector<f32>& src, i32 srcWidth, i32 srcHeight, i32 dstWidth, i32 dstHeight) {
		Vector<f32> dst(static_cast<size_t>(dstWidth) * dstHeight, 0.0f, GetMemoryResource(MemTag::Graphics));
		const f32 tx = 2.0f / static_cast<f32>(dstWidth);
		const f32 ty = 2.0f / static_cast<f32>(dstHeight);
		for (i32 y = 0; y < dstHeight; ++y) {
			const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(dstHeight);
			for (i32 x = 0; x < dstWidth; ++x) {
				const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(dstWidth);
				auto tap = [&](f32 ox, f32 oy) { return sampleLinear(src, srcWidth, srcHeight, u + tx * ox, v + ty * oy); };
				dst[static_cast<size_t>(y) * dstWidth + x] =
					(tap(-1.0f, -1.0f) + tap(0.0f, -1.0f) * 2.0f + tap(1.0f, -1.0f) + tap(-1.0f, 0.0f) * 2.0f + tap(0.0f, 0.0f) * 4.0f +
					 tap(1.0f, 0.0f) * 2.0f + tap(-1.0f, 1.0f) + tap(0.0f, 1.0f) * 2.0f + tap(1.0f, 1.0f)) *
					0.0625f;
			}
		}
		return dst;
	};

	Vector<f32> scene(static_cast<size_t>(size.x) * size.y, 0.0f, GetMemoryResource(MemTag::Graphics));
	for (size_t i = 0; i < scene.size(); ++i) {
		scene[i] = ByteToLinear(base[i * 4]);
	}

	constexpr i32 LEVELS = 5;
	std::array<Vector<f32>, LEVELS> down = {Vector<f32>(GetMemoryResource(MemTag::Graphics)), Vector<f32>(GetMemoryResource(MemTag::Graphics)),
											Vector<f32>(GetMemoryResource(MemTag::Graphics)), Vector<f32>(GetMemoryResource(MemTag::Graphics)),
											Vector<f32>(GetMemoryResource(MemTag::Graphics))};
	std::array<i32, LEVELS> widths{};
	std::array<i32, LEVELS> heights{};
	for (i32 level = 0; level < LEVELS; ++level) {
		widths[level] = size.x >> (level + 1);
		heights[level] = size.y >> (level + 1);
		if (level == 0) {
			down[0] = downsample(scene, size.x, size.y, widths[0], heights[0]);
		} else {
			down[level] = downsample(down[level - 1], widths[level - 1], heights[level - 1], widths[level], heights[level]);
		}
	}

	constexpr f32 SCATTER = 0.95f;
	Vector<f32> up = down[LEVELS - 1];
	for (i32 level = LEVELS - 2; level >= 0; --level) {
		Vector<f32> lower = upsampleTent(up, widths[level + 1], heights[level + 1], widths[level], heights[level]);
		up = Vector<f32>(lower.size(), 0.0f, GetMemoryResource(MemTag::Graphics));
		for (size_t i = 0; i < lower.size(); ++i) {
			up[i] = down[level][i] * (1.0f - SCATTER) + lower[i] * SCATTER;
		}
	}
	const Vector<f32> bloom = upsampleTent(up, widths[0], heights[0], size.x, size.y);

	f32 worstDelta = 0.0f;
	Vec2I worstAt{};
	f32 worstActual = 0.0f;
	f32 worstExpected = 0.0f;
	u32 haloPixels = 0;
	for (i32 y = 0; y < size.y; ++y) {
		for (i32 x = 0; x < size.x; ++x) {
			const size_t idx = static_cast<size_t>(y) * size.x + x;
			const f32 expected = LinearToByte(scene[idx] + bloom[idx]);
			const f32 actual = static_cast<f32>(Texel(pixels, size, x, y)[0]);
			const f32 delta = std::abs(actual - expected);
			if (delta > worstDelta) {
				worstDelta = delta;
				worstAt = Vec2I(x, y);
				worstActual = actual;
				worstExpected = expected;
			}
			if (base[idx * 4] == 0 && actual > 20.0f) {
				++haloPixels;
			}
		}
	}
	EXPECT_GT(haloPixels, 200u);
	EXPECT_LE(worstDelta, 2.0f) << "at (" << worstAt.x << "," << worstAt.y << ") actual=" << worstActual << " expected=" << worstExpected;
}

#endif
