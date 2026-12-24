#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Draw/TerrainGPU.h"
#include "Pages/PageFormat.h"
#include "Store/PageStore.h"

#include <span>

namespace Shalltear::TerrainImpl {

	inline constexpr u32 MAX_SELECTION_PLANES = 6;

	struct SelectionView {
		// terrain-local
		Vec3 viewpoint{};
		// pixels per meter at 1 m
		f32 scale = 1.0f;
		bool perspective = true;
		f32 pixelError = 2.0f;
		f32 fullDistance = 256.0f;
		u32 finestLevel = 0;
		// terrain-local, inside where SignedDistance >= 0
		Plane planes[MAX_SELECTION_PLANES];
		u32 planeCount = 0;
	};

	struct SelectedPatch {
		PageKey page;
		u32 slot = 0;
		u16 node = 0;
		u8 depth = 0;
		u8 level = 0;
		// height steps, parent 1st
		u16 errors[PATCH_ANCESTORS] = {};
		f32 nearest = 0.0f;
		f32 farthest = 0.0f;
	};

	class PatchSelector {
	public:
		PatchSelector();

		u32 Select(const PageStore& store, const SelectionView& view);
		std::span<const SelectedPatch> GetPatches() const { return _patches; }
		u32 GetVisited() const { return _visited; }
	private:
		struct Box {
			Vec3 low;
			Vec3 high;
		};

		void VisitPage(PageKey key, const ResidentPage& page);
		void VisitRoot(PageKey key, const ResidentPage& page);
		void VisitNode(PageKey key, const ResidentPage& page, u32 depth, u32 x, u32 z, const Box& box, f32 nearest);
		f32 Ring(u32 level) const;
		Box NodeBox(PageKey key, const PageNode& node, u32 depth, u32 x, u32 z) const;
		bool Outside(const Box& box) const;
		f32 Nearest(const Box& box) const;
		f32 Farthest(const Box& box) const;

		const PageStore* _store = nullptr;
		const SelectionView* _view = nullptr;
		Vector<SelectedPatch> _patches{GetMemoryResource(MemTag::Scene)};
		u32 _visited = 0;
		// by level, nodes over the one visited
		u16 _chain[MAX_PAGE_LEVELS + NODE_DEPTHS + PATCH_ANCESTORS] = {};
	};

} // namespace Shalltear::TerrainImpl
