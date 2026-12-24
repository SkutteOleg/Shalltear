#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainRenderFixture.h"

#include "Shalltear/Core/Graphics/FramePass.h"

#include <algorithm>
#include <memory>
#include <set>

using namespace Shalltear;
using namespace TerrainTest;

namespace {

	constexpr const char* DEPTH_PROBE_KERNEL =
		"#pragma shalltear_kernel\n"
		"#include \"ShalltearAddress.hlsli\"\n"
		"SHALLTEAR_RW_BUFFER(values, 0, 0)\n"
		"[[vk::binding(1, 0)]] Texture2D<float> depth;\n"
		"struct ProbePush { uint2 size; };\n"
		"SHALLTEAR_PUSH_BLOCK(ProbePush, push)\n"
		"[numthreads(9, 1, 1)]\n"
		"void CSMain(uint3 id : SV_DispatchThreadID) {\n"
		"\tuint2 pixel = uint2(push.size.x * (1u + id.x % 3u) / 4u, push.size.y * (1u + id.x / 3u) / 4u);\n"
		"\tvalues.Store(id.x * 4u, asuint(depth.Load(int3(pixel, 0))));\n"
		"}\n";

	constexpr u32 PROBES = 9;

	u64 PatchKey(TerrainImpl::PageKey page, u32 node) {
		return TerrainImpl::PackPageKey(page) ^ (static_cast<u64>(node) << 40);
	}

	class DepthProbePass final : public FramePass {
	public:
		Handle<ShaderAsset> kernel;
		Handle<Camera> camera;
		RHI::BufferHandle values;
		CameraDepth answer;

		void Declare(FramePassPlan& plan) override {
			plan.AddStep();
			answer = plan.ReadCameraDepth(camera);
			plan.Write(values, RHI::ResourceState::UnorderedAccess);
		}

		void Record(ComputeContext& context) override {
			if (!answer.image.IsValid()) {
				return;
			}
			const u32 extent[2] = {static_cast<u32>(answer.size.x), static_cast<u32>(answer.size.y)};
			const ComputeBinding binding{0, values};
			const ComputeTexture texture{1, 0, {}, answer.image};
			context.Dispatch(kernel, {&binding, 1}, {&texture, 1}, {reinterpret_cast<const u8*>(extent), sizeof(extent)}, 1);
		}
	};

	char probeOwner = 0;

	struct Events {
		u32 splits = 0;
		u32 merges = 0;
		u32 descents = 0;
	};

} // anonymous namespace

class TerrainSlideTest : public TerrainRenderFixture {
protected:
	void TearDown() override {
		FramePasses::UnregisterOwnedBy(&probeOwner);
		if (_values.IsValid()) {
			RenderSystem::GetDevice()->DestroyResource(_values);
		}
		if (_target != INVALID_VIEW_TARGET) {
			RenderSystem::DestroyViewTarget(_target);
		}
		TerrainRenderFixture::TearDown();
	}

	bool StandUp() {
		WriteProjectFile("DepthProbe.hlsl", DEPTH_PROBE_KERNEL);
		auto* kernel = static_cast<ShaderAsset*>(AssetDatabase::LoadAsset(Path("project://DepthProbe.hlsl")));
		if (!kernel) {
			return false;
		}
		Handle<Scene> scene = SceneSystem::CreateScene("Ground");
		AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
		MakeTerrain(scene, _walkShape, 1);
		_terrain->SetLoadOnStart(false);
		_camera = SceneSystem::CreateObject("Camera", scene)->AddComponent<Camera>();
		SceneSystem::EndFrame();
		TerrainImpl::TerrainAccess::Tick(*_terrain, 0.0f);
		if (!Runtime()) {
			return false;
		}
		RHI::Device& device = *RenderSystem::GetDevice();
		RHI::BufferDesc valuesDesc;
		valuesDesc.size = PROBES * sizeof(f32);
		valuesDesc.usage = RHI::BufferUsage::Storage | RHI::BufferUsage::TransferSrc;
		_values = device.CreateBufferResource(valuesDesc);
		_probe = std::make_unique<DepthProbePass>();
		_probe->kernel = Handle<ShaderAsset>(kernel);
		_probe->camera = _camera;
		_probe->values = _values;
		_target = RenderSystem::CreateViewTarget({static_cast<i32>(_side), static_cast<i32>(_side)});
		return FramePasses::Register(*_probe, &probeOwner) && _target != INVALID_VIEW_TARGET;
	}

	Vec3 EyeAt(f64 z) const {
		return Vec3(700.0f, static_cast<f32>(ShapeHeight(_walkShape, ModelFactorsX(700.0), ModelFactorsZ(z)) + 3.0), static_cast<f32>(z));
	}

	bool Frame(const Vec3& eye, f32 distances[PROBES]) {
		TerrainImpl::TerrainRuntime* runtime = Runtime();
		runtime->AddViewer(TerrainImpl::StoreViewer{eye - _terrain->GetOwner()->GetWorldPosition(), 1.0f});
		TerrainImpl::TerrainAccess::Tick(*_terrain, 1.0f / 60.0f);
		ViewDesc desc = Looking(eye, eye + Vec3(0.0f, -0.5f, 1.0f), 60.0f);
		desc.camera = _camera;
		RenderSystem::SubmitView(_target, desc);
		RenderSystem::RenderAll();
		RHI::Device& device = *RenderSystem::GetDevice();
		device.WaitIdle();
		Count();
		if (!_probe->answer.image.IsValid()) {
			return false;
		}
		f32 values[PROBES] = {};
		device.ReadbackBuffer(_values, {reinterpret_cast<u8*>(values), sizeof(values)});
		const Mat4 inverse = desc.projection.Inverse();
		for (u32 at = 0; at < PROBES; ++at) {
			const f32 x = (static_cast<f32>(1 + at % 3) / 4.0f) * 2.0f - 1.0f;
			const f32 y = (static_cast<f32>(1 + at / 3) / 4.0f) * 2.0f - 1.0f;
			const Vec4 point = inverse * Vec4(x, y, values[at], 1.0f);
			distances[at] = values[at] > 0.0f ? Vec3(point.x, point.y, point.z).Length() / point.w : 0.0f;
		}
		return true;
	}

	void Count() {
		TerrainImpl::TerrainRuntime* runtime = Runtime();
		for (u32 at = 0; at < runtime->GetSelectionCount(); ++at) {
			if (runtime->GetSelectionView(at).planeCount != 5) {
				continue;
			}
			std::set<u64> now;
			std::set<u64> pages;
			bool split = false;
			bool merge = false;
			bool descent = false;
			for (const TerrainImpl::SelectedPatch& patch : runtime->GetSelection(at)) {
				now.insert(PatchKey(patch.page, patch.node));
				pages.insert(TerrainImpl::PackPageKey(patch.page));
				if (_last.empty() || _last.count(PatchKey(patch.page, patch.node)) > 0) {
					continue;
				}
				descent = descent || (!_lastPages.empty() && _lastPages.count(TerrainImpl::PackPageKey(patch.page)) == 0);
				const u32 local = patch.node - TerrainImpl::NodeFirst(patch.depth);
				const u32 x = local & ((1u << patch.depth) - 1);
				const u32 z = local >> patch.depth;
				split = split || (patch.depth > 0 && _last.count(PatchKey(patch.page, TerrainImpl::NodeIndex(patch.depth - 1, x / 2, z / 2))) > 0);
				merge = merge ||
						(patch.depth + 1 < TerrainImpl::NODE_DEPTHS && _last.count(PatchKey(patch.page, TerrainImpl::NodeIndex(patch.depth + 1, x * 2, z * 2))) > 0);
			}
			_events.splits += split ? 1u : 0u;
			_events.merges += merge ? 1u : 0u;
			_events.descents += descent ? 1u : 0u;
			_last = std::move(now);
			_lastPages = std::move(pages);
		}
	}

	f32 Allowed(f32 distance) const { return 0.02f + 1.5f * distance / (static_cast<f32>(_side) / (2.0f * std::tan(30.0f * Math::DEG_TO_RAD))); }

	void Walk(f32 fullDistance) {
		TerrainImpl::TerrainAccess::SetFullResolutionDistance(*_terrain, fullDistance);
		TerrainImpl::TerrainAccess::Tick(*_terrain, 0.0f);
		const f64 start = 230.0;
		ASSERT_TRUE(Settle(EyeAt(start)));
		f32 previous[PROBES] = {};
		bool havePrevious = false;
		u32 compared = 0;
		for (u32 frame = 0; frame < 6000; ++frame) {
			const f64 z = start + 0.01 * (frame < 3000 ? frame : 6000 - frame);
			f32 distances[PROBES] = {};
			if (!Frame(EyeAt(z), distances)) {
				continue;
			}
			for (u32 at = 0; at < PROBES && havePrevious; ++at) {
				if (distances[at] <= 0.0f || previous[at] <= 0.0f) {
					continue;
				}
				EXPECT_LT(std::abs(distances[at] - previous[at]), Allowed(distances[at])) << "frame " << frame << " probe " << at << " at " << distances[at] << " m";
				++compared;
			}
			std::copy(std::begin(distances), std::end(distances), std::begin(previous));
			havePrevious = true;
		}
		EXPECT_GT(compared, 20000u);
		EXPECT_GT(_events.splits, 0u);
		EXPECT_GT(_events.merges, 0u);
		EXPECT_GT(_events.descents, 0u);
	}

	Handle<Camera> _camera;
	RHI::BufferHandle _values;
	std::unique_ptr<DepthProbePass> _probe;
	ViewTargetId _target = INVALID_VIEW_TARGET;
	std::set<u64> _last;
	std::set<u64> _lastPages;
	Events _events;
	u32 _side = 64;
	Shape _walkShape = Shape::Model;
};

TEST_F(TerrainSlideTest, ArrivalsFadeOverFrames) {
	if (!Ready() || !CompilerAvailable()) {
		GTEST_SKIP() << "no Vulkan device, no shader compiler or engine shaders didn't import";
	}
	ASSERT_TRUE(StandUp());
	const Vec3 eye = EyeAt(200.0);
	f32 previous[PROBES] = {};
	f32 largest[PROBES] = {};
	f32 total[PROBES] = {};
	bool havePrevious = false;
	for (u32 frame = 0; frame < 90; ++frame) {
		f32 distances[PROBES] = {};
		if (!Frame(eye, distances)) {
			continue;
		}
		for (u32 at = 0; at < PROBES && havePrevious; ++at) {
			if (distances[at] > 0.0f && previous[at] > 0.0f) {
				const f32 change = std::abs(distances[at] - previous[at]);
				largest[at] = std::max(largest[at], change);
				total[at] += change;
			}
		}
		std::copy(std::begin(distances), std::end(distances), std::begin(previous));
		havePrevious = true;
	}
	EXPECT_GT(_events.descents, 0u);
	u32 moving = 0;
	for (u32 at = 0; at < PROBES; ++at) {
		if (total[at] < Allowed(previous[at])) {
			continue;
		}
		++moving;
		EXPECT_LT(largest[at], 0.5f * total[at]) << "probe " << at << " moved " << total[at] << " m";
	}
	EXPECT_GT(moving, 0u);
}

TEST_F(TerrainSlideTest, DepthIsContinuousOnAPath) {
	if (!Ready() || !CompilerAvailable()) {
		GTEST_SKIP() << "no Vulkan device, no shader compiler or engine shaders didn't import";
	}
	_side = 128;
	ASSERT_TRUE(StandUp());
	Walk(16.0f);
}

TEST_F(TerrainSlideTest, UnevenErrorsStayContinuous) {
	if (!Ready() || !CompilerAvailable()) {
		GTEST_SKIP() << "no Vulkan device, no shader compiler or engine shaders didn't import";
	}
	_scaledFirst = 1;
	_scaledLast = 1;
	_errorFactor = 12.0f;
	ASSERT_TRUE(StandUp());
	Walk(16.0f);
}

TEST_F(TerrainSlideTest, SmoothTerrainStaysContinuous) {
	if (!Ready() || !CompilerAvailable()) {
		GTEST_SKIP() << "no Vulkan device, no shader compiler or engine shaders didn't import";
	}
	_side = 128;
	_walkShape = Shape::Rolling;
	ASSERT_TRUE(StandUp());
	Walk(16.0f);
}

TEST_F(TerrainSlideTest, ShortRingsStayContinuous) {
	if (!Ready() || !CompilerAvailable()) {
		GTEST_SKIP() << "no Vulkan device, no shader compiler or engine shaders didn't import";
	}
	_side = 128;
	ASSERT_TRUE(StandUp());
	Walk(8.0f);
}

#endif
