#include "TestsPCH.h"

#include "TestPlatform.h"
#include "WindowTestSupport.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Window/WindowEvents.h"
#include "Shalltear/Core/Window/WindowSystem.h"

using namespace Shalltear;
using WindowTestSupport::HiddenDesc;

namespace {

	class CloseRecorder : public Object {
	public:
		void Subscribe() {
			WindowEvents::CloseRequested.Subscribe(EventBus::GetGlobal(), Handle<CloseRecorder>(this), &CloseRecorder::OnClose);
		}

		~CloseRecorder() override { EventBus::GetGlobal().UnsubscribeAll(GetInstanceId()); }

		void OnClose(const WindowCloseRequestedEvent& event) {
			++count;
			last = event.window;
		}

		int count = 0;
		Handle<Window> last;
	};

	class ApplicationEventsTest : public WindowTest {};

} // namespace

TEST_F(ApplicationEventsTest, QuitRequestsClose) {
	Handle<Window> primary = WindowSystem::Create(HiddenDesc());
	Handle<Window> other = WindowSystem::Create(HiddenDesc());
	ASSERT_TRUE(primary.IsValid());
	ASSERT_TRUE(other.IsValid());
	auto recorder = MakeShared<CloseRecorder>();
	recorder->Subscribe();

	Application::Quit();

	EXPECT_EQ(recorder->count, 1);
	EXPECT_EQ(recorder->last, primary);
	EXPECT_TRUE(primary.IsValid());
	EXPECT_EQ(WindowSystem::GetWindowCount(), 2u);
}

TEST_F(ApplicationEventsTest, QuitWithoutWindowsRequestsNothing) {
	auto recorder = MakeShared<CloseRecorder>();
	recorder->Subscribe();
	Application::Quit();
	EXPECT_EQ(recorder->count, 0);
}

TEST_F(ApplicationEventsTest, NativeHandleIsNullOffAndroid) {
	const NativeApplicationHandle handle = Application::GetNativeHandle();
	EXPECT_EQ(handle.javaVM, nullptr);
	EXPECT_EQ(handle.activity, nullptr);
}
