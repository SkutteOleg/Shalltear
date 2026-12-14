#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Module/ModuleAPI.h"

#include "Shalltear/TerrainPhysics3D/TerrainCollider.h"

#include "TerrainColliders.h"

namespace Shalltear::TerrainPhysics3DImpl {

	namespace {

		void UpdateStage(const FrameStageArgs&, void*) {
			UpdateColliders();
		}

	} // anonymous namespace

	void RegisterPackage(const void* owner) {
		// static player drops types without these
		TerrainCollider::GetReflectType();
		FrameStages::Register(FrameStage::FixedUpdate, FrameStagePosition::Normal, &UpdateStage, nullptr, owner);
	}

	void ShutdownPackage() {
		ReleaseColliders();
	}

} // namespace Shalltear::TerrainPhysics3DImpl

SLT_IMPLEMENT_PACKAGE_WITH_SHUTDOWN(TerrainPhysics3D,
									&Shalltear::TerrainPhysics3DImpl::RegisterPackage,
									&Shalltear::TerrainPhysics3DImpl::ShutdownPackage)
