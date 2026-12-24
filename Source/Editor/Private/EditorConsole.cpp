#include "Shalltear/Editor/EditorConsole.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Memory.h"

#include <algorithm>
#include <atomic>
#include <mutex>

namespace Shalltear {

	namespace {

		constexpr size_t RING_CAP = 4096;

		std::atomic<u64> _clears{0};
		std::atomic<u64> _runIds{0};

		bool IsProjectFile(const str& file) {
			return !file.empty() && FileSystem::Virtualize(Path(file)).ToString().starts_with("project://");
		}

		struct Slot {
			ConsoleEntry entry;
			u64 run = 0;
		};

		struct OwnedRun {
			const void* owner = nullptr;
			u64 id = 0;
		};

		// sink owns the ring (late events may still arrive)
		class EditorConsoleSink final : public ILogSink {
		public:
			EditorConsoleSink() {
				_slots.resize(RING_CAP);
			}

			void ReceiveLog(const LogEvent& event) override {
				std::lock_guard lock(_mutex);
				Slot& slot = Claim();
				ConsoleEntry& entry = slot.entry;
				entry.level = event.level;
				entry.category = event.category;
				entry.message = event.message;
				entry.file = event.file ? str(event.file) : str();
				entry.function = event.function ? str(event.function) : str();
				entry.line = event.line;
				entry.column = 0;
				entry.clickable = IsProjectFile(entry.file);
				entry.fromEngine = !entry.clickable;
				entry.sequence = _nextSequence++;
				slot.run = 0;
			}

			void Push(LogLevel level, std::string_view category, std::string_view message, const ConsoleOrigin& origin, u64 run) {
				std::lock_guard lock(_mutex);
				Slot& slot = Claim();
				ConsoleEntry& entry = slot.entry;
				entry.level = level;
				entry.category = str(category);
				entry.message = str(message);
				entry.file = origin.file;
				entry.function.clear();
				entry.line = origin.line;
				entry.column = origin.column;
				entry.clickable = !origin.file.empty();
				entry.fromEngine = false;
				entry.sequence = _nextSequence++;
				slot.run = run;
			}

			void Flush() override {}

			u64 BeginRun(const void* owner) {
				std::lock_guard lock(_mutex);
				const u64 id = ++_runIds;
				for (OwnedRun& run : _runs) {
					if (run.owner == owner) {
						run.id = id;
						return id;
					}
				}
				_runs.push_back({owner, id});
				return id;
			}

			u32 EndRunsOwnedBy(const void* owner) {
				std::lock_guard lock(_mutex);
				return static_cast<u32>(std::erase_if(_runs, [owner](const OwnedRun& run) { return run.owner == owner; }));
			}

			u64 ReadSince(u64 sinceSequence, Vector<ConsoleEntry>& out) {
				std::lock_guard lock(_mutex);
				if (_count == 0) {
					return sinceSequence;
				}
				size_t first = 0;
				size_t last = _count;
				while (first < last) {
					const size_t middle = first + (last - first) / 2;
					if (At(middle).entry.sequence <= sinceSequence) {
						first = middle + 1;
					} else {
						last = middle;
					}
				}
				for (size_t index = first; index < _count; ++index) {
					out.push_back(At(index).entry);
				}
				const u64 newest = At(_count - 1).entry.sequence;
				return newest > sinceSequence ? newest : sinceSequence;
			}

			void MarkSeenThrough(u64 sequence) {
				std::lock_guard lock(_mutex);
				if (sequence > _seenThrough) {
					_seenThrough = sequence;
				}
			}

			ConsoleSummary Summarize(LogLevel messageFloor) {
				std::lock_guard lock(_mutex);
				ConsoleSummary summary;
				for (size_t index = _count; index > 0; --index) {
					const ConsoleEntry& entry = At(index - 1).entry;
					if (entry.sequence <= _seenThrough) {
						break;
					}
					if (entry.level >= LogLevel::Error) {
						++summary.unseenErrors;
						if (summary.newestUnseenError.sequence == 0) {
							summary.newestUnseenError = entry;
						}
					} else if (entry.level == LogLevel::Warn) {
						++summary.unseenWarnings;
					}
				}

				for (size_t index = _count; index > 0; --index) {
					const ConsoleEntry& entry = At(index - 1).entry;
					if (entry.level >= messageFloor) {
						summary.newest = entry;
						break;
					}
				}
				return summary;
			}

			void Clear() {
				std::lock_guard lock(_mutex);
				size_t kept = 0;
				for (size_t index = 0; index < _count; ++index) {
					if (!IsCurrentError(At(index))) {
						continue;
					}
					if (kept != index) {
						At(kept) = std::move(At(index));
					}
					++kept;
				}
				_count = kept;
			}

			u32 GetBufferedCount() {
				std::lock_guard lock(_mutex);
				return static_cast<u32>(_count);
			}

			u64 GetDroppedCount() {
				std::lock_guard lock(_mutex);
				return _dropped;
			}
		private:
			Slot& At(size_t index) {
				return _slots[(_head + index) % RING_CAP];
			}

			bool IsCurrentError(const Slot& slot) const {
				if (slot.run == 0 || slot.entry.level < LogLevel::Error) {
					return false;
				}
				return std::any_of(_runs.begin(), _runs.end(), [&slot](const OwnedRun& run) { return run.id == slot.run; });
			}

			Slot& Claim() {
				size_t slot;
				if (_count == RING_CAP) {
					slot = _head;
					_head = (_head + 1) % RING_CAP;
					++_dropped;
				} else {
					slot = (_head + _count) % RING_CAP;
					++_count;
				}
				return _slots[slot];
			}

			std::mutex _mutex;
			Vector<Slot> _slots{GetMemoryResource(MemTag::Editor)};
			Vector<OwnedRun> _runs{GetMemoryResource(MemTag::Editor)};
			size_t _head = 0;
			size_t _count = 0;
			u64 _nextSequence = 1;
			u64 _dropped = 0;
			u64 _seenThrough = 0;
		};

		std::shared_ptr<EditorConsoleSink> _sink;

	} // anonymous namespace

	void EditorConsole::Initialize() {
		if (_sink) {
			return;
		}
		_sink = std::make_shared<EditorConsoleSink>();
		++_clears;
		LogManager::AddSink(_sink);
	}

	void EditorConsole::Terminate() {
		if (!_sink) {
			return;
		}
		LogManager::RemoveSink(_sink);
		_sink.reset();
	}

	bool EditorConsole::IsInitialized() {
		return _sink != nullptr;
	}

	void EditorConsole::Push(LogLevel level, std::string_view category, std::string_view message,
							 const ConsoleOrigin& origin, u64 run) {
		if (_sink) {
			_sink->Push(level, category, message, origin, run);
		}
	}

	u64 EditorConsole::BeginRun(const void* owner) {
		return _sink && owner ? _sink->BeginRun(owner) : 0;
	}

	u32 EditorConsole::EndRunsOwnedBy(const void* owner) {
		return _sink ? _sink->EndRunsOwnedBy(owner) : 0;
	}

	u64 EditorConsole::ReadSince(u64 sinceSequence, Vector<ConsoleEntry>& out) {
		return _sink ? _sink->ReadSince(sinceSequence, out) : sinceSequence;
	}

	void EditorConsole::MarkSeenThrough(u64 sequence) {
		if (_sink) {
			_sink->MarkSeenThrough(sequence);
		}
	}

	ConsoleSummary EditorConsole::GetSummary(LogLevel messageFloor) {
		return _sink ? _sink->Summarize(messageFloor) : ConsoleSummary{};
	}

	void EditorConsole::Clear() {
		if (_sink) {
			_sink->Clear();
			++_clears;
		}
	}

	u64 EditorConsole::GetClearCount() {
		return _clears.load();
	}

	u32 EditorConsole::GetBufferedCount() {
		return _sink ? _sink->GetBufferedCount() : 0;
	}

	u64 EditorConsole::GetDroppedCount() {
		return _sink ? _sink->GetDroppedCount() : 0;
	}

} // namespace Shalltear
