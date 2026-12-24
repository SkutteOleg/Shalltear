#include "TerrainSystem.h"

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Graphics/GraphicsEvents.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Time.h"

#include "Shalltear/Terrain/Terrain.h"

#include "Draw/Pools.h"
#include "TerrainRuntime.h"

#include <algorithm>

namespace Shalltear::TerrainImpl {

	namespace {

		class DeviceWatcher : public Object {
		public:
			void OnDeviceRestored(const GraphicsDeviceRestoredEvent&);
		};

		struct TerrainList {
			Vector<Terrain*> terrains{GetMemoryResource(MemTag::Scene)};
			DeviceWatcher* watcher = nullptr;
		};

		TerrainList* _list = nullptr;
		u64 _visits = 0;

		void DeviceWatcher::OnDeviceRestored(const GraphicsDeviceRestoredEvent&) {
			TerrainPools::RestoreGrid();
			if (!_list) {
				return;
			}
			for (Terrain* terrain : _list->terrains) {
				TerrainAccess::RestoreDevice(*terrain);
			}
		}

		void StartStage(const FrameStageArgs&, void*) {
			for (size_t at = 0; _list && at < _list->terrains.size(); ++at) {
				TerrainAccess::Start(*_list->terrains[at]);
			}
		}

		void TickStage(const FrameStageArgs&, void*) {
			if (!_list || _list->terrains.empty()) {
				return;
			}
			const f32 deltaSeconds = Time::GetUnscaledDeltaTime();
			for (size_t at = 0; _list && at < _list->terrains.size(); ++at) {
				TerrainAccess::Tick(*_list->terrains[at], deltaSeconds);
				++_visits;
			}
		}

	} // anonymous namespace

	void RegisterStage(const void* owner) {
		FrameStages::Register(FrameStage::FixedUpdate, FrameStagePosition::Early, &StartStage, nullptr, owner);
		FrameStages::Register(FrameStage::EndFrame, FrameStagePosition::Late, &TickStage, nullptr, owner);
	}

	void ReleaseTerrainList() {
		if (!_list) {
			return;
		}
		if (_list->watcher) {
			EventBus::GetGlobal().UnsubscribeAll(_list->watcher->GetInstanceId());
			Delete(_list->watcher);
		}
		Delete(_list);
		_list = nullptr;
	}

	void AddTerrain(Terrain* terrain) {
		if (!_list) {
			_list = New<TerrainList>(MemTag::Scene);
			_list->watcher = New<DeviceWatcher>(MemTag::Scene);
			GraphicsEvents::DeviceRestored.Subscribe(EventBus::GetGlobal(), Handle<DeviceWatcher>(_list->watcher), &DeviceWatcher::OnDeviceRestored);
		}
		if (std::find(_list->terrains.begin(), _list->terrains.end(), terrain) == _list->terrains.end()) {
			_list->terrains.push_back(terrain);
		}
	}

	void RemoveTerrain(Terrain* terrain) {
		if (_list) {
			Vector<Terrain*>& terrains = _list->terrains;
			terrains.erase(std::remove(terrains.begin(), terrains.end(), terrain), terrains.end());
			if (terrains.empty()) {
				ReleaseTerrainList();
			}
		}
	}

	std::span<Terrain* const> GetEnabledTerrains() {
		if (!_list) {
			return {};
		}
		return std::span<Terrain* const>(_list->terrains.data(), _list->terrains.size());
	}

	u64 GetStageVisits() {
		return _visits;
	}

} // namespace Shalltear::TerrainImpl
