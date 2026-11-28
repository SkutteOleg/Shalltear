#include "Input/TextInputInternal.h"

#include "Shalltear/Core/Event.h"

namespace Shalltear {

	namespace {

		struct TextInputCore {
			const TextInputBackend* installed = nullptr;
			bool active = false;
			u64 count = 0;
			u64 session = 0;
			u64 deliveredSerial = 0;
			u64 submitSerial = 0;
			TextInputState delivered;
		};

		TextInputCore& GetCore() {
			static TextInputCore core;
			return core;
		}

		const TextInputBackend& GetBackend() {
			const TextInputCore& core = GetCore();
			return core.installed ? *core.installed : Platform::GetTextInputBackend();
		}

	} // anonymous namespace

	bool TextInput::UsesSharedState() {
		return GetBackend().sharedState;
	}

	void TextInput::Begin(const TextInputDesc& desc, const TextInputState& state) {
		TextInputCore& core = GetCore();
		core.active = true;
		++core.count;
		++core.session;
		if (const auto begin = GetBackend().begin) {
			begin(desc, state, core.count);
		}
	}

	void TextInput::SetState(const TextInputState& state) {
		TextInputCore& core = GetCore();
		if (!core.active) {
			return;
		}
		++core.count;
		if (const auto setState = GetBackend().setState) {
			setState(state, core.count);
		}
	}

	void TextInput::End() {
		TextInputCore& core = GetCore();
		if (!core.active) {
			return;
		}
		core.active = false;
		if (const auto end = GetBackend().end) {
			end();
		}
	}

	bool TextInput::IsActive() {
		return GetCore().active;
	}

} // namespace Shalltear

namespace Shalltear::TextInputInternal {

	void InstallBackend(const TextInputBackend* backend) {
		TextInput::End();
		GetCore().installed = backend;
	}

	void Deliver(const TextInputState& state, u64 stamp) {
		TextInputCore& core = GetCore();
		if (!core.active || stamp < core.count) {
			return;
		}
		core.delivered = state;
		++core.deliveredSerial;
		TextInputEvents::StateChanged.Publish(EventBus::GetGlobal(), TextInputStateEvent{state});
	}

	void Submit() {
		TextInputCore& core = GetCore();
		if (!core.active) {
			return;
		}
		++core.submitSerial;
		TextInputEvents::Submitted.Publish(EventBus::GetGlobal(), TextInputSubmittedEvent{});
	}

	u64 GetSession() {
		return GetCore().session;
	}

	u64 GetDeliveredSerial() {
		return GetCore().deliveredSerial;
	}

	const TextInputState& GetDelivered() {
		return GetCore().delivered;
	}

	u64 GetSubmitSerial() {
		return GetCore().submitSerial;
	}

} // namespace Shalltear::TextInputInternal
