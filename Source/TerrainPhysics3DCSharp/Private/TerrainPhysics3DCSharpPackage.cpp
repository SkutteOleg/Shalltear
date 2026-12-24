#include "PackageBindings.h"

#include "Generated/TerrainPhysics3DBindings.generated.h"

#include "Shalltear/Core/Module/ModuleAPI.h"

namespace Shalltear::TerrainPhysics3DCSharpImpl {

	namespace {

		constexpr const char* BINDINGS_NAME = "TerrainPhysics3D";

		SltTerrainPhysics3DBindings _table{};

	} // anonymous namespace

	void RegisterPackage(const void*) {
		CSharpImpl::Generated::FillTerrainPhysics3DTable(_table);
		CSharpImpl::PackageBindings::Add(BINDINGS_NAME, &_table, static_cast<i32>(sizeof(_table)), SLT_TERRAINPHYSICS3D_LAYOUT_HASH);
	}

	void ShutdownPackage() {
		CSharpImpl::PackageBindings::Remove(BINDINGS_NAME);
	}

} // namespace Shalltear::TerrainPhysics3DCSharpImpl

SLT_IMPLEMENT_PACKAGE_WITH_SHUTDOWN(TerrainPhysics3DCSharp, &Shalltear::TerrainPhysics3DCSharpImpl::RegisterPackage, &Shalltear::TerrainPhysics3DCSharpImpl::ShutdownPackage)
