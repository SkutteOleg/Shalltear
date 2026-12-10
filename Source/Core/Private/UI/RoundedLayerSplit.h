#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/UI/RenderList.h"

#include <algorithm>
#include <cmath>

namespace Shalltear::UI {

	struct SplitCorner {
		RectI clipScissor{};
		RectI atlasRect{};
		u32 quadOffset = 0;
	};

	struct SplitRoundedLayer {
		size_t pushIndex = 0;
		size_t popIndex = 0;
		size_t compositeIndex = 0;
		Rect compositeRect{};
		Radii compositeRadii{};
		RectI clipBounds{};
		RectI strips[3]{};
		u32 stripCount = 0;
		SplitCorner corners[4]{};
		u32 cornerCount = 0;
	};

	struct RoundedLayerSplitPlan {
		Vector<SplitRoundedLayer> layers{GetMemoryResource(MemTag::UI)};
		Vec2I atlasSizePx{};
		u32 totalCornerQuads = 0;
	};

	inline constexpr i64 SPLIT_LAYER_MIN_AREA_PX = 16384;
	inline constexpr i32 CORNER_ATLAS_GUTTER_PX = 1;
	inline constexpr i32 CORNER_ATLAS_ALIGN_PX = 32;

	inline bool IsWholeCoord(f32 value) {
		return std::isfinite(value) && std::floor(value) == value;
	}

	inline bool IsWholeRect(const Rect& rect) {
		return IsWholeCoord(rect.x) && IsWholeCoord(rect.y) && IsWholeCoord(rect.w) && IsWholeCoord(rect.h);
	}

	inline RectI PixelBoundsOf(const Rect& rect) {
		const i32 x0 = static_cast<i32>(std::floor(rect.x));
		const i32 y0 = static_cast<i32>(std::floor(rect.y));
		const i32 x1 = static_cast<i32>(std::ceil(rect.x + rect.w));
		const i32 y1 = static_cast<i32>(std::ceil(rect.y + rect.h));
		return RectI{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
	}

	inline RectI IntersectPixelRect(const RectI& a, const RectI& b) {
		const i32 x0 = std::max(a.position.x, b.position.x);
		const i32 y0 = std::max(a.position.y, b.position.y);
		const i32 x1 = std::min(a.position.x + a.size.x, b.position.x + b.size.x);
		const i32 y1 = std::min(a.position.y + a.size.y, b.position.y + b.size.y);
		if (x1 <= x0 || y1 <= y0) {
			return RectI{};
		}
		return RectI{x0, y0, x1 - x0, y1 - y0};
	}

	inline Radii ClampRoundedRadii(const Radii& radii, f32 width, f32 height) {
		const f32 w = std::max(width, 0.0f);
		const f32 h = std::max(height, 0.0f);
		const f32 top = radii.topLeft + radii.topRight;
		const f32 right = radii.topRight + radii.bottomRight;
		const f32 bottom = radii.bottomRight + radii.bottomLeft;
		const f32 left = radii.bottomLeft + radii.topLeft;
		f32 scale = 1.0f;
		if (top > 0.0f) {
			scale = std::min(scale, w / top);
		}
		if (bottom > 0.0f) {
			scale = std::min(scale, w / bottom);
		}
		if (right > 0.0f) {
			scale = std::min(scale, h / right);
		}
		if (left > 0.0f) {
			scale = std::min(scale, h / left);
		}
		return Radii{radii.topLeft * scale, radii.topRight * scale, radii.bottomRight * scale, radii.bottomLeft * scale};
	}

	inline bool QuadMayOverlapRect(const UIQuad& quad, const RectI& rect) {
		if ((quad.flags & QUAD_FLAG_ROTATED) != 0u) {
			return true;
		}
		const f32 margin = quad.softness > 0.0f ? (1.0f + quad.softness) : 2.0f;
		const f32 qx0 = quad.rect.x - margin;
		const f32 qy0 = quad.rect.y - margin;
		const f32 qx1 = quad.rect.x + quad.rect.w + margin;
		const f32 qy1 = quad.rect.y + quad.rect.h + margin;
		const f32 rx0 = static_cast<f32>(rect.position.x);
		const f32 ry0 = static_cast<f32>(rect.position.y);
		const f32 rx1 = static_cast<f32>(rect.position.x + rect.size.x);
		const f32 ry1 = static_cast<f32>(rect.position.y + rect.size.y);
		return qx1 > rx0 && qx0 < rx1 && qy1 > ry0 && qy0 < ry1;
	}

	inline bool CommandMayOverlapRect(const RenderList& list, const UICommand& command, const RectI& rect) {
		const u32 end = command.firstQuad + command.quadCount;
		for (u32 q = command.firstQuad; q < end; ++q) {
			if (QuadMayOverlapRect(list.quads[q], rect)) {
				return true;
			}
		}
		return false;
	}

	inline RoundedLayerSplitPlan PlanRoundedLayerSplits(const RenderList& list, Vec2I targetSizePx) {
		RoundedLayerSplitPlan plan;
		if (targetSizePx.x <= 0 || targetSizePx.y <= 0 || list.commands.empty()) {
			return plan;
		}
		const RectI targetRect{0, 0, targetSizePx.x, targetSizePx.y};

		u32 depth = 0;
		for (size_t i = 0; i < list.commands.size(); ++i) {
			const UICommand& cmd = list.commands[i];
			if (cmd.kind == UICommandKind::PopLayer) {
				if (depth > 0) {
					--depth;
				}
				continue;
			}
			if (cmd.kind != UICommandKind::PushLayer) {
				continue;
			}
			if (depth > 0) {
				++depth;
				continue;
			}

			size_t popIdx = i + 1;
			u32 innerDepth = 1;
			bool hasNestedLayer = false;
			for (; popIdx < list.commands.size(); ++popIdx) {
				if (list.commands[popIdx].kind == UICommandKind::PushLayer) {
					++innerDepth;
					hasNestedLayer = true;
				} else if (list.commands[popIdx].kind == UICommandKind::PopLayer) {
					if (--innerDepth == 0) {
						break;
					}
				}
			}
			if (popIdx >= list.commands.size()) {
				break;
			}

			const size_t compIdx = popIdx + 1;
			if (hasNestedLayer || compIdx >= list.commands.size()) {
				i = popIdx;
				continue;
			}
			const UICommand& compCmd = list.commands[compIdx];
			if (compCmd.kind != UICommandKind::Quads || compCmd.texture != LayerCompositeTexture ||
				compCmd.quadCount != 1 || compCmd.firstQuad >= list.quads.size()) {
				i = popIdx;
				continue;
			}

			const UIQuad& comp = list.quads[compCmd.firstQuad];
			const bool pureOpacity = comp.color0.r == 1.0f && comp.color0.g == 1.0f && comp.color0.b == 1.0f && comp.color0.a == 1.0f &&
									 comp.color1.r == 1.0f && comp.color1.g == 1.0f && comp.color1.b == 1.0f && comp.color1.a == 1.0f;
			if (!pureOpacity || (comp.flags & ~QUAD_FLAG_PREMULTIPLIED) != 0u || comp.softness > 0.0f ||
				comp.radii.IsZero() || !comp.clipRadii.IsZero() || !IsWholeRect(comp.rect) || !IsWholeRect(comp.clipRect)) {
				i = popIdx;
				continue;
			}

			const RectI bounds = PixelBoundsOf(cmd.layerBounds);
			const RectI compBounds = PixelBoundsOf(comp.rect);
			if (bounds.position != compBounds.position || bounds.size != compBounds.size) {
				i = popIdx;
				continue;
			}
			if (static_cast<i64>(bounds.size.x) * static_cast<i64>(bounds.size.y) < SPLIT_LAYER_MIN_AREA_PX) {
				i = popIdx;
				continue;
			}

			const Radii clamped = ClampRoundedRadii(comp.radii, static_cast<f32>(bounds.size.x), static_cast<f32>(bounds.size.y));
			const i32 rTL = clamped.topLeft > 0.0f ? static_cast<i32>(std::ceil(clamped.topLeft)) + 1 : 0;
			const i32 rTR = clamped.topRight > 0.0f ? static_cast<i32>(std::ceil(clamped.topRight)) + 1 : 0;
			const i32 rBR = clamped.bottomRight > 0.0f ? static_cast<i32>(std::ceil(clamped.bottomRight)) + 1 : 0;
			const i32 rBL = clamped.bottomLeft > 0.0f ? static_cast<i32>(std::ceil(clamped.bottomLeft)) + 1 : 0;
			const i32 rTop = std::max(rTL, rTR);
			const i32 rBot = std::max(rBL, rBR);
			if (rTL + rTR >= bounds.size.x || rBL + rBR >= bounds.size.x || rTop + rBot >= bounds.size.y) {
				i = popIdx;
				continue;
			}

			const RectI clipBounds = IntersectPixelRect(bounds, IntersectPixelRect(PixelBoundsOf(comp.clipRect), targetRect));
			SplitRoundedLayer split;
			split.pushIndex = i;
			split.popIndex = popIdx;
			split.compositeIndex = compIdx;
			split.compositeRect = comp.rect;
			split.compositeRadii = comp.radii;
			split.clipBounds = clipBounds;

			const i32 x0 = bounds.position.x;
			const i32 y0 = bounds.position.y;
			const i32 x1 = x0 + bounds.size.x;
			const i32 y1 = y0 + bounds.size.y;

			auto addStrip = [&](RectI strip) {
				const RectI clipped = IntersectPixelRect(strip, clipBounds);
				if (clipped.size.x > 0 && clipped.size.y > 0) {
					split.strips[split.stripCount++] = clipped;
				}
			};
			if (rTop > 0) {
				addStrip(RectI{x0 + rTL, y0, (x1 - rTR) - (x0 + rTL), rTop});
			}
			addStrip(RectI{x0, y0 + rTop, bounds.size.x, (y1 - rBot) - (y0 + rTop)});
			if (rBot > 0) {
				addStrip(RectI{x0 + rBL, y1 - rBot, (x1 - rBR) - (x0 + rBL), rBot});
			}

			auto addCorner = [&](RectI cornerRect) {
				const RectI clipped = IntersectPixelRect(cornerRect, clipBounds);
				if (clipped.size.x > 0 && clipped.size.y > 0) {
					SplitCorner corner;
					corner.clipScissor = clipped;
					corner.quadOffset = plan.totalCornerQuads++;
					split.corners[split.cornerCount++] = corner;
				}
			};
			if (rTL > 0) {
				addCorner(RectI{x0, y0, rTL, rTop});
			}
			if (rTR > 0) {
				addCorner(RectI{x1 - rTR, y0, rTR, rTop});
			}
			if (rBL > 0) {
				addCorner(RectI{x0, y1 - rBot, rBL, rBot});
			}
			if (rBR > 0) {
				addCorner(RectI{x1 - rBR, y1 - rBot, rBR, rBot});
			}

			plan.layers.push_back(split);
			i = compIdx;
		}

		if (plan.totalCornerQuads == 0) {
			return plan;
		}

		// shelf-pack corner tiles with 1px gutter; align size to 32px so pool hits stay 100%
		constexpr i32 MAX_ROW_WIDTH = 512;
		i32 penX = CORNER_ATLAS_GUTTER_PX;
		i32 penY = CORNER_ATLAS_GUTTER_PX;
		i32 rowHeight = 0;
		i32 usedWidth = 0;
		for (SplitRoundedLayer& layer : plan.layers) {
			for (u32 c = 0; c < layer.cornerCount; ++c) {
				SplitCorner& corner = layer.corners[c];
				const i32 w = corner.clipScissor.size.x;
				const i32 h = corner.clipScissor.size.y;
				if (penX > CORNER_ATLAS_GUTTER_PX && penX + w + CORNER_ATLAS_GUTTER_PX > MAX_ROW_WIDTH) {
					penX = CORNER_ATLAS_GUTTER_PX;
					penY += rowHeight + CORNER_ATLAS_GUTTER_PX;
					rowHeight = 0;
				}
				corner.atlasRect = RectI{penX, penY, w, h};
				penX += w + CORNER_ATLAS_GUTTER_PX;
				rowHeight = std::max(rowHeight, h);
				usedWidth = std::max(usedWidth, penX);
			}
		}
		const i32 usedHeight = penY + rowHeight + CORNER_ATLAS_GUTTER_PX;
		auto alignUp = [](i32 value) {
			return std::max(CORNER_ATLAS_ALIGN_PX, ((value + CORNER_ATLAS_ALIGN_PX - 1) / CORNER_ATLAS_ALIGN_PX) * CORNER_ATLAS_ALIGN_PX);
		};
		plan.atlasSizePx = {alignUp(usedWidth), alignUp(usedHeight)};
		return plan;
	}

} // namespace Shalltear::UI
