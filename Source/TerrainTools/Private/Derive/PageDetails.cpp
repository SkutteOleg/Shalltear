#include "Derive/PageDetails.h"

#include "Derive/PageTextures.h"
#include "Sources/TileReader.h"

#include <algorithm>

namespace Shalltear::TerrainTools {

	using TerrainImpl::PAGE_CELLS;
	using TerrainImpl::PageDetailPlane;
	using TerrainImpl::PageKey;

	bool ReadPageDetails(TileReader& reader, PageKey key, Vector<PageDetailPlane>& out, str& outError) {
		out.clear();
		if (key.level != 0) {
			return true;
		}
		SampleRect rect;
		rect.firstX = key.x * static_cast<i32>(PAGE_CELLS);
		rect.firstZ = key.z * static_cast<i32>(PAGE_CELLS);
		rect.lastX = rect.firstX + static_cast<i32>(PAGE_CELLS);
		rect.lastZ = rect.firstZ + static_cast<i32>(PAGE_CELLS);
		Vector<u16> kinds{GetMemoryResource(MemTag::Editor)};
		if (!reader.ListDetailKinds(rect, kinds, outError)) {
			return false;
		}
		if (kinds.empty()) {
			return true;
		}
		Grid<u8> holes;
		if (!reader.ReadPlane(rect, HOLE_PLANE, holes, outError)) {
			return false;
		}
		for (const u16 kind : kinds) {
			Grid<u8> values;
			if (!reader.ReadPlane(rect, static_cast<u16>(DETAIL_PLANE | kind), values, outError)) {
				return false;
			}
			for (size_t at = 0; at < values.values.size() && at < holes.values.size(); ++at) {
				values.values[at] = holes.values[at] != 0 ? u8{0} : values.values[at];
			}
			if (std::all_of(values.values.begin(), values.values.end(), [](u8 value) { return value == 0; })) {
				continue;
			}
			PageDetailPlane& plane = out.emplace_back();
			plane.kind = kind;
			plane.density.assign(values.values.begin(), values.values.end());
		}
		return true;
	}

} // namespace Shalltear::TerrainTools
