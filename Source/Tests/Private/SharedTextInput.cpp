#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Input/TextInputInternal.h"

#include <algorithm>

namespace TestPlatform {

	using namespace Shalltear;

	namespace {

		SharedTextInput _fake;

		void Apply(const TextInputState& state, u64 count) {
			_fake.state = state;
			_fake.applied = count;
		}

		void Begin(const TextInputDesc& desc, const TextInputState& state, u64 count) {
			++_fake.begins;
			_fake.desc = desc;
			_fake.shown = true;
			_fake.held.clear();
			Apply(state, count);
		}

		void SetState(const TextInputState& state, u64 count) {
			++_fake.setStates;
			if (_fake.holdCalls) {
				_fake.held.emplace_back(state, count);
				return;
			}
			Apply(state, count);
		}

		void End() {
			++_fake.ends;
			_fake.shown = false;
		}

	} // anonymous namespace

	SharedTextInput& InstallSharedTextInput() {
		static const TextInputBackend backend{true, &Begin, &SetState, &End};
		_fake = {};
		TextInputInternal::InstallBackend(&backend);
		return _fake;
	}

	void ApplyHeldTextCalls(size_t count) {
		count = std::min(count, _fake.held.size());
		for (size_t at = 0; at < count; ++at) {
			Apply(_fake.held[at].first, _fake.held[at].second);
		}
		_fake.held.erase(_fake.held.begin(), _fake.held.begin() + static_cast<std::ptrdiff_t>(count));
	}

	void RemoveSharedTextInput() {
		TextInputInternal::InstallBackend(DefaultTextInputBackend());
		_fake = {};
	}

} // namespace TestPlatform
