#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Module/ModuleAPI.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainLayer.h"
#include "Shalltear/Terrain/TerrainTileAsset.h"
#include "Shalltear/Terrain/TerrainViewer.h"

#include "Assets/CookHooks.h"
#include "TerrainRuntime.h"
#include "TerrainPackage.h"
#include "TerrainSettings.h"
#include "TerrainSystem.h"

#if defined(SLT_WITH_EDITOR)
#include "TerrainEditor.h"
#endif

namespace Shalltear::TerrainImpl {

	void RegisterAssetImporters(const void* owner);
	void ReleaseViewerList();

	constexpr const char* PACKAGE_DISPLAY_NAME = "Terrain";
	constexpr const char* SETTINGS_CATEGORY_PATH = "Terrain";

	namespace {

		const TerrainSettings* _settings = nullptr;

	} // anonymous namespace

	const TerrainSettings& GetSettings() {
		static const TerrainSettings fallback;
		return _settings ? *_settings : fallback;
	}

	void RegisterPackage(const void* owner) {
		_settings = Settings::DeclareCategory<TerrainSettings>(SETTINGS_CATEGORY_PATH, SettingScope::Project, false);
		if (!_settings) {
			SLT_LOG_ERROR("Terrain", "couldn't register the {} settings category", SETTINGS_CATEGORY_PATH);
		}

		// static player drops types without these
		TerrainAsset::GetReflectType();
		TerrainTileAsset::GetReflectType();
		TerrainLayer::GetReflectType();
		Terrain::GetReflectType();
		TerrainViewer::GetReflectType();

		RegisterAssetImporters(owner);
		RegisterStage(owner);
#if defined(SLT_WITH_EDITOR)
		TerrainEditor::RegisterImporters(owner);
		TerrainEditor::RegisterSources(owner);
		TerrainEditor::RegisterCook(owner);
		TerrainEditor::RegisterEditing(owner);
#endif
		SLT_LOG_INFO("Terrain", "{} up: terrains, tiles and layers", PACKAGE_DISPLAY_NAME);
	}

	void ShutdownPackage() {
		ReleaseTerrainList();
		ReleaseSourceFactories();
		ReleaseCookHooks();
#if defined(SLT_WITH_EDITOR)
		TerrainEditor::ShutdownCook();
		TerrainEditor::ShutdownTool();
		TerrainEditor::ShutdownEditing();
#endif
		ReleaseViewerList();
		_settings = nullptr;
	}

} // namespace Shalltear::TerrainImpl

SLT_IMPLEMENT_PACKAGE_WITH_SHUTDOWN(Terrain,
									&Shalltear::TerrainImpl::RegisterPackage,
									&Shalltear::TerrainImpl::ShutdownPackage)
