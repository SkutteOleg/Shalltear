#include "BuildIssueActions.h"

#include "Shalltear/Core/Memory.h"

#include "Targets/AndroidTarget.h"
#include "Targets/WebTarget.h"

#include <vector>

namespace Shalltear::BuildIssueActions {

	namespace {

		struct Entry {
			str id;
			Action action;
			const void* owner = nullptr;
		};

		struct State {
			std::vector<Entry> entries;
		};

		State* _state = nullptr;
		u64 _finished = 0;

		State& Actions() {
			if (!_state) {
				_state = New<State>(MemTag::Editor);
				AndroidTarget::RegisterIssueActions();
				WebTarget::RegisterIssueActions();
			}
			return *_state;
		}

	} // anonymous namespace

	bool Register(std::string_view id, str label, RunFn run, const void* owner) {
		if (id.empty() || !run) {
			return false;
		}
		State& state = _state ? *_state : Actions();
		for (Entry& entry : state.entries) {
			if (entry.id == id) {
				if (entry.owner != owner) {
					return false;
				}
				entry.action = Action{std::move(label), std::move(run)};
				return true;
			}
		}
		state.entries.push_back(Entry{str(id), Action{std::move(label), std::move(run)}, owner});
		return true;
	}

	u32 UnregisterOwnedBy(const void* owner) {
		if (!owner || !_state) {
			return 0;
		}
		const size_t before = _state->entries.size();
		std::erase_if(_state->entries, [owner](const Entry& entry) { return entry.owner == owner; });
		return static_cast<u32>(before - _state->entries.size());
	}

	const Action* Find(std::string_view id) {
		if (id.empty()) {
			return nullptr;
		}
		for (const Entry& entry : Actions().entries) {
			if (entry.id == id) {
				return &entry.action;
			}
		}
		return nullptr;
	}

	void NotifyFinished() {
		++_finished;
	}

	u64 GetFinishedCount() {
		return _finished;
	}

	void Shutdown() {
		if (_state) {
			Delete(_state);
			_state = nullptr;
		}
	}

} // namespace Shalltear::BuildIssueActions
