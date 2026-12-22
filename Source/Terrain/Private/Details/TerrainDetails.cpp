#include "Shalltear/Terrain/Terrain.h"

#include "Shalltear/Core/Graphics/GraphicsProfile.h"
#include "Shalltear/Core/Graphics/MeshAsset.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Math/MathUtil.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Profiler.h"
#include "Shalltear/Core/Scene/SceneObject.h"

#include "Details/DetailState.h"
#include "TerrainRuntime.h"
#include "TerrainSettings.h"

#include <cmath>

namespace Shalltear {

	namespace {

		constexpr f32 FADE_START = 0.6f;
		constexpr f32 MOST_DETAIL_DISTANCE = 1000.0f;

		f32 LODBias() {
			const GraphicsProfile* profile = RenderSystem::GetActiveProfile();
			return profile ? profile->lodBias : 1.0f;
		}

		Vec3 OriginOf(const Terrain& terrain) {
			const SceneObject* owner = terrain.GetOwner().Get();
			return owner ? owner->GetWorldPosition() : Vec3{};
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

		void PatchBox(const TerrainImpl::DetailPatch& patch, const TerrainImpl::TerrainGrid& grid, f32 sway, Vec3& low, Vec3& high) {
			const auto corner = [&](i32 page, u8 at) {
				return (static_cast<f32>(page) * static_cast<f32>(TerrainImpl::PAGE_CELLS) + static_cast<f32>(at * TerrainImpl::DETAIL_PATCH_CELLS)) * grid.spacing;
			};
			const f32 size = static_cast<f32>(TerrainImpl::DETAIL_PATCH_CELLS) * grid.spacing;
			const f32 x = corner(patch.page.x, patch.patchX);
			const f32 z = corner(patch.page.z, patch.patchZ);
			low = Vec3(x - sway, patch.lowY, z - sway);
			high = Vec3(x + size + sway, patch.highY, z + size + sway);
		}

		// terrain-local
		void SidePlanes(const Mat4& viewProjection, const Vec3& origin, Plane (&out)[4]) {
			const Frustum frustum = Frustum::FromMatrix(viewProjection);
			for (u32 side = Frustum::Left; side <= Frustum::Top; ++side) {
				out[side - Frustum::Left] = frustum.planes[side];
				out[side - Frustum::Left].distance += Vec3::Dot(frustum.planes[side].normal, origin);
			}
		}

		struct DetailReach {
			f32 distance = 0.0f;
			f32 fadeStart = 0.0f;
			f32 densityScale = 1.0f;
		};

		DetailReach ReachOf(const Terrain& terrain) {
			const f32 distance = Math::Clamp(terrain.GetDetailDistance(), 0.0f, MOST_DETAIL_DISTANCE) * LODBias();
			return {distance, distance * FADE_START, terrain.GetDetailDensityScale()};
		}

		u32 GatherPatches(const TerrainImpl::TerrainRuntime& runtime, TerrainImpl::DetailState& state, u16 kind, f32 sway, const DetailReach& reach,
						  std::span<const Plane> planes, const Vec3& viewpoint) {
			const TerrainImpl::TerrainGrid& grid = runtime.GetStore().GetGrid();
			state.visible.clear();
			u32 chunks = 0;
			for (const auto& [id, patch] : runtime.GetDetails().GetPatches()) {
				if (patch.kind != kind || !patch.ready || patch.chunks.empty()) {
					continue;
				}
				Vec3 low;
				Vec3 high;
				PatchBox(patch, grid, sway, low, high);
				if (Outside(planes, low, high)) {
					continue;
				}
				const f32 away = BoxDistance(viewpoint, low, high);
				if (away >= reach.distance) {
					continue;
				}
				const f32 limit = reach.densityScale * Math::Clamp((reach.distance - away) / std::max(reach.distance - reach.fadeStart, 1e-3f), 0.0f, 1.0f);
				u32 count = 0;
				while (count < patch.firsts.size() && (static_cast<f32>(patch.firsts[count]) + 0.5f) / 256.0f < limit) {
					++count;
				}
				if (count == 0) {
					continue;
				}
				state.visible.emplace_back(&patch, count);
				chunks += count;
				if (state.visible.size() >= TerrainImpl::MAX_DETAIL_RECORDS) {
					break;
				}
			}
			return chunks;
		}

		bool FillPush(const Terrain& terrain, const TerrainImpl::TerrainRuntime& runtime, const TerrainImpl::DetailState& state, const MeshAsset* mesh,
					  const DetailReach& reach, const Vec3& viewpoint, const Vec3& relativeTo, u32 chunks, TerrainImpl::GPUDetailPush& out) {
			RHI::Device* device = RenderSystem::GetDevice();
			const RHI::TransientAllocation entries = device->AllocateTransient(sizeof(u32) * chunks, 16);
			const RHI::TransientAllocation records = device->AllocateTransient(sizeof(TerrainImpl::GPUDetailPatch) * state.visible.size(), 16);
			if (!entries.IsValid() || !records.IsValid()) {
				return false;
			}
			const TerrainImpl::TerrainGrid& grid = runtime.GetStore().GetGrid();
			const Vec3 origin = OriginOf(terrain);
			u32* entry = static_cast<u32*>(entries.cpu);
			auto* record = static_cast<TerrainImpl::GPUDetailPatch*>(records.cpu);
			const f64 fromX = static_cast<f64>(origin.x) - static_cast<f64>(relativeTo.x);
			const f64 fromY = static_cast<f64>(origin.y) - static_cast<f64>(relativeTo.y);
			const f64 fromZ = static_cast<f64>(origin.z) - static_cast<f64>(relativeTo.z);
			for (size_t at = 0; at < state.visible.size(); ++at) {
				const TerrainImpl::DetailPatch& patch = *state.visible[at].first;
				const f64 cell = static_cast<f64>(grid.spacing);
				const f64 cornerX = (static_cast<f64>(patch.page.x) * TerrainImpl::PAGE_CELLS + patch.patchX * TerrainImpl::DETAIL_PATCH_CELLS) * cell;
				const f64 cornerZ = (static_cast<f64>(patch.page.z) * TerrainImpl::PAGE_CELLS + patch.patchZ * TerrainImpl::DETAIL_PATCH_CELLS) * cell;
				record[at].relativeOrigin = Vec3(static_cast<f32>(cornerX + fromX), static_cast<f32>(fromY), static_cast<f32>(cornerZ + fromZ));
				for (u32 chunk = 0; chunk < state.visible[at].second; ++chunk) {
					*entry++ = patch.chunks[chunk] | (static_cast<u32>(at) << TerrainImpl::DETAIL_ENTRY_CHUNK_BITS);
				}
			}
			out.instances = device->GetBufferDeviceAddress(runtime.GetDetails().GetPool());
			out.entries = device->GetBufferDeviceAddress(entries.buffer) + entries.offset;
			out.records = device->GetBufferDeviceAddress(records.buffer) + records.offset;
			if (mesh) {
				out.vertices = mesh->vertexBufferAddress;
				out.indices = mesh->indexBufferAddress;
				out.firstIndex = mesh->submeshes[0].firstIndex;
			}
			out.spacing = grid.spacing;
			out.relativeViewpoint = viewpoint - relativeTo;
			out.fadeStart = reach.fadeStart;
			out.fadeEnd = reach.distance;
			out.densityScale = reach.densityScale;
			out.windSpeed = terrain.GetWindSpeed();
			out.windSize = terrain.GetWindSize();
			out.windBending = terrain.GetWindBending();
			const Color tint = terrain.GetWindTint();
			out.windTint = Vec3(tint.r, tint.g, tint.b);
			out.drawLayers = terrain.GetRenderingLayerMask();
			return true;
		}

		const MeshAsset* DrawnMesh(TerrainImpl::DetailState& state, const TerrainDetail& detail) {
			const MeshAsset* mesh = detail.mode == TerrainDetailMode::Mesh ? detail.mesh.Get() : state.draws.GetGrassMesh();
			const bool loaded = mesh && !mesh->submeshes.empty() && mesh->submeshes[0].indexCount > 0 && mesh->vertexBufferAddress != 0 && mesh->indexBufferAddress != 0;
			return loaded ? mesh : nullptr;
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

	void Terrain::DeclareDetails(ProceduralPlan& plan, const AABB& bounds) {
		if (!_detailState) {
			return;
		}
		TerrainImpl::DetailState& state = *_detailState;
		state.itemCount = 0;
		RHI::Device* device = RenderSystem::GetDevice();
		const TerrainAsset* asset = _asset.Get();
		if (!_drawDetailsAndTrees || !_runtime || !asset || !device) {
			return;
		}
		const TerrainImpl::DetailField& field = _runtime->GetDetails();
		if (!field.GetPool().IsValid()) {
			return;
		}
		const size_t kinds = std::min<size_t>(asset->details.size(), TerrainImpl::MAX_DETAIL_KINDS);
		if (state.materials.size() < kinds) {
			state.materials.resize(kinds);
		}
		u32 surfaceChunks = 0;
		bool surfaceCasts = false;
		for (u16 kind = 0; kind < kinds; ++kind) {
			const TerrainDetail& detail = asset->details[kind];
			if (detail.IsFree() || !field.HasKind(kind) || !TerrainImpl::SyncDetailMaterial(state.materials[kind], detail)) {
				continue;
			}
			if (detail.mode == TerrainDetailMode::Grass && detail.material.IsValid()) {
				state.draws.GetGrassMesh();
			}
			state.itemKinds[state.itemCount++] = kind;
			if (state.materials[kind].program == TerrainImpl::DetailProgram::Surface) {
				surfaceChunks += field.CountChunks(kind);
				surfaceCasts = surfaceCasts || detail.castShadows;
			}
		}
		const bool surfaces = surfaceChunks > 0 && state.draws.BeginFrame(*device, surfaceChunks);
		for (u32 at = 0; at < state.itemCount; ++at) {
			const u16 kind = state.itemKinds[at];
			const TerrainImpl::DetailMaterial& material = state.materials[kind];
			const u32 item = plan.AddItem(material.instance, bounds.Center(), asset->details[kind].castShadows ? ShadowCasting::On : ShadowCasting::Off);
			if (material.program != TerrainImpl::DetailProgram::Surface) {
				plan.Read(field.GetPool(), RHI::ResourceState::ShaderResource);
			} else if (surfaces) {
				plan.Read(state.draws.GetBuffer(), RHI::ResourceState::ShaderResource);
			}
			if (at == 0) {
				state.firstItem = item;
			}
		}
		if (surfaces) {
			plan.AddViewStep();
			plan.Read(field.GetPool(), RHI::ResourceState::ShaderResource);
			plan.Write(state.draws.GetBuffer(), RHI::ResourceState::UnorderedAccess);
		}
		if (surfaces && surfaceCasts) {
			// view missing bounds has no view step (shadows still need it)
			AABB reached = bounds;
			reached.Expand(ReachOf(*this).distance);
			plan.SetBounds(reached);
		}
	}

	bool Terrain::CastsDetails() const {
		const TerrainAsset* asset = _asset.Get();
		for (u32 at = 0; _detailState && asset && at < _detailState->itemCount; ++at) {
			const u16 kind = _detailState->itemKinds[at];
			if (kind < asset->details.size() && asset->details[kind].castShadows) {
				return true;
			}
		}
		return false;
	}

	void Terrain::RecordView(ComputeContext& context, const ProceduralView& view) {
		RHI::Device* device = RenderSystem::GetDevice();
		const TerrainAsset* asset = _asset.Get();
		if (!_detailState || !_runtime || !device || !asset) {
			return;
		}
		SLT_PROFILE_ZONE("Terrain.RecordDetailDraws");
		TerrainImpl::DetailState& state = *_detailState;
		const TerrainImpl::TerrainGrid& grid = _runtime->GetStore().GetGrid();
		const Vec3 origin = OriginOf(*this);
		Plane planes[4];
		SidePlanes(view.projection * view.view, origin, planes);
		const DetailReach reach = ReachOf(*this);
		state.draws.BeginView(view.cameraPosition);
		for (u32 at = 0; at < state.itemCount; ++at) {
			const u16 kind = state.itemKinds[at];
			if (state.materials[kind].program != TerrainImpl::DetailProgram::Surface || kind >= asset->details.size()) {
				continue;
			}
			const TerrainDetail& detail = asset->details[kind];
			const MaterialAsset* material = state.materials[kind].instance.Get();
			const MeshAsset* mesh = DrawnMesh(state, detail);
			// off screen casters needed by shadow maps
			const std::span<const Plane> sides = detail.castShadows ? std::span<const Plane>{} : std::span<const Plane>{planes};
			const u32 chunks = GatherPatches(*_runtime, state, kind, detail.maxHeight, reach, sides, view.cameraPosition - origin);
			TerrainImpl::GPUDetailDraws draws;
			if (chunks == 0 || !material || !mesh || !FillPush(*this, *_runtime, state, mesh, reach, view.cameraPosition, Vec3{}, chunks, draws.detail)) {
				continue;
			}
			draws.healthy = detail.healthyColor;
			draws.dry = detail.dryColor;
			draws.sizes = Color(detail.minWidth, detail.maxWidth, detail.minHeight, detail.maxHeight);
			draws.align = detail.alignToGround;
			draws.bending = detail.bending;
			draws.time = view.time;
			draws.groundNormals = detail.mode == TerrainDetailMode::Grass ? 1 : 0;
			draws.info = GetInstanceDrawInfo(*mesh, *material, true);
			u32 first = 0;
			if (!state.draws.Write(context, *device, draws, chunks, first)) {
				continue;
			}
			for (const auto& [patch, count] : state.visible) {
				TerrainImpl::DetailDrawRange range;
				PatchBox(*patch, grid, detail.maxHeight, range.low, range.high);
				range.draws = InstanceRange{first, count * TerrainImpl::DETAIL_CHUNK};
				range.kind = kind;
				state.draws.AddRange(range);
				first += range.draws.count;
			}
		}
	}

	bool Terrain::RecordDetails(ProceduralContext& context) {
		if (!_detailState || _detailState->itemCount == 0) {
			return false;
		}
		TerrainImpl::DetailState& state = *_detailState;
		const u32 item = context.GetItem();
		if (item < state.firstItem || item >= state.firstItem + state.itemCount) {
			return false;
		}
		const TerrainAsset* asset = _asset.Get();
		const u16 kind = state.itemKinds[item - state.firstItem];
		if (context.GetPass() == ProceduralPass::Value || !_runtime || !RenderSystem::GetDevice() || !asset || kind >= asset->details.size()) {
			return true;
		}
		SLT_PROFILE_ZONE("Terrain.RecordDetails");
		const TerrainDetail& detail = asset->details[kind];
		const ProceduralLODView& lod = context.GetLODView();
		const Vec3 origin = OriginOf(*this);
		Plane planes[4];
		SidePlanes(context.GetProjection() * context.GetView(), origin, planes);
		const bool pulled = detail.mode == TerrainDetailMode::Mesh || detail.material.IsValid();
		const MeshAsset* mesh = pulled ? DrawnMesh(state, detail) : nullptr;

		if (state.materials[kind].program == TerrainImpl::DetailProgram::Surface) {
			state.ranges.clear();
			for (const TerrainImpl::DetailDrawRange& range : state.draws.GetRanges(lod.origin)) {
				if (range.kind != kind || Outside(planes, range.low, range.high)) {
					continue;
				}
				if (!state.ranges.empty() && state.ranges.back().first + state.ranges.back().count == range.draws.first) {
					state.ranges.back().count += range.draws.count;
				} else {
					state.ranges.push_back(range.draws);
				}
			}
			if (mesh && !state.ranges.empty()) {
				context.DrawInstances(*mesh, 0, state.draws.GetBuffer(), state.ranges);
			}
			return true;
		}

		const DetailReach reach = ReachOf(*this);
		const u32 chunks = GatherPatches(*_runtime, state, kind, detail.maxHeight, reach, planes, lod.origin - origin);
		TerrainImpl::GPUDetailPush push;
		if (chunks == 0 || (pulled && !mesh) || !FillPush(*this, *_runtime, state, mesh, reach, lod.origin, lod.origin, chunks, push)) {
			return true;
		}
		const u32 vertices = detail.mode == TerrainDetailMode::Mesh ? mesh->submeshes[0].indexCount : TerrainImpl::GRASS_VERTEX_COUNT;
		context.Draw({reinterpret_cast<const u8*>(&push), sizeof(push)}, vertices, chunks * TerrainImpl::DETAIL_CHUNK);
		return true;
	}

} // namespace Shalltear
