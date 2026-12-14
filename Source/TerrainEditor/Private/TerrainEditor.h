#pragma once

namespace Shalltear::TerrainEditor {

	void RegisterImporters(const void* owner);

	void RegisterSources(const void* owner);

	void RegisterCook(const void* owner);

	void ShutdownCook();

	void RegisterPresentation(const void* owner);

	void RegisterEditorExtensions(const void* owner);

} // namespace Shalltear::TerrainEditor
