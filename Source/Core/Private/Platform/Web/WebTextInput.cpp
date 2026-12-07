#include "Platform/TextInputBackend.h"

extern "C" {
void ShalltearHostTextBegin(Shalltear::i32 kind, Shalltear::i32 multiline, const char* text, Shalltear::u32 selectionStart,
							Shalltear::u32 selectionEnd, Shalltear::u32 count);
void ShalltearHostTextSetState(const char* text, Shalltear::u32 selectionStart, Shalltear::u32 selectionEnd, Shalltear::u32 count);
void ShalltearHostTextEnd();
}

namespace Shalltear::Platform {

	namespace {

		void Begin(const TextInputDesc& desc, const TextInputState& state, u64 count) {
			ShalltearHostTextBegin(static_cast<i32>(desc.kind), desc.multiline ? 1 : 0, state.text.c_str(), state.selectionStart, state.selectionEnd,
								   static_cast<u32>(count));
		}

		void SetState(const TextInputState& state, u64 count) {
			ShalltearHostTextSetState(state.text.c_str(), state.selectionStart, state.selectionEnd, static_cast<u32>(count));
		}

		void End() {
			ShalltearHostTextEnd();
		}

	} // anonymous namespace

	const TextInputBackend& GetTextInputBackend() {
		static const TextInputBackend backend{true, &Begin, &SetState, &End};
		return backend;
	}

} // namespace Shalltear::Platform
