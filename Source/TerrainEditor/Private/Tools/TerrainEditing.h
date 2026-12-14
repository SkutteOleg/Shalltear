#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Reflection.h"
#include "Shalltear/Core/Types.h"
#include "Shalltear/Editor/UndoSystem.h"

#include "Edit/HotTiles.h"
#include "Edit/TerrainStroke.h"
#include "Sources/EditorSource.h"

#include <functional>
#include <memory>
#include <string_view>

namespace Shalltear {
	class Terrain;
	namespace UI {
		class Context;
	} // namespace UI
} // namespace Shalltear

namespace Shalltear::TerrainEditor {

	enum class TerrainHeightSpace : u8 {
		World,
		Local,
	};

} // namespace Shalltear::TerrainEditor

SLT_REFLECT_ENUM(::Shalltear::TerrainEditor::TerrainHeightSpace)
SLT_ENUM_VALUE(World)
SLT_ENUM_VALUE(Local)
SLT_END_ENUM()

namespace Shalltear::TerrainEditor {

	struct TerrainEditorSettings {
		SLT_REFLECT_VALUE(TerrainEditorSettings)
		SLT_REFLECT_CONSTRUCTIBLE()
		SLT_REFLECT_FIELD(unsavedTilesLimit, SLT_RANGE(1, 4096))
		SLT_REFLECT_FIELD(raiseLowerSize, SLT_HIDDEN, SLT_RANGE(0.5f, 1024.0f))
		SLT_REFLECT_FIELD(raiseLowerOpacity, SLT_HIDDEN, SLT_RANGE(0.0f, 100.0f))
		SLT_REFLECT_FIELD(raiseLowerBrush, SLT_HIDDEN)
		SLT_REFLECT_FIELD(setHeightSize, SLT_HIDDEN, SLT_RANGE(0.5f, 1024.0f))
		SLT_REFLECT_FIELD(setHeightOpacity, SLT_HIDDEN, SLT_RANGE(0.0f, 100.0f))
		SLT_REFLECT_FIELD(setHeightBrush, SLT_HIDDEN)
		SLT_REFLECT_FIELD(setHeightHeight, SLT_HIDDEN)
		SLT_REFLECT_FIELD(setHeightSpace, SLT_HIDDEN)
		SLT_REFLECT_FIELD(smoothHeightSize, SLT_HIDDEN, SLT_RANGE(0.5f, 1024.0f))
		SLT_REFLECT_FIELD(smoothHeightOpacity, SLT_HIDDEN, SLT_RANGE(0.0f, 100.0f))
		SLT_REFLECT_FIELD(smoothHeightBrush, SLT_HIDDEN)
		SLT_REFLECT_FIELD(smoothBlurDirection, SLT_HIDDEN, SLT_RANGE(-1.0f, 1.0f))
		SLT_REFLECT_FIELD(stampSize, SLT_HIDDEN, SLT_RANGE(0.5f, 1024.0f))
		SLT_REFLECT_FIELD(stampOpacity, SLT_HIDDEN, SLT_RANGE(0.0f, 100.0f))
		SLT_REFLECT_FIELD(stampBrush, SLT_HIDDEN)
		SLT_REFLECT_FIELD(stampHeight, SLT_HIDDEN)
		SLT_REFLECT_FIELD(stampSubtract, SLT_HIDDEN)
		SLT_REFLECT_FIELD(stampMaxToAdd, SLT_HIDDEN, SLT_RANGE(0.0f, 1.0f))
		SLT_REFLECT_FIELD(paintHolesSize, SLT_HIDDEN, SLT_RANGE(0.5f, 1024.0f))
		SLT_REFLECT_FIELD(paintHolesOpacity, SLT_HIDDEN, SLT_RANGE(0.0f, 100.0f))
		SLT_REFLECT_FIELD(paintHolesBrush, SLT_HIDDEN)
		SLT_REFLECT_FIELD(paintTextureSize, SLT_HIDDEN, SLT_RANGE(0.5f, 1024.0f))
		SLT_REFLECT_FIELD(paintTextureOpacity, SLT_HIDDEN, SLT_RANGE(0.0f, 100.0f))
		SLT_REFLECT_FIELD(paintTextureBrush, SLT_HIDDEN)
		SLT_REFLECT_FIELD(paintTextureLayer, SLT_HIDDEN)
		SLT_REFLECT_FIELD(paintDetailsSize, SLT_HIDDEN, SLT_RANGE(0.5f, 1024.0f))
		SLT_REFLECT_FIELD(paintDetailsOpacity, SLT_HIDDEN, SLT_RANGE(0.0f, 100.0f))
		SLT_REFLECT_FIELD(paintDetailsBrush, SLT_HIDDEN)
		SLT_REFLECT_FIELD(paintDetailsKind, SLT_HIDDEN)
		SLT_REFLECT_FIELD(paintTreesSize, SLT_HIDDEN, SLT_RANGE(0.5f, 1024.0f))
		SLT_REFLECT_FIELD(paintTreesOpacity, SLT_HIDDEN, SLT_RANGE(0.0f, 100.0f))
		SLT_REFLECT_FIELD(paintTreesBrush, SLT_HIDDEN)
		SLT_REFLECT_FIELD(paintTreesKind, SLT_HIDDEN)
		SLT_REFLECT_FIELD(treeDensity, SLT_HIDDEN, SLT_RANGE(0.1f, 100.0f))
		SLT_REFLECT_FIELD(treeHeight, SLT_HIDDEN, SLT_RANGE(0.25f, 3.9f))
		SLT_REFLECT_FIELD(treeHeightRandom, SLT_HIDDEN, SLT_RANGE(0.0f, 1.0f))
		SLT_REFLECT_FIELD(lockTreeWidth, SLT_HIDDEN)
		SLT_REFLECT_FIELD(treeWidth, SLT_HIDDEN, SLT_RANGE(0.25f, 3.9f))
		SLT_REFLECT_FIELD(treeWidthRandom, SLT_HIDDEN, SLT_RANGE(0.0f, 1.0f))
		SLT_REFLECT_FIELD(randomTreeRotation, SLT_HIDDEN)
		SLT_REFLECT_FIELD(treeColorVariation, SLT_HIDDEN, SLT_RANGE(0.0f, 1.0f))
		SLT_REFLECT_FIELD(massPlaceCount, SLT_HIDDEN)
		SLT_REFLECT_FIELD(massPlaceKeepExisting, SLT_HIDDEN)
		SLT_REFLECT_FIELD(tilesFillFromNeighbors, SLT_HIDDEN)
		SLT_END_REFLECT()

		u32 unsavedTilesLimit = 64;
		f32 raiseLowerSize = 25.0f;
		f32 raiseLowerOpacity = 50.0f;
		str raiseLowerBrush;
		f32 setHeightSize = 25.0f;
		f32 setHeightOpacity = 50.0f;
		str setHeightBrush;
		f32 setHeightHeight = 0.0f;
		TerrainHeightSpace setHeightSpace = TerrainHeightSpace::World;
		f32 smoothHeightSize = 25.0f;
		f32 smoothHeightOpacity = 50.0f;
		str smoothHeightBrush;
		f32 smoothBlurDirection = 0.0f;
		f32 stampSize = 25.0f;
		f32 stampOpacity = 100.0f;
		str stampBrush;
		f32 stampHeight = 10.0f;
		bool stampSubtract = false;
		f32 stampMaxToAdd = 1.0f;
		f32 paintHolesSize = 10.0f;
		f32 paintHolesOpacity = 100.0f;
		str paintHolesBrush;
		f32 paintTextureSize = 25.0f;
		f32 paintTextureOpacity = 50.0f;
		str paintTextureBrush;
		u32 paintTextureLayer = 0;
		f32 paintDetailsSize = 25.0f;
		f32 paintDetailsOpacity = 100.0f;
		str paintDetailsBrush;
		u32 paintDetailsKind = 0;
		f32 paintTreesSize = 25.0f;
		f32 paintTreesOpacity = 50.0f;
		str paintTreesBrush;
		u32 paintTreesKind = 0;
		// trees per 100 m2 at Opacity 100
		f32 treeDensity = 10.0f;
		f32 treeHeight = 1.0f;
		f32 treeHeightRandom = 0.2f;
		bool lockTreeWidth = true;
		f32 treeWidth = 1.0f;
		f32 treeWidthRandom = 0.2f;
		bool randomTreeRotation = true;
		f32 treeColorVariation = 0.1f;
		u32 massPlaceCount = 1000;
		bool massPlaceKeepExisting = true;
		bool tilesFillFromNeighbors = true;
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
	u32 ForgetStrokes(const TerrainTools::HotTileSet& hot);

	// dropped from history with hot's strokes
	class TerrainCommand : public IEditorCommand {
	public:
		explicit TerrainCommand(const TerrainTools::HotTileSet* hot);
		~TerrainCommand() override;
	};

	struct TileTaskDesc {
		str text;
		bool cancellable = true;
		u32 count = 0;
		std::function<bool(u32 index, str& outError)> work;
		std::function<void(bool completed)> finish;
	};

	bool StartTileTask(std::shared_ptr<TerrainTools::HotTileSet> hot, TileTaskDesc desc);
	bool IsTerrainTaskRunning(const TerrainTools::HotTileSet& hot);
	bool StartFlattenAll(TerrainTools::EditorSource& source, u16 sample);
	// map[old layer] = new layer, or -1 for a removed one
	bool StartLayerRemap(TerrainTools::EditorSource& source, Vector<i32> map, str text);
	bool StartDetailClear(TerrainTools::EditorSource& source, u16 kind, str text);
	bool StartTreeClear(TerrainTools::EditorSource& source, u16 kind, str text);

	void RegisterEditing(const void* owner);
	void ShutdownEditing();

} // namespace Shalltear::TerrainEditor
