#include "Platform/NativeMenuBar.h"

#include "Shalltear/Core/Memory.h"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>

#include <cctype>
#include <span>
#include <string_view>
#include <utility>

@interface ShalltearNativeMenuHandler : NSObject <NSMenuDelegate>
- (void)invokeAbout:(id)sender;
- (void)invokeRestart:(id)sender;
- (void)invokeQuit:(id)sender;
- (void)invokeMenuItem:(id)sender;
@end

namespace Shalltear::EditorPlatform {

	namespace {

		struct MenuSlot {
			NSMenu* menu = nil;
			std::function<void(Vector<UI::Widgets::MenuItem>&)> fill;
			Vector<std::function<void()>> actions{GetMemoryResource(MemTag::Editor)};
		};

		struct MenuBarState {
			std::function<void()> onAbout;
			std::function<void()> onRequestRestart;
			std::function<void()> onRequestQuit;
			Vector<MenuSlot> slots{GetMemoryResource(MemTag::Editor)};
		};

		struct ParsedShortcut {
			NSString* keyEquivalent = @"";
			NSEventModifierFlags modifierMask = 0;
		};

		MenuBarState* _menuState = nullptr;
		ShalltearNativeMenuHandler* _menuHandler = nil;
		KeyMod _activeMenuModifiers = KeyMod::None;

		class ScopedMenuModifiers {
		public:
			explicit ScopedMenuModifiers(KeyMod mods) : _previous(_activeMenuModifiers) {
				_activeMenuModifiers = mods;
			}
			~ScopedMenuModifiers() {
				_activeMenuModifiers = _previous;
			}

			ScopedMenuModifiers(const ScopedMenuModifiers&) = delete;
			ScopedMenuModifiers& operator=(const ScopedMenuModifiers&) = delete;
		private:
			KeyMod _previous = KeyMod::None;
		};

		NSString* ToCocoaString(std::string_view text) {
			if (text.empty()) {
				return @"";
			}
			NSString* result = [[NSString alloc] initWithBytes:text.data()
														length:text.size()
													  encoding:NSUTF8StringEncoding];
			return result ? result : @"";
		}

		KeyMod ModifiersFromFlags(NSEventModifierFlags flags) {
			KeyMod mods = KeyMod::None;
			if ((flags & NSEventModifierFlagShift) != 0) {
				mods = mods | KeyMod::Shift;
			}
			if ((flags & NSEventModifierFlagControl) != 0) {
				mods = mods | KeyMod::Ctrl;
			}
			if ((flags & NSEventModifierFlagOption) != 0) {
				mods = mods | KeyMod::Alt;
			}
			if ((flags & NSEventModifierFlagCommand) != 0) {
				mods = mods | KeyMod::Super;
			}
			return mods;
		}

		KeyMod CurrentEventModifiers() {
			NSEvent* current = [NSApp currentEvent];
			NSEventModifierFlags flags = [NSEvent modifierFlags];
			if (current) {
				flags |= current.modifierFlags;
			}
			return ModifiersFromFlags(flags);
		}

		std::string_view TrimAscii(std::string_view text) {
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
				text.remove_prefix(1);
			}
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
				text.remove_suffix(1);
			}
			return text;
		}

		bool EqualsIgnoreCase(std::string_view a, std::string_view b) {
			if (a.size() != b.size()) {
				return false;
			}
			for (size_t i = 0; i < a.size(); ++i) {
				const int ca = std::tolower(static_cast<unsigned char>(a[i]));
				const int cb = std::tolower(static_cast<unsigned char>(b[i]));
				if (ca != cb) {
					return false;
				}
			}
			return true;
		}

		NSString* SingleUnicodeChar(unichar ch) {
			return [NSString stringWithCharacters:&ch length:1];
		}

		NSString* ParseKeyToken(std::string_view token) {
			if (token.empty()) {
				return @"";
			}
			if (token.size() == 1) {
				const unsigned char byte = static_cast<unsigned char>(token[0]);
				if (byte >= 0x20u && byte < 0x7Fu) {
					const unichar lower = static_cast<unichar>(std::tolower(byte));
					return SingleUnicodeChar(lower);
				}
				return @"";
			}
			if ((token[0] == 'F' || token[0] == 'f') && token.size() <= 3) {
				u32 number = 0;
				bool valid = true;
				for (size_t i = 1; i < token.size(); ++i) {
					if (token[i] < '0' || token[i] > '9') {
						valid = false;
						break;
					}
					number = number * 10u + static_cast<u32>(token[i] - '0');
				}
				if (valid && number >= 1u && number <= 12u) {
					return SingleUnicodeChar(static_cast<unichar>(NSF1FunctionKey + (number - 1u)));
				}
			}
			if (EqualsIgnoreCase(token, "Del") || EqualsIgnoreCase(token, "Delete")) {
				return SingleUnicodeChar(NSDeleteFunctionKey);
			}
			if (EqualsIgnoreCase(token, "Backspace")) {
				return SingleUnicodeChar(NSBackspaceCharacter);
			}
			if (EqualsIgnoreCase(token, "Tab")) {
				return @"\t";
			}
			if (EqualsIgnoreCase(token, "Enter") || EqualsIgnoreCase(token, "Return")) {
				return @"\r";
			}
			if (EqualsIgnoreCase(token, "Esc") || EqualsIgnoreCase(token, "Escape")) {
				return SingleUnicodeChar(0x001Bu);
			}
			if (EqualsIgnoreCase(token, "Space")) {
				return @" ";
			}
			if (EqualsIgnoreCase(token, "Up")) {
				return SingleUnicodeChar(NSUpArrowFunctionKey);
			}
			if (EqualsIgnoreCase(token, "Down")) {
				return SingleUnicodeChar(NSDownArrowFunctionKey);
			}
			if (EqualsIgnoreCase(token, "Left")) {
				return SingleUnicodeChar(NSLeftArrowFunctionKey);
			}
			if (EqualsIgnoreCase(token, "Right")) {
				return SingleUnicodeChar(NSRightArrowFunctionKey);
			}
			if (EqualsIgnoreCase(token, "Home")) {
				return SingleUnicodeChar(NSHomeFunctionKey);
			}
			if (EqualsIgnoreCase(token, "End")) {
				return SingleUnicodeChar(NSEndFunctionKey);
			}
			if (EqualsIgnoreCase(token, "PageUp")) {
				return SingleUnicodeChar(NSPageUpFunctionKey);
			}
			if (EqualsIgnoreCase(token, "PageDown")) {
				return SingleUnicodeChar(NSPageDownFunctionKey);
			}
			return @"";
		}

		ParsedShortcut ParseShortcut(std::string_view shortcut) {
			shortcut = TrimAscii(shortcut);
			if (shortcut.empty()) {
				return {};
			}

			Vector<std::string_view> tokens{GetMemoryResource(MemTag::Editor)};
			size_t cursor = 0;
			while (cursor < shortcut.size()) {
				const size_t plus = shortcut.find('+', cursor);
				if (plus == std::string_view::npos) {
					const std::string_view part = TrimAscii(shortcut.substr(cursor));
					if (!part.empty()) {
						tokens.push_back(part);
					}
					break;
				}
				if (plus == shortcut.size() - 1) {
					if (plus > cursor) {
						const std::string_view part = TrimAscii(shortcut.substr(cursor, plus - cursor));
						if (!part.empty()) {
							tokens.push_back(part);
						}
					}
					tokens.push_back("+");
					break;
				}
				const std::string_view part = TrimAscii(shortcut.substr(cursor, plus - cursor));
				if (!part.empty()) {
					tokens.push_back(part);
				}
				cursor = plus + 1;
			}

			if (tokens.empty()) {
				return {};
			}

			NSString* keyEquivalent = ParseKeyToken(tokens.back());
			if (keyEquivalent.length == 0) {
				return {};
			}

			bool hasCtrl = false;
			bool hasCmd = false;
			bool hasShift = false;
			bool hasAlt = false;
			for (size_t i = 0; i + 1 < tokens.size(); ++i) {
				const std::string_view mod = tokens[i];
				if (EqualsIgnoreCase(mod, "Ctrl") || EqualsIgnoreCase(mod, "Control")) {
					hasCtrl = true;
				} else if (EqualsIgnoreCase(mod, "Cmd") || EqualsIgnoreCase(mod, "Command") ||
						   EqualsIgnoreCase(mod, "Super") || EqualsIgnoreCase(mod, "Win") ||
						   EqualsIgnoreCase(mod, "Meta")) {
					hasCmd = true;
				} else if (EqualsIgnoreCase(mod, "Shift")) {
					hasShift = true;
				} else if (EqualsIgnoreCase(mod, "Alt") || EqualsIgnoreCase(mod, "Option") ||
						   EqualsIgnoreCase(mod, "Opt")) {
					hasAlt = true;
				}
			}

			NSEventModifierFlags mask = 0;
			// EditorShortcuts binds Command for every Ctrl shortcut on macOS
			if (hasCmd) {
				mask |= NSEventModifierFlagCommand;
				if (hasCtrl) {
					mask |= NSEventModifierFlagControl;
				}
			} else if (hasCtrl) {
				mask |= NSEventModifierFlagCommand;
			}
			if (hasShift) {
				mask |= NSEventModifierFlagShift;
			}
			if (hasAlt) {
				mask |= NSEventModifierFlagOption;
			}

			return {keyEquivalent, mask};
		}

		void DetachDelegates(NSMenu* menu) {
			if (!menu) {
				return;
			}
			[menu setDelegate:nil];
			for (NSMenuItem* item in menu.itemArray) {
				if (item.submenu) {
					DetachDelegates(item.submenu);
				}
			}
		}

		void PopulateMenu(NSMenu* menu, std::span<const UI::Widgets::MenuItem> items, u32 slotIndex,
						  Vector<std::function<void()>>& actions, ShalltearNativeMenuHandler* handler) {
			for (const UI::Widgets::MenuItem& item : items) {
				if (item.separatorBefore && menu.numberOfItems > 0 && !menu.itemArray.lastObject.isSeparatorItem) {
					[menu addItem:[NSMenuItem separatorItem]];
				}
				NSString* title = ToCocoaString(item.label);
				if (!item.children.empty()) {
					NSMenuItem* parentItem = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
					[parentItem setEnabled:item.enabled ? YES : NO];
					NSMenu* childMenu = [[NSMenu alloc] initWithTitle:title];
					[childMenu setAutoenablesItems:NO];
					[childMenu setDelegate:handler];
					PopulateMenu(childMenu, {item.children.data(), item.children.size()}, slotIndex, actions, handler);
					[parentItem setSubmenu:childMenu];
					[menu addItem:parentItem];
					continue;
				}

				const ParsedShortcut shortcut = ParseShortcut(item.shortcut);
				const bool hasAction = static_cast<bool>(item.onSelect);
				NSMenuItem* menuItem = [[NSMenuItem alloc] initWithTitle:title
																  action:(hasAction ? @selector(invokeMenuItem:) : nil)
																		 keyEquivalent:shortcut.keyEquivalent];
				if (shortcut.keyEquivalent.length > 0) {
					[menuItem setKeyEquivalentModifierMask:shortcut.modifierMask];
				}
				[menuItem setEnabled:(item.enabled && hasAction) ? YES : NO];
				[menuItem setState:(item.checked ? NSControlStateValueOn : NSControlStateValueOff)];
				if (hasAction) {
					const u32 actionIndex = static_cast<u32>(actions.size());
					actions.push_back(item.onSelect);
					const u64 packed = (static_cast<u64>(slotIndex) << 32) | static_cast<u64>(actionIndex);
					[menuItem setTarget:handler];
					[menuItem setRepresentedObject:@(packed)];
				}
				[menu addItem:menuItem];
			}
		}

		void RebuildTopLevelMenu(NSMenu* menu) {
			if (!_menuState || !_menuHandler || !menu) {
				return;
			}
			for (u32 slotIndex = 0; slotIndex < static_cast<u32>(_menuState->slots.size()); ++slotIndex) {
				MenuSlot& slot = _menuState->slots[slotIndex];
				if (slot.menu != menu) {
					continue;
				}
				for (NSMenuItem* existing in menu.itemArray) {
					if (existing.submenu) {
						DetachDelegates(existing.submenu);
					}
				}
				[menu removeAllItems];
				slot.actions.clear();
				if (!slot.fill) {
					return;
				}
				Vector<UI::Widgets::MenuItem> items{GetMemoryResource(MemTag::Editor)};
				slot.fill(items);
				PopulateMenu(menu, {items.data(), items.size()}, slotIndex, slot.actions, _menuHandler);
				return;
			}
		}

		void InvokeSlotAction(u64 packed) {
			if (!_menuState) {
				return;
			}
			const u32 slotIndex = static_cast<u32>(packed >> 32);
			const u32 actionIndex = static_cast<u32>(packed & 0xFFFFFFFFu);
			if (slotIndex >= static_cast<u32>(_menuState->slots.size())) {
				return;
			}
			MenuSlot& slot = _menuState->slots[slotIndex];
			if (actionIndex >= static_cast<u32>(slot.actions.size())) {
				return;
			}
			std::function<void()> callback = slot.actions[actionIndex];
			if (!callback) {
				return;
			}
			const ScopedMenuModifiers guard(CurrentEventModifiers());
			callback();
		}

		void InvokeAppCallback(const std::function<void()>& callback) {
			if (!callback) {
				return;
			}
			std::function<void()> copy = callback;
			const ScopedMenuModifiers guard(CurrentEventModifiers());
			copy();
		}

		void InstallMinimalDefaultMenu(NSApplication* app) {
			if (!app) {
				return;
			}
			[app setHelpMenu:nil];
			NSMenu* mainMenu = [[NSMenu alloc] init];
			NSMenuItem* appItem = [[NSMenuItem alloc] init];
			[mainMenu addItem:appItem];
			NSMenu* appMenu = [[NSMenu alloc] init];
			NSMenuItem* quitItem = [[NSMenuItem alloc] initWithTitle:@"Quit"
															  action:@selector(terminate:)
													   keyEquivalent:@"q"];
			[appMenu addItem:quitItem];
			[appItem setSubmenu:appMenu];
			[app setMainMenu:mainMenu];
		}

		void ResetState() {
			if (_menuState) {
				for (MenuSlot& slot : _menuState->slots) {
					DetachDelegates(slot.menu);
				}
				Delete(_menuState);
				_menuState = nullptr;
			}
			_menuHandler = nil;
		}

	} // anonymous namespace

	bool InstallNativeMenuBar(NativeMenuBarDesc desc) {
		@autoreleasepool {
			NSApplication* app = [NSApplication sharedApplication];
			if (!app) {
				return false;
			}

			ResetState();

			MenuBarState* state = New<MenuBarState>(MemTag::Editor);
			state->onAbout = std::move(desc.onAbout);
			state->onRequestRestart = std::move(desc.onRequestRestart);
			state->onRequestQuit = std::move(desc.onRequestQuit);

			ShalltearNativeMenuHandler* handler = [[ShalltearNativeMenuHandler alloc] init];
			_menuState = state;
			_menuHandler = handler;

			NSMenu* mainMenu = [[NSMenu alloc] initWithTitle:@"MainMenu"];
			[mainMenu setAutoenablesItems:NO];

			const std::string_view appNameView = desc.appName.empty() ? std::string_view("Shalltear") : std::string_view(desc.appName);
			NSString* appName = ToCocoaString(appNameView);

			NSMenuItem* appTopItem = [[NSMenuItem alloc] initWithTitle:appName action:nil keyEquivalent:@""];
			NSMenu* appMenu = [[NSMenu alloc] initWithTitle:appName];
			[appMenu setAutoenablesItems:NO];

			bool addedTopSection = false;
			if (state->onAbout) {
				NSMenuItem* aboutItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithFormat:@"About %@", appName]
																   action:@selector(invokeAbout:)
															keyEquivalent:@""];
				[aboutItem setTarget:handler];
				[appMenu addItem:aboutItem];
				addedTopSection = true;
			}
			if (state->onRequestRestart) {
				if (addedTopSection) {
					[appMenu addItem:[NSMenuItem separatorItem]];
				}
				NSMenuItem* restartItem = [[NSMenuItem alloc] initWithTitle:@"Restart Editor"
																	 action:@selector(invokeRestart:)
															  keyEquivalent:@""];
				[restartItem setTarget:handler];
				[appMenu addItem:restartItem];
				addedTopSection = true;
			}
			if (addedTopSection) {
				[appMenu addItem:[NSMenuItem separatorItem]];
			}

			NSMenuItem* hideItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithFormat:@"Hide %@", appName]
															  action:@selector(hide:)
													   keyEquivalent:@"h"];
			[hideItem setTarget:app];
			[appMenu addItem:hideItem];

			NSMenuItem* hideOthersItem = [[NSMenuItem alloc] initWithTitle:@"Hide Others"
																	action:@selector(hideOtherApplications:)
															 keyEquivalent:@"h"];
			[hideOthersItem setKeyEquivalentModifierMask:(NSEventModifierFlagCommand | NSEventModifierFlagOption)];
			[hideOthersItem setTarget:app];
			[appMenu addItem:hideOthersItem];

			NSMenuItem* showAllItem = [[NSMenuItem alloc] initWithTitle:@"Show All"
																 action:@selector(unhideAllApplications:)
														  keyEquivalent:@""];
			[showAllItem setTarget:app];
			[appMenu addItem:showAllItem];

			[appMenu addItem:[NSMenuItem separatorItem]];

			NSMenuItem* quitItem = [[NSMenuItem alloc] initWithTitle:[NSString stringWithFormat:@"Quit %@", appName]
															  action:@selector(invokeQuit:)
													   keyEquivalent:@"q"];
			[quitItem setTarget:handler];
			[appMenu addItem:quitItem];

			[appTopItem setSubmenu:appMenu];
			[mainMenu addItem:appTopItem];

			NSMenu* helpMenu = nil;
			state->slots.reserve(desc.menus.size());
			for (UI::Widgets::MenuBarItemDesc& menuDesc : desc.menus) {
				NSString* title = ToCocoaString(menuDesc.label);
				NSMenuItem* topItem = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
				NSMenu* submenu = [[NSMenu alloc] initWithTitle:title];
				[submenu setAutoenablesItems:NO];
				[submenu setDelegate:handler];
				[topItem setSubmenu:submenu];
				[mainMenu addItem:topItem];

				if (menuDesc.label == "Help") {
					helpMenu = submenu;
				}
				state->slots.push_back({submenu, std::move(menuDesc.fill), Vector<std::function<void()>>{GetMemoryResource(MemTag::Editor)}});
			}

			[app setMainMenu:mainMenu];
			[app setHelpMenu:helpMenu];
			return true;
		}
	}

	void ClearNativeMenuBar() {
		@autoreleasepool {
			ResetState();
			InstallMinimalDefaultMenu(NSApp);
		}
	}

	KeyMod GetNativeMenuModifiers() {
		return _activeMenuModifiers;
	}

} // namespace Shalltear::EditorPlatform

@implementation ShalltearNativeMenuHandler

- (void)menuNeedsUpdate:(NSMenu*)menu {
	@autoreleasepool {
		Shalltear::EditorPlatform::RebuildTopLevelMenu(menu);
	}
}

- (BOOL)menuHasKeyEquivalent:(NSMenu*)menu
					forEvent:(NSEvent*)event
					  target:(_Nullable id* _Nonnull)target
					  action:(_Nullable SEL* _Nonnull)action {
	(void)menu;
	(void)event;
	// EditorShortcuts owns keyboard routing; avoid rebuilding menus on every keypress or double-firing
	if (target) {
		*target = nil;
	}
	if (action) {
		*action = nil;
	}
	return NO;
}

- (void)invokeAbout:(id)sender {
	(void)sender;
	@autoreleasepool {
		if (Shalltear::EditorPlatform::_menuState) {
			Shalltear::EditorPlatform::InvokeAppCallback(Shalltear::EditorPlatform::_menuState->onAbout);
		}
	}
}

- (void)invokeRestart:(id)sender {
	(void)sender;
	@autoreleasepool {
		if (Shalltear::EditorPlatform::_menuState) {
			Shalltear::EditorPlatform::InvokeAppCallback(Shalltear::EditorPlatform::_menuState->onRequestRestart);
		}
	}
}

- (void)invokeQuit:(id)sender {
	(void)sender;
	@autoreleasepool {
		if (Shalltear::EditorPlatform::_menuState && Shalltear::EditorPlatform::_menuState->onRequestQuit) {
			Shalltear::EditorPlatform::InvokeAppCallback(Shalltear::EditorPlatform::_menuState->onRequestQuit);
			return;
		}
		[NSApp terminate:nil];
	}
}

- (void)invokeMenuItem:(id)sender {
	@autoreleasepool {
		if (![sender isKindOfClass:[NSMenuItem class]]) {
			return;
		}
		id represented = [(NSMenuItem*)sender representedObject];
		if (![represented isKindOfClass:[NSNumber class]]) {
			return;
		}
		Shalltear::EditorPlatform::InvokeSlotAction([(NSNumber*)represented unsignedLongLongValue]);
	}
}

@end
