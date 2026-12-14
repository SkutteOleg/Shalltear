#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Module/ModuleAPI.h"
#include "Shalltear/Core/Object.h"

#include "Shalltear/TerrainPhysics3D/TerrainCollider.h"

#include "TerrainColliders.h"

namespace Shalltear::TerrainPhysics3DImpl {

	namespace {

		void UpdateStage(const FrameStageArgs&, void*) {
			UpdateColliders();
		}

		class EditWatcher : public Object {
		public:
			void OnRegionChanged(const TerrainRegionEvent& event) { RefreshChangedPage(event); }
		};

		EditWatcher* _watcher = nullptr;

	} // anonymous namespace

	void RegisterPackage(const void* owner) {
		// static player drops types without these
		TerrainCollider::GetReflectType();
		FrameStages::Register(FrameStage::FixedUpdate, FrameStagePosition::Normal, &UpdateStage, nullptr, owner);
		if (!_watcher) {
			_watcher = New<EditWatcher>(MemTag::Physics);
			TerrainEvents::RegionChanged.Subscribe(EventBus::GetGlobal(), Handle<EditWatcher>(_watcher), &EditWatcher::OnRegionChanged);
		}
	}

	void ShutdownPackage() {
		if (_watcher) {
			EventBus::GetGlobal().UnsubscribeAll(_watcher->GetInstanceId());
			Delete(_watcher);
			_watcher = nullptr;
		}
		ReleaseColliders();
	}

} // namespace Shalltear::TerrainPhysics3DImpl

SLT_IMPLEMENT_PACKAGE_WITH_SHUTDOWN(TerrainPhysics3D,
									&Shalltear::TerrainPhysics3DImpl::RegisterPackage,
									&Shalltear::TerrainPhysics3DImpl::ShutdownPackage)
