#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainRenderFixture.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

using namespace Shalltear;
using namespace TerrainTest;

namespace {

	constexpr u32 CRATES = 600;

} // anonymous namespace

class TerrainOcclusionTest : public TerrainRenderFixture {
protected:
	struct Shot {
		Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
	};

	Handle<Scene> _scene;
	std::vector<Handle<MaterialAsset>> _whites;
	ViewTargetId _culled = INVALID_VIEW_TARGET;
	ViewTargetId _whole = INVALID_VIEW_TARGET;
	Vec2I _size{128, 128};
	Vec3 _eye{-70.0f, 4.0f, 0.0f};
	Vec3 _ahead{1.0f, 0.05f, 0.0f};
	u32 _hidden = 0;

	void Open() {
		if (!Ready()) {
			GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
		}
		_scene = SceneSystem::CreateScene("Ground");
		MakeTerrain(_scene, Shape::Ridge, 1);
		ASSERT_TRUE(Settle(_eye));
		Asset* cube = AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Cube)));
		MaterialAsset* white = LoadUnlitColor("White.mat", Color::White());
		ASSERT_TRUE(cube && white);
		for (u32 crate = 0; crate < CRATES; ++crate) {
			Handle<SceneObject> object = SceneSystem::CreateObject("Crate", _scene);
			object->SetLocalPosition(Vec3(45.0f + 1.5f * static_cast<f32>(crate / 30), 1.5f, 1.5f * (static_cast<f32>(crate % 30) - 14.5f)));
			Handle<MeshRenderer> renderer = object->AddComponent<MeshRenderer>();
			renderer->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(cube)));
			_whites.push_back(MaterialAsset::CreateInstance(Handle<MaterialAsset>(white)));
			renderer->SetMaterial(0, _whites.back());
		}
		_culled = RenderSystem::CreateViewTarget(_size);
		_whole = RenderSystem::CreateViewTarget(_size);
	}

	void TearDown() override {
		for (const ViewTargetId target : {_culled, _whole}) {
			if (target != INVALID_VIEW_TARGET) {
				RenderSystem::DestroyViewTarget(target);
			}
		}
		for (const Handle<MaterialAsset>& white : _whites) {
			MaterialAsset::DestroyInstance(white);
		}
		TerrainRenderFixture::TearDown();
	}

	u32 Differing(i32 tolerance = 0) {
		SceneSystem::EndFrame();
		ViewDesc desc = Looking(_eye, _eye + _ahead, 60.0f);
		RenderSystem::SubmitView(_culled, desc);
		desc.occlusionCulling = false;
		RenderSystem::SubmitView(_whole, desc);
		RenderSystem::RenderAll();
		_hidden = RenderSystem::GetStats().renderersOccluded;
		Shot culled;
		if (!RenderSystem::ReadbackViewTarget(_culled, culled.pixels, culled.size) || !RenderSystem::ReadbackViewTarget(_whole, _last.pixels, _last.size)) {
			return ~0u;
		}
		u32 differing = 0;
		for (size_t at = 0; at + 3 < culled.pixels.size(); at += 4) {
			i32 worst = 0;
			for (size_t channel = 0; channel < 3; ++channel) {
				worst = std::max(worst, std::abs(static_cast<i32>(culled.pixels[at + channel]) - static_cast<i32>(_last.pixels[at + channel])));
			}
			differing += worst > tolerance ? 1u : 0u;
		}
		return differing;
	}

	u32 White() const {
		u32 white = 0;
		for (size_t at = 0; at + 3 < _last.pixels.size(); at += 4) {
			white += std::min({_last.pixels[at], _last.pixels[at + 1], _last.pixels[at + 2]}) > 240 ? 1u : 0u;
		}
		return white;
	}

	void SettleHidden() {
		for (u32 frame = 0; frame < 120 && _hidden < CRATES; ++frame) {
			ASSERT_EQ(Differing(), 0u) << "frame " << frame;
		}
		ASSERT_EQ(_hidden, CRATES);
	}

	Shot _last;
};

TEST_F(TerrainOcclusionTest, RidgeHidesCratesOnWalk) {
	Open();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	SettleHidden();
	EXPECT_EQ(White(), 0u);
	u32 hiding = 0;
	for (u32 frame = 0; frame < 50; ++frame) {
		const f32 t = static_cast<f32>(frame);
		_eye = Vec3(-70.0f + 0.15f * t, 4.0f + 0.05f * std::sin(0.7f * t), 0.08f * t);
		_ahead = Vec3(1.0f, 0.05f, 0.3f * std::sin(0.08f * t));
		EXPECT_LE(Differing(2), 2u) << "frame " << frame << ", " << _hidden << " hidden";
		hiding += _hidden > CRATES * 3 / 4 ? 1u : 0u;
	}
	EXPECT_GT(hiding, 45u);
}

TEST_F(TerrainOcclusionTest, RisingCameraSeesOverRidge) {
	const auto aim = [&] { _ahead = Vec3(120.0f, -_eye.y, 0.0f).Normalized(); };
	_size = Vec2I(512, 512);
	_eye.y = 70.0f;
	aim();
	Open();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	SettleHidden();
	u32 peeking = 0;
	for (u32 frame = 0; frame < 60; ++frame) {
		_eye.y += 0.7f;
		aim();
		EXPECT_LE(Differing(2), 2u) << "frame " << frame << ", " << _hidden << " hidden";
		peeking += _hidden > 0 && White() > 0 ? 1u : 0u;
	}
	EXPECT_GT(peeking, 5u);
	EXPECT_EQ(_hidden, 0u);
}

TEST_F(TerrainOcclusionTest, ChangedGroundShowsAtOnce) {
	Open();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	const auto expectShown = [&](const char* change) {
		SCOPED_TRACE(change);
		for (u32 frame = 0; frame < 4; ++frame) {
			EXPECT_EQ(Differing(), 0u) << "frame " << frame << ", " << _hidden << " hidden";
			EXPECT_GT(White(), 30u);
		}
	};
	SettleHidden();
	_terrain->GetOwner()->SetLocalPosition(Vec3(0.0f, -45.0f, 0.0f));
	expectShown("lower");
	_terrain->GetOwner()->SetLocalPosition(Vec3::Zero());
	SettleHidden();
	TerrainImpl::TerrainAccess::SetDraw(*_terrain, false);
	expectShown("draw off");
	TerrainImpl::TerrainAccess::SetDraw(*_terrain, true);
	SettleHidden();
	const std::vector<u8> flat(static_cast<size_t>(TerrainImpl::HEIGHT_RANGE) * Runtime()->GetPools()->GetSlotCount(), 0x01);
	RenderSystem::GetDevice()->UploadBuffer(Runtime()->GetPools()->GetHeights(), flat);
	expectShown("heights");
}

TEST_F(TerrainOcclusionTest, ProjectGroundHidesWhenStill) {
	Open();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	WriteProjectFile("Ground.hlsl", GROUND_SHADER);
	WriteProjectFile("Swaying.hlsl", str("#define SWAYS\n") + GROUND_SHADER);
	str holed = str("#define HOLES\n") + GROUND_SHADER;
	holed.replace(holed.find("clip value"), 10, "value");
	WriteProjectFile("Holed.hlsl", holed);
	const Asset* still = AssetDatabase::LoadAsset(Path("project://Ground.hlsl"));
	ASSERT_NE(still, nullptr);
	const str color = "\t\"colors\": { \"baseColor\": [0.2, 0.4, 0.2, 1] }";
	_terrain->SetMaterial(Handle<MaterialAsset>(LoadMaterial("Ground.mat", still->assetId, color)));
	SettleHidden();
	for (const str& name : {str("Swaying"), str("Holed")}) {
		SCOPED_TRACE(name.c_str());
		const Asset* shader = AssetDatabase::LoadAsset(Path("project://" + name + ".hlsl"));
		ASSERT_NE(shader, nullptr);
		_terrain->SetMaterial(Handle<MaterialAsset>(LoadMaterial((name + ".mat").c_str(), shader->assetId, color)));
		for (u32 frame = 0; frame < 50; ++frame) {
			EXPECT_EQ(Differing(), 0u);
			EXPECT_EQ(_hidden, 0u) << "frame " << frame;
		}
	}
}

#endif
