#include "Shalltear/Terrain/Terrain.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Graphics/GraphicsProfile.h"
#include "Shalltear/Core/Graphics/MeshAsset.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Math/MathUtil.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Profiler.h"
#include "Shalltear/Core/Scene/SceneObject.h"

#include "Details/DetailState.h"
#include "TerrainRuntime.h"
#include "TerrainSettings.h"
#include "TerrainShaders.h"

#include <cmath>

namespace Shalltear {

	namespace {

		constexpr f32 FADE_START = 0.6f;
		constexpr f32 MOST_DETAIL_DISTANCE = 1000.0f;

		struct EngineDetailMaterial {
			Guid guid;
			const char* path;
			Handle<MaterialAsset> loaded;
			bool warned = false;
		};

		EngineDetailMaterial _grassMaterial{TerrainImpl::GrassDetailMaterial, "engine://Materials/TerrainDetail.mat"};
		EngineDetailMaterial _meshMaterial{TerrainImpl::MeshDetailMaterial, "engine://Materials/TerrainDetailMesh.mat"};

		MaterialAsset* LoadDetailMaterial(EngineDetailMaterial& material) {
			if (MaterialAsset* loaded = material.loaded.Get()) {
				return loaded;
			}
			Asset* asset = AssetDatabase::LoadAssetByGuid(material.guid);
			if (asset && asset->GetAssetTypeId() == StringHash("MaterialAsset")) {
				material.loaded = Handle<MaterialAsset>(static_cast<MaterialAsset*>(asset));
				return material.loaded.Get();
			}
			if (!material.warned) {
				material.warned = true;
				SLT_LOG_WARN("Terrain", "{} can't be loaded (terrain details using it not drawn)", material.path);
			}
			return nullptr;
		}

		f32 LODBias() {
			const GraphicsProfile* profile = RenderSystem::GetActiveProfile();
			return profile ? profile->lodBias : 1.0f;
		}

		Vec3 OriginOf(const Terrain& terrain) {
			const SceneObject* owner = terrain.GetOwner().Get();
			return owner ? owner->GetWorldPosition() : Vec3{};
		}

		void BindTexture(MaterialAsset& material, const TextureAsset* texture) {
			const StringHash hash{std::string_view{TerrainImpl::DETAIL_TEXTURE_SLOT}};
			const Handle<TextureAsset> resolved = texture ? Handle<TextureAsset>(const_cast<TextureAsset*>(texture)) : Handle<TextureAsset>{};
			for (MaterialAsset::TextureParam& param : material.textures) {
				if (param.hash == hash) {
					param.resolved = resolved;
					return;
				}
			}
			material.textures.push_back({str(TerrainImpl::DETAIL_TEXTURE_SLOT), hash, Guid{}, resolved});
		}

		MaterialAsset* SyncMaterial(TerrainImpl::DetailMaterial& made, const TerrainDetail& detail) {
			if (made.instance.IsValid() && made.mode != detail.mode) {
				TerrainImpl::DestroyDetailMaterial(made);
			}
			if (!made.instance.IsValid()) {
				MaterialAsset* source = LoadDetailMaterial(detail.mode == TerrainDetailMode::Mesh ? _meshMaterial : _grassMaterial);
				if (!source) {
					return nullptr;
				}
				made = TerrainImpl::DetailMaterial{};
				made.instance = MaterialAsset::CreateInstance(Handle<MaterialAsset>(source));
				made.mode = detail.mode;
			}
			MaterialAsset* material = made.instance.Get();
			if (!material) {
				return nullptr;
			}
			const TextureAsset* texture = detail.mode == TerrainDetailMode::Grass ? detail.texture.Get() : nullptr;
			if (texture != made.texture) {
				made.texture = texture;
				BindTexture(*material, texture);
			}
			const Color sizes(detail.minWidth, detail.maxWidth, detail.minHeight, detail.maxHeight);
			if (!(made.healthy == detail.healthyColor) || !(made.dry == detail.dryColor) || !(made.sizes == sizes) || made.align != detail.alignToGround ||
				made.bending != detail.bending) {
				made.healthy = detail.healthyColor;
				made.dry = detail.dryColor;
				made.sizes = sizes;
				made.align = detail.alignToGround;
				made.bending = detail.bending;
				material->SetColor("healthyColor", detail.healthyColor);
				material->SetColor("dryColor", detail.dryColor);
				material->SetColor("sizeRange", sizes);
				material->SetFloat("alignToGround", detail.alignToGround);
				material->SetFloat("bending", detail.bending);
			}
			return material;
		}

		bool Outside(std::span<const Plane> planes, const Vec3& low, const Vec3& high) {
			for (const Plane& plane : planes) {
				const Vec3 far(plane.normal.x >= 0.0f ? high.x : low.x, plane.normal.y >= 0.0f ? high.y : low.y, plane.normal.z >= 0.0f ? high.z : low.z);
				if (plane.SignedDistance(far) < 0.0f) {
					return true;
				}
			}
			return false;
		}

		f32 BoxDistance(const Vec3& point, const Vec3& low, const Vec3& high) {
			const f32 dx = std::max({low.x - point.x, 0.0f, point.x - high.x});
			const f32 dy = std::max({low.y - point.y, 0.0f, point.y - high.y});
			const f32 dz = std::max({low.z - point.z, 0.0f, point.z - high.z});
			return std::sqrt(dx * dx + dy * dy + dz * dz);
		}

	} // anonymous namespace

	namespace TerrainImpl {

		void FillDetailRules(const TerrainAsset& asset, Vector<DetailRule>& out) {
			const size_t count = std::min<size_t>(asset.details.size(), MAX_DETAIL_KINDS);
			out.resize(count);
			for (size_t kind = 0; kind < count; ++kind) {
				const TerrainDetail& detail = asset.details[kind];
				DetailRule& rule = out[kind];
				const bool drawable = detail.mode == TerrainDetailMode::Mesh ? detail.mesh.IsValid() : detail.texture.IsValid();
				rule.density = drawable && std::isfinite(detail.density) ? std::max(detail.density, 0.0f) : 0.0f;
				rule.minWidth = detail.minWidth;
				rule.maxWidth = detail.maxWidth;
				rule.minHeight = detail.minHeight;
				rule.maxHeight = detail.maxHeight;
				rule.noiseSpread = detail.noiseSpread;
				rule.seed = detail.seed;
				rule.kind = static_cast<u32>(kind);
			}
		}

		void DestroyDetailMaterial(DetailMaterial& material) {
			if (MaterialAsset* instance = material.instance.Get()) {
				// unload would release a texture never loaded
				BindTexture(*instance, nullptr);
			}
			MaterialAsset::DestroyInstance(material.instance);
			material = DetailMaterial{};
		}

	} // namespace TerrainImpl

	void Terrain::SetDetailDistance(f32 meters) {
		if (std::isfinite(meters)) {
			_detailDistance = Math::Clamp(meters, 0.0f, MOST_DETAIL_DISTANCE);
		}
	}

	void Terrain::SetDetailDensityScale(f32 scale) {
		if (std::isfinite(scale)) {
			_detailDensityScale = Math::Clamp(scale, 0.0f, 1.0f);
		}
	}

	void Terrain::SetTreeDistance(f32 meters) {
		if (std::isfinite(meters)) {
			_treeDistance = Math::Clamp(meters, 0.0f, 16384.0f);
		}
	}

	void Terrain::SetWindSpeed(f32 speed) {
		if (std::isfinite(speed)) {
			_windSpeed = Math::Clamp(speed, 0.0f, 1.0f);
		}
	}

	void Terrain::SetWindSize(f32 size) {
		if (std::isfinite(size)) {
			_windSize = Math::Clamp(size, 0.0f, 1.0f);
		}
	}

	void Terrain::SetWindBending(f32 bending) {
		if (std::isfinite(bending)) {
			_windBending = Math::Clamp(bending, 0.0f, 1.0f);
		}
	}

	u32 Terrain::GetDetailInstanceCount() const {
		return _runtime ? _runtime->GetDetails().GetCounters().instances : 0;
	}

	void Terrain::TickDetails() {
		const TerrainAsset* asset = _asset.Get();
		if (!_runtime || !asset) {
			return;
		}
		if (!_detailState) {
			_detailState = New<TerrainImpl::DetailState>(MemTag::Scene);
		}
		TerrainImpl::FillDetailRules(*asset, _detailState->rules);
		TerrainImpl::DetailSettings settings;
		settings.distance = Math::Clamp(_detailDistance, 0.0f, MOST_DETAIL_DISTANCE) * LODBias();
		settings.budget = TerrainImpl::GetSettings().detailInstanceBudget;
		settings.draw = _drawDetailsAndTrees && !_detailState->rules.empty();
		_runtime->TickDetails(_detailState->rules, settings, _draw);
	}

	bool Terrain::FinishDetails(f64 timeoutSeconds) {
		const TerrainAsset* asset = _asset.Get();
		if (!_runtime || !asset || asset->details.empty()) {
			return true;
		}
		if (!_detailState) {
			_detailState = New<TerrainImpl::DetailState>(MemTag::Scene);
		}
		TerrainImpl::FillDetailRules(*asset, _detailState->rules);
		TerrainImpl::DetailSettings settings;
		settings.distance = Math::Clamp(_detailDistance, 0.0f, MOST_DETAIL_DISTANCE) * LODBias();
		settings.budget = TerrainImpl::GetSettings().detailInstanceBudget;
		settings.draw = _drawDetailsAndTrees;
		return _runtime->FinishDetails(_detailState->rules, settings, timeoutSeconds, _draw);
	}

	void Terrain::DropDetails() {
		if (!_detailState) {
			return;
		}
		for (TerrainImpl::DetailMaterial& material : _detailState->materials) {
			TerrainImpl::DestroyDetailMaterial(material);
		}
		Delete(_detailState);
		_detailState = nullptr;
	}

	void Terrain::DeclareDetails(ProceduralPlan& plan, const Vec3& sortPoint) {
		if (!_detailState) {
			return;
		}
		_detailState->itemCount = 0;
		const TerrainAsset* asset = _asset.Get();
		if (!_drawDetailsAndTrees || !_runtime || !asset) {
			return;
		}
		const TerrainImpl::DetailField& field = _runtime->GetDetails();
		if (!field.GetPool().IsValid()) {
			return;
		}
		const size_t kinds = std::min<size_t>(asset->details.size(), TerrainImpl::MAX_DETAIL_KINDS);
		if (_detailState->materials.size() < kinds) {
			_detailState->materials.resize(kinds);
		}
		for (u16 kind = 0; kind < kinds; ++kind) {
			const TerrainDetail& detail = asset->details[kind];
			if (detail.IsFree() || !field.HasKind(kind)) {
				continue;
			}
			MaterialAsset* material = SyncMaterial(_detailState->materials[kind], detail);
			if (!material) {
				continue;
			}
			const u32 item = plan.AddItem(Handle<MaterialAsset>(material), sortPoint, detail.castShadows ? ShadowCasting::On : ShadowCasting::Off);
			plan.Read(field.GetPool(), RHI::ResourceState::ShaderResource);
			if (_detailState->itemCount == 0) {
				_detailState->firstItem = item;
			}
			_detailState->itemKinds[_detailState->itemCount++] = kind;
		}
	}

	bool Terrain::RecordDetails(ProceduralContext& context) {
		if (!_detailState || _detailState->itemCount == 0) {
			return false;
		}
		const u32 item = context.GetItem();
		if (item < _detailState->firstItem || item >= _detailState->firstItem + _detailState->itemCount) {
			return false;
		}
		RHI::Device* device = RenderSystem::GetDevice();
		const TerrainAsset* asset = _asset.Get();
		const u16 kind = _detailState->itemKinds[item - _detailState->firstItem];
		if (context.GetPass() == ProceduralPass::Value || !_runtime || !device || !asset || kind >= asset->details.size()) {
			return true;
		}
		SLT_PROFILE_ZONE("Terrain.RecordDetails");
		const TerrainImpl::DetailField& field = _runtime->GetDetails();
		const TerrainDetail& detail = asset->details[kind];
		const TerrainImpl::TerrainGrid& grid = _runtime->GetStore().GetGrid();
		const ProceduralLODView& lod = context.GetLODView();
		const Vec3 origin = OriginOf(*this);
		const Vec3 viewpoint = lod.origin - origin;

		const Frustum frustum = Frustum::FromMatrix(context.GetProjection() * context.GetView());
		Plane planes[4];
		for (u32 side = Frustum::Left; side <= Frustum::Top; ++side) {
			planes[side - Frustum::Left] = frustum.planes[side];
			planes[side - Frustum::Left].distance += Vec3::Dot(frustum.planes[side].normal, origin);
		}

		const f32 distance = Math::Clamp(_detailDistance, 0.0f, MOST_DETAIL_DISTANCE) * LODBias();
		const f32 fadeStart = distance * FADE_START;
		const f32 patchSize = static_cast<f32>(TerrainImpl::DETAIL_PATCH_CELLS) * grid.spacing;
		_detailState->visible.clear();
		u32 chunks = 0;
		for (const auto& [id, patch] : field.GetPatches()) {
			if (patch.kind != kind || !patch.ready || patch.chunks.empty()) {
				continue;
			}
			const f32 x0 = (static_cast<f32>(patch.page.x) * static_cast<f32>(TerrainImpl::PAGE_CELLS) +
							static_cast<f32>(patch.patchX * TerrainImpl::DETAIL_PATCH_CELLS)) *
						   grid.spacing;
			const f32 z0 = (static_cast<f32>(patch.page.z) * static_cast<f32>(TerrainImpl::PAGE_CELLS) +
							static_cast<f32>(patch.patchZ * TerrainImpl::DETAIL_PATCH_CELLS)) *
						   grid.spacing;
			const f32 sway = detail.maxHeight;
			const Vec3 low(x0 - sway, patch.lowY, z0 - sway);
			const Vec3 high(x0 + patchSize + sway, patch.highY, z0 + patchSize + sway);
			if (Outside(planes, low, high)) {
				continue;
			}
			const f32 reach = BoxDistance(viewpoint, low, high);
			if (reach >= distance) {
				continue;
			}
			const f32 limit = _detailDensityScale * Math::Clamp((distance - reach) / std::max(distance - fadeStart, 1e-3f), 0.0f, 1.0f);
			u32 count = 0;
			while (count < patch.firsts.size() && (static_cast<f32>(patch.firsts[count]) + 0.5f) / 256.0f < limit) {
				++count;
			}
			if (count == 0) {
				continue;
			}
			_detailState->visible.emplace_back(&patch, count);
			chunks += count;
			if (_detailState->visible.size() >= TerrainImpl::MAX_DETAIL_RECORDS) {
				break;
			}
		}
		if (chunks == 0) {
			return true;
		}

		u32 vertices = TerrainImpl::GRASS_VERTEX_COUNT;
		TerrainImpl::GPUDetailPush push;
		if (detail.mode == TerrainDetailMode::Mesh) {
			const MeshAsset* mesh = detail.mesh.Get();
			if (!mesh || mesh->submeshes.empty() || mesh->vertexBufferAddress == 0 || mesh->indexBufferAddress == 0) {
				return true;
			}
			const SubMesh& part = mesh->submeshes[0];
			if (part.indexCount == 0 || part.indexCount > TerrainImpl::MAX_DETAIL_MESH_INDICES) {
				return true;
			}
			push.vertices = mesh->vertexBufferAddress;
			push.indices = mesh->indexBufferAddress;
			push.firstIndex = part.firstIndex;
			vertices = part.indexCount;
		}

		const RHI::TransientAllocation entries = device->AllocateTransient(sizeof(u32) * chunks, 16);
		const RHI::TransientAllocation records = device->AllocateTransient(sizeof(TerrainImpl::GPUDetailPatch) * _detailState->visible.size(), 16);
		if (!entries.IsValid() || !records.IsValid()) {
			return true;
		}
		u32* entry = static_cast<u32*>(entries.cpu);
		auto* record = static_cast<TerrainImpl::GPUDetailPatch*>(records.cpu);
		const f64 fromX = static_cast<f64>(origin.x) - static_cast<f64>(lod.origin.x);
		const f64 fromY = static_cast<f64>(origin.y) - static_cast<f64>(lod.origin.y);
		const f64 fromZ = static_cast<f64>(origin.z) - static_cast<f64>(lod.origin.z);
		for (size_t at = 0; at < _detailState->visible.size(); ++at) {
			const TerrainImpl::DetailPatch& patch = *_detailState->visible[at].first;
			const f64 cell = static_cast<f64>(grid.spacing);
			const f64 cornerX = (static_cast<f64>(patch.page.x) * TerrainImpl::PAGE_CELLS + patch.patchX * TerrainImpl::DETAIL_PATCH_CELLS) * cell;
			const f64 cornerZ = (static_cast<f64>(patch.page.z) * TerrainImpl::PAGE_CELLS + patch.patchZ * TerrainImpl::DETAIL_PATCH_CELLS) * cell;
			record[at].relativeOrigin = Vec3(static_cast<f32>(cornerX + fromX), static_cast<f32>(fromY), static_cast<f32>(cornerZ + fromZ));
			for (u32 chunk = 0; chunk < _detailState->visible[at].second; ++chunk) {
				*entry++ = patch.chunks[chunk] | (static_cast<u32>(at) << TerrainImpl::DETAIL_ENTRY_CHUNK_BITS);
			}
		}

		push.instances = device->GetBufferDeviceAddress(field.GetPool());
		push.entries = device->GetBufferDeviceAddress(entries.buffer) + entries.offset;
		push.records = device->GetBufferDeviceAddress(records.buffer) + records.offset;
		push.spacing = grid.spacing;
		push.fadeStart = fadeStart;
		push.fadeEnd = distance;
		push.densityScale = _detailDensityScale;
		push.windSpeed = _windSpeed;
		push.windSize = _windSize;
		push.windBending = _windBending;
		push.windTint = Vec3(_windTint.r, _windTint.g, _windTint.b);
		push.drawLayers = GetRenderingLayerMask();
		context.Draw({reinterpret_cast<const u8*>(&push), sizeof(push)}, vertices, chunks * TerrainImpl::DETAIL_CHUNK);
		return true;
	}

} // namespace Shalltear
