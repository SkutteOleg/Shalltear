#include "TerrainEditor.h"

#include "Shalltear/Editor/ComponentMenu.h"
#include "Shalltear/Editor/EditorExtensions.h"
#include "Shalltear/Editor/EditorIcons.h"
#include "Shalltear/Editor/EditorPreviews.h"
#include "Shalltear/Editor/EditorTheme.h"

#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainLayer.h"
#include "Shalltear/Terrain/TerrainTileAsset.h"
#include "Shalltear/Terrain/TerrainViewer.h"

namespace Shalltear::TerrainEditor {

	namespace {

		constexpr std::string_view TerrainMark = "engine://Icons/Components/Terrain.svg";

		constexpr std::string_view ViewerMark = "engine://Icons/Components/TerrainViewer.svg";

		constexpr std::string_view Category = "Terrain";

	} // anonymous namespace

	void RegisterPresentation(const void* owner) {
		EditorIcons::ComponentIcons::Register(Terrain::GetReflectType()->name, TerrainMark, owner);
		ComponentMenu::Register(Terrain::GetReflectType()->name, Category, owner);
		EditorIcons::ComponentIcons::Register(TerrainViewer::GetReflectType()->name, ViewerMark, owner);
		ComponentMenu::Register(TerrainViewer::GetReflectType()->name, Category, owner);

		EditorPreviews::AssetBadges::Register(TerrainAsset::GetReflectType()->name, EditorIcons::Glyph::AssetTerrain,
											  EditorTheme::ColorToken::AssetMesh, owner);
		EditorPreviews::AssetBadges::Register(TerrainTileAsset::GetReflectType()->name, EditorIcons::Glyph::AssetTerrainTile,
											  EditorTheme::ColorToken::AssetMesh, owner);
		EditorPreviews::AssetBadges::Register(TerrainLayer::GetReflectType()->name, EditorIcons::Glyph::AssetTerrainLayer,
											  EditorTheme::ColorToken::AssetMaterial, owner);
	}

	void RegisterEditorExtensions(const void* owner) {
		RegisterPresentation(owner);
		RegisterBrushes(owner);
		RegisterTool(owner);
		RegisterCreation(owner);
		RegisterInspector(owner);
		RegisterPreviews(owner);
	}

} // namespace Shalltear::TerrainEditor

SLT_IMPLEMENT_EDITOR_EXTENSIONS(&Shalltear::TerrainEditor::RegisterEditorExtensions)
