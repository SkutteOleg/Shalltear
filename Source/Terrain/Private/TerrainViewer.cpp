#include "Shalltear/Terrain/TerrainViewer.h"

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Memory.h"

#include <algorithm>

namespace Shalltear {

	namespace {

		struct ViewerList {
			Vector<TerrainViewer*> viewers{GetMemoryResource(MemTag::Scene)};
		};

		ViewerList* _list = nullptr;

		void Remove(TerrainViewer* viewer) {
			if (_list) {
				Vector<TerrainViewer*>& viewers = _list->viewers;
				viewers.erase(std::remove(viewers.begin(), viewers.end(), viewer), viewers.end());
				if (viewers.empty()) {
					Delete(_list);
					_list = nullptr;
				}
			}
		}

	} // anonymous namespace

	TerrainViewer::~TerrainViewer() {
		Remove(this);
	}

	void TerrainViewer::OnEnable() {
		if (!_list) {
			_list = New<ViewerList>(MemTag::Scene);
		}
		if (std::find(_list->viewers.begin(), _list->viewers.end(), this) == _list->viewers.end()) {
			_list->viewers.push_back(this);
		}
	}

	void TerrainViewer::OnDisable() {
		Remove(this);
	}

	u32 TerrainViewer::GetEnabledCount() {
		return _list ? static_cast<u32>(_list->viewers.size()) : 0;
	}

	TerrainViewer* TerrainViewer::GetEnabled(u32 index) {
		return _list && index < _list->viewers.size() ? _list->viewers[index] : nullptr;
	}

	namespace TerrainImpl {

		void ReleaseViewerList() {
			if (_list) {
				Delete(_list);
				_list = nullptr;
			}
		}

	} // namespace TerrainImpl

} // namespace Shalltear
