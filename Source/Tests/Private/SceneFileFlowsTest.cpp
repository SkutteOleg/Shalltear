#include "TestsPCH.h"

#include "SceneFileFlows.h"
#include "Shalltear/Editor/EditorTasks.h"

using namespace Shalltear;

namespace {

	Vector<str> ActiveTaskTexts() {
		Vector<EditorTasks::TaskView> tasks{GetMemoryResource(MemTag::Editor)};
		EditorTasks::GetActive(tasks);
		Vector<str> texts{GetMemoryResource(MemTag::Editor)};
		for (const EditorTasks::TaskView& task : tasks) {
			texts.push_back(task.text);
		}
		return texts;
	}

} // anonymous namespace

TEST(SceneFileFlowsTest, NoticedWorkWaitsForTheNoticeFrame) {
	u32 runs = 0;
	SceneFileFlows::RunAfterNotice("Opening Town.scene", [&runs]() { ++runs; });
	Vector<str> texts = ActiveTaskTexts();
	ASSERT_EQ(texts.size(), 1u);
	EXPECT_EQ(texts[0], "Opening Town.scene");

	SceneFileFlows::PumpMainThread();
	SceneFileFlows::PumpMainThread();
	EXPECT_EQ(runs, 0u);
	EXPECT_EQ(ActiveTaskTexts().size(), 1u);

	SceneFileFlows::PumpMainThread();
	EXPECT_EQ(runs, 1u);
	EXPECT_TRUE(ActiveTaskTexts().empty());

	SceneFileFlows::PumpMainThread();
	EXPECT_EQ(runs, 1u);
}

TEST(SceneFileFlowsTest, RequestNotifiesTheNoticeAtOnce) {
	Vector<str> seen{GetMemoryResource(MemTag::Editor)};
	SceneFileFlows::SetNoticeListener([&seen]() {
		for (const str& text : ActiveTaskTexts()) {
			seen.push_back(text);
		}
	});
	u32 runs = 0;
	SceneFileFlows::RunAfterNotice("Opening Town.scene", [&runs]() { ++runs; });
	SceneFileFlows::SetNoticeListener({});
	ASSERT_EQ(seen.size(), 1u);
	EXPECT_EQ(seen[0], "Opening Town.scene");
	EXPECT_EQ(runs, 0u);

	for (int boundary = 0; boundary < 3; ++boundary) {
		SceneFileFlows::PumpMainThread();
	}
	EXPECT_EQ(runs, 1u);
}

TEST(SceneFileFlowsTest, LaterRequestReplacesPendingWork) {
	u32 first = 0;
	u32 second = 0;
	SceneFileFlows::RunAfterNotice("Opening Town.scene", [&first]() { ++first; });
	SceneFileFlows::PumpMainThread();
	SceneFileFlows::RunAfterNotice("Opening Farm.scene", [&second]() { ++second; });
	Vector<str> texts = ActiveTaskTexts();
	ASSERT_EQ(texts.size(), 1u);
	EXPECT_EQ(texts[0], "Opening Farm.scene");

	for (int boundary = 0; boundary < 4; ++boundary) {
		SceneFileFlows::PumpMainThread();
	}
	EXPECT_EQ(first, 0u);
	EXPECT_EQ(second, 1u);
	EXPECT_TRUE(ActiveTaskTexts().empty());
}
