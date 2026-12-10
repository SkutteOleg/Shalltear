#pragma once

#include "UI/RoundedLayerSplit.h"

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/UI/RenderList.h"

#include <algorithm>
#include <array>

namespace Shalltear::UI {

	inline constexpr i64 OCCLUDER_MIN_AREA_PX = 65536;
	inline constexpr i64 CULL_CHECK_MIN_AREA_PX = 16384;
	inline constexpr u32 MAX_ROOT_OCCLUDERS = 32;
	inline constexpr u32 MAX_CULLED_PIECES = 8;

	struct OpaqueOccluder {
		RectI rect{};
		size_t cmdIndex = 0;
		u32 quadIndex = 0;
	};

	struct SplitQuadReplacement {
		u32 pieceCount = 0;
		std::array<RectI, MAX_CULLED_PIECES> pieces{};
	};

	inline i64 PixelRectArea(const RectI& rect) {
		return rect.size.x > 0 && rect.size.y > 0
				   ? static_cast<i64>(rect.size.x) * static_cast<i64>(rect.size.y)
				   : 0;
	}

	inline bool PixelRectContains(const RectI& outer, const RectI& inner) {
		return inner.size.x > 0 && inner.size.y > 0 &&
			   outer.position.x <= inner.position.x &&
			   outer.position.y <= inner.position.y &&
			   outer.position.x + outer.size.x >= inner.position.x + inner.size.x &&
			   outer.position.y + outer.size.y >= inner.position.y + inner.size.y;
	}

	inline bool IsSimpleRectQuadForCull(const UIQuad& quad) {
		constexpr u32 ALLOWED = QUAD_FLAG_GLYPH | QUAD_FLAG_GRADIENT_VERTICAL | QUAD_FLAG_PREMULTIPLIED | QUAD_FLAG_OPAQUE;
		return (quad.flags & ~ALLOWED) == 0u && quad.softness <= 0.0f &&
			   quad.radii.IsZero() && quad.clipRadii.IsZero() &&
			   IsWholeRect(quad.rect) && IsWholeRect(quad.clipRect);
	}

	inline bool IsOpaqueSimpleRectQuad(const UIQuad& quad, bool isWhiteTexture) {
		return IsSimpleRectQuadForCull(quad) &&
			   (quad.flags & QUAD_FLAG_GLYPH) == 0u &&
			   quad.color0.a >= 1.0f && quad.color1.a >= 1.0f &&
			   (isWhiteTexture || (quad.flags & QUAD_FLAG_OPAQUE) != 0u);
	}

	inline bool IsUniformSolidSimpleQuad(const UIQuad& quad, bool isWhiteTexture) {
		return isWhiteTexture && IsSimpleRectQuadForCull(quad) &&
			   (quad.flags & QUAD_FLAG_GLYPH) == 0u &&
			   quad.color0.r == quad.color1.r && quad.color0.g == quad.color1.g &&
			   quad.color0.b == quad.color1.b && quad.color0.a == quad.color1.a;
	}

	// collects large opaque root-pass quads (including direct strips of split rounded layers)
	template <typename IsWhiteFn>
	inline void CollectRootOpaqueOccluders(const RenderList& list, const RoundedLayerSplitPlan& splitPlan,
										   Vec2I targetSizePx, IsWhiteFn&& isWhiteTexture,
										   Vector<OpaqueOccluder>& outOccluders) {
		outOccluders.clear();
		if (targetSizePx.x <= 0 || targetSizePx.y <= 0 || list.commands.empty()) {
			return;
		}
		const RectI targetRect{0, 0, targetSizePx.x, targetSizePx.y};

		auto pushOccluder = [&](const RectI& rect, size_t cmdIndex, u32 quadIndex) {
			const i64 area = PixelRectArea(rect);
			if (area < OCCLUDER_MIN_AREA_PX) {
				return;
			}
			if (outOccluders.size() < MAX_ROOT_OCCLUDERS) {
				outOccluders.push_back({rect, cmdIndex, quadIndex});
				return;
			}
			size_t smallest = 0;
			i64 smallestArea = PixelRectArea(outOccluders[0].rect);
			for (size_t i = 1; i < outOccluders.size(); ++i) {
				const i64 candidateArea = PixelRectArea(outOccluders[i].rect);
				if (candidateArea < smallestArea) {
					smallestArea = candidateArea;
					smallest = i;
				}
			}
			if (area > smallestArea) {
				outOccluders[smallest] = {rect, cmdIndex, quadIndex};
			}
		};

		size_t nextSplit = 0;
		u32 layerDepth = 0;
		for (size_t cmdIdx = 0; cmdIdx < list.commands.size(); ++cmdIdx) {
			if (layerDepth == 0 && nextSplit < splitPlan.layers.size() && cmdIdx == splitPlan.layers[nextSplit].pushIndex) {
				const SplitRoundedLayer& split = splitPlan.layers[nextSplit++];
				for (size_t j = split.pushIndex + 1; j < split.popIndex; ++j) {
					const UICommand& inner = list.commands[j];
					if (inner.kind != UICommandKind::Quads || inner.quadCount == 0 ||
						inner.texture == ShadowMaskTexture || inner.texture == LayerCompositeTexture) {
						continue;
					}
					const bool isWhite = isWhiteTexture(inner.texture);
					const u32 end = inner.firstQuad + inner.quadCount;
					for (u32 q = inner.firstQuad; q < end; ++q) {
						const UIQuad& quad = list.quads[q];
						if (!IsOpaqueSimpleRectQuad(quad, isWhite)) {
							continue;
						}
						const RectI quadBounds = IntersectPixelRect(PixelBoundsOf(quad.rect), PixelBoundsOf(quad.clipRect));
						if (PixelRectArea(quadBounds) < OCCLUDER_MIN_AREA_PX) {
							continue;
						}
						for (u32 s = 0; s < split.stripCount; ++s) {
							pushOccluder(IntersectPixelRect(quadBounds, split.strips[s]), j, q);
						}
					}
				}
				cmdIdx = split.compositeIndex;
				continue;
			}

			const UICommand& command = list.commands[cmdIdx];
			if (command.kind == UICommandKind::PushLayer) {
				++layerDepth;
				continue;
			}
			if (command.kind == UICommandKind::PopLayer) {
				if (layerDepth > 0) {
					--layerDepth;
				}
				continue;
			}
			if (layerDepth > 0 || command.kind != UICommandKind::Quads || command.quadCount == 0 ||
				command.texture == ShadowMaskTexture || command.texture == LayerCompositeTexture) {
				continue;
			}
			const bool isWhite = isWhiteTexture(command.texture);
			const u32 end = command.firstQuad + command.quadCount;
			for (u32 q = command.firstQuad; q < end; ++q) {
				const UIQuad& quad = list.quads[q];
				if (!IsOpaqueSimpleRectQuad(quad, isWhite)) {
					continue;
				}
				const RectI visible = IntersectPixelRect(
					IntersectPixelRect(PixelBoundsOf(quad.rect), PixelBoundsOf(quad.clipRect)), targetRect);
				pushOccluder(visible, cmdIdx, q);
			}
		}
	}

	// returns true if the quad is modified (either completely culled with pieceCount == 0 or split into strips)
	inline bool CullOrSplitSimpleQuad(const UIQuad& quad, bool isWhiteTexture, size_t cmdIndex, u32 quadIndex,
									  const RectI& clipScissor, std::span<const OpaqueOccluder> occluders,
									  SplitQuadReplacement& outReplacement) {
		outReplacement.pieceCount = 0;
		if (occluders.empty() || !IsSimpleRectQuadForCull(quad)) {
			return false;
		}
		const RectI visible = IntersectPixelRect(
			IntersectPixelRect(PixelBoundsOf(quad.rect), PixelBoundsOf(quad.clipRect)), clipScissor);
		const i64 visibleArea = PixelRectArea(visible);
		if (visibleArea == 0) {
			return true;
		}
		if (visibleArea < CULL_CHECK_MIN_AREA_PX) {
			return false;
		}

		for (const OpaqueOccluder& occ : occluders) {
			if (occ.cmdIndex < cmdIndex || (occ.cmdIndex == cmdIndex && occ.quadIndex <= quadIndex)) {
				continue;
			}
			if (PixelRectContains(occ.rect, visible)) {
				outReplacement.pieceCount = 0;
				return true;
			}
		}

		if (visibleArea < OCCLUDER_MIN_AREA_PX || !IsUniformSolidSimpleQuad(quad, isWhiteTexture)) {
			return false;
		}

		std::array<RectI, MAX_CULLED_PIECES> current{};
		u32 count = 1;
		current[0] = visible;
		bool modified = false;

		for (const OpaqueOccluder& occ : occluders) {
			if (occ.cmdIndex < cmdIndex || (occ.cmdIndex == cmdIndex && occ.quadIndex <= quadIndex)) {
				continue;
			}
			std::array<RectI, MAX_CULLED_PIECES> next{};
			u32 nextCount = 0;
			bool stepModified = false;
			bool overflowed = false;

			for (u32 i = 0; i < count; ++i) {
				const RectI& piece = current[i];
				const RectI hole = IntersectPixelRect(piece, occ.rect);
				if (PixelRectArea(hole) < OCCLUDER_MIN_AREA_PX) {
					if (nextCount >= MAX_CULLED_PIECES) {
						overflowed = true;
						break;
					}
					next[nextCount++] = piece;
					continue;
				}
				const i32 px0 = piece.position.x;
				const i32 py0 = piece.position.y;
				const i32 px1 = px0 + piece.size.x;
				const i32 py1 = py0 + piece.size.y;
				const i32 hx0 = hole.position.x;
				const i32 hy0 = hole.position.y;
				const i32 hx1 = hx0 + hole.size.x;
				const i32 hy1 = hy0 + hole.size.y;

				const RectI strips[4] = {
					{px0, py0, px1 - px0, hy0 - py0},
					{px0, hy1, px1 - px0, py1 - hy1},
					{px0, hy0, hx0 - px0, hy1 - hy0},
					{hx1, hy0, px1 - hx1, hy1 - hy0},
				};
				u32 validStrips = 0;
				for (const RectI& strip : strips) {
					if (strip.size.x > 0 && strip.size.y > 0) {
						++validStrips;
					}
				}
				if (nextCount + validStrips > MAX_CULLED_PIECES) {
					overflowed = true;
					break;
				}
				for (const RectI& strip : strips) {
					if (strip.size.x > 0 && strip.size.y > 0) {
						next[nextCount++] = strip;
					}
				}
				stepModified = true;
			}

			if (!overflowed && stepModified) {
				current = next;
				count = nextCount;
				modified = true;
				if (count == 0) {
					break;
				}
			}
		}

		if (!modified) {
			return false;
		}
		outReplacement.pieceCount = count;
		for (u32 i = 0; i < count; ++i) {
			outReplacement.pieces[i] = current[i];
		}
		return true;
	}

} // namespace Shalltear::UI
