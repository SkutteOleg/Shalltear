#include "TestsPCH.h"

#include "TestPlatform.h"
#include "UITestUtil.h"

#include "EditorShell.h"
#include "Platform/EditorPlatform.h"
#include "Platform/MacOS/MacOSEditorPlatform.h"
#include "Platform/NativeMenuBar.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Core/Window.h"

#include "Shalltear/Editor/CompileService.h"
#include "Shalltear/Editor/EditorConsole.h"
#include "Shalltear/Editor/EditorFonts.h"
#include "Shalltear/Editor/EditorIcons.h"
#include "Shalltear/Editor/EditorMenus.h"
#include "Shalltear/Editor/EditorSceneOps.h"
#include "Shalltear/Editor/EditorSelection.h"
#include "Shalltear/Editor/EditorTheme.h"
#include "Shalltear/Editor/PanelManager.h"
#include "Shalltear/Editor/PlayModeController.h"

#import <AppKit/AppKit.h>

#include <filesystem>
#include <fstream>

using namespace Shalltear;

namespace {

	constexpr u16 MAC_VK_ANSI_S = 0x01;
	constexpr u16 MAC_VK_F7 = 0x62;

	std::filesystem::path FindEngineAssetsDir() {
		std::error_code ec;
		std::filesystem::path probe = std::filesystem::current_path(ec);
		for (int depth = 0; depth < 6 && !probe.empty(); ++depth) {
			std::filesystem::path candidate = probe / "EngineAssets";
			if (std::filesystem::exists(candidate, ec)) {
				return candidate;
			}
			probe = probe.parent_path();
		}
		return {};
	}

	NSMenu* FindTopLevelSubmenu(NSString* title) {
		NSMenu* mainMenu = [NSApp mainMenu];
		if (!mainMenu) {
			return nil;
		}
		for (NSMenuItem* item in mainMenu.itemArray) {
			if ([item.title isEqualToString:title] || (item.submenu && [item.submenu.title isEqualToString:title])) {
				return item.submenu;
			}
		}
		return nil;
	}

	NSInteger FindItemIndex(NSMenu* menu, NSString* title) {
		if (!menu) {
			return -1;
		}
		NSArray<NSMenuItem*>* items = menu.itemArray;
		for (NSInteger i = 0; i < static_cast<NSInteger>(items.count); ++i) {
			if ([items[static_cast<NSUInteger>(i)].title isEqualToString:title]) {
				return i;
			}
		}
		return -1;
	}

	void RefreshMenu(NSMenu* menu) {
		ASSERT_NE(menu, nil);
		ASSERT_NE(menu.delegate, nil);
		[menu.delegate menuNeedsUpdate:menu];
	}

	class MacOSMenuBarTest : public ::testing::Test {
	protected:
		void SetUp() override {
			if (!TestPlatform::HasDisplay()) {
				GTEST_SKIP() << "no display in this process";
			}
			WindowSystem::Initialize();
		}

		void TearDown() override {
			EditorPlatform::ClearNativeMenuBar();
			WindowSystem::Terminate();
		}
	};

} // anonymous namespace

TEST_F(MacOSMenuBarTest, InstallsAppAndTopLevelMenusAndClearsCleanly) {
	@autoreleasepool {
		u32 aboutCount = 0;
		u32 restartCount = 0;
		u32 quitCount = 0;

		EditorPlatform::NativeMenuBarDesc desc;
		desc.appName = "Shalltear";
		desc.onAbout = [&aboutCount]() { ++aboutCount; };
		desc.onRequestRestart = [&restartCount]() { ++restartCount; };
		desc.onRequestQuit = [&quitCount]() { ++quitCount; };
		desc.menus.push_back({"File", {}});
		desc.menus.push_back({"Edit", {}});
		desc.menus.push_back({"Scripting", {}});
		desc.menus.push_back({"Window", {}});
		desc.menus.push_back({"Help", {}});

		ASSERT_TRUE(EditorPlatform::InstallNativeMenuBar(std::move(desc)));

		NSMenu* mainMenu = [NSApp mainMenu];
		ASSERT_NE(mainMenu, nil);
		ASSERT_EQ(mainMenu.numberOfItems, 6);
		EXPECT_TRUE([[mainMenu itemAtIndex:0].title isEqualToString:@"Shalltear"]);
		EXPECT_TRUE([[mainMenu itemAtIndex:1].title isEqualToString:@"File"]);
		EXPECT_TRUE([[mainMenu itemAtIndex:2].title isEqualToString:@"Edit"]);
		EXPECT_TRUE([[mainMenu itemAtIndex:3].title isEqualToString:@"Scripting"]);
		EXPECT_TRUE([[mainMenu itemAtIndex:4].title isEqualToString:@"Window"]);
		EXPECT_TRUE([[mainMenu itemAtIndex:5].title isEqualToString:@"Help"]);

		NSMenu* helpMenu = FindTopLevelSubmenu(@"Help");
		EXPECT_EQ([NSApp helpMenu], helpMenu);

		NSMenu* appMenu = [mainMenu itemAtIndex:0].submenu;
		ASSERT_NE(appMenu, nil);
		EXPECT_FALSE(appMenu.autoenablesItems);

		const NSInteger aboutIndex = FindItemIndex(appMenu, @"About Shalltear");
		const NSInteger restartIndex = FindItemIndex(appMenu, @"Restart Editor");
		const NSInteger hideIndex = FindItemIndex(appMenu, @"Hide Shalltear");
		const NSInteger hideOthersIndex = FindItemIndex(appMenu, @"Hide Others");
		const NSInteger showAllIndex = FindItemIndex(appMenu, @"Show All");
		const NSInteger quitIndex = FindItemIndex(appMenu, @"Quit Shalltear");

		ASSERT_GE(aboutIndex, 0);
		ASSERT_GE(restartIndex, 0);
		ASSERT_GE(hideIndex, 0);
		ASSERT_GE(hideOthersIndex, 0);
		ASSERT_GE(showAllIndex, 0);
		ASSERT_GE(quitIndex, 0);

		NSMenuItem* quitItem = [appMenu itemAtIndex:quitIndex];
		EXPECT_TRUE([quitItem.keyEquivalent isEqualToString:@"q"]);
		EXPECT_EQ(quitItem.keyEquivalentModifierMask, NSEventModifierFlagCommand);

		[appMenu performActionForItemAtIndex:aboutIndex];
		[appMenu performActionForItemAtIndex:restartIndex];
		[appMenu performActionForItemAtIndex:quitIndex];
		EXPECT_EQ(aboutCount, 1u);
		EXPECT_EQ(restartCount, 1u);
		EXPECT_EQ(quitCount, 1u);

		EditorPlatform::ClearNativeMenuBar();
		NSMenu* restored = [NSApp mainMenu];
		ASSERT_NE(restored, nil);
		EXPECT_EQ(restored.numberOfItems, 1);
		EXPECT_EQ([NSApp helpMenu], nil);
		EXPECT_EQ(EditorPlatform::GetNativeMenuModifiers(), KeyMod::None);
	}
}

TEST_F(MacOSMenuBarTest, PopulatesItemsSubmenusCheckmarksShortcutsAndInvokesActions) {
	@autoreleasepool {
		bool checked = true;
		u32 saveClicks = 0;
		u32 childClicks = 0;

		EditorPlatform::NativeMenuBarDesc desc;
		desc.menus.push_back({"File", [&](Vector<UI::Widgets::MenuItem>& items) {
								  items.push_back({"Save Scene", "Ctrl+S", true, true, [&saveClicks]() { ++saveClicks; }});
								  items.push_back({"Recompile", "Shift+F7", true, false, []() {}});

								  UI::Widgets::MenuItem toggle{"Auto Compile", "", true, true, [&checked]() { checked = !checked; }};
								  toggle.checked = checked;
								  items.push_back(std::move(toggle));

								  items.push_back({"Disabled Hint", "", false, false, {}});

								  UI::Widgets::MenuItem group;
								  group.label = "Panels";
								  group.separatorBefore = true;
								  group.children.push_back({"Console", "", true, false, [&childClicks]() { ++childClicks; }});
								  items.push_back(std::move(group));
							  }});

		ASSERT_TRUE(EditorPlatform::InstallNativeMenuBar(std::move(desc)));

		NSMenu* fileMenu = FindTopLevelSubmenu(@"File");
		ASSERT_NE(fileMenu, nil);
		EXPECT_FALSE(fileMenu.autoenablesItems);

		RefreshMenu(fileMenu);
		ASSERT_GT(fileMenu.numberOfItems, 0);
		EXPECT_FALSE([fileMenu itemAtIndex:0].isSeparatorItem);

		const NSInteger saveIndex = FindItemIndex(fileMenu, @"Save Scene");
		ASSERT_GE(saveIndex, 0);
		NSMenuItem* saveItem = [fileMenu itemAtIndex:saveIndex];
		EXPECT_TRUE([saveItem.keyEquivalent isEqualToString:@"s"]);
		EXPECT_EQ(saveItem.keyEquivalentModifierMask, NSEventModifierFlagCommand);
		EXPECT_TRUE(saveItem.enabled);
		EXPECT_EQ(saveItem.state, NSControlStateValueOff);

		const NSInteger recompileIndex = FindItemIndex(fileMenu, @"Recompile");
		ASSERT_GE(recompileIndex, 0);
		NSMenuItem* recompileItem = [fileMenu itemAtIndex:recompileIndex];
		ASSERT_EQ(recompileItem.keyEquivalent.length, 1u);
		EXPECT_EQ([recompileItem.keyEquivalent characterAtIndex:0], static_cast<unichar>(NSF7FunctionKey));
		EXPECT_EQ(recompileItem.keyEquivalentModifierMask, NSEventModifierFlagShift);

		const NSInteger toggleIndex = FindItemIndex(fileMenu, @"Auto Compile");
		ASSERT_GE(toggleIndex, 0);
		EXPECT_EQ([fileMenu itemAtIndex:toggleIndex].state, NSControlStateValueOn);

		const NSInteger hintIndex = FindItemIndex(fileMenu, @"Disabled Hint");
		ASSERT_GE(hintIndex, 0);
		EXPECT_FALSE([fileMenu itemAtIndex:hintIndex].enabled);
		EXPECT_EQ([fileMenu itemAtIndex:hintIndex].action, nullptr);

		const NSInteger panelsIndex = FindItemIndex(fileMenu, @"Panels");
		ASSERT_GE(panelsIndex, 0);
		NSMenu* panelsSubmenu = [fileMenu itemAtIndex:panelsIndex].submenu;
		ASSERT_NE(panelsSubmenu, nil);
		EXPECT_FALSE(panelsSubmenu.autoenablesItems);
		const NSInteger consoleIndex = FindItemIndex(panelsSubmenu, @"Console");
		ASSERT_GE(consoleIndex, 0);

		[fileMenu performActionForItemAtIndex:saveIndex];
		[fileMenu performActionForItemAtIndex:toggleIndex];
		[panelsSubmenu performActionForItemAtIndex:consoleIndex];
		EXPECT_EQ(saveClicks, 1u);
		EXPECT_FALSE(checked);
		EXPECT_EQ(childClicks, 1u);

		RefreshMenu(fileMenu);
		const NSInteger updatedToggleIndex = FindItemIndex(fileMenu, @"Auto Compile");
		ASSERT_GE(updatedToggleIndex, 0);
		EXPECT_EQ([fileMenu itemAtIndex:updatedToggleIndex].state, NSControlStateValueOff);
	}
}

TEST_F(MacOSMenuBarTest, DoesNotInterceptShortcutsInMenuDelegate) {
	@autoreleasepool {
		u32 fillCount = 0;

		EditorPlatform::NativeMenuBarDesc desc;
		desc.menus.push_back({"File", [&fillCount](Vector<UI::Widgets::MenuItem>& items) {
								  ++fillCount;
								  items.push_back({"Save Scene", "Ctrl+S", true, false, []() {}});
								  items.push_back({"Compile", "F7", true, false, []() {}});
							  }});

		ASSERT_TRUE(EditorPlatform::InstallNativeMenuBar(std::move(desc)));

		NSMenu* fileMenu = FindTopLevelSubmenu(@"File");
		ASSERT_NE(fileMenu, nil);
		ASSERT_NE(fileMenu.delegate, nil);

		NSEvent* cmdS = [NSEvent keyEventWithType:NSEventTypeKeyDown
										 location:NSZeroPoint
									modifierFlags:NSEventModifierFlagCommand
										timestamp:0
									 windowNumber:0
										  context:nil
									   characters:@"s"
					  charactersIgnoringModifiers:@"s"
										isARepeat:NO
										  keyCode:MAC_VK_ANSI_S];
		ASSERT_NE(cmdS, nil);

		id target = nil;
		SEL action = nullptr;
		EXPECT_FALSE([fileMenu.delegate menuHasKeyEquivalent:fileMenu forEvent:cmdS target:&target action:&action]);
		EXPECT_EQ(target, nil);
		EXPECT_EQ(action, nullptr);

		const unichar f7Char = static_cast<unichar>(NSF7FunctionKey);
		NSString* f7Str = [NSString stringWithCharacters:&f7Char length:1];
		NSEvent* f7 = [NSEvent keyEventWithType:NSEventTypeKeyDown
									   location:NSZeroPoint
								  modifierFlags:0
									  timestamp:0
								   windowNumber:0
										context:nil
									 characters:f7Str
					charactersIgnoringModifiers:f7Str
									  isARepeat:NO
										keyCode:MAC_VK_F7];
		ASSERT_NE(f7, nil);

		EXPECT_FALSE([fileMenu.delegate menuHasKeyEquivalent:fileMenu forEvent:f7 target:&target action:&action]);
		EXPECT_EQ(fillCount, 0u);
	}
}

TEST(MacOSEditorPlatformTest, FileManagerLabelUsesFinder) {
	EXPECT_EQ(EditorPlatform::GetRevealInFileManagerLabel(), "Reveal in Finder");
}

TEST(MacOSEditorPlatformTest, RevealSelectsPackagesInsteadOfOpeningThem) {
	const std::filesystem::path root = std::filesystem::temp_directory_path() / "shalltear_reveal_package_test";
	std::error_code ec;
	std::filesystem::remove_all(root, ec);
	const std::filesystem::path plainDir = root / "Folder";
	const std::filesystem::path appBundle = root / "Demo.app";
	const std::filesystem::path xcodeBundle = root / "Demo.xcodeproj";
	const std::filesystem::path plainFile = root / "notes.txt";
	ASSERT_TRUE(std::filesystem::create_directories(plainDir, ec));
	ASSERT_TRUE(std::filesystem::create_directories(appBundle, ec));
	ASSERT_TRUE(std::filesystem::create_directories(xcodeBundle, ec));
	{
		std::ofstream out(plainFile);
		out << "hello\n";
	}

	EXPECT_FALSE(EditorPlatform::ShouldSelectInFinder(plainDir.generic_string(), true));
	EXPECT_TRUE(EditorPlatform::ShouldSelectInFinder(appBundle.generic_string(), true));
	EXPECT_TRUE(EditorPlatform::ShouldSelectInFinder(xcodeBundle.generic_string(), true));
	EXPECT_TRUE(EditorPlatform::ShouldSelectInFinder(plainFile.generic_string(), false));

	std::filesystem::remove_all(root, ec);
}

TEST(MacOSEditorShellMenuBarTest, VisibleEditorShellUsesNativeMenuBarAndOmitsDuplicateBar) {
	@autoreleasepool {
		if (!TestPlatform::HasDisplay()) {
			GTEST_SKIP() << "no display in this process";
		}

		TypeRegistry::InitializePrimitives();
		const std::filesystem::path engineAssets = FindEngineAssetsDir();
		ASSERT_FALSE(engineAssets.empty());
		FileSystem::Mount("engine", Path(engineAssets.string()));
		JobSystem::Initialize();
		LogManager::Initialize({false, false});
		AssetDatabase::Initialize();
		SceneSystem::Initialize();
		WindowSystem::Initialize();
		RenderSystem::Initialize();
		UISystem::Initialize();
		UISystem::SetContextInitializer([](UI::Context& context) { EditorTheme::ApplyToContext(context); });
		EditorConsole::Initialize();
		EditorSceneOps::Initialize();
		EditorSelection::Initialize();
		PanelManager::Initialize();

		WindowDesc desc;
		desc.title = "MacOSMenuBarShellTest";
		desc.clientSize = {320, 240};
		desc.flags = WindowFlags::Borderless | WindowFlags::ScaleToMonitor;
		Shalltear::Handle<Window> window = WindowSystem::Create(desc);
		ASSERT_TRUE(window.IsValid());
		PanelManager::SetDefaultWindow(window);

		PlayModeController playMode;
		CompileService compileService;
		EditorShell shell;
		u32 quitCount = 0;
		u32 restartCount = 0;
		EditorShell::Hooks hooks;
		hooks.onRequestQuit = [&quitCount]() { ++quitCount; };
		hooks.onRequestRestart = [&restartCount]() { ++restartCount; };

		shell.Initialize(window, "MenuBarProject", nullptr, &playMode, &compileService, std::move(hooks));
		ASSERT_TRUE(shell.IsBuilt());
		EXPECT_TRUE(shell.HasNativeMenuBar());

		UI::Context* context = UISystem::GetContext(window);
		ASSERT_NE(context, nullptr);
		context->Update();

		// duplicate in-window menu bar must be absent when native menu bar is active
		EXPECT_FALSE(UITest::FindByText(*context, context->GetRoot(), "Scripting").IsValid());

		NSMenu* fileMenu = FindTopLevelSubmenu(@"File");
		ASSERT_NE(fileMenu, nil);
		RefreshMenu(fileMenu);
		EXPECT_GE(FindItemIndex(fileMenu, @"New Scene"), 0);
		EXPECT_GE(FindItemIndex(fileMenu, @"Save Scene"), 0);
		EXPECT_EQ(FindItemIndex(fileMenu, @"Restart Editor"), -1);
		EXPECT_EQ(FindItemIndex(fileMenu, @"Exit"), -1);

		NSMenu* helpMenu = FindTopLevelSubmenu(@"Help");
		ASSERT_NE(helpMenu, nil);
		RefreshMenu(helpMenu);
		EXPECT_EQ(FindItemIndex(helpMenu, @"About Shalltear"), -1);

		u32 contributedClicks = 0;
		int ownerToken = 0;
		EditorMenus::MenuItemDesc contributed;
		contributed.label = "Custom Script Action";
		contributed.onSelect = [&contributedClicks, context](UI::Context& given) {
			contributedClicks += (&given == context) ? 1u : 100u;
		};
		ASSERT_TRUE(EditorMenus::Register("Scripting", std::move(contributed), &ownerToken));

		NSMenu* scriptingMenu = FindTopLevelSubmenu(@"Scripting");
		ASSERT_NE(scriptingMenu, nil);
		RefreshMenu(scriptingMenu);
		const NSInteger customIndex = FindItemIndex(scriptingMenu, @"Custom Script Action");
		ASSERT_GE(customIndex, 0);
		[scriptingMenu performActionForItemAtIndex:customIndex];
		EXPECT_EQ(contributedClicks, 1u);

		NSMenu* appMenu = [[NSApp mainMenu] itemAtIndex:0].submenu;
		ASSERT_NE(appMenu, nil);
		const NSInteger aboutIndex = FindItemIndex(appMenu, @"About Shalltear");
		ASSERT_GE(aboutIndex, 0);
		[appMenu performActionForItemAtIndex:aboutIndex];
		context->Update();
		EXPECT_EQ(context->GetOpenPopupCount(), 1u);

		const NSInteger restartIndex = FindItemIndex(appMenu, @"Restart Editor");
		const NSInteger quitIndex = FindItemIndex(appMenu, @"Quit Shalltear");
		ASSERT_GE(restartIndex, 0);
		ASSERT_GE(quitIndex, 0);
		[appMenu performActionForItemAtIndex:restartIndex];
		[appMenu performActionForItemAtIndex:quitIndex];
		EXPECT_EQ(restartCount, 1u);
		EXPECT_EQ(quitCount, 1u);

		EXPECT_EQ(EditorMenus::UnregisterOwnedBy(&ownerToken), 1u);
		shell.Terminate();
		EXPECT_FALSE(shell.HasNativeMenuBar());
		EXPECT_EQ([NSApp mainMenu].numberOfItems, 1);

		PanelManager::Terminate();
		EditorSelection::Terminate();
		EditorSceneOps::Terminate();
		EditorConsole::Terminate();
		UISystem::SetContextInitializer(nullptr);
		EditorIcons::Shutdown();
		EditorFonts::Shutdown();
		UISystem::Terminate();
		RenderSystem::Terminate();
		WindowSystem::Terminate();
		SceneSystem::Terminate();
		AssetDatabase::Terminate();
		LogManager::Terminate();
		JobSystem::Terminate();
		FileSystem::Unmount("engine");
	}
}
