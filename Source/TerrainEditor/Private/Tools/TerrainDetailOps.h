#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Terrain/TerrainAsset.h"

#include <string_view>

namespace Shalltear {
	class Terrain;
	namespace UI {
		class Context;
	} // namespace UI
} // namespace Shalltear

namespace Shalltear::TerrainEditor {

	Guid DetailAsset(const TerrainDetail& detail);
	str DetailName(const TerrainDetail& detail);
	Guid DetailMaterialAsset(const TerrainDetail& detail);
	str DetailMaterialName(const TerrainDetail& detail);

	bool AddDetail(Terrain& terrain, TerrainDetailMode mode, const Guid& drawn);
	// 1 undo step per field inside an undo group
	bool SetDetail(Terrain& terrain, u32 index, const TerrainDetail& value, std::string_view field);
	// material replaced too while it's the old mesh's
	bool SetDetailMesh(Terrain& terrain, u32 index, Handle<MeshAsset> mesh);
	// tile density cleared as a task, terrain's undo history dropped
	bool RemoveDetail(Terrain& terrain, u32 index);

	void OpenAddDetailMenu(UI::Context& context, Vec2 anchorPx, u64 terrain);
	void AskRemoveDetail(UI::Context& context, u64 terrain, u32 index);

} // namespace Shalltear::TerrainEditor
