#pragma once

namespace Shalltear::TerrainEditor {

	void RegisterImporters(const void* owner);

	void RegisterSources(const void* owner);

	void RegisterCook(const void* owner);

	void ShutdownCook();

	void RegisterPresentation(const void* owner);

	void RegisterTool(const void* owner);

	void ShutdownTool();

	void RegisterEditing(const void* owner);

	void ShutdownEditing();

	void RegisterBrushes(const void* owner);

	void RegisterCreation(const void* owner);

	void RegisterInspector(const void* owner);

	void RegisterPreviews(const void* owner);

	void RegisterEditorExtensions(const void* owner);

} // namespace Shalltear::TerrainEditor
