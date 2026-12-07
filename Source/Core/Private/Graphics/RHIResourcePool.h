#pragma once

#include "Shalltear/Core/Assert.h"
#include "Shalltear/Core/Containers.h"

#include <utility>

namespace Shalltear::RHI {

	template <typename TResource>
	struct ResourcePool {
		struct Slot {
			TResource resource{};
			u32 generation = 1;
			bool alive = false;
		};

		Vector<Slot> slots{GetMemoryResource(MemTag::Graphics)};
		Vector<u32> freeIndices{GetMemoryResource(MemTag::Graphics)};
		u32 liveCount = 0;

		ResourcePool() {
			slots.emplace_back();
		}

		std::pair<u32, u32> Acquire() {
			u32 index;
			if (!freeIndices.empty()) {
				index = freeIndices.back();
				freeIndices.pop_back();
			} else {
				index = static_cast<u32>(slots.size());
				slots.emplace_back();
			}
			Slot& slot = slots[index];
			slot.resource = TResource{};
			slot.alive = true;
			++liveCount;
			return {index, slot.generation};
		}

		void Release(u32 index) {
			Slot& slot = slots[index];
			SLT_CORE_ASSERT(slot.alive);
			slot.alive = false;
			++slot.generation;
			--liveCount;
			freeIndices.push_back(index);
		}

		template <typename THandle>
		TResource* Resolve(THandle handle) {
			if (handle.index == 0 || handle.index >= slots.size()) {
				return nullptr;
			}
			Slot& slot = slots[handle.index];
			if (!slot.alive || slot.generation != handle.generation) {
				return nullptr;
			}
			return &slot.resource;
		}
	};

} // namespace Shalltear::RHI
