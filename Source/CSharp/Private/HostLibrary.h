#pragma once

#include "Shalltear/Core/Types.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <string_view>
#include <vector>

namespace Shalltear::CSharpImpl {

	// never closed
	void* OpenHostLibrary(const str& utf8Path, str& outError);

	void* FindHostSymbol(void* library, const char* name);

	std::string_view GetSharedLibrarySuffix();

	// must match LibraryNameOf in CSharpBuildSteps.cpp
	str GetPlayerLibraryName();

	str FindPlayerLibrary(const str& name);

	using ThreadSlot = u64;
	using ThreadSlotDestructor = void (*)(void*);

	// avoids compiler thread_local so dynamic libraries unmap cleanly under dlclose on macOS/glibc
	ThreadSlot CreateThreadSlot(ThreadSlotDestructor destructor);
	void DestroyThreadSlot(ThreadSlot slot);
	void* GetThreadSlot(ThreadSlot slot);
	void SetThreadSlot(ThreadSlot slot, void* value);

	template <typename T>
	class ThreadLocalStorage {
	public:
		ThreadLocalStorage() = default;

		~ThreadLocalStorage() {
			const ThreadSlot slot = _slot.exchange(0, std::memory_order_acq_rel);
			if (slot != 0) {
				DestroyThreadSlot(slot);
			}
			std::vector<Node*> remaining;
			{
				const std::lock_guard lock(_gate);
				remaining.swap(_nodes);
			}
			for (Node* node : remaining) {
				delete node;
			}
		}

		ThreadLocalStorage(const ThreadLocalStorage&) = delete;
		ThreadLocalStorage& operator=(const ThreadLocalStorage&) = delete;

		T& Get() {
			const ThreadSlot slot = _slot.load(std::memory_order_acquire);
			if (slot != 0) {
				if (void* raw = GetThreadSlot(slot)) {
					return static_cast<Node*>(raw)->value;
				}
			}
			return GetSlow();
		}
	private:
		struct Node {
			ThreadLocalStorage* owner = nullptr;
			T value{};
		};

		static void OnThreadExit(void* raw) {
			auto* node = static_cast<Node*>(raw);
			if (!node) {
				return;
			}
			bool owned = false;
			{
				const std::lock_guard lock(node->owner->_gate);
				owned = std::erase(node->owner->_nodes, node) > 0;
			}
			if (owned) {
				delete node;
			}
		}

		T& GetSlow() {
			const std::lock_guard lock(_gate);
			ThreadSlot slot = _slot.load(std::memory_order_relaxed);
			if (slot == 0) {
				slot = CreateThreadSlot(&OnThreadExit);
				if (slot == 0) {
					return _fallback;
				}
				_slot.store(slot, std::memory_order_release);
			}
			if (void* existing = GetThreadSlot(slot)) {
				return static_cast<Node*>(existing)->value;
			}
			auto* node = new Node{this, {}};
			_nodes.push_back(node);
			SetThreadSlot(slot, node);
			return node->value;
		}

		std::atomic<ThreadSlot> _slot{0};
		std::mutex _gate;
		std::vector<Node*> _nodes;
		T _fallback{};
	};

} // namespace Shalltear::CSharpImpl
