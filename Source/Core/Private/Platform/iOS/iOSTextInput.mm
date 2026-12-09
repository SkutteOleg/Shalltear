#include "Platform/TextInputBackend.h"

#include "Input/TextInputInternal.h"
#include "Platform/iOS/iOSBridge.h"

#import <UIKit/UIKit.h>

#include <algorithm>

namespace Shalltear::iOS {

	namespace {

		size_t SequenceLength(u8 lead) {
			if (lead >= 0xF0) {
				return 4;
			}
			if (lead >= 0xE0) {
				return 3;
			}
			return lead >= 0xC0 ? 2 : 1;
		}

		u32 CountCodepoints(std::string_view utf8) {
			u32 count = 0;
			for (size_t at = 0; at < utf8.size();) {
				at += SequenceLength(static_cast<u8>(utf8[at]));
				++count;
			}
			return count;
		}

		size_t ByteOffsetOfCodepoint(std::string_view utf8, u32 target) {
			u32 seen = 0;
			size_t at = 0;
			while (at < utf8.size() && seen < target) {
				at += SequenceLength(static_cast<u8>(utf8[at]));
				++seen;
			}
			return std::min(at, utf8.size());
		}

		struct SoftKeyboardState {
			TextInputDesc desc;
			TextInputState state;
			u64 stamp = 0;
			bool active = false;
			__strong UIView* responder = nil;
		};

		SoftKeyboardState& KeyboardState() {
			static SoftKeyboardState state;
			return state;
		}

	} // anonymous namespace

} // namespace Shalltear::iOS

@interface ShalltearTextInputView : UIView <UIKeyInput>
@property(nonatomic) UIKeyboardType keyboardType;
@property(nonatomic) UIReturnKeyType returnKeyType;
@property(nonatomic, getter=isSecureTextEntry) BOOL secureTextEntry;
@end

@implementation ShalltearTextInputView

- (BOOL)canBecomeFirstResponder {
	return YES;
}

- (BOOL)hasText {
	return !Shalltear::iOS::KeyboardState().state.text.empty();
}

- (void)insertText:(NSString*)text {
	if (!text || text.length == 0) {
		return;
	}
	Shalltear::iOS::SoftKeyboardState& kb = Shalltear::iOS::KeyboardState();
	if (!kb.active) {
		return;
	}
	const char* utf8 = text.UTF8String;
	if (!utf8) {
		return;
	}
	std::string_view inserted(utf8);
	if (!kb.desc.multiline && (inserted == "\n" || inserted == "\r")) {
		Shalltear::TextInputInternal::Submit();
		return;
	}
	const Shalltear::u32 startCp = std::min(kb.state.selectionStart, kb.state.selectionEnd);
	const Shalltear::u32 endCp = std::max(kb.state.selectionStart, kb.state.selectionEnd);
	const size_t startByte = Shalltear::iOS::ByteOffsetOfCodepoint(kb.state.text, startCp);
	const size_t endByte = Shalltear::iOS::ByteOffsetOfCodepoint(kb.state.text, endCp);
	kb.state.text.replace(startByte, endByte - startByte, inserted);
	const Shalltear::u32 caret = startCp + Shalltear::iOS::CountCodepoints(inserted);
	kb.state.selectionStart = caret;
	kb.state.selectionEnd = caret;
	Shalltear::TextInputInternal::Deliver(kb.state, kb.stamp);
}

- (void)deleteBackward {
	Shalltear::iOS::SoftKeyboardState& kb = Shalltear::iOS::KeyboardState();
	if (!kb.active) {
		return;
	}
	Shalltear::u32 startCp = std::min(kb.state.selectionStart, kb.state.selectionEnd);
	const Shalltear::u32 endCp = std::max(kb.state.selectionStart, kb.state.selectionEnd);
	if (startCp == endCp) {
		if (startCp == 0) {
			return;
		}
		--startCp;
	}
	const size_t startByte = Shalltear::iOS::ByteOffsetOfCodepoint(kb.state.text, startCp);
	const size_t endByte = Shalltear::iOS::ByteOffsetOfCodepoint(kb.state.text, endCp);
	kb.state.text.erase(startByte, endByte - startByte);
	kb.state.selectionStart = startCp;
	kb.state.selectionEnd = startCp;
	Shalltear::TextInputInternal::Deliver(kb.state, kb.stamp);
}

@end

namespace Shalltear::iOS {

	void RequestSoftKeyboard(const TextInputDesc& desc, const TextInputState& state, u64 count) {
		@autoreleasepool {
			SoftKeyboardState& kb = KeyboardState();
			kb.desc = desc;
			kb.state = state;
			kb.stamp = count;
			kb.active = true;

			UIViewController* root = (__bridge UIViewController*)GetRootViewController();
			if (!root || !root.view) {
				return;
			}
			ShalltearTextInputView* view = nil;
			if ([kb.responder isKindOfClass:[ShalltearTextInputView class]]) {
				view = static_cast<ShalltearTextInputView*>(kb.responder);
			} else {
				view = [[ShalltearTextInputView alloc] initWithFrame:CGRectZero];
				view.hidden = YES;
				[root.view addSubview:view];
				kb.responder = view;
			}

			switch (desc.kind) {
			case TextInputKind::Number:
				view.keyboardType = UIKeyboardTypeNumbersAndPunctuation;
				view.secureTextEntry = NO;
				break;
			case TextInputKind::Password:
				view.keyboardType = UIKeyboardTypeDefault;
				view.secureTextEntry = YES;
				break;
			case TextInputKind::Text:
			default:
				view.keyboardType = UIKeyboardTypeDefault;
				view.secureTextEntry = NO;
				break;
			}
			view.returnKeyType = desc.multiline ? UIReturnKeyDefault : UIReturnKeyDone;
			[view becomeFirstResponder];
		}
	}

	void UpdateSoftKeyboardState(const TextInputState& state, u64 count) {
		SoftKeyboardState& kb = KeyboardState();
		kb.state = state;
		kb.stamp = count;
	}

	void DismissSoftKeyboard() {
		@autoreleasepool {
			SoftKeyboardState& kb = KeyboardState();
			kb.active = false;
			if (kb.responder) {
				[kb.responder resignFirstResponder];
			}
		}
	}

} // namespace Shalltear::iOS

namespace Shalltear::Platform {

	const TextInputBackend& GetTextInputBackend() {
		static const TextInputBackend backend{true, &iOS::RequestSoftKeyboard, &iOS::UpdateSoftKeyboardState,
											  &iOS::DismissSoftKeyboard};
		static const TextInputBackend keys{};
		return iOS::IsApplicationRunning() ? backend : keys;
	}

} // namespace Shalltear::Platform
