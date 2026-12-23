#include "TestsPCH.h"

#include "Graphics/GraphicsSettings.h"
#include "Graphics/OcclusionCulling.h"
#include "Graphics/RenderGraph.h"

#include "ShadingHarness.h"

#include "Shalltear/Core/Graphics/Camera.h"
#include "Shalltear/Core/Graphics/InstancedMeshRenderer.h"
#include "Shalltear/Core/Graphics/LODGroup.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/SkinnedMeshRenderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <utility>
#include <vector>

using namespace Shalltear;
using ShadingTest::MaterialReadbackFixture;

namespace {

	constexpr Vec2I ViewSize{192, 144};
	constexpr u32 CRATES = 480;
	constexpr u32 NEAR_CRATES = 280;
	constexpr u32 EDGE_PIXELS = 4;

	struct Shot {
		Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
	};

	struct Pair {
		Shot culled;
		Shot whole;
		u32 hidden = 0;
	};

	u32 Differing(const Shot& a, const Shot& b, i32 tolerance = 0) {
		if (a.pixels.size() != b.pixels.size() || a.pixels.empty()) {
			return ~0u;
		}
		u32 count = 0;
		for (size_t at = 0; at + 3 < a.pixels.size(); at += 4) {
			i32 worst = 0;
			for (size_t channel = 0; channel < 3; ++channel) {
				worst = std::max(worst, std::abs(static_cast<i32>(a.pixels[at + channel]) - static_cast<i32>(b.pixels[at + channel])));
			}
			count += worst > tolerance ? 1u : 0u;
		}
		return count;
	}

	bool FrameHasPass(const char* name) {
		const GraphicsInternal::RenderGraph* graph = GraphicsInternal::GetFrameGraph();
		for (u32 index = 0; graph && index < graph->GetPassCount(); ++index) {
			if (std::strcmp(graph->GetPass(index).name, name) == 0) {
				return true;
			}
		}
		return false;
	}

	class OcclusionCullingFixture : public MaterialReadbackFixture {
	protected:
		Handle<Scene> _scene;
		bool _isolated = false;
		Handle<MeshAsset> _cube;
		Handle<MeshAsset> _sphere;
		Handle<MaterialAsset> _red;
		Handle<MaterialAsset> _white;
		Handle<MeshRenderer> _floor;
		Handle<MeshRenderer> _wall;
		std::vector<Handle<MeshRenderer>> _crates;
		ViewTargetId _culled = INVALID_VIEW_TARGET;
		ViewTargetId _whole = INVALID_VIEW_TARGET;
		Vec3 _eye{0.0f, 1.6f, 0.0f};
		Vec3 _at{0.0f, 1.6f, 1.0f};
		DebugView _debugView = DebugView::None;
		std::vector<MeshAsset*> _ownedMeshes;
		std::vector<Handle<MaterialAsset>> _whites;

		str ProjectSettingsDocument() const override { return "[Graphics]\n"; }

		void TearDown() override {
			for (const ViewTargetId target : {_culled, _whole}) {
				if (target != INVALID_VIEW_TARGET) {
					RenderSystem::DestroyViewTarget(target);
				}
			}
			if (_scene.IsValid()) {
				SceneSystem::UnloadScene(_scene);
				SceneSystem::EndFrame();
			}
			for (MeshAsset* mesh : _ownedMeshes) {
				mesh->NotifyUnloaded();
				Delete(mesh);
			}
			_ownedMeshes.clear();
			for (const Handle<MaterialAsset>& white : _whites) {
				MaterialAsset::DestroyInstance(white);
			}
			_whites.clear();
			MaterialReadbackFixture::TearDown();
		}

		Handle<MaterialAsset> UnlitMaterial(const char* name, const Color& color, const str& more = "") {
			Asset* unlit = AssetDatabase::LoadAsset(Path("engine://Shaders/Unlit.hlsl"));
			MaterialAsset* material = unlit ? LoadMaterial(name, unlit->assetId, more) : nullptr;
			if (material) {
				material->SetColor("baseColor", color);
			}
			return Handle<MaterialAsset>(material);
		}

		void UseSamples(u32 samples) {
			const Guid id = AssetDatabase::CreateAsset(Path("project://Samples.slprofile"), StringHash("GraphicsProfile"));
			auto* profile = static_cast<GraphicsProfile*>(AssetDatabase::LoadAssetByGuid(id));
			GraphicsSettings* settings = Settings::DeclareCategory<GraphicsSettings>("Graphics", SettingScope::Project, true);
			ASSERT_TRUE(profile && settings);
			profile->msaa = samples;
			settings->qualityProfiles = id.ToString();
			settings->qualityLevel = 0;
			Settings::NotifyChanged("Graphics", "qualityLevel");
		}

		void BuildYard(bool isolated = false) {
			if (!RenderSystem::IsRenderingAvailable()) {
				GTEST_SKIP() << "no Vulkan device available";
			}
			_cube = Handle<MeshAsset>(static_cast<MeshAsset*>(AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Cube)))));
			_sphere = Handle<MeshAsset>(static_cast<MeshAsset*>(AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Sphere)))));
			_red = UnlitMaterial("Red.mat", Color(0.8f, 0.1f, 0.1f, 1.0f));
			_white = UnlitMaterial("White.mat", Color::White());
			ASSERT_TRUE(_cube && _sphere && _red && _white);
			_scene = isolated ? SceneSystem::CreateIsolatedScene("Yard") : SceneSystem::CreateScene("Yard");
			_isolated = isolated;
			_culled = RenderSystem::CreateViewTarget(ViewSize);
			_whole = RenderSystem::CreateViewTarget(ViewSize);
			ASSERT_TRUE(_culled != INVALID_VIEW_TARGET && _whole != INVALID_VIEW_TARGET);
			_floor = AddBox(Vec3(0.0f, -0.25f, 20.0f), Vec3(80.0f, 0.5f, 80.0f), UnlitMaterial("Floor.mat", Color(0.1f, 0.2f, 0.1f, 1.0f)));
			for (u32 crate = 0; crate < CRATES; ++crate) {
				const Vec3 at(-4.75f + 0.5f * static_cast<f32>(crate % 20), 0.25f, 11.0f + 0.5f * static_cast<f32>(crate / 20));
				_whites.push_back(MaterialAsset::CreateInstance(_white));
				_crates.push_back(AddBox(at, Vec3(0.3f, 0.5f, 0.3f), _whites.back()));
			}
			_wall = AddWall();
		}

		Handle<MeshRenderer> AddBox(const Vec3& position, const Vec3& scale, const Handle<MaterialAsset>& material) {
			Handle<SceneObject> object = SceneSystem::CreateObject("Box", _scene);
			object->SetLocalPosition(position);
			object->SetLocalScale(scale);
			Handle<MeshRenderer> renderer = object->AddComponent<MeshRenderer>();
			renderer->SetMesh(_cube);
			renderer->SetMaterial(0, material);
			return renderer;
		}

		Handle<MeshRenderer> AddWall() { return AddBox(Vec3(0.0f, 2.0f, 8.0f), Vec3(12.0f, 4.0f, 0.5f), _red); }

		MeshAsset* MakeBoard(u32 parts = 1) {
			MeshAsset* mesh = New<MeshAsset>(MemTag::Asset);
			for (u32 part = 0; part < parts; ++part) {
				const f32 left = -0.5f + static_cast<f32>(part) / static_cast<f32>(parts);
				const f32 right = -0.5f + static_cast<f32>(part + 1) / static_cast<f32>(parts);
				SubMesh submesh;
				submesh.firstIndex = static_cast<u32>(mesh->indices.size());
				submesh.indexCount = 6;
				submesh.materialSlot = part;
				for (const u32 corner : {0u, 1u, 2u, 0u, 2u, 3u}) {
					mesh->indices.push_back(static_cast<u32>(mesh->vertices.size()) + corner);
				}
				for (const Vec3& corner : {Vec3(left, -0.5f, 0.0f), Vec3(left, 0.5f, 0.0f), Vec3(right, 0.5f, 0.0f), Vec3(right, -0.5f, 0.0f)}) {
					MeshVertex vertex;
					vertex.position = corner;
					vertex.normal = Vec3(0.0f, 0.0f, -1.0f);
					vertex.tangent = Vec3(1.0f, 0.0f, 0.0f);
					mesh->vertices.push_back(vertex);
					submesh.bounds.Encapsulate(corner);
				}
				mesh->bounds.Encapsulate(submesh.bounds);
				mesh->submeshes.push_back(submesh);
			}
			mesh->NotifyLoaded();
			_ownedMeshes.push_back(mesh);
			return mesh;
		}

		ViewDesc View() const {
			ViewDesc desc;
			desc.view = Mat4::LookAt(_eye, _at);
			desc.projection = Mat4::PerspectiveReverseZ(55.0f, static_cast<f32>(ViewSize.x) / static_cast<f32>(ViewSize.y), 0.1f, 100.0f);
			desc.cameraPosition = _eye;
			desc.clearColor = Color(0.2f, 0.3f, 0.5f, 1.0f);
			desc.debugView = _debugView;
			if (_isolated) {
				desc.scenes = {&_scene, 1};
			}
			return desc;
		}

		u32 Frame() {
			SceneSystem::EndFrame();
			ViewDesc desc = View();
			RenderSystem::SubmitView(_culled, desc);
			desc.occlusionCulling = false;
			RenderSystem::SubmitView(_whole, desc);
			RenderSystem::RenderAll();
			return RenderSystem::GetStats().renderersOccluded;
		}

		Pair Draw() {
			Pair pair;
			pair.hidden = Frame();
			EXPECT_TRUE(RenderSystem::ReadbackViewTarget(_culled, pair.culled.pixels, pair.culled.size));
			EXPECT_TRUE(RenderSystem::ReadbackViewTarget(_whole, pair.whole.pixels, pair.whole.size));
			return pair;
		}

		void Settle(u32 wanted = CRATES) {
			u32 frames = 0;
			while (Frame() < wanted && frames < 120) {
				++frames;
			}
			const Pair pair = Draw();
			ASSERT_GE(pair.hidden, wanted) << "after " << frames << " frames";
			EXPECT_EQ(Differing(pair.culled, pair.whole), 0u);
		}

		u32 MapsOnWalk(u32 frames = 60) {
			u32 maps = 0;
			for (u32 frame = 0; frame < frames; ++frame) {
				_eye.x += 0.01f;
				_at.x = _eye.x;
				Frame();
				maps += FrameHasPass("Render.Occluders") ? 1u : 0u;
			}
			return maps;
		}

		struct Change {
			const char* name;
			std::function<void()> apply;
			MeshAsset* wall = nullptr;
		};

		void ExpectShownAtOnce(const std::vector<Change>& changes, u32 visible = 100) {
			for (const Change& change : changes) {
				SCOPED_TRACE(change.name);
				if (!_wall) {
					_wall = AddWall();
				}
				if (change.wall) {
					_wall->SetMesh(Handle<MeshAsset>(change.wall));
				}
				Settle();
				if (HasFatalFailure()) {
					return;
				}
				const Pair before = Draw();
				change.apply();
				for (u32 frame = 0; frame < 4; ++frame) {
					const Pair after = Draw();
					EXPECT_EQ(Differing(after.culled, after.whole), 0u) << "frame " << frame << " after the change, " << after.hidden << " hidden";
					EXPECT_GE(Differing(before.whole, after.whole), visible);
				}
				if (_wall) {
					SceneSystem::Destroy(_wall->GetOwner());
				}
				SceneSystem::EndFrame();
				_wall = {};
			}
		}
	};

	constexpr const char* LIFTED_SHADER = "#define SHALLTEAR_VERTEX_FUNCTION\n"
										  "#pragma shalltear_template unlit\n"
										  "[[vk::binding(0, 1)]] cbuffer ShalltearMaterial { float4 baseColor; };\n"
										  "void ShalltearVertexFunction(ShalltearVertexInput input, inout ShalltearVertexOutput vertex) {\n"
										  "\tvertex.positionOS = input.positionOS + float3(0.0, 12.0, 0.0);\n"
										  "}\n"
										  "void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {\n"
										  "\tsurface.baseColor = baseColor.rgb;\n"
										  "}\n";

	constexpr const char* HOLED_SHADER = "#pragma shalltear_template unlit\n"
										 "[[vk::binding(0, 1)]] cbuffer ShalltearMaterial { float4 baseColor; };\n"
										 "void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {\n"
										 "\tclip(input.uv.x - baseColor.a);\n"
										 "\tsurface.baseColor = baseColor.rgb;\n"
										 "}\n";

	constexpr const char* PLAIN_SHADER = "#pragma shalltear_template unlit\n"
										 "[[vk::binding(0, 1)]] cbuffer ShalltearMaterial { float4 baseColor; };\n"
										 "void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {\n"
										 "\tsurface.baseColor = baseColor.rgb;\n"
										 "}\n";

} // anonymous namespace

TEST_F(OcclusionCullingFixture, WallHidesCratesBehind) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	Settle();
	RenderSystem::SubmitView(_culled, View());
	RenderSystem::RenderAll();
	const GraphicsStats culled = RenderSystem::GetStats();
	EXPECT_FALSE(FrameHasPass("Render.Occluders"));
	ViewDesc desc = View();
	desc.occlusionCulling = false;
	RenderSystem::SubmitView(_whole, desc);
	RenderSystem::RenderAll();
	const GraphicsStats whole = RenderSystem::GetStats();
	EXPECT_EQ(culled.renderersOccluded, CRATES);
	EXPECT_EQ(whole.renderersOccluded, 0u);
	EXPECT_EQ(whole.drawCalls + whole.drawCallsSaved, culled.drawCalls + culled.drawCallsSaved + CRATES);
}

TEST_F(OcclusionCullingFixture, MapsFollowDrawCallsSaved) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	Settle();
	EXPECT_GT(MapsOnWalk(), 50u);
	for (u32 crate = CRATES / 2; crate < CRATES; ++crate) {
		SceneSystem::Destroy(_crates[crate]->GetOwner());
	}
	MapsOnWalk();
	EXPECT_LT(MapsOnWalk(), 15u);
	_debugView = DebugView::Normals;
	MapsOnWalk();
	EXPECT_GT(MapsOnWalk(), 50u);
	for (u32 crate = 0; crate < CRATES / 2; ++crate) {
		_crates[crate]->SetMaterial(0, _white);
	}
	MapsOnWalk();
	EXPECT_LT(MapsOnWalk(), 15u);
	for (u32 crate = 0; crate < CRATES / 2; ++crate) {
		_crates[crate]->SetMesh(Handle<MeshAsset>(MakeBoard()));
	}
	MapsOnWalk();
	EXPECT_GT(MapsOnWalk(), 50u);
}

TEST_F(OcclusionCullingFixture, PrepassSkipsHiddenToo) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	_debugView = DebugView::Normals;
	Settle();
	const auto draws = [&](ViewTargetId target, bool culls) {
		ViewDesc desc = View();
		desc.occlusionCulling = culls;
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
		const GraphicsStats stats = RenderSystem::GetStats();
		return stats.drawCalls + stats.drawCallsSaved;
	};
	const u32 culled = draws(_culled, true);
	EXPECT_EQ(draws(_whole, false), culled + 2 * CRATES);
}

TEST_F(OcclusionCullingFixture, WallPartsHideWhatTheyCover) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	const auto drawsOnWalk = [&](MeshAsset* board) {
		_wall->SetMesh(Handle<MeshAsset>(board));
		for (u32 part = 0; part < board->submeshes.size(); ++part) {
			_wall->SetMaterial(part, _red);
		}
		Settle();
		EXPECT_GE(MapsOnWalk(8), 6u);
		EXPECT_TRUE(FrameHasPass("Render.Occluders"));
		return RenderSystem::GetStats().drawCalls;
	};
	const u32 whole = drawsOnWalk(MakeBoard());
	EXPECT_EQ(drawsOnWalk(MakeBoard(3)), whole + 2 * 2);
	const Handle<MaterialAsset> glass = UnlitMaterial("Glass.mat", Color(0.1f, 0.1f, 0.8f, 0.5f), "\t\"blend\": \"alpha\"");
	const Handle<MaterialAsset> backs = UnlitMaterial("Backs.mat", Color(0.8f, 0.1f, 0.1f, 1.0f), "\t\"cull\": \"front\"");
	for (const Handle<MaterialAsset>& middle : {glass, backs, Handle<MaterialAsset>(), glass}) {
		_wall->SetMaterial(1, middle);
		u32 hidden = 0;
		for (u32 frame = 0; frame < 50; ++frame) {
			const Pair pair = Draw();
			ASSERT_EQ(Differing(pair.culled, pair.whole), 0u) << "frame " << frame << ", " << pair.hidden << " hidden";
			hidden = pair.hidden;
		}
		EXPECT_GT(hidden, 20u);
		EXPECT_LT(hidden, CRATES);
	}
}

TEST_F(OcclusionCullingFixture, WallChangesShowAtOnce) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	const Handle<MaterialAsset> glass = UnlitMaterial("Glass.mat", Color(0.1f, 0.1f, 0.8f, 0.5f), "\t\"blend\": \"alpha\"");
	const Handle<MaterialAsset> backs = UnlitMaterial("Backs.mat", Color(0.8f, 0.1f, 0.1f, 1.0f), "\t\"cull\": \"front\"");
	MeshAsset* board = MakeBoard();
	const Handle<LODGroup> group = SceneSystem::CreateObject("Group", _scene)->AddComponent<LODGroup>();
	group->AddLevel(0.0f);
	const auto wall = [&]() -> SceneObject& { return *_wall->GetOwner(); };
	ExpectShownAtOnce({
		{"move", [&] { wall().SetLocalPosition(Vec3(9.0f, 2.0f, 8.0f)); }},
		{"turn", [&] { wall().SetLocalRotation(Quat::AngleAxis(80.0f, Vec3::Up())); }},
		{"scale", [&] { wall().SetLocalScale(Vec3(12.0f, 0.5f, 0.5f)); }},
		{"mesh", [&] { _wall->SetMesh(_sphere); }},
		{"no mesh", [&] { _wall->SetMesh({}); }},
		{"material", [&] { _wall->SetMaterial(0, glass); }},
		{"shadows only", [&] { _wall->SetCastShadows(ShadowCasting::ShadowsOnly); }},
		{"layers", [&] { _wall->SetRenderingLayerMask(0); }},
		{"cull", [&] { _wall->SetMaterial(0, backs); }, board},
		{"vertices",
		 [&] {
			 for (MeshVertex& vertex : board->vertices) {
				 vertex.position.y *= 0.2f;
			 }
			 RenderSystem::GetDevice()->UploadBuffer(board->vertexBuffer, {reinterpret_cast<const u8*>(board->vertices.data()), board->vertices.size() * sizeof(MeshVertex)});
		 },
		 board},
		{"disable", [&] { _wall->SetEnabled(false); }},
		{"deactivate", [&] { wall().SetActive(false); }},
		{"destroy",
		 [&] {
			 SceneSystem::Destroy(_wall->GetOwner());
			 _wall = {};
		 }},
		{"join a level",
		 [&] {
			 group->EditLevel(0).objects.push_back(_wall->GetOwner());
			 group->EditLevel(0).screenRelativeHeight = 5.0f;
		 }},
	});
}

TEST_F(OcclusionCullingFixture, CrateChangesShowAtOnce) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	Settle();
	Pair last = Draw();
	const auto expectShown = [&](const char* name, u32 visible) {
		SCOPED_TRACE(name);
		const Pair now = Draw();
		EXPECT_EQ(Differing(now.culled, now.whole), 0u);
		EXPECT_GE(Differing(last.whole, now.whole), visible);
		last = now;
	};
	_crates[10]->GetOwner()->SetLocalPosition(Vec3(0.0f, 6.0f, 12.0f));
	expectShown("lift", 5);
	_crates[11]->GetOwner()->SetLocalScale(Vec3(1.0f, 20.0f, 1.0f));
	expectShown("grow", 20);
	_crates.push_back(AddBox(Vec3(0.0f, 1.5f, 6.0f), Vec3(0.5f, 0.5f, 0.5f), _white));
	expectShown("add before the wall", 20);
	_crates.push_back(AddBox(Vec3(2.0f, 1.0f, 12.0f), Vec3(0.5f, 0.5f, 0.5f), _white));
	expectShown("add behind the wall", 0);
	EXPECT_EQ(last.hidden, CRATES - 1);
}

TEST_F(OcclusionCullingFixture, WalkMatchesWholeView) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	SceneSystem::Destroy(_wall->GetOwner());
	AddBox(Vec3(-3.15f, 2.0f, 8.0f), Vec3(6.0f, 4.0f, 0.5f), _red);
	AddBox(Vec3(3.15f, 2.0f, 8.0f), Vec3(6.0f, 4.0f, 0.5f), _red);
	AddBox(Vec3(-1.5f, 1.0f, 4.0f), Vec3(0.3f, 2.0f, 0.3f), _red);
	Settle(CRATES / 2);
	u32 culling = 0;
	u32 slits = 0;
	for (u32 frame = 0; frame < 60; ++frame) {
		const f32 t = static_cast<f32>(frame) - 30.0f;
		_eye = Vec3(0.05f * t, 1.6f + 0.1f * std::sin(0.4f * t), 0.02f * t);
		_at = _eye + Vec3(0.15f * std::sin(0.2f * t), 0.05f * std::sin(0.3f * t), 1.0f);
		const Pair pair = Draw();
		EXPECT_LE(Differing(pair.culled, pair.whole, 2), EDGE_PIXELS) << "frame " << frame << ", " << pair.hidden << " hidden";
		culling += pair.hidden > CRATES / 2 ? 1u : 0u;
		slits += pair.hidden > 0 && pair.hidden < CRATES ? 1u : 0u;
	}
	EXPECT_GT(culling, 50u);
	EXPECT_GT(slits, 5u);
	EXPECT_TRUE(FrameHasPass("Render.Occluders"));
	EXPECT_TRUE(FrameHasPass("Render.OccluderCells"));
}

TEST_F(OcclusionCullingFixture, CameraCutsShowAtOnce) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	Settle();
	const Vec3 eyes[] = {{0.0f, 1.6f, 24.0f}, {0.0f, 8.0f, 0.0f}, {-14.0f, 1.6f, 12.0f}, {0.0f, 1.6f, 6.5f}, {0.0f, 1.6f, 9.5f}, {0.0f, 1.6f, 0.0f}};
	for (const Vec3& eye : eyes) {
		_eye = eye;
		_at = Vec3(0.0f, 0.5f, 13.0f);
		for (u32 frame = 0; frame < 5; ++frame) {
			const Pair pair = Draw();
			EXPECT_EQ(Differing(pair.culled, pair.whole), 0u) << "eye z " << eye.z << " frame " << frame << ", " << pair.hidden << " hidden";
		}
	}
}

TEST_F(OcclusionCullingFixture, PinholesShowAtRest) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	SceneSystem::Destroy(_wall->GetOwner());
	constexpr f32 half = 0.02f;
	AddBox(Vec3(-3.0f - 0.5f * half, 2.0f, 8.0f), Vec3(6.0f - half, 4.0f, 0.002f), _red);
	AddBox(Vec3(3.0f + 0.5f * half, 2.0f, 8.0f), Vec3(6.0f - half, 4.0f, 0.002f), _red);
	AddBox(Vec3(0.0f, 0.8f - 0.5f * half, 8.0f), Vec3(2.0f * half, 1.6f - half, 0.002f), _red);
	AddBox(Vec3(0.0f, 2.8f + 0.5f * half, 8.0f), Vec3(2.0f * half, 2.4f - half, 0.002f), _red);
	AddBox(Vec3(0.0f, 1.6f, 11.0f), Vec3(1.0f, 1.0f, 0.2f), _white);
	for (u32 crate = NEAR_CRATES; crate < CRATES; ++crate) {
		SceneSystem::Destroy(_crates[crate]->GetOwner());
	}
	Settle(NEAR_CRATES);
	u32 shown = 0;
	for (u32 step = 0; step < 12; ++step) {
		_eye = Vec3(0.007f * static_cast<f32>(step), 1.6f + 0.009f * static_cast<f32>(step), 0.0f);
		_at = _eye + Vec3(0.0f, 0.0f, 1.0f);
		for (u32 frame = 0; frame < 5; ++frame) {
			Frame();
		}
		const Pair pair = Draw();
		EXPECT_EQ(Differing(pair.culled, pair.whole), 0u) << "step " << step << ", " << pair.hidden << " hidden";
		EXPECT_GE(pair.hidden, NEAR_CRATES);
		shown += pair.hidden == NEAR_CRATES ? 1u : 0u;
	}
	EXPECT_GT(shown, 3u);
}

TEST_F(OcclusionCullingFixture, MultisampledEdgesShowAtRest) {
	UseSamples(4);
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	Frame();
	ASSERT_EQ(RenderSystem::GetSampleCount(), 4u);
	constexpr f32 center = 0.5f * static_cast<f32>(ViewSize.y);
	constexpr f32 wallTop = 24.45f;
	const f32 scale = center * View().projection(1, 1);
	_eye.y = 4.0f - 7.75f * (center - wallTop) / scale;
	_at.y = _eye.y;
	const Handle<MeshRenderer> board = AddBox(Vec3(0.0f, 1.0f, 11.001f), Vec3(1.0f, 1.0f, 0.002f), _white);
	Settle(CRATES + 1);
	u32 covered = 0;
	u32 shown = 0;
	for (u32 step = 0; step < 30; ++step) {
		const f32 top = wallTop + 1.0f - 0.05f * static_cast<f32>(step);
		board->GetOwner()->SetLocalPosition(Vec3(0.0f, _eye.y + 11.0f * (center - top) / scale - 0.5f, 11.001f));
		const Pair pair = Draw();
		EXPECT_EQ(Differing(pair.culled, pair.whole), 0u) << "step " << step << ", " << pair.hidden << " hidden";
		(pair.hidden == CRATES ? shown : covered) += 1;
	}
	EXPECT_GT(covered, 5u);
	EXPECT_GT(shown, 5u);
}

TEST_F(OcclusionCullingFixture, MultisampledViewMatches) {
	UseSamples(4);
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	Frame();
	ASSERT_EQ(RenderSystem::GetSampleCount(), 4u);
	Settle();
	for (u32 frame = 0; frame < 12; ++frame) {
		_eye.x += 0.08f;
		_at.x = _eye.x;
		const Pair pair = Draw();
		EXPECT_LE(Differing(pair.culled, pair.whole, 2), EDGE_PIXELS) << "frame " << frame;
		EXPECT_GT(pair.hidden, CRATES / 2) << "frame " << frame;
	}
}

TEST_F(OcclusionCullingFixture, OtherRenderersHideToo) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	const Handle<InstancedMeshRenderer> field = SceneSystem::CreateObject("Field", _scene)->AddComponent<InstancedMeshRenderer>();
	field->SetMesh(_cube);
	field->SetMaterial(0, _white);
	for (u32 i = 0; i < 20; ++i) {
		MeshInstance instance;
		instance.position = Vec3(-3.0f + 0.3f * static_cast<f32>(i), 0.5f, 10.0f);
		instance.scale = Vec3(0.2f, 0.2f, 0.2f);
		field->AddInstance(instance);
	}
	const Handle<SkinnedMeshRenderer> skinned = SceneSystem::CreateObject("Skinned", _scene)->AddComponent<SkinnedMeshRenderer>();
	skinned->SetMesh(_cube);
	skinned->SetMaterial(0, _white);
	skinned->GetOwner()->SetLocalPosition(Vec3(1.0f, 1.0f, 10.0f));
	_crates[0]->SetMaterial(0, UnlitMaterial("Clear.mat", Color(1.0f, 1.0f, 1.0f, 0.5f), "\t\"blend\": \"alpha\""));
	Settle(CRATES + 2);
	MeshInstance tall;
	tall.position = Vec3(0.0f, 5.0f, 10.0f);
	field->AddInstance(tall);
	Pair pair = Draw();
	EXPECT_EQ(pair.hidden, CRATES + 1);
	EXPECT_EQ(Differing(pair.culled, pair.whole), 0u);
	skinned->GetOwner()->SetLocalPosition(Vec3(1.0f, 5.0f, 10.0f));
	pair = Draw();
	EXPECT_EQ(pair.hidden, CRATES);
	EXPECT_EQ(Differing(pair.culled, pair.whole), 0u);
}

TEST_F(OcclusionCullingFixture, IsolatedSceneHidesToo) {
	BuildYard(true);
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	const Handle<Scene> world = SceneSystem::CreateScene("World");
	SceneSystem::CreateObject("Outside", world)->AddComponent<MeshRenderer>()->SetMesh(_cube);
	ExpectShownAtOnce({
		{"move", [&] { _wall->GetOwner()->SetLocalPosition(Vec3(9.0f, 2.0f, 8.0f)); }},
		{"disable", [&] { _wall->SetEnabled(false); }},
	});
	SceneSystem::UnloadScene(world);
}

TEST_F(OcclusionCullingFixture, MeshWithUnsetBoundsDraws) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	Settle();
	const Pair before = Draw();
	const AABB bounds = _sphere->bounds;
	_sphere->bounds = AABB();
	const Handle<MeshRenderer> tall = AddBox(Vec3(0.0f, 0.5f, 12.0f), Vec3(1.0f, 14.0f, 1.0f), _white);
	tall->SetMesh(_sphere);
	const Pair above = Draw();
	EXPECT_EQ(Differing(above.culled, above.whole), 0u);
	EXPECT_GE(Differing(before.whole, above.whole), 20u);
	EXPECT_EQ(above.hidden, CRATES);
	_sphere->bounds = bounds;
}

TEST_F(OcclusionCullingFixture, BoundsMarginHidesMovedVertices) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	Settle();
	const std::pair<const char*, u32> margins[] = {{"0", CRATES}, {"0.3", CRATES}, {"12", CRATES - 1}};
	for (const auto& [margin, hidden] : margins) {
		SCOPED_TRACE(margin);
		const str name = str("Margin") + margin;
		WriteProjectFile((name + ".hlsl").c_str(), str("#pragma shalltear_bounds_margin ") + margin + "\n" + LIFTED_SHADER);
		const Asset* shader = AssetDatabase::LoadAsset(Path("project://" + name + ".hlsl"));
		ASSERT_NE(shader, nullptr);
		_crates[30]->SetMaterial(0, Handle<MaterialAsset>(LoadMaterial((name + ".mat").c_str(), shader->assetId, "\t\"colors\": { \"baseColor\": [1, 1, 0, 1] }")));
		EXPECT_EQ(Draw().hidden, hidden);
	}
}

TEST_F(OcclusionCullingFixture, MovedAndSeenThroughCratesDraw) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	WriteProjectFile("Lifted.hlsl", LIFTED_SHADER);
	const Asset* lifted = AssetDatabase::LoadAsset(Path("project://Lifted.hlsl"));
	ASSERT_NE(lifted, nullptr);
	Settle();
	const Pair before = Draw();
	_crates[30]->SetMaterial(0, Handle<MaterialAsset>(LoadMaterial("Lifted.mat", lifted->assetId, "\t\"colors\": { \"baseColor\": [1, 1, 0, 1] }")));
	const Pair above = Draw();
	EXPECT_EQ(Differing(above.culled, above.whole), 0u);
	EXPECT_GE(Differing(before.whole, above.whole), 4u);
	const std::pair<str, str> looks[] = {{"Off", "depth off"}, {"Farther", "depth_compare farther"}, {"Always", "depth_compare always"}};
	for (const auto& [name, depth] : looks) {
		SCOPED_TRACE(name.c_str());
		WriteProjectFile((name + ".hlsl").c_str(), "#pragma shalltear_blend additive\n#pragma shalltear_" + depth + "\n" + PLAIN_SHADER);
		const Asset* seen = AssetDatabase::LoadAsset(Path("project://" + name + ".hlsl"));
		ASSERT_NE(seen, nullptr);
		_crates[50]->SetMaterial(0, Handle<MaterialAsset>(LoadMaterial((name + ".mat").c_str(), seen->assetId, "\t\"colors\": { \"baseColor\": [0, 1, 0, 1] }")));
		const Pair through = Draw();
		EXPECT_EQ(Differing(through.culled, through.whole), 0u);
		EXPECT_GE(Differing(above.whole, through.whole), 4u);
		EXPECT_EQ(through.hidden, CRATES - 2);
	}
}

TEST_F(OcclusionCullingFixture, SeeThroughWallsHideNothing) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	SceneSystem::Destroy(_floor->GetOwner());
	_wall->SetMaterial(0, UnlitMaterial("Glass.mat", Color(0.1f, 0.1f, 0.8f, 0.5f), "\t\"blend\": \"alpha\""));
	for (u32 frame = 0; frame < 10; ++frame) {
		EXPECT_EQ(Frame(), 0u) << "frame " << frame;
		EXPECT_FALSE(FrameHasPass("Render.Occluders")) << "frame " << frame;
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	WriteProjectFile("Holed.hlsl", HOLED_SHADER);
	const Asset* holed = AssetDatabase::LoadAsset(Path("project://Holed.hlsl"));
	ASSERT_NE(holed, nullptr);
	const Handle<MaterialAsset> walls[] = {UnlitMaterial("Clipped.mat", Color::White(), "\t\"alphaClip\": 0.5"),
										   Handle<MaterialAsset>(LoadMaterial("Holed.mat", holed->assetId, "\t\"colors\": { \"baseColor\": [1, 1, 1, 0.5] }"))};
	for (const Handle<MaterialAsset>& wall : walls) {
		_wall->SetMaterial(0, wall);
		for (u32 frame = 0; frame < 40; ++frame) {
			EXPECT_EQ(Frame(), 0u) << "frame " << frame;
		}
		const Pair pair = Draw();
		EXPECT_EQ(Differing(pair.culled, pair.whole), 0u);
	}
}

TEST_F(OcclusionCullingFixture, BiasedDepthSkipsTheCull) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	const auto biased = [&](const str& name, const char* bias) {
		WriteProjectFile((name + ".hlsl").c_str(), str("#pragma shalltear_depth_bias ") + bias + "\n" + PLAIN_SHADER);
		const Asset* shader = AssetDatabase::LoadAsset(Path("project://" + name + ".hlsl"));
		return Handle<MaterialAsset>(shader ? LoadMaterial((name + ".mat").c_str(), shader->assetId, "\t\"colors\": { \"baseColor\": [0, 1, 0, 1] }") : nullptr);
	};
	const Handle<MaterialAsset> pulled = biased("Pulled", "60000000 0");
	const Handle<MaterialAsset> sloped = biased("Sloped", "0 1");
	ASSERT_TRUE(pulled && sloped);
	Settle();
	const Pair before = Draw();
	_crates[50]->SetMaterial(0, pulled);
	const Pair shown = Draw();
	EXPECT_EQ(shown.hidden, CRATES - 1);
	EXPECT_EQ(Differing(shown.culled, shown.whole), 0u);
	EXPECT_GE(Differing(before.whole, shown.whole), 4u);
	_wall->SetMaterial(0, sloped);
	for (u32 frame = 0; frame < 40; ++frame) {
		EXPECT_EQ(Frame(), 0u) << "frame " << frame;
	}
}

TEST_F(OcclusionCullingFixture, HiddenCrateStillCasts) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	const Handle<SceneObject> sun = SceneSystem::CreateObject("Sun", _scene);
	sun->SetLocalRotation(Quat::LookRotation(Vec3(0.0f, -0.35f, -1.0f).Normalized()));
	sun->AddComponent<Light>()->SetIntensity(2.0f);
	AddBox(Vec3(0.0f, 0.01f, 3.0f), Vec3(20.0f, 0.02f, 8.0f), {});
	const Handle<MeshRenderer> tower = AddBox(Vec3(0.0f, 3.0f, 12.0f), Vec3(2.0f, 3.0f, 0.5f), _white);
	_wall->SetCastShadows(ShadowCasting::Off);
	Settle(CRATES + 1);
	const Pair casting = Draw();
	tower->SetCastShadows(ShadowCasting::Off);
	const Pair open = Draw();
	EXPECT_EQ(Differing(open.culled, open.whole), 0u);
	EXPECT_GE(Differing(casting.culled, open.culled), 100u);
}

TEST_F(OcclusionCullingFixture, OneCameraDrawsTwoTargets) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	const Handle<SceneObject> eye = SceneSystem::CreateObject("Eye", _scene);
	eye->SetLocalPosition(_eye);
	const Handle<Camera> camera = eye->AddComponent<Camera>();
	const Handle<Camera> cameras[] = {camera};
	RenderSystem::SetSceneCamerasRenderToWindows(false);
	RenderSystem::ResizeViewTarget(_whole, {256, 96});
	const auto draw = [&](Shot(&shots)[2]) {
		SceneSystem::EndFrame();
		RenderSystem::SubmitCameras(_culled, cameras);
		RenderSystem::SubmitCameras(_whole, cameras);
		RenderSystem::RenderAll();
		EXPECT_TRUE(RenderSystem::ReadbackViewTarget(_culled, shots[0].pixels, shots[0].size));
		EXPECT_TRUE(RenderSystem::ReadbackViewTarget(_whole, shots[1].pixels, shots[1].size));
	};
	Shot culled[2];
	for (u32 frame = 0; frame < 12; ++frame) {
		draw(culled);
	}
	EXPECT_EQ(RenderSystem::GetStats().renderersOccluded, CRATES);
	camera->SetOcclusionCulling(false);
	Shot whole[2];
	draw(whole);
	EXPECT_EQ(Differing(culled[0], whole[0]), 0u);
	EXPECT_EQ(Differing(culled[1], whole[1]), 0u);
	RenderSystem::SetSceneCamerasRenderToWindows(true);
}

TEST_F(OcclusionCullingFixture, ResizedTargetStartsOver) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	Settle();
	for (const Vec2I size : {Vec2I(128, 96), Vec2I(256, 192)}) {
		RenderSystem::ResizeViewTarget(_culled, size);
		RenderSystem::ResizeViewTarget(_whole, size);
		const Pair pair = Draw();
		EXPECT_EQ(pair.hidden, 0u);
		EXPECT_EQ(Differing(pair.culled, pair.whole), 0u);
		Settle();
	}
}

TEST_F(OcclusionCullingFixture, LostDeviceRecovers) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	Settle();
	RenderSystem::GetDevice()->SimulateLoss();
	for (u32 frame = 0; frame < 3; ++frame) {
		Frame();
	}
	ASSERT_FALSE(RenderSystem::GetDevice()->IsLost());
	Settle();
}

TEST_F(OcclusionCullingFixture, IdleViewReleasesItsBuffers) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	ViewDesc desc = View();
	desc.occlusionCulling = false;
	const auto drawWhole = [&](u32 frames) {
		for (u32 frame = 0; frame < frames; ++frame) {
			RenderSystem::SubmitView(_whole, desc);
			RenderSystem::RenderAll();
		}
		return RenderSystem::GetStats().liveBuffers;
	};
	const u32 before = drawWhole(3);
	Settle();
	const u32 used = drawWhole(1);
	EXPECT_GE(used, before + 2);
	EXPECT_EQ(drawWhole(200), used - 2);
}

TEST_F(OcclusionCullingFixture, FewRenderersNeedNoCull) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	for (u32 crate = 100; crate < CRATES; ++crate) {
		SceneSystem::Destroy(_crates[crate]->GetOwner());
	}
	for (u32 frame = 0; frame < 12; ++frame) {
		EXPECT_EQ(Frame(), 0u);
		EXPECT_FALSE(FrameHasPass("Render.Occluders"));
	}
}

TEST_F(OcclusionCullingFixture, CameraPropertyTurnsItOff) {
	BuildYard();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	const Handle<SceneObject> eye = SceneSystem::CreateObject("Eye", _scene);
	eye->SetLocalPosition(_eye);
	const Handle<Camera> camera = eye->AddComponent<Camera>();
	const Handle<Camera> cameras[] = {camera};
	RenderSystem::SetSceneCamerasRenderToWindows(false);
	const auto draw = [&](Shot& shot) {
		SceneSystem::EndFrame();
		RenderSystem::SubmitCameras(_culled, cameras);
		RenderSystem::RenderAll();
		EXPECT_TRUE(RenderSystem::ReadbackViewTarget(_culled, shot.pixels, shot.size));
		return RenderSystem::GetStats().renderersOccluded;
	};
	EXPECT_TRUE(camera->GetOcclusionCulling());
	Shot culled;
	for (u32 frame = 0; frame < 12; ++frame) {
		draw(culled);
	}
	EXPECT_EQ(draw(culled), CRATES);
	camera->SetOcclusionCulling(false);
	Shot whole;
	EXPECT_EQ(draw(whole), 0u);
	EXPECT_EQ(Differing(culled, whole), 0u);
	RenderSystem::SetSceneCamerasRenderToWindows(true);
	Settle();
	ViewDesc desc = View();
	desc.camera = camera;
	RenderSystem::SubmitView(_culled, desc);
	RenderSystem::RenderAll();
	EXPECT_EQ(RenderSystem::GetStats().renderersOccluded, 0u);
}
