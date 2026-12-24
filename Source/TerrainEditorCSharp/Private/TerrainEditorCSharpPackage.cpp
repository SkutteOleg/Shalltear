#include "PackageBindings.h"

#include "Generated/TerrainEditorBindings.generated.h"

#include "Shalltear/Core/Module/ModuleAPI.h"

namespace Shalltear::TerrainEditorCSharpImpl {

	namespace {

		constexpr const char* BINDINGS_NAME = "TerrainEditor";

		SltTerrainEditorBindings _table{};

	} // anonymous namespace

	void RegisterPackage(const void*) {
		CSharpImpl::Generated::FillTerrainEditorTable(_table);
		CSharpImpl::PackageBindings::Add(BINDINGS_NAME, &_table, static_cast<i32>(sizeof(_table)), SLT_TERRAINEDITOR_LAYOUT_HASH);
	}

	void ShutdownPackage() {
		CSharpImpl::PackageBindings::Remove(BINDINGS_NAME);
	}

} // namespace Shalltear::TerrainEditorCSharpImpl

SLT_IMPLEMENT_PACKAGE_WITH_SHUTDOWN(TerrainEditorCSharp, &Shalltear::TerrainEditorCSharpImpl::RegisterPackage, &Shalltear::TerrainEditorCSharpImpl::ShutdownPackage)
