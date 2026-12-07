#include "TestsPCH.h"

#include "TestPlatform.h"
#include "UITestUtil.h"

#include "Input/TextInputInternal.h"
#include "Platform/Web/WebBridge.h"

#include "Shalltear/Core/Input.h"
#include "Shalltear/Core/Input/TextInput.h"
#include "Shalltear/Core/Window.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <random>
#include <thread>

using namespace Shalltear;
using namespace UITest;

extern "C" {
i32 ShalltearTestsTextFocus();
i32 ShalltearTestsTextInfo(char* buffer, i32 size);
void ShalltearTestsTextType(const char* text, u32 start, u32 end);
void ShalltearTestsTextSelect(u32 start, u32 end);
void ShalltearTestsTextCompose(const char* type, const char* text, u32 caret);
void ShalltearTestsTextKey(const char* type, const char* key, const char* code);
i32 ShalltearTestsCanvasMouseDownKept();
void ShalltearTestsDispatchKey(const char* type, const char* key, const char* code, i32 shift);
void ShalltearTestsDispatchPointer(const char* type, const char* pointerType, i32 id, i32 x, i32 y, f32 pressure);
void ShalltearTestsPostFull(u32 kind, u32 flags, const i32* values, const f32* axes);
void ShalltearTestsRepostFocus();
}

namespace {

	constexpr i32 FIELD_FOCUSED = 1;
	constexpr i32 CANVAS_FOCUSED = 2;

	class WebTextInputTest : public ::testing::Test {
	protected:
		void SetUp() override {
			TextInputInternal::InstallBackend(nullptr);
			WindowSystem::Initialize();
			WindowSystem::PumpEvents();
			_window = WindowSystem::Create(WindowDesc{});
			ASSERT_TRUE(_window.IsValid());
			TestPlatform::PostFocus(_window, true);
			WindowSystem::PumpEvents();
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
			if (TextInput::IsActive()) {
				TextInput::End();
			}
			ShalltearTestsRepostFocus();
			WindowSystem::PumpEvents();
			if (_window.IsValid()) {
				WindowSystem::RequestDestroy(_window);
				WindowSystem::PumpEvents();
			}
			WindowSystem::Terminate();
			TextInputInternal::InstallBackend(TestPlatform::DefaultTextInputBackend());
		}

		void Focus() {
			_ctx->SetFocus(_field);
			_ctx->Update();
		}

		void Unfocus() {
			_ctx->SetFocus({});
			_ctx->Update();
		}

		void Pump() {
			WindowSystem::PumpEvents();
			_ctx->Update();
		}

		str Text() const {
			return _ctx->GetTextString(_field);
		}

		static str Info() {
			char buffer[512];
			return ShalltearTestsTextInfo(buffer, static_cast<i32>(sizeof(buffer))) > 0 ? str(buffer) : str();
		}

		template <typename Done>
		static bool Within(f64 seconds, Done done) {
			const auto start = std::chrono::steady_clock::now();
			while (std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count() < seconds) {
				if (done()) {
					return true;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			return false;
		}

		static bool Released(Key key) {
			for (const InputEvent& event : Input::GetFrameEvents()) {
				if (event.type == InputEventType::KeyUp && event.key == key) {
					return true;
				}
			}
			return false;
		}

		MockFontSystem _fonts;
		std::unique_ptr<UI::Context> _ctx;
		UI::ElementHandle _field;
		Handle<Window> _window;
	};

} // namespace

TEST_F(WebTextInputTest, TypingReachesTheField) {
	ASSERT_TRUE(TextInput::UsesSharedState());
	Focus();
	ASSERT_TRUE(TextInput::IsActive());
	EXPECT_EQ(ShalltearTestsTextFocus(), FIELD_FOCUSED);
	EXPECT_EQ(Info(), "INPUT text text 0:5 hello");

	ShalltearTestsTextType("hello world", 11, 11);
	Pump();
	EXPECT_EQ(Text(), "hello world");
	EXPECT_EQ(TextInputInternal::GetDelivered().selectionEnd, 11u);

	ShalltearTestsTextSelect(1, 2);
	EXPECT_TRUE(Within(2.0, [this] {
		Pump();
		return TextInputInternal::GetDelivered().selectionStart == 1;
	}));

	ShalltearTestsTextType("hi \xF0\x9F\x98\x80!", 5, 5);
	Pump();
	EXPECT_EQ(TextInputInternal::GetDelivered().selectionEnd, 4u);
	_ctx->SetTextString(_field, "\xF0\x9F\x98\x80"
								"ab");
	_ctx->Update();
	EXPECT_EQ(Info(), "INPUT text text 4:4 \xF0\x9F\x98\x80"
					  "ab");
}

TEST_F(WebTextInputTest, CompositionMarksItsRange) {
	_ctx->SetTextString(_field, "");
	Focus();
	ShalltearTestsTextCompose("compositionstart", "", 0);
	ShalltearTestsTextCompose("compositionupdate", "ni", 2);
	Pump();
	EXPECT_EQ(Text(), "ni");
	EXPECT_EQ(TextInputInternal::GetDelivered().composingStart, 0);
	EXPECT_EQ(TextInputInternal::GetDelivered().composingEnd, 2);

	ShalltearTestsTextCompose("compositionend", "\xE4\xBD\xA0", 1);
	Pump();
	EXPECT_EQ(Text(), "\xE4\xBD\xA0");
	EXPECT_EQ(TextInputInternal::GetDelivered().composingStart, -1);
	EXPECT_EQ(TextInputInternal::GetDelivered().selectionEnd, 1u);
}

TEST_F(WebTextInputTest, StaleStateIsDropped) {
	Focus();
	_ctx->SetTextString(_field, "game");
	_ctx->Update();
	char* stale = static_cast<char*>(std::malloc(6));
	std::memcpy(stale, "stale", 6);
	const i32 values[6] = {static_cast<i32>(reinterpret_cast<uintptr_t>(stale)), 5, 5, 5, -1, -1};
	const f32 axes[6] = {};
	ShalltearTestsPostFull(static_cast<u32>(Web::RecordKind::TextState), 0, values, axes);
	Pump();
	EXPECT_EQ(Text(), "game");

	ShalltearTestsTextType("game on", 7, 7);
	Pump();
	EXPECT_EQ(Text(), "game on");
}

TEST_F(WebTextInputTest, EnterSubmitsASingleLine) {
	u32 commits = 0;
	_ctx->Events(_field).onTextCommit = [&commits](std::string_view) { ++commits; };
	Focus();
	ShalltearTestsTextKey("keydown", "Enter", "Enter");
	Pump();
	Pump();
	EXPECT_EQ(commits, 1u);

	Unfocus();
	_ctx->SetTextInputMultiline(_field, true);
	Focus();
	EXPECT_EQ(Info().rfind("TEXTAREA", 0), 0u) << Info();
	ShalltearTestsTextKey("keydown", "Enter", "Enter");
	Pump();
	EXPECT_EQ(commits, 1u);
}

TEST_F(WebTextInputTest, EndReturnsFocusToTheCanvas) {
	Focus();
	EXPECT_EQ(ShalltearTestsTextFocus(), FIELD_FOCUSED);
	Unfocus();
	EXPECT_FALSE(TextInput::IsActive());
	EXPECT_EQ(ShalltearTestsTextFocus(), CANVAS_FOCUSED);
}

TEST_F(WebTextInputTest, FieldDestroyedWhileOpenEndsInput) {
	Focus();
	EXPECT_EQ(ShalltearTestsTextFocus(), FIELD_FOCUSED);
	_ctx->DestroyElement(_field);
	_ctx->Update();
	EXPECT_FALSE(TextInput::IsActive());
	EXPECT_EQ(ShalltearTestsTextFocus(), CANVAS_FOCUSED);
}

TEST_F(WebTextInputTest, EscapeAndTabReachTheGame) {
	Focus();
	ShalltearTestsTextKey("keydown", "Escape", "Escape");
	ShalltearTestsTextKey("keydown", "Tab", "Tab");
	ShalltearTestsTextKey("keydown", "a", "KeyA");
	WindowSystem::PumpEvents();
	EXPECT_TRUE(Input::IsKeyDown(Key::Escape));
	EXPECT_TRUE(Input::IsKeyDown(Key::Tab));
	EXPECT_FALSE(Input::IsKeyDown(Key::A));

	ShalltearTestsTextKey("keyup", "Escape", "Escape");
	ShalltearTestsTextKey("keyup", "Tab", "Tab");
	ShalltearTestsTextKey("keyup", "a", "KeyA");
	WindowSystem::PumpEvents();
	EXPECT_FALSE(Input::IsKeyDown(Key::Escape));
	EXPECT_FALSE(Input::IsKeyDown(Key::Tab));
	EXPECT_FALSE(Released(Key::A));
}

TEST_F(WebTextInputTest, HeldKeyIsReleasedThroughTheField) {
	ShalltearTestsDispatchKey("keydown", "t", "KeyT", 0);
	WindowSystem::PumpEvents();
	ASSERT_TRUE(Input::IsKeyDown(Key::T));
	Focus();
	ShalltearTestsTextKey("keyup", "t", "KeyT");
	ShalltearTestsTextKey("keydown", "Enter", "Enter");
	WindowSystem::PumpEvents();
	EXPECT_FALSE(Input::IsKeyDown(Key::T));
	EXPECT_FALSE(Input::IsKeyDown(Key::Enter));

	Unfocus();
	ShalltearTestsDispatchKey("keyup", "Enter", "Enter", 0);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(Released(Key::Enter));
}

TEST_F(WebTextInputTest, ClickKeepsTheFieldFocused) {
	Focus();
	ShalltearTestsDispatchPointer("pointerdown", "mouse", 1, 10, 10, 0.5f);
	ShalltearTestsDispatchPointer("pointerup", "mouse", 1, 10, 10, 0.0f);
	EXPECT_EQ(ShalltearTestsTextFocus(), FIELD_FOCUSED);
	EXPECT_EQ(ShalltearTestsCanvasMouseDownKept(), 0);

	Unfocus();
	ShalltearTestsDispatchPointer("pointerdown", "mouse", 1, 10, 10, 0.5f);
	ShalltearTestsDispatchPointer("pointerup", "mouse", 1, 10, 10, 0.0f);
	EXPECT_EQ(ShalltearTestsTextFocus(), CANVAS_FOCUSED);
	EXPECT_EQ(ShalltearTestsCanvasMouseDownKept(), 1);
	WindowSystem::PumpEvents();
}

TEST_F(WebTextInputTest, RandomEditsFromBothSidesConverge) {
	Focus();
	std::mt19937 random(20261205u);
	str page = "hello";
	u32 checks = 0;
	for (u32 step = 0; step < 300; ++step) {
		switch (random() % 3) {
		case 0: {
			str text;
			for (u32 length = random() % 9; length > 0; --length) {
				text += static_cast<char>('a' + random() % 26);
			}
			_ctx->SetTextString(_field, text);
			_ctx->Update();
			page = text;
			break;
		}
		case 1: {
			const u32 caret = static_cast<u32>(page.size());
			page += static_cast<char>('A' + random() % 26);
			ShalltearTestsTextType(page.c_str(), caret + 1, caret + 1);
			break;
		}
		default:
			Pump();
			++checks;
			ASSERT_EQ(Text(), page) << "step " << step;
			ASSERT_EQ(Info().substr(Info().rfind(' ') + 1), page) << "step " << step;
			break;
		}
	}
	EXPECT_GT(checks, 50u);
}
