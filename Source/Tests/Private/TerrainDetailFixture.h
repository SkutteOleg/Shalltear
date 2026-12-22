#pragma once

#ifndef SHALLTEAR_SHARED

#include "TerrainRenderFixture.h"

#include "Details/DetailField.h"

#include <algorithm>
#include <cmath>

namespace TerrainTest {

	inline constexpr i64 SQUARE_LOW = 96;
	inline constexpr i64 SQUARE_HIGH = 104;
	inline constexpr f64 SETTLE_SECONDS = 20.0;

	inline ViewDesc Oblique(const Vec3& eye, const Vec3& target) {
		ViewDesc desc;
		desc.view = Mat4::LookAt(eye, target);
		desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 2000.0f);
		desc.cameraPosition = eye;
		desc.clearColor = Color::Black();
		return desc;
	}

	inline ViewDesc ObliqueFlat(const Vec3& eye, const Vec3& target, f32 width) {
		ViewDesc desc = Oblique(eye, target);
		desc.projection = Mat4::OrthographicReverseZ(-width * 0.5f, width * 0.5f, -width * 0.5f, width * 0.5f, 0.1f, 2000.0f);
		return desc;
	}

	inline bool IsGreen(const Color32& color) {
		return color.g > color.r + 40 && color.g > color.b + 40;
	}

	inline u32 CountGreen(const Vector<u8>& pixels) {
		u32 count = 0;
		for (size_t at = 0; at + 3 < pixels.size(); at += 4) {
			count += IsGreen(Color32(pixels[at], pixels[at + 1], pixels[at + 2], pixels[at + 3])) ? 1u : 0u;
		}
		return count;
	}

	class TerrainDetailFixture : public TerrainRenderFixture {
	protected:
		void TearDown() override {
			_terrain = {};
			SceneSystem::Terminate();
			SceneSystem::Initialize();
			if (_drawnTexture) {
				_drawnTexture->NotifyUnloaded();
				Delete(_drawnTexture);
				_drawnTexture = nullptr;
			}
			TerrainRenderFixture::TearDown();
		}

		void PaintSquare() {
			_details = [](u16, i64 x, i64 z) {
				const bool inside = x >= SQUARE_LOW && x <= SQUARE_HIGH && z >= SQUARE_LOW && z <= SQUARE_HIGH;
				return inside ? u8{255} : u8{0};
			};
			_detailKinds = 1;
		}

		void AddGrass(TextureAsset* texture, f32 density) {
			if (!_asset) {
				_asset = New<TerrainAsset>(MemTag::Asset);
			}
			TerrainDetail detail;
			detail.mode = TerrainDetailMode::Grass;
			detail.texture = Handle<TextureAsset>(texture);
			detail.density = density;
			detail.minWidth = 0.15f;
			detail.maxWidth = 0.15f;
			detail.minHeight = 0.5f;
			detail.maxHeight = 0.5f;
			detail.healthyColor = Color(0.05f, 1.0f, 0.05f, 1.0f);
			detail.dryColor = detail.healthyColor;
			detail.bending = 0.0f;
			detail.seed = 11;
			_asset->details.push_back(detail);
		}

		TextureAsset* White() {
			return MakeLayerTexture({4, 4}, true, [](i32, i32) { return Color32(255, 255, 255, 255); });
		}

		bool Start(Handle<Scene> scene, const Vec3& eye, f32 distance) {
			AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
			MakeTerrain(scene, Shape::Level, 1);
			_terrain->SetDetailDistance(distance);
			_terrain->SetWindBending(0.0f);
			return Settle(eye);
		}

		bool SettleDetails(ViewTargetId target, const ViewDesc& desc) {
			for (u32 frame = 0; frame < 3; ++frame) {
				RenderSystem::SubmitView(target, desc);
				RenderSystem::RenderAll();
				TerrainImpl::TerrainAccess::Tick(*_terrain, 0.0f);
			}
			return TerrainImpl::TerrainAccess::FinishDetails(*_terrain, SETTLE_SECONDS) && _terrain->GetDetailInstanceCount() > 0;
		}

		bool Draw(ViewTargetId target, const ViewDesc& desc, Vector<u8>& pixels, Vec2I& size) {
			for (u32 frame = 0; frame < 2; ++frame) {
				RenderSystem::SubmitView(target, desc);
				RenderSystem::RenderAll();
				TerrainImpl::TerrainAccess::Tick(*_terrain, 0.0f);
			}
			return RenderSystem::ReadbackViewTarget(target, pixels, size);
		}

		TextureAsset* _drawnTexture = nullptr;
	};

} // namespace TerrainTest

#endif
