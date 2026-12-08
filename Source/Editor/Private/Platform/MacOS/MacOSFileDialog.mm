#include "Platform/EditorPlatform.h"

#include "Shalltear/Editor/EditorDialogs.h"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>

namespace Shalltear::EditorPlatform {

	bool RunOpenFileDialog(const EditorDialogs::FileDialogDesc& desc, Vector<str>& outPaths, str&) {
		void (^present)() = ^{
		  @autoreleasepool {
			  NSOpenPanel* panel = [NSOpenPanel openPanel];
			  panel.canChooseFiles = YES;
			  panel.canChooseDirectories = NO;
			  panel.allowsMultipleSelection = desc.multiple ? YES : NO;
			  if (!desc.title.empty()) {
				  panel.title = [[NSString alloc] initWithBytes:desc.title.data()
														 length:desc.title.size()
													   encoding:NSUTF8StringEncoding];
			  }
			  if (!desc.physicalFolder.empty()) {
				  NSString* folder = [[NSString alloc] initWithBytes:desc.physicalFolder.data()
															  length:desc.physicalFolder.size()
															encoding:NSUTF8StringEncoding];
				  if (folder) {
					  panel.directoryURL = [NSURL fileURLWithPath:folder isDirectory:YES];
				  }
			  }
			  if ([panel runModal] == NSModalResponseOK) {
				  for (NSURL* url in panel.URLs) {
					  if (url.path) {
						  outPaths.emplace_back(url.path.UTF8String);
					  }
				  }
			  }
		  }
		};

		if ([NSThread isMainThread]) {
			present();
		} else {
			dispatch_sync(dispatch_get_main_queue(), present);
		}
		return true;
	}

} // namespace Shalltear::EditorPlatform
