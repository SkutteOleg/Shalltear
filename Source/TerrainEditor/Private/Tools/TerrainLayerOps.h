#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

#include <string_view>

namespace Shalltear {
	class Terrain;
	class TerrainAsset;
	namespace UI {
		class Context;
	} // namespace UI
} // namespace Shalltear

namespace Shalltear::TerrainEditor {

	struct LayerTextures {
		Guid color;
		Guid normal;
		Guid mask;
	};

	void ListLayers(const TerrainAsset& asset, Vector<Guid>& out);
	str LayerName(const Guid& layer);

	Guid WriteLayerAsset(const Path& folder, std::string_view name, const LayerTextures& textures);

	bool AddLayer(Terrain& terrain, const Guid& layer);
	bool ReplaceLayer(Terrain& terrain, u32 index, const Guid& layer);

	// tile weights remapped as a task, terrain's undo history dropped
	bool MoveLayer(Terrain& terrain, u32 index, i32 offset);
	bool RemoveLayer(Terrain& terrain, u32 index);

	void OpenAddLayerMenu(UI::Context& context, Vec2 anchorPx, u64 terrain);
	void OpenCreateLayer(UI::Context& context, u64 terrain);
	void AskRemoveLayer(UI::Context& context, u64 terrain, u32 index);

} // namespace Shalltear::TerrainEditor
