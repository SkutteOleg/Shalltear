#include "TestsPCH.h"

#include "TestPlatform.h"
#include "UITestUtil.h"

#include "Shalltear/Core/Input/TextInput.h"

#include "Input/TextInputInternal.h"

#include <deque>
#include <memory>
#include <random>

using namespace Shalltear;
using namespace UITest;

namespace {

	class TextInputTest : public ::testing::Test {
	protected:
		void SetUp() override {
			_method = &TestPlatform::InstallSharedTextInput();
			UI::ContextDesc desc;
			desc.sizePx = {400, 300};
			desc.contentScale = 1.0f;
			_ctx = std::make_unique<UI::Context>(desc, &_fonts);
			_field = _ctx->CreateElement();
			_ctx->AppendChild(_ctx->GetRoot(), _field);
			_ctx->SetStyle(_field, FixedBox(300.0f, 30.0f));
			_ctx->SetText(_field, Handle<FontAsset>{}, 14.0f, Color::White(), "hello");
			_ctx->SetTextInput(_field, true);
			_ctx->Update();
		}

		void TearDown() override {
			_ctx.reset();
			TestPlatform::RemoveSharedTextInput();
		}

		void Focus() {
			_ctx->SetFocus(_field);
			_ctx->Update();
		}

		static TextInputState State(std::string_view text, u32 start, u32 end, i32 composingStart = -1, i32 composingEnd = -1) {
			TextInputState state;
			state.text = str(text);
			state.selectionStart = start;
			state.selectionEnd = end;
			state.composingStart = composingStart;
			state.composingEnd = composingEnd;
			return state;
		}

		void Deliver(const TextInputState& state) {
			TextInputInternal::Deliver(state, _method->applied);
			_ctx->Update();
		}

		str Text() const {
			return _ctx->GetTextString(_field);
		}

		u32 Underlines() {
			_ctx->Update();
			UI::RenderList list;
			_ctx->BuildRenderList(list);
			u32 count = 0;
			for (const UI::UIQuad& quad : list.quads) {
				count += quad.rect.h <= 2.0f && quad.rect.w > 2.0f ? 1 : 0;
			}
			return count;
		}

		MockFontSystem _fonts;
		std::unique_ptr<UI::Context> _ctx;
		UI::ElementHandle _field;
		TestPlatform::SharedTextInput* _method = nullptr;
	};

	InputEvent KeyPress(Key key) {
		InputEvent event{};
		event.type = InputEventType::KeyDown;
		event.key = key;
		return event;
	}

} // namespace

TEST_F(TextInputTest, FocusBegins) {
	EXPECT_TRUE(TextInput::UsesSharedState());
	EXPECT_EQ(_method->begins, 0u);
	Focus();
	EXPECT_EQ(_method->begins, 1u);
	EXPECT_TRUE(TextInput::IsActive());
	EXPECT_TRUE(_method->shown);
	EXPECT_EQ(_method->state.text, "hello");
	EXPECT_EQ(_method->state.selectionStart, 0u);
	EXPECT_EQ(_method->state.selectionEnd, 5u);
	EXPECT_EQ(_method->desc.kind, TextInputKind::Text);
	EXPECT_FALSE(_method->desc.multiline);
}

TEST_F(TextInputTest, StateReplacesTheText) {
	Focus();
	Deliver(State("h\xC3\xA9llo world", 7, 7));
	EXPECT_EQ(Text(), "h\xC3\xA9llo world");
	EXPECT_EQ(_method->setStates, 0u);
	_ctx->InjectInput(KeyPress(Key::Left));
	_ctx->Update();
	EXPECT_EQ(_method->setStates, 1u);
	EXPECT_EQ(_method->state.selectionStart, 6u);
	EXPECT_EQ(_method->state.selectionEnd, 6u);
	EXPECT_EQ(_method->state.text, "h\xC3\xA9llo world");
}

TEST_F(TextInputTest, ComposingRangeIsMarked) {
	Focus();
	Deliver(State("hello", 5, 5));
	const u32 before = Underlines();
	Deliver(State("hello", 5, 5, 2, 5));
	EXPECT_EQ(Underlines(), before + 1);
	UI::RenderList list;
	_ctx->BuildRenderList(list);
	bool found = false;
	for (const UI::UIQuad& quad : list.quads) {
		found |= quad.rect.h <= 2.0f && quad.rect.w == 3.0f * MockFontSystem::ADVANCE;
	}
	EXPECT_TRUE(found);
	Deliver(State("hello", 5, 5));
	EXPECT_EQ(Underlines(), before);
}

TEST_F(TextInputTest, GameEditReachesTheBackend) {
	Focus();
	_ctx->SetTextString(_field, "abc");
	_ctx->Update();
	EXPECT_EQ(_method->setStates, 1u);
	EXPECT_EQ(_method->state.text, "abc");
	_ctx->Update();
	EXPECT_EQ(_method->setStates, 1u);
}

TEST_F(TextInputTest, BlurEnds) {
	Focus();
	_ctx->ClearFocus();
	EXPECT_EQ(_method->ends, 1u);
	EXPECT_FALSE(TextInput::IsActive());
	EXPECT_FALSE(_method->shown);
	Deliver(State("late", 4, 4));
	EXPECT_EQ(Text(), "hello");
}

TEST_F(TextInputTest, DestroyedFieldEnds) {
	Focus();
	_ctx->DestroyElement(_field);
	_ctx->Update();
	EXPECT_EQ(_method->ends, 1u);
	EXPECT_FALSE(TextInput::IsActive());
}

TEST_F(TextInputTest, SubmitFiresOnce) {
	u32 commits = 0;
	_ctx->Events(_field).onTextCommit = [&commits](std::string_view) { ++commits; };
	Focus();
	TextInputInternal::Submit();
	_ctx->Update();
	_ctx->Update();
	EXPECT_EQ(commits, 1u);
}

TEST_F(TextInputTest, StaleStateIsDropped) {
	Focus();
	const u64 stale = _method->applied;
	_ctx->SetTextString(_field, "game");
	_ctx->Update();
	ASSERT_GT(_method->applied, stale);
	TextInputInternal::Deliver(State("method", 6, 6), stale);
	_ctx->Update();
	EXPECT_EQ(Text(), "game");
	Deliver(State("method", 6, 6));
	EXPECT_EQ(Text(), "method");
}

TEST_F(TextInputTest, RandomEditsFromBothSidesConverge) {
	Focus();
	_method->holdCalls = true;
	std::mt19937 random(20261127u);
	std::deque<std::pair<TextInputState, u64>> posted;
	u32 checks = 0;
	for (u32 step = 0; step < 1000; ++step) {
		switch (random() % 4) {
		case 0: {
			str text;
			for (u32 length = random() % 9; length > 0; --length) {
				text += static_cast<char>('a' + random() % 26);
			}
			_ctx->SetTextString(_field, text);
			_ctx->Update();
			break;
		}
		case 1: {
			TextInputState state = _method->state;
			const u32 caret = std::min<u32>(state.selectionEnd, static_cast<u32>(state.text.size()));
			if (random() % 3 == 0 && caret > 0) {
				state.text.erase(caret - 1, 1);
				state.selectionStart = state.selectionEnd = caret - 1;
			} else {
				state.text.insert(state.text.begin() + caret, static_cast<char>('A' + random() % 26));
				state.selectionStart = state.selectionEnd = caret + 1;
			}
			_method->state = state;
			posted.emplace_back(state, _method->applied);
			break;
		}
		case 2:
			for (u32 burst = 1 + random() % 4; burst > 0 && !posted.empty(); --burst) {
				TextInputInternal::Deliver(posted.front().first, posted.front().second);
				posted.pop_front();
			}
			_ctx->Update();
			break;
		default:
			TestPlatform::ApplyHeldTextCalls(1 + random() % 4);
			break;
		}
		if (posted.empty() && _method->held.empty()) {
			++checks;
			ASSERT_EQ(Text(), _method->state.text) << "step " << step;
		}
	}
	EXPECT_GT(checks, 100u);
}
