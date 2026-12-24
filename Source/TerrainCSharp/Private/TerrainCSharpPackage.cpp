#include "PackageBindings.h"

#include "Generated/TerrainBindings.generated.h"

#include "Shalltear/Core/Module/ModuleAPI.h"

namespace Shalltear::TerrainCSharpImpl {

	namespace {

		constexpr const char* BINDINGS_NAME = "Terrain";

		SltTerrainBindings _table{};

	} // anonymous namespace

	void RegisterPackage(const void*) {
		CSharpImpl::Generated::FillTerrainTable(_table);
		CSharpImpl::PackageBindings::Add(BINDINGS_NAME, &_table, static_cast<i32>(sizeof(_table)), SLT_TERRAIN_LAYOUT_HASH);
	}

	void ShutdownPackage() {
		CSharpImpl::PackageBindings::Remove(BINDINGS_NAME);
	}

} // namespace Shalltear::TerrainCSharpImpl

SLT_IMPLEMENT_PACKAGE_WITH_SHUTDOWN(TerrainCSharp, &Shalltear::TerrainCSharpImpl::RegisterPackage, &Shalltear::TerrainCSharpImpl::ShutdownPackage)
