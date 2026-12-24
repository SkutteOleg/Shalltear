#include "UI/UIInternal.h"

#include "Input/InputInternal.h"
#include "Input/TextInputInternal.h"

#include "Shalltear/Core/Input/TextInput.h"
#include "Shalltear/Core/Time.h"
#include "Shalltear/Core/Window/WindowSystem.h"

#include <algorithm>

namespace Shalltear::UI {

	namespace {

		bool IsUTF8Start(char c) {
			return (c & 0xC0) != 0x80;
		}

		u32 UTF8Prev(const String& text, u32 i) {
			if (i == 0) {
				return 0;
			}
			--i;
			while (i > 0 && !IsUTF8Start(text[i])) {
				--i;
			}
			return i;
		}

		u32 UTF8Next(const String& text, u32 i) {
			if (i >= text.size()) {
				return static_cast<u32>(text.size());
			}
			++i;
			while (i < text.size() && !IsUTF8Start(text[i])) {
				++i;
			}
			return i;
		}

		void UTF8Append(String& out, char32_t c) {
			if (c < 0x80) {
				out += static_cast<char>(c);
			} else if (c < 0x800) {
				out += static_cast<char>(0xC0 | (c >> 6));
				out += static_cast<char>(0x80 | (c & 0x3F));
			} else if (c < 0x10000) {
				out += static_cast<char>(0xE0 | (c >> 12));
				out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
				out += static_cast<char>(0x80 | (c & 0x3F));
			} else {
				out += static_cast<char>(0xF0 | (c >> 18));
				out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
				out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
				out += static_cast<char>(0x80 | (c & 0x3F));
			}
		}

		bool PointInRoundedRect(Vec2 p, const Rect& r, const Radii& radii) {
			if (radii.IsZero()) {
				return r.Contains(p);
			}
			if (!r.Contains(p)) {
				return false;
			}
			auto inCorner = [&](f32 cx, f32 cy, f32 radius) {
				if (radius <= 0.0f) {
					return true;
				}
				f32 dx = p.x - cx;
				f32 dy = p.y - cy;
				return dx * dx + dy * dy <= radius * radius;
			};
			if (p.x < r.x + radii.topLeft && p.y < r.y + radii.topLeft) {
				return inCorner(r.x + radii.topLeft, r.y + radii.topLeft, radii.topLeft);
			}
			if (p.x > r.x + r.w - radii.topRight && p.y < r.y + radii.topRight) {
				return inCorner(r.x + r.w - radii.topRight, r.y + radii.topRight, radii.topRight);
			}
			if (p.x > r.x + r.w - radii.bottomRight && p.y > r.y + r.h - radii.bottomRight) {
				return inCorner(r.x + r.w - radii.bottomRight, r.y + r.h - radii.bottomRight, radii.bottomRight);
			}
			if (p.x < r.x + radii.bottomLeft && p.y > r.y + r.h - radii.bottomLeft) {
				return inCorner(r.x + radii.bottomLeft, r.y + r.h - radii.bottomLeft, radii.bottomLeft);
			}
			return true;
		}

		constexpr f32 TURN_EPSILON_DEG = 1e-3f;
		constexpr f32 DEG_TO_RAD = 0.01745329252f;

		f32 OriginOffset(const Length& origin, f32 size, f32 scale) {
			switch (origin.unit) {
			case Length::Unit::Pixel:
				return origin.value * scale;
			case Length::Unit::Percent:
				return origin.value * size;
			default:
				return size * 0.5f;
			}
		}

	} // anonymous namespace

	ElementTurn ContextImpl::TurnOf(u32 index) const {
		ElementTurn turn;
		const Style& style = ComputedS(index);
		f32 degrees = std::fmod(style.rotate, 360.0f);
		if (degrees < 0.0f) {
			degrees += 360.0f;
		}
		if (!std::isfinite(degrees) || degrees < TURN_EPSILON_DEG || degrees > 360.0f - TURN_EPSILON_DEG) {
			return turn;
		}
		const f32 scale = std::max(0.0f, desc.contentScale);
		const Rect box = SnapRect(L(index).borderBox);
		turn.pivot = {box.x + OriginOffset(style.transformOrigin.x, box.w, scale),
					  box.y + OriginOffset(style.transformOrigin.y, box.h, scale)};
		turn.turned = true;

		const f32 quarters = std::round(degrees / 90.0f);
		if (std::abs(degrees - quarters * 90.0f) >= TURN_EPSILON_DEG) {
			turn.rads = degrees * DEG_TO_RAD;
			turn.cos = std::cos(turn.rads);
			turn.sin = std::sin(turn.rads);
			return turn;
		}
		// snap pivot at 90/180/270 deg for crisp px
		const i32 quarter = static_cast<i32>(quarters) & 3;
		constexpr f32 COS[4] = {1.0f, 0.0f, -1.0f, 0.0f};
		constexpr f32 SIN[4] = {0.0f, 1.0f, 0.0f, -1.0f};
		turn.cos = COS[quarter];
		turn.sin = SIN[quarter];
		turn.rads = static_cast<f32>(quarter) * 90.0f * DEG_TO_RAD;
		if (quarter == 2) {
			turn.pivot = {std::round(turn.pivot.x * 2.0f) * 0.5f, std::round(turn.pivot.y * 2.0f) * 0.5f};
		} else {
			const f32 sum = std::round(turn.pivot.x + turn.pivot.y);
			const f32 difference = std::round(turn.pivot.y - turn.pivot.x);
			turn.pivot = {(sum - difference) * 0.5f, (sum + difference) * 0.5f};
		}
		return turn;
	}

	Vec2 ContextImpl::ToLayoutSpace(u32 index, Vec2 point) const {
		Vector<u32> turned{GetMemoryResource(MemTag::UI)};
		for (u32 at = index; at != INVALID_UI_INDEX; at = E(at).parent) {
			if (ComputedS(at).rotate != 0.0f) {
				turned.push_back(at);
			}
		}
		for (size_t i = turned.size(); i-- > 0;) {
			const ElementTurn turn = TurnOf(turned[i]);
			if (turn.turned) {
				point = UnturnPoint(turn, point);
			}
		}
		return point;
	}

	u32 ContextImpl::HitTestRecursive(u32 index, Vec2 point, HitTestMode mode, const Rect* clip) const {
		const Element& element = E(index);
		const Style& style = ComputedS(index);
		if (!HasFlag(element.flags, ElementFlags::Visible) || style.display == Display::None) {
			return INVALID_UI_INDEX;
		}

		if (style.rotate != 0.0f) {
			const ElementTurn turn = TurnOf(index);
			if (turn.turned) {
				if (clip && !clip->Contains(point)) {
					return INVALID_UI_INDEX;
				}
				point = UnturnPoint(turn, point);
				clip = nullptr;
			}
		}

		const Rect& bounds = L(index).borderBox;

		Rect narrowed{};
		const Rect* effectiveClip = clip;
		if (style.overflow != Overflow::Visible) {
			narrowed = clip ? RectIntersect(*clip, bounds) : bounds;
			if (narrowed.w <= 0.0f || narrowed.h <= 0.0f) {
				return INVALID_UI_INDEX;
			}
			effectiveClip = &narrowed;
		}

		bool selfHittable;
		if (clip) {
			selfHittable = RectIntersect(*clip, bounds).Contains(point);
		} else {
			selfHittable = bounds.Contains(point);
		}

		u32 found = INVALID_UI_INDEX;
		for (u32 child = element.firstChild; child != INVALID_UI_INDEX; child = E(child).nextSibling) {
			u32 hit = HitTestRecursive(child, point, mode, effectiveClip);
			if (hit != INVALID_UI_INDEX) {
				found = hit;
			}
		}
		if (found != INVALID_UI_INDEX) {
			return found;
		}
		if (!selfHittable) {
			return INVALID_UI_INDEX;
		}

		if (style.pointerEvents && HasFlag(element.flags, ElementFlags::Hoverable)) {
			bool inside;
			if (mode == HitTestMode::Box) {
				inside = bounds.Contains(point);
			} else {
				f32 scale = std::max(0.0f, desc.contentScale);
				Radii physical = {
					style.borderRadius.topLeft * scale,
					style.borderRadius.topRight * scale,
					style.borderRadius.bottomRight * scale,
					style.borderRadius.bottomLeft * scale};
				inside = PointInRoundedRect(point, bounds, physical);
			}
			if (inside) {
				return index;
			}
		}
		return INVALID_UI_INDEX;
	}

	u32 ContextImpl::HitTestIndex(Vec2 point, HitTestMode mode) const {
		for (size_t i = popups.size(); i-- > 0;) {
			u32 hit = HitTestRecursive(popups[i].index, point, mode, nullptr);
			if (hit != INVALID_UI_INDEX) {
				return hit;
			}
		}
		if (popupScrim != INVALID_UI_INDEX && HasFlag(E(popupScrim).flags, ElementFlags::Visible) &&
			L(popupScrim).borderBox.Contains(point)) {
			return popupScrim;
		}
		return HitTestRecursive(root, point, mode, nullptr);
	}

	u32 ContextImpl::CaptureOwner() const {
		if (pressed == INVALID_UI_INDEX) {
			return INVALID_UI_INDEX;
		}
		auto eventsIt = events.find(pressed);
		if (eventsIt == events.end() || !eventsIt->second.onPressDrag) {
			return INVALID_UI_INDEX;
		}
		return pressed;
	}

	void ContextImpl::ClearPointerClaim() {
		pointerClaim = 0;
		pointerClaimOwner = {};
		pointerClaimMode = CursorMode::Normal;
	}

	void ContextImpl::ExpireDeadPointerClaim() {
		if (pointerClaim != 0 && !IsAliveHandle(pointerClaimOwner)) {
			ClearPointerClaim();
		}
	}

	void ContextImpl::SetHovered(u32 index) {
		if (hoverSuppressed || pointerClaim != 0) {
			index = INVALID_UI_INDEX;
		}
		u32 capture = CaptureOwner();
		if (capture != INVALID_UI_INDEX && index != capture) {
			index = INVALID_UI_INDEX;
		}
		if (index == hovered) {
			return;
		}
		u32 previous = hovered;
		hovered = index;
		if (previous != INVALID_UI_INDEX) {
			E(previous).flags &= ~ElementFlags::Hovered;
			RecalcPointerState(previous);
			auto eventsIt = events.find(previous);
			if (eventsIt != events.end() && eventsIt->second.onHoverLeave) {
				eventsIt->second.onHoverLeave();
			}
		}
		if (index != INVALID_UI_INDEX) {
			E(index).flags |= ElementFlags::Hovered;
			RecalcPointerState(index);
			auto eventsIt = events.find(index);
			if (eventsIt != events.end() && eventsIt->second.onHoverEnter) {
				eventsIt->second.onHoverEnter();
			}
		}
	}

	void ContextImpl::SetFocused(u32 index) {
		if (index == focused) {
			return;
		}
		u32 previous = focused;
		focused = index;
		if (previous != INVALID_UI_INDEX) {
			if (previous == sharedText) {
				EndSharedText();
			}
			E(previous).flags &= ~ElementFlags::Focused;
			RecalcStyle(previous);
			if (E(previous).textInputIndex != INVALID_UI_INDEX) {
				E(previous).scrollOffset.x = 0.0f;
			}
			auto eventsIt = events.find(previous);
			if (eventsIt != events.end() && eventsIt->second.onFocusLost) {
				eventsIt->second.onFocusLost();
			}
		}
		if (index != INVALID_UI_INDEX) {
			E(index).flags |= ElementFlags::Focused;
			RecalcStyle(index);

			if (E(index).textInputIndex != INVALID_UI_INDEX) {
				TextInputState* input = GetTextInput(index);
				const TextComponent* text = GetText(index);
				if (input && text) {
					input->preFocus = text->utf8;
					input->anchor = 0;
					input->cursor = static_cast<i32>(text->utf8.size());
				}
				caretBlinkStart = Time::GetRealtimeSinceStartup();
				if (TextInput::UsesSharedState()) {
					BeginSharedText(index);
				}
			}
			auto eventsIt = events.find(index);
			if (eventsIt != events.end() && eventsIt->second.onFocusGained) {
				eventsIt->second.onFocusGained();
			}
		}
	}

	i32 ContextImpl::CaretIndexFromMouse(u32 elementIndex, Vec2 mouse) {
		TextComponent* text = GetText(elementIndex);
		if (!text || !fontSystem) {
			return 0;
		}
		EnsureShaped(elementIndex);
		mouse = ToLayoutSpace(elementIndex, mouse);
		const Vec2 origin = TextOriginPx(elementIndex);
		const ShapedRun& run = text->shaped;
		const f32 lineHeight = run.lineHeight > 0.0f ? run.lineHeight : 1.0f;
		const f32 below = (mouse.y - origin.y) / lineHeight;
		const u32 line = below > 0.0f ? static_cast<u32>(below) : 0u;
		return static_cast<i32>(run.ByteForCaret(mouse.x - origin.x, line));
	}

	ContextImpl::CaretMark ContextImpl::MarkCaret() {
		CaretMark mark;
		if (focused >= elements.size() || E(focused).textInputIndex == INVALID_UI_INDEX) {
			return mark;
		}
		const TextInputState* input = GetTextInput(focused);
		const TextComponent* text = GetText(focused);
		if (!input || !text) {
			return mark;
		}
		mark.element = focused;
		mark.cursor = input->cursor;
		mark.anchor = input->anchor;
		mark.length = text->utf8.size();
		return mark;
	}

	void ContextImpl::RestartBlinkIfCaretMoved(const CaretMark& before) {
		const CaretMark after = MarkCaret();
		if (after.element == INVALID_UI_INDEX) {
			return;
		}
		if (after.element != before.element || after.cursor != before.cursor || after.anchor != before.anchor ||
			after.length != before.length) {
			caretBlinkStart = Time::GetRealtimeSinceStartup();
		}
	}

	f32 ContextImpl::ScrollAxisToShow(f32 offset, f32 windowSize, f32 targetMin, f32 targetMax, f32 maxOffset) {
		if (windowSize <= 0.0f) {
			return offset;
		}
		const f32 visibleEnd = offset + windowSize - SCROLL_SHOW_MARGIN;
		if (targetMin < offset) {
			offset = targetMin;
		} else if (targetMax > visibleEnd) {
			offset = targetMax - windowSize + SCROLL_SHOW_MARGIN;
		}
		return std::clamp(offset, 0.0f, std::max(0.0f, maxOffset));
	}

	void ContextImpl::ScrollIntoView(u32 index) {
		if (index == INVALID_UI_INDEX) {
			return;
		}
		for (u32 scroller = E(index).parent; scroller != INVALID_UI_INDEX; scroller = E(scroller).parent) {
			if (ComputedS(scroller).overflow != Overflow::Scroll) {
				continue;
			}
			Element& element = E(scroller);
			const Rect& window = L(scroller).content;
			const Rect& target = L(index).borderBox;
			const f32 targetX = target.x - window.x + element.scrollOffset.x;
			const f32 targetY = target.y - window.y + element.scrollOffset.y;
			Vec2 wanted = {
				ScrollAxisToShow(element.scrollOffset.x, window.w, targetX, targetX + target.w, element.maxScroll.x),
				ScrollAxisToShow(element.scrollOffset.y, window.h, targetY, targetY + target.h, element.maxScroll.y)};
			if (wanted.x != element.scrollOffset.x || wanted.y != element.scrollOffset.y) {
				element.scrollOffset = wanted;
				MarkLayoutDirtyUpwards(scroller);
			}
			return;
		}
	}

	void ContextImpl::ScrollRangeIntoView(u32 index, f32 startY, f32 endY) {
		if (index == INVALID_UI_INDEX || ComputedS(index).overflow != Overflow::Scroll) {
			return;
		}
		Element& element = E(index);
		const f32 wanted =
			ScrollAxisToShow(element.scrollOffset.y, L(index).content.h, startY, endY, element.maxScroll.y);
		if (wanted != element.scrollOffset.y) {
			element.scrollOffset.y = wanted;
			MarkLayoutDirtyUpwards(index);
		}
	}

	void ContextImpl::FollowCaret() {
		if (focused == INVALID_UI_INDEX) {
			return;
		}
		Element& element = E(focused);
		if (element.textInputIndex == INVALID_UI_INDEX || element.textIndex == INVALID_UI_INDEX) {
			return;
		}
		TextInputState* input = GetTextInput(focused);
		TextComponent* text = GetText(focused);
		if (!input || !text || !fontSystem) {
			return;
		}
		EnsureShaped(focused);
		const Rect& content = L(focused).content;
		if (input->multiline) {
			const ShapedRun& run = text->shaped;
			const f32 top = static_cast<f32>(run.StopForByte(static_cast<u32>(input->cursor)).line) * run.lineHeight;
			element.scrollOffset.x = 0.0f;
			element.scrollOffset.y = ScrollAxisToShow(element.scrollOffset.y, content.h, top,
													  top + run.lineHeight - SCROLL_SHOW_MARGIN, run.extent.y - content.h);
			return;
		}
		f32 caretX = text->shaped.CaretXForByte(static_cast<u32>(input->cursor));
		element.scrollOffset.x = ScrollAxisToShow(element.scrollOffset.x, content.w, caretX, caretX,
												  text->shaped.extent.x - content.w + SCROLL_SHOW_MARGIN);
	}

	bool ContextImpl::HandlePopupPress(Vec2 point) {
		if (popups.empty()) {
			return false;
		}
		for (size_t i = popups.size(); i-- > 0;) {
			if (L(popups[i].index).borderBox.Contains(point)) {
				ClosePopupsFrom(i + 1);
				return false;
			}
		}
		return CloseDismissibleTop();
	}

	bool ContextImpl::HandlePopupWheel(Vec2 point) {
		for (const PopupEntry& popup : popups) {
			if (L(popup.index).borderBox.Contains(point)) {
				return false;
			}
		}
		return CloseDismissibleTop();
	}

	bool ContextImpl::CloseDismissibleTop() {
		size_t firstClosed = popups.size();
		while (firstClosed > 0 && !HasFlag(popups[firstClosed - 1].flags, PopupFlags::NoOutsideDismiss)) {
			--firstClosed;
		}
		if (firstClosed == popups.size()) {
			return false;
		}
		ClosePopupsFrom(firstClosed);
		return true;
	}

	bool ContextImpl::PressPopupDefaultButton() {
		if (popups.empty()) {
			return false;
		}
		auto defaultIt = popupDefaultButtons.find(popups.back().index);
		if (defaultIt == popupDefaultButtons.end()) {
			return false;
		}
		const u32 button = defaultIt->second;
		if (button >= elements.size() || !HasFlag(E(button).flags, ElementFlags::Visible)) {
			return false;
		}
		auto eventsIt = events.find(button);
		if (eventsIt == events.end() || !eventsIt->second.onClick) {
			return false;
		}
		std::function<void()> click = eventsIt->second.onClick;
		click();
		return true;
	}

	void ContextImpl::ResolveHoverFromCachedPointer() {
		if (!mouseInside) {
			return;
		}
		SetHovered(HitTestIndex(lastMousePos, HitTestMode::Box));
	}

	void ContextImpl::ResolveDesiredCursor() {
		if (pressed != INVALID_UI_INDEX) {
			desiredCursor = ComputedS(pressed).cursor;
		} else if (hovered != INVALID_UI_INDEX) {
			desiredCursor = ComputedS(hovered).cursor;
		} else {
			desiredCursor = SystemCursor::Arrow;
		}
	}

	// logical pxs (times content scale)
	constexpr f32 TOUCH_SLOP_PX = 8.0f;

	namespace {

		u32 CodePointsBefore(std::string_view utf8, i32 byteOffset) {
			u32 count = 0;
			for (size_t at = 0; at < utf8.size() && at < static_cast<size_t>(std::max(byteOffset, 0)); ++at) {
				count += (static_cast<u8>(utf8[at]) & 0xC0) != 0x80 ? 1 : 0;
			}
			return count;
		}

		size_t SequenceLength(u8 lead) {
			if (lead >= 0xF0) {
				return 4;
			}
			if (lead >= 0xE0) {
				return 3;
			}
			return lead >= 0xC0 ? 2 : 1;
		}

		size_t DecodeUTF8(std::string_view text, char32_t& out) {
			if (text.empty()) {
				return 0;
			}
			const u8 lead = static_cast<u8>(text[0]);
			const size_t length = SequenceLength(lead);
			if (length > text.size()) {
				return 0;
			}
			out = length == 1 ? lead : lead & (0x7F >> length);
			for (size_t at = 1; at < length; ++at) {
				out = (out << 6) | (static_cast<u8>(text[at]) & 0x3F);
			}
			return length;
		}

		i32 ByteOfCodePoint(std::string_view utf8, u32 codePoint) {
			u32 seen = 0;
			for (size_t at = 0; at < utf8.size(); ++at) {
				if ((static_cast<u8>(utf8[at]) & 0xC0) == 0x80) {
					continue;
				}
				if (seen == codePoint) {
					return static_cast<i32>(at);
				}
				++seen;
			}
			return static_cast<i32>(utf8.size());
		}

	} // anonymous namespace

	void ContextImpl::BeginSharedText(u32 index) {
		TextInputState* input = GetTextInput(index);
		const TextComponent* text = GetText(index);
		if (!input || !text) {
			return;
		}
		const std::string_view utf8(text->utf8.data(), text->utf8.size());
		::Shalltear::TextInputState state;
		state.text = str(utf8);
		state.selectionStart = CodePointsBefore(utf8, input->anchor);
		state.selectionEnd = CodePointsBefore(utf8, input->cursor);
		TextInputDesc desc;
		desc.kind = input->kind;
		desc.multiline = input->multiline;
		input->composingStart = input->composingEnd = -1;
		TextInput::Begin(desc, state);
		sharedText = index;
		sharedTextGeneration = E(index).generation;
		sharedTextSession = TextInputInternal::GetSession();
		sharedTextSeen = TextInputInternal::GetDeliveredSerial();
		sharedSubmitSeen = TextInputInternal::GetSubmitSerial();
		sharedSentText.assign(utf8.begin(), utf8.end());
		sharedSentStart = state.selectionStart;
		sharedSentEnd = state.selectionEnd;
	}

	void ContextImpl::EndSharedText() {
		if (sharedText == INVALID_UI_INDEX) {
			return;
		}
		sharedText = INVALID_UI_INDEX;
		if (TextInputInternal::GetSession() == sharedTextSession) {
			TextInput::End();
		}
	}

	void ContextImpl::PullSharedText() {
		if (sharedText == INVALID_UI_INDEX) {
			return;
		}
		if (TextInputInternal::GetSession() != sharedTextSession || !TextInput::IsActive()) {
			sharedText = INVALID_UI_INDEX;
			return;
		}
		if (sharedText >= elements.size() || elements[sharedText].generation != sharedTextGeneration) {
			EndSharedText();
			return;
		}
		const u64 serial = TextInputInternal::GetDeliveredSerial();
		if (serial != sharedTextSeen) {
			sharedTextSeen = serial;
			ApplySharedText(TextInputInternal::GetDelivered());
		}
		const u64 submits = TextInputInternal::GetSubmitSerial();
		if (submits != sharedSubmitSeen) {
			sharedSubmitSeen = submits;
			if (focused == sharedText) {
				CommitFocusedText();
			}
		}
	}

	void ContextImpl::ApplySharedText(const ::Shalltear::TextInputState& state) {
		TextInputState* input = GetTextInput(sharedText);
		TextComponent* text = GetText(sharedText);
		if (!input || !text) {
			return;
		}
		sharedSentText.assign(state.text.begin(), state.text.end());
		sharedSentStart = state.selectionStart;
		sharedSentEnd = state.selectionEnd;

		auto eventsIt = events.find(sharedText);
		const std::function<bool(char32_t)>* filter =
			eventsIt != events.end() && eventsIt->second.onTextFilter ? &eventsIt->second.onTextFilter : nullptr;
		String accepted{GetMemoryResource(MemTag::UI)};
		// accepted code point count before each code point of state.text
		Vector<u32> kept{GetMemoryResource(MemTag::UI)};
		u32 acceptedCount = 0;
		const std::string_view source(state.text);
		for (size_t at = 0; at < source.size();) {
			char32_t codepoint = 0;
			const size_t read = DecodeUTF8(source.substr(at), codepoint);
			if (read == 0) {
				break;
			}
			kept.push_back(acceptedCount);
			const bool newline = codepoint == U'\n' || codepoint == U'\r';
			if ((!newline || input->multiline) && (newline || codepoint >= 0x20) && (!filter || (*filter)(codepoint))) {
				accepted.append(source.data() + at, read);
				++acceptedCount;
			}
			at += read;
		}
		kept.push_back(acceptedCount);
		auto keptIndex = [&kept](i64 codePoint) -> u32 {
			return kept.empty() ? 0 : kept[static_cast<size_t>(std::clamp<i64>(codePoint, 0, static_cast<i64>(kept.size()) - 1))];
		};

		const std::string_view result(accepted.data(), accepted.size());
		const bool changed = result != std::string_view(text->utf8.data(), text->utf8.size());
		if (changed) {
			text->utf8 = accepted;
		}
		input->anchor = ByteOfCodePoint(result, keptIndex(state.selectionStart));
		input->cursor = ByteOfCodePoint(result, keptIndex(state.selectionEnd));
		if (state.composingStart >= 0 && state.composingEnd > state.composingStart) {
			input->composingStart = ByteOfCodePoint(result, keptIndex(state.composingStart));
			input->composingEnd = ByteOfCodePoint(result, keptIndex(state.composingEnd));
		} else {
			input->composingStart = input->composingEnd = -1;
		}
		input->preferredX = -1.0f;
		caretBlinkStart = Time::GetRealtimeSinceStartup();
		if (changed) {
			OnTextEdited(sharedText);
		}
	}

	void ContextImpl::PushSharedText() {
		if (sharedText == INVALID_UI_INDEX || TextInputInternal::GetSession() != sharedTextSession || !TextInput::IsActive()) {
			return;
		}
		TextInputState* input = GetTextInput(sharedText);
		const TextComponent* text = GetText(sharedText);
		if (!input || !text) {
			return;
		}
		const std::string_view utf8(text->utf8.data(), text->utf8.size());
		::Shalltear::TextInputState state;
		state.selectionStart = CodePointsBefore(utf8, input->anchor);
		state.selectionEnd = CodePointsBefore(utf8, input->cursor);
		const bool textChanged = utf8 != std::string_view(sharedSentText.data(), sharedSentText.size());
		if (!textChanged && state.selectionStart == sharedSentStart && state.selectionEnd == sharedSentEnd) {
			return;
		}
		if (textChanged) {
			input->composingStart = input->composingEnd = -1;
		} else if (input->composingStart >= 0) {
			state.composingStart = static_cast<i32>(CodePointsBefore(utf8, input->composingStart));
			state.composingEnd = static_cast<i32>(CodePointsBefore(utf8, input->composingEnd));
		}
		state.text = str(utf8);
		sharedSentText.assign(utf8.begin(), utf8.end());
		sharedSentStart = state.selectionStart;
		sharedSentEnd = state.selectionEnd;
		TextInput::SetState(state);
	}

	void ContextImpl::CommitFocusedText() {
		TextInputState* input = GetTextInput(focused);
		TextComponent* text = GetText(focused);
		if (!input || !text) {
			return;
		}
		auto eventsIt = events.find(focused);
		if (eventsIt != events.end() && eventsIt->second.onTextCommit) {
			String committed = text->utf8;
			const u32 generation = E(focused).generation;
			eventsIt->second.onTextCommit(std::string_view(committed));
			if (focused >= elements.size() || elements[focused].generation != generation) {
				return;
			}
			input = GetTextInput(focused);
			text = GetText(focused);
			if (!input || !text) {
				return;
			}
		}
		input->preFocus = text->utf8;
		PressPopupDefaultButton();
	}

	void ContextImpl::ProcessInput() {
		PullSharedText();
		for (const InputEvent& event : pendingInput) {
			const CaretMark caretBefore = MarkCaret();
			switch (event.type) {
			case InputEventType::MouseMove: {
				lastMousePos = {static_cast<f32>(event.mousePosPx.x), static_cast<f32>(event.mousePosPx.y)};
				lastMouseMods = event.mods;
				mouseInside = true;

				if (pressed != INVALID_UI_INDEX && pressed == focused &&
					E(pressed).textInputIndex != INVALID_UI_INDEX) {
					if (TextInputState* input = GetTextInput(pressed)) {
						i32 caret = CaretIndexFromMouse(pressed, lastMousePos);
						if (!pressSelectedAll || caret != pressCaret) {
							if (pressSelectedAll) {
								input->anchor = pressCaret;
								pressSelectedAll = false;
							}
							input->cursor = caret;
						}
					}
				}
				if (pressed != INVALID_UI_INDEX) {
					auto eventsIt = events.find(pressed);
					if (eventsIt != events.end() && eventsIt->second.onPressDrag) {
						eventsIt->second.onPressDrag(ToLayoutSpace(pressed, lastMousePos));
					}
				}
				if (pressedMiddle != INVALID_UI_INDEX) {
					const Vec2 now = ToLayoutSpace(pressedMiddle, lastMousePos);
					const Vec2 before = ToLayoutSpace(pressedMiddle, middleDragLast);
					const Vec2 delta{now.x - before.x, now.y - before.y};
					middleDragLast = lastMousePos;
					auto eventsIt = events.find(pressedMiddle);
					if (eventsIt != events.end() && eventsIt->second.onMiddleDrag) {
						eventsIt->second.onMiddleDrag(delta);
					}
				}
				SetHovered(HitTestIndex(lastMousePos, HitTestMode::Box));
				break;
			}
			case InputEventType::MouseLeave: {
				mouseInside = false;
				SetHovered(INVALID_UI_INDEX);
				break;
			}
			case InputEventType::MouseEnter: {
				mouseInside = true;
				break;
			}
			case InputEventType::TouchDown: {
				if (touchScroller != INVALID_UI_INDEX) {
					break;
				}
				const Vec2 point{static_cast<f32>(event.mousePosPx.x), static_cast<f32>(event.mousePosPx.y)};
				u32 target = HitTestIndex(point, HitTestMode::Box);
				while (target != INVALID_UI_INDEX && !(ComputedS(target).overflow == Overflow::Scroll &&
													   (E(target).maxScroll.x > 0.0f || E(target).maxScroll.y > 0.0f))) {
					target = E(target).parent;
				}
				if (target != INVALID_UI_INDEX) {
					touchScroller = target;
					touchScrollId = event.touchId;
					touchScrollStart = point;
					touchScrollLast = point;
					touchScrolling = false;
				}
				break;
			}
			case InputEventType::TouchMove: {
				if (touchScroller == INVALID_UI_INDEX || event.touchId != touchScrollId || touchScroller >= elements.size()) {
					break;
				}
				const Vec2 point{static_cast<f32>(event.mousePosPx.x), static_cast<f32>(event.mousePosPx.y)};
				if (!touchScrolling) {
					const Vec2 travel = point - touchScrollStart;
					const f32 slop = TOUCH_SLOP_PX * desc.contentScale;
					if (travel.x * travel.x + travel.y * travel.y < slop * slop) {
						break;
					}
					touchScrolling = true;
					if (pressed != INVALID_UI_INDEX) {
						E(pressed).flags &= ~ElementFlags::Pressed;
						RecalcPointerState(pressed);
						pressed = INVALID_UI_INDEX;
					}
				}
				Element& element = E(touchScroller);
				element.scrollOffset.x = std::clamp(element.scrollOffset.x - (point.x - touchScrollLast.x), 0.0f, element.maxScroll.x);
				element.scrollOffset.y = std::clamp(element.scrollOffset.y - (point.y - touchScrollLast.y), 0.0f, element.maxScroll.y);
				touchScrollLast = point;
				MarkLayoutDirtyUpwards(touchScroller);
				break;
			}
			case InputEventType::TouchUp:
			case InputEventType::TouchCancel: {
				if (event.touchId == touchScrollId) {
					touchScroller = INVALID_UI_INDEX;
					touchScrolling = false;
				}
				break;
			}
			case InputEventType::MouseDown: {
				lastMousePos = {static_cast<f32>(event.mousePosPx.x), static_cast<f32>(event.mousePosPx.y)};
				lastMouseMods = event.mods;
				if (CaptureOwner() != INVALID_UI_INDEX || pointerClaim != 0) {
					break;
				}
				if (HandlePopupPress(lastMousePos)) {
					break;
				}
				if (event.button == MouseButton::Right) {
					pressedRight = HitTestIndex(lastMousePos, HitTestMode::Box);
					break;
				}
				pressSelectedAll = false;
				if (event.button == MouseButton::Middle) {
					pressedMiddle = HitTestIndex(lastMousePos, HitTestMode::Box);
					middleDragLast = lastMousePos;
					break;
				}
				if (event.button != MouseButton::Left) {
					break;
				}
				pressMods = event.mods;
				u32 hit = HitTestIndex(lastMousePos, HitTestMode::Box);
				if (hit != INVALID_UI_INDEX && hit == popupScrim) {
					break;
				}

				auto now = std::chrono::steady_clock::now();
				f32 clickDx = lastMousePos.x - lastClickPos.x;
				f32 clickDy = lastMousePos.y - lastClickPos.y;
				f32 maxDist = desc.doubleClickDistancePx * std::max(1.0f, desc.contentScale);
				bool streak = hit != INVALID_UI_INDEX && hit == lastClickIndex &&
							  std::chrono::duration<f32>(now - lastClickTime).count() <= desc.doubleClickSeconds &&
							  clickDx * clickDx + clickDy * clickDy <= maxDist * maxDist;
				clickStreak = streak ? clickStreak + 1 : 1;
				lastClickIndex = hit;
				lastClickPos = lastMousePos;
				lastClickTime = now;

				if (hit != INVALID_UI_INDEX) {
					pressed = hit;
					E(hit).flags |= ElementFlags::Pressed;
					RecalcPointerState(hit);

					auto eventsIt = events.find(hit);
					if (eventsIt != events.end() && eventsIt->second.onMouseDown) {
						eventsIt->second.onMouseDown();
					}
				}

				u32 focusTarget = INVALID_UI_INDEX;
				for (u32 walk = hit; walk != INVALID_UI_INDEX; walk = E(walk).parent) {
					if (HasFlag(E(walk).flags, ElementFlags::Focusable)) {
						focusTarget = walk;
						break;
					}
				}
				if (focusTarget != INVALID_UI_INDEX) {
					const bool alreadyFocused = focused == focusTarget;
					SetFocused(focusTarget);
					if (E(focusTarget).textInputIndex != INVALID_UI_INDEX) {
						if (TextInputState* input = GetTextInput(focusTarget)) {
							i32 caret = CaretIndexFromMouse(focusTarget, lastMousePos);
							input->preferredX = -1.0f;
							pressCaret = caret;
							pressSelectedAll = !alreadyFocused && !HasFlag(event.mods, KeyMod::Shift);
							if (!pressSelectedAll) {
								input->cursor = caret;
								if (!HasFlag(event.mods, KeyMod::Shift)) {
									input->anchor = caret;
								}
							}
						}
					}
				} else {
					SetFocused(INVALID_UI_INDEX);
					const size_t holder = PopupContaining(hit);
					if (holder < popups.size()) {
						popups[holder].focusDroppedInside = true;
					} else {
						for (PopupEntry& popup : popups) {
							popup.focusDroppedInside = false;
						}
					}
				}
				break;
			}
			case InputEventType::MouseUp: {
				u32 capture = CaptureOwner();
				if (event.button == MouseButton::Right) {
					if (capture != INVALID_UI_INDEX) {
						break;
					}
					lastMousePos = {static_cast<f32>(event.mousePosPx.x), static_cast<f32>(event.mousePosPx.y)};
					u32 hit = HitTestIndex(lastMousePos, HitTestMode::Box);
					if (hit != INVALID_UI_INDEX && hit == pressedRight) {
						auto eventsIt = events.find(hit);
						if (eventsIt != events.end() && eventsIt->second.onRightClick) {
							eventsIt->second.onRightClick();
						}
					}
					pressedRight = INVALID_UI_INDEX;
					break;
				}
				if (event.button == MouseButton::Middle) {
					pressedMiddle = INVALID_UI_INDEX;
					break;
				}
				if (event.button != MouseButton::Left) {
					break;
				}
				lastMousePos = {static_cast<f32>(event.mousePosPx.x), static_cast<f32>(event.mousePosPx.y)};
				lastMouseMods = event.mods;
				u32 hit = HitTestIndex(lastMousePos, HitTestMode::Box);
				u32 deliverTo = (capture != INVALID_UI_INDEX && hit != capture) ? INVALID_UI_INDEX : hit;
				if (deliverTo != INVALID_UI_INDEX) {
					auto eventsIt = events.find(deliverTo);
					if (eventsIt != events.end()) {
						if (eventsIt->second.onMouseUp) {
							eventsIt->second.onMouseUp();
						}
						if (deliverTo == pressed) {
							if (eventsIt->second.onClick) {
								eventsIt->second.onClick();
							}
							if (clickStreak == 2 && eventsIt->second.onDoubleClick) {
								eventsIt->second.onDoubleClick();
								clickStreak = 0;
								lastClickIndex = INVALID_UI_INDEX;
							}
						}
					}
				}
				if (pressed != INVALID_UI_INDEX) {
					auto pressedIt = events.find(pressed);
					if (pressedIt != events.end() && pressedIt->second.onPressEnd) {
						pressedIt->second.onPressEnd();
					}
					if (pressed != INVALID_UI_INDEX) {
						E(pressed).flags &= ~ElementFlags::Pressed;
						RecalcPointerState(pressed);
						pressed = INVALID_UI_INDEX;
					}
				}
				SetHovered(hit);
				break;
			}
			case InputEventType::MouseWheel: {
				if (!mouseInside || pointerClaim != 0) {
					break;
				}
				if (CaptureOwner() == INVALID_UI_INDEX && HandlePopupWheel(lastMousePos)) {
					break;
				}
				u32 capture = CaptureOwner();
				u32 target = capture != INVALID_UI_INDEX ? capture : HitTestIndex(lastMousePos, HitTestMode::Box);
				constexpr f32 SCROLL_SPEED = 48.0f;
				while (target != INVALID_UI_INDEX) {
					Element& element = E(target);
					{
						auto eventsIt = events.find(target);
						if (eventsIt != events.end() && eventsIt->second.onWheel &&
							eventsIt->second.onWheel(event.wheel)) {
							break;
						}
					}
					if (ComputedS(target).overflow == Overflow::Scroll) {
						f32 wheelX = event.wheel.x;
						f32 wheelY = event.wheel.y;
						if (wheelX == 0.0f && element.maxScroll.x > 0.0f && element.maxScroll.y <= 0.0f) {
							wheelX = wheelY;
							wheelY = 0.0f;
						}
						element.scrollOffset.x = std::clamp(element.scrollOffset.x - wheelX * SCROLL_SPEED, 0.0f, element.maxScroll.x);
						element.scrollOffset.y = std::clamp(element.scrollOffset.y - wheelY * SCROLL_SPEED, 0.0f, element.maxScroll.y);
						MarkLayoutDirtyUpwards(target);
						break;
					}
					target = element.parent;
				}
				break;
			}
			case InputEventType::KeyDown: {
				if (focused == INVALID_UI_INDEX || IsBehindPopupScrim(focused)) {
					if (event.key == Key::Escape && !popups.empty()) {
						ClosePopupsFrom(popups.size() - 1);
					} else if (event.key == Key::Enter) {
						PressPopupDefaultButton();
					}
					break;
				}
				{
					auto eventsIt = events.find(focused);
					if (eventsIt != events.end() && eventsIt->second.onKeyDown &&
						eventsIt->second.onKeyDown(event.key, event.mods)) {
						break;
					}
				}
				if (event.key == Key::Escape) {
					Element& focusedElement = E(focused);
					if (focusedElement.textInputIndex != INVALID_UI_INDEX &&
						focusedElement.textIndex != INVALID_UI_INDEX) {
						TextInputState* input = GetTextInput(focused);
						TextComponent* text = GetText(focused);
						if (input && text && text->utf8 != input->preFocus) {
							text->utf8 = input->preFocus;
							input->cursor = input->anchor = static_cast<i32>(text->utf8.size());
							OnTextEdited(focused);
						}
						SetFocused(INVALID_UI_INDEX);
					} else if (!popups.empty()) {
						ClosePopupsFrom(popups.size() - 1);
					} else {
						SetFocused(INVALID_UI_INDEX);
					}
					break;
				}
				Element& element = E(focused);
				if (element.textInputIndex == INVALID_UI_INDEX || element.textIndex == INVALID_UI_INDEX) {
					if (event.key == Key::Enter) {
						PressPopupDefaultButton();
					}
					break;
				}
				TextInputState* input = GetTextInput(focused);
				TextComponent* text = GetText(focused);
				if (!input || !text) {
					break;
				}

				bool shift = HasFlag(event.mods, KeyMod::Shift);
				bool ctrl = InputInternal::IsCtrlChord(event.mods);
				bool superMod = HasFlag(event.mods, KeyMod::Super);
				bool shortcut = ctrl || superMod;
				bool changed = false;
				// shared field edited by input method, keys only move caret
				const bool shared = focused == sharedText;
				const bool vertical = input->multiline && !shortcut && (event.key == Key::Up || event.key == Key::Down);
				if (!vertical) {
					input->preferredX = -1.0f;
				}
				auto moveCaret = [&](i32 to) {
					input->cursor = to;
					if (!shift) {
						input->anchor = to;
					}
				};
				auto lineEnd = [&](bool end) -> i32 {
					EnsureShaped(focused);
					const ShapedRun& run = GetText(focused)->shaped;
					const u32 line = run.StopForByte(static_cast<u32>(input->cursor)).line;
					return static_cast<i32>(run.ByteForCaret(end ? run.extent.x + 1.0f : -1.0f, line));
				};

				auto deleteSelection = [&]() -> bool {
					if (input->cursor == input->anchor) {
						return false;
					}
					i32 begin = std::min(input->cursor, input->anchor);
					i32 end = std::max(input->cursor, input->anchor);
					text->utf8.erase(static_cast<size_t>(begin), static_cast<size_t>(end - begin));
					input->cursor = input->anchor = begin;
					return true;
				};
				auto selectedText = [&]() -> str {
					i32 begin = std::min(input->cursor, input->anchor);
					i32 end = std::max(input->cursor, input->anchor);
					return str(text->utf8.data() + begin, static_cast<size_t>(end - begin));
				};

				if (shortcut) {
					switch (event.key) {
					case Key::A:
						input->anchor = 0;
						input->cursor = static_cast<i32>(text->utf8.size());
						break;
					case Key::Left:
						if (superMod && !ctrl) {
							moveCaret(input->multiline ? lineEnd(false) : 0);
						}
						break;
					case Key::Right:
						if (superMod && !ctrl) {
							moveCaret(input->multiline ? lineEnd(true) : static_cast<i32>(text->utf8.size()));
						}
						break;
					case Key::Up:
						if (superMod && !ctrl) {
							moveCaret(0);
						}
						break;
					case Key::Down:
						if (superMod && !ctrl) {
							moveCaret(static_cast<i32>(text->utf8.size()));
						}
						break;
					case Key::Home:
						moveCaret(0);
						break;
					case Key::End:
						moveCaret(static_cast<i32>(text->utf8.size()));
						break;
					case Key::C:
						if (input->cursor != input->anchor && input->kind != TextInputKind::Password && WindowSystem::IsInitialized()) {
							WindowSystem::SetClipboardText(selectedText());
						}
						break;
					case Key::X:
						if (input->cursor != input->anchor && input->kind != TextInputKind::Password && WindowSystem::IsInitialized()) {
							WindowSystem::SetClipboardText(selectedText());
							changed = deleteSelection();
						}
						break;
					case Key::V: {
						if (!WindowSystem::IsInitialized()) {
							break;
						}
						str pasted = WindowSystem::GetClipboardText();
						if (pasted.empty()) {
							break;
						}
						deleteSelection();
						const bool keepBreaks = input->multiline;
						auto eventsIt = events.find(focused);
						String insert{GetMemoryResource(MemTag::UI)};
						size_t i = 0;
						while (i < pasted.size()) {
							unsigned char c = static_cast<unsigned char>(pasted[i]);
							char32_t code = 0;
							u32 extra = 0;
							if (c < 0x80) {
								code = c;
							} else if ((c >> 5) == 0x6) {
								code = c & 0x1F;
								extra = 1;
							} else if ((c >> 4) == 0xE) {
								code = c & 0x0F;
								extra = 2;
							} else if ((c >> 3) == 0x1E) {
								code = c & 0x07;
								extra = 3;
							} else {
								++i;
								continue;
							}
							++i;
							for (u32 k = 0; k < extra && i < pasted.size(); ++k, ++i) {
								code = (code << 6) | (static_cast<unsigned char>(pasted[i]) & 0x3F);
							}
							if (code < 32 && !(code == '\n' && keepBreaks)) {
								continue;
							}
							if (eventsIt != events.end() && eventsIt->second.onTextFilter && !eventsIt->second.onTextFilter(code)) {
								continue;
							}
							UTF8Append(insert, code);
						}
						if (focused >= elements.size()) {
							break;
						}
						input = GetTextInput(focused);
						text = GetText(focused);
						if (!input || !text) {
							break;
						}
						if (!insert.empty()) {
							text->utf8.insert(static_cast<size_t>(input->cursor), insert);
							input->cursor += static_cast<i32>(insert.size());
							input->anchor = input->cursor;
							changed = true;
						}
						break;
					}
					default:
						break;
					}
				} else {
					switch (event.key) {
					case Key::Left:
						if (input->cursor > 0) {
							input->cursor = static_cast<i32>(SnapToCaretStop(focused, UTF8Prev(text->utf8, static_cast<u32>(input->cursor)), false));
						}
						if (!shift) {
							input->anchor = input->cursor;
						}
						break;
					case Key::Right:
						if (input->cursor < static_cast<i32>(text->utf8.size())) {
							input->cursor = static_cast<i32>(SnapToCaretStop(focused, UTF8Next(text->utf8, static_cast<u32>(input->cursor)), true));
						}
						if (!shift) {
							input->anchor = input->cursor;
						}
						break;
					case Key::Home:
						moveCaret(input->multiline ? lineEnd(false) : 0);
						break;
					case Key::End:
						moveCaret(input->multiline ? lineEnd(true) : static_cast<i32>(text->utf8.size()));
						break;
					case Key::Up:
					case Key::Down: {
						if (!input->multiline) {
							break;
						}
						EnsureShaped(focused);
						const ShapedRun& run = GetText(focused)->shaped;
						const CaretStop at = run.StopForByte(static_cast<u32>(input->cursor));
						const f32 column = input->preferredX >= 0.0f ? input->preferredX : at.x;
						const bool up = event.key == Key::Up;
						if (up && at.line == 0) {
							moveCaret(0);
						} else if (!up && at.line + 1 >= run.LineCount()) {
							moveCaret(static_cast<i32>(text->utf8.size()));
						} else {
							moveCaret(static_cast<i32>(run.ByteForCaret(column, up ? at.line - 1 : at.line + 1)));
						}
						input->preferredX = column;
						break;
					}
					case Key::Tab: {
						const i32 end = static_cast<i32>(text->utf8.size());
						if (!shared && !shift && !input->completion.empty() && input->cursor == end && input->anchor == end) {
							text->utf8.append(input->completion.data(), input->completion.size());
							input->cursor = input->anchor = static_cast<i32>(text->utf8.size());
							changed = true;
						}
						break;
					}
					case Key::Backspace:
						if (shared) {
							break;
						}
						if (deleteSelection()) {
							changed = true;
						} else if (input->cursor > 0) {
							u32 previous = SnapToCaretStop(focused, UTF8Prev(text->utf8, static_cast<u32>(input->cursor)), false);
							text->utf8.erase(previous, static_cast<u32>(input->cursor) - previous);
							input->cursor = input->anchor = static_cast<i32>(previous);
							changed = true;
						}
						break;
					case Key::Delete:
						if (shared) {
							break;
						}
						if (deleteSelection()) {
							changed = true;
						} else if (input->cursor < static_cast<i32>(text->utf8.size())) {
							u32 next = SnapToCaretStop(focused, UTF8Next(text->utf8, static_cast<u32>(input->cursor)), true);
							text->utf8.erase(static_cast<size_t>(input->cursor), next - static_cast<u32>(input->cursor));
							changed = true;
						}
						break;
					case Key::Enter: {
						if (shared) {
							break;
						}
						if (input->multiline) {
							deleteSelection();
							text->utf8.insert(static_cast<size_t>(input->cursor), 1, '\n');
							input->cursor = input->anchor = input->cursor + 1;
							changed = true;
							break;
						}
						CommitFocusedText();
						break;
					}
					default:
						break;
					}
				}

				if (changed) {
					OnTextEdited(focused);
				}
				break;
			}
			case InputEventType::Text: {
				if (focused == INVALID_UI_INDEX || focused == sharedText || event.codepoint < 32 || IsBehindPopupScrim(focused)) {
					break;
				}
				Element& element = E(focused);
				if (element.textInputIndex == INVALID_UI_INDEX || element.textIndex == INVALID_UI_INDEX) {
					break;
				}
				auto eventsIt = events.find(focused);
				if (eventsIt != events.end() && eventsIt->second.onTextFilter &&
					!eventsIt->second.onTextFilter(event.codepoint)) {
					break;
				}
				TextInputState* input = GetTextInput(focused);
				TextComponent* text = GetText(focused);
				if (!input || !text) {
					break;
				}
				if (input->cursor != input->anchor) {
					i32 begin = std::min(input->cursor, input->anchor);
					i32 end = std::max(input->cursor, input->anchor);
					text->utf8.erase(static_cast<size_t>(begin), static_cast<size_t>(end - begin));
					input->cursor = input->anchor = begin;
				}
				input->preferredX = -1.0f;
				String encoded{GetMemoryResource(MemTag::UI)};
				UTF8Append(encoded, event.codepoint);
				text->utf8.insert(static_cast<size_t>(input->cursor), encoded);
				input->cursor += static_cast<i32>(encoded.size());
				input->anchor = input->cursor;
				OnTextEdited(focused);
				break;
			}
			default:
				break;
			}
			RestartBlinkIfCaretMoved(caretBefore);
		}
		pendingInput.clear();
	}

} // namespace Shalltear::UI
