#include "TestsPCH.h"

#include "TestHelperProcess.h"
#include "TestPlatform.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/FileSystem.h"

using namespace Shalltear;

TEST(ErrorDialogTest, ShowsTitleAndText) {
	if (!TestPlatform::ShowsErrorDialogs()) {
		GTEST_SKIP() << "no error dialogs on this host";
	}
	const str title = "Caf\xC3\xA9 Racer";
	const str text = "The graphics driver can't run this game.\n\nGeForce \xC3\x9Cltra: <b>1.2</b> & older";
	const TestPlatform::DialogRun run = TestPlatform::RunUntilErrorDialog(
		"\"" + FileSystem::GetExecutablePath().ToString() + "\" " + TestHelpers::SHOW_ERROR_FLAG + " \"" + title + "\" \"" + text + "\"", 30000);
	ASSERT_TRUE(run.exited);
	EXPECT_EQ(run.exitCode, 0);
	EXPECT_EQ(run.dialogs, 1u);
	EXPECT_EQ(run.title, title);
	EXPECT_EQ(run.text, text);
}

TEST(ErrorDialogTest, EmptyTextOpensNothing) {
	EXPECT_FALSE(Application::ShowErrorDialog("Title", ""));
}
