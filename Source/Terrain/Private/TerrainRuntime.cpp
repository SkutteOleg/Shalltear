#include "TerrainRuntime.h"

#include "Shalltear/Core/Memory.h"

#include <algorithm>
#include <cmath>

namespace Shalltear::TerrainImpl {

	namespace {

		struct FactoryEntry {
			SourceFactory factory = nullptr;
			void* user = nullptr;
			const void* owner = nullptr;
		};

		struct FactoryList {
			Vector<FactoryEntry> entries{GetMemoryResource(MemTag::Scene)};
		};

		FactoryList* _factories = nullptr;
		u64 _factoryRevision = 1;

		// 1 cm apart = same view
		constexpr f32 SAME_VIEW_SQUARED = 1e-4f;

	} // anonymous namespace

	void RegisterSourceFactory(SourceFactory factory, void* user, const void* owner) {
		if (!factory) {
			return;
		}
		if (!_factories) {
			_factories = New<FactoryList>(MemTag::Scene);
		}
		_factories->entries.push_back(FactoryEntry{factory, user, owner});
		++_factoryRevision;
	}

	u32 UnregisterSourceFactoriesOwnedBy(const void* owner) {
		if (!_factories) {
			return 0;
		}
		Vector<FactoryEntry>& entries = _factories->entries;
		const size_t before = entries.size();
		entries.erase(std::remove_if(entries.begin(), entries.end(), [owner](const FactoryEntry& entry) { return entry.owner == owner; }),
					  entries.end());
		const u32 removed = static_cast<u32>(before - entries.size());
		_factoryRevision += removed > 0 ? 1 : 0;
		if (entries.empty()) {
			Delete(_factories);
			_factories = nullptr;
		}
		return removed;
	}

	IPageSource* CreateSource(const TerrainAsset& asset) {
		if (!_factories) {
			return nullptr;
		}
		for (size_t at = _factories->entries.size(); at-- > 0;) {
			const FactoryEntry& entry = _factories->entries[at];
			if (IPageSource* source = entry.factory(asset, entry.user)) {
				return source;
			}
		}
		return nullptr;
	}

	void ReleaseSourceFactories() {
		if (_factories) {
			Delete(_factories);
			_factories = nullptr;
			++_factoryRevision;
		}
	}

	u64 GetSourceFactoryRevision() {
		return _factoryRevision;
	}

	TerrainRuntime::OwnedSource::~OwnedSource() {
		Delete(source);
	}

	TerrainRuntime::TerrainRuntime(IPageSource* source, const StoreSettings& settings) : _source{source}, _store(*source, settings) {
		_viewers.reserve(MAX_NOTED_VIEWS * 2);
	}

	TerrainRuntime::~TerrainRuntime() = default;

	void TerrainRuntime::NoteView(const Vec3& origin) {
		for (u32 at = 0; at < _notedCount; ++at) {
			const Vec3 delta = _noted[at] - origin;
			if (delta.x * delta.x + delta.y * delta.y + delta.z * delta.z < SAME_VIEW_SQUARED) {
				return;
			}
		}
		if (_notedCount < MAX_NOTED_VIEWS) {
			_noted[_notedCount++] = origin;
		}
	}

	void TerrainRuntime::Tick(f32 deltaSeconds) {
		for (u32 at = 0; at < _notedCount; ++at) {
			_viewers.push_back(StoreViewer{_noted[at], 1.0f});
		}
		_notedCount = 0;
		_store.Tick(_viewers, deltaSeconds);
		_viewers.clear();
	}

} // namespace Shalltear::TerrainImpl
