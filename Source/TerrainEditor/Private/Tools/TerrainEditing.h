#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Reflection.h"
#include "Shalltear/Core/Types.h"

#include "Edit/HotTiles.h"
#include "Edit/TerrainStroke.h"
#include "Sources/EditorSource.h"

#include <memory>
#include <string_view>

namespace Shalltear {
	class Terrain;
	namespace UI {
		class Context;
	} // namespace UI
} // namespace Shalltear

namespace Shalltear::TerrainEditor {

	struct TerrainEditorSettings {
		SLT_REFLECT_VALUE(TerrainEditorSettings)
		SLT_REFLECT_CONSTRUCTIBLE()
		SLT_REFLECT_FIELD(unsavedTilesLimit, SLT_RANGE(1, 4096))
		SLT_REFLECT_FIELD(raiseLowerSize, SLT_HIDDEN, SLT_RANGE(0.5f, 1024.0f))
		SLT_REFLECT_FIELD(raiseLowerOpacity, SLT_HIDDEN, SLT_RANGE(0.0f, 100.0f))
		SLT_REFLECT_FIELD(raiseLowerBrush, SLT_HIDDEN)
		SLT_END_REFLECT()

		u32 unsavedTilesLimit = 64;
		f32 raiseLowerSize = 25.0f;
		f32 raiseLowerOpacity = 50.0f;
		str raiseLowerBrush;
	};

	inline constexpr std::string_view SettingsCategory = "Editor/Terrain";

	const TerrainEditorSettings& GetSettings();
	TerrainEditorSettings* GetLiveSettings();
	void NoteSettingChanged(std::string_view field);

	TerrainTools::EditorSource* FindEditorSource(Terrain& terrain);
	bool IsSourceLive(const TerrainTools::EditorSource* source);

	void MarkHeatedDirty(TerrainTools::HotTileSet& hot);
	u32 SaveHotTiles(TerrainTools::HotTileSet& hot);

	void PushStroke(std::shared_ptr<TerrainTools::HotTileSet> hot, TerrainTools::StrokeUndo undo, std::string_view label);

	void RegisterEditing(const void* owner);
	void ShutdownEditing();

} // namespace Shalltear::TerrainEditor
