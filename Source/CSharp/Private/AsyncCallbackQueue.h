#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include <algorithm>
#include <mutex>
#include <utility>

namespace Shalltear::CSharpImpl {

	// cooperative queue for single-threaded async/timer callbacks on platforms whose main loop doesn't yield to a host event loop
	class AsyncCallbackQueue {
	public:
		using CallbackFn = void (*)(void*);
		using InvokeFn = void (*)(CallbackFn func, void* arg);

		// bounds chained zero-delay callbacks (e.g. timer -> thread pool) so infinite re-enqueueing can't stall a frame
		static constexpr u32 MAX_PASSES_PER_PUMP = 2;

		void Enqueue(CallbackFn func, void* arg, i64 dueNanoseconds, bool nextFrameOnly = false) {
			if (!func) {
				return;
			}
			std::scoped_lock lock(_mutex);
			_pending.push_back(Entry{func, arg, dueNanoseconds, _nextOrder++, nextFrameOnly});
		}

		template <typename NowFn>
		void DrainDue(NowFn&& nowNanoseconds, InvokeFn invoke = &DirectInvoke) {
			u64 startGeneration = 0;
			{
				std::scoped_lock lock(_mutex);
				if (_draining || _pending.empty()) {
					return;
				}
				_draining = true;
				startGeneration = _generation;
			}

			struct DrainGuard {
				AsyncCallbackQueue& queue;
				~DrainGuard() {
					std::scoped_lock lock(queue._mutex);
					queue._draining = false;
				}
			};
			const DrainGuard guard{*this};

			Vector<Entry> batch{GetMemoryResource(MemTag::Scripting)};
			for (u32 pass = 0; pass < MAX_PASSES_PER_PUMP; ++pass) {
				batch.clear();
				const i64 now = nowNanoseconds();
				{
					std::scoped_lock lock(_mutex);
					if (_generation != startGeneration || _pending.empty()) {
						return;
					}
					const u64 cutoffOrder = _nextOrder;
					size_t kept = 0;
					for (size_t i = 0; i < _pending.size(); ++i) {
						const Entry& entry = _pending[i];
						const bool eligible = entry.order < cutoffOrder && entry.dueNanoseconds <= now && (pass == 0 || !entry.nextFrameOnly);
						if (eligible) {
							batch.push_back(entry);
						} else {
							if (kept != i) {
								_pending[kept] = entry;
							}
							++kept;
						}
					}
					_pending.resize(kept);
				}

				if (batch.empty()) {
					return;
				}

				std::sort(batch.begin(), batch.end(), [](const Entry& left, const Entry& right) {
					return left.dueNanoseconds != right.dueNanoseconds ? left.dueNanoseconds < right.dueNanoseconds : left.order < right.order;
				});

				for (const Entry& entry : batch) {
					{
						std::scoped_lock lock(_mutex);
						if (_generation != startGeneration) {
							return;
						}
					}
					invoke(entry.func, entry.arg);
				}
			}
		}

		void Clear() {
			std::scoped_lock lock(_mutex);
			_pending.clear();
			++_generation;
		}

		bool IsEmpty() const {
			std::scoped_lock lock(_mutex);
			return _pending.empty();
		}
	private:
		struct Entry {
			CallbackFn func = nullptr;
			void* arg = nullptr;
			i64 dueNanoseconds = 0;
			u64 order = 0;
			bool nextFrameOnly = false;
		};

		static void DirectInvoke(CallbackFn func, void* arg) {
			func(arg);
		}

		mutable std::mutex _mutex;
		Vector<Entry> _pending{GetMemoryResource(MemTag::Scripting)};
		u64 _nextOrder = 0;
		u64 _generation = 0;
		bool _draining = false;
	};

	void PumpPlatformAsync();
	void ClearPlatformAsync();

} // namespace Shalltear::CSharpImpl
