#include "Platform/EditorPlatform.h"

#include "Shalltear/Editor/EditorDialogs.h"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <filesystem>
#include <string_view>
#include <system_error>

namespace Shalltear::EditorPlatform {

	namespace {

		str ResolveStartFolder(const str& input) {
			if (input.empty()) {
				return {};
			}
			std::error_code ec;
			std::filesystem::path p(input);
			if (std::filesystem::is_regular_file(p, ec)) {
				p = p.parent_path();
			}
			while (!p.empty() && !std::filesystem::is_directory(p, ec)) {
				std::filesystem::path parent = p.parent_path();
				if (parent == p) {
					return {};
				}
				p = std::move(parent);
			}
			return std::filesystem::is_directory(p, ec) ? str(p.generic_string()) : str{};
		}

	} // anonymous namespace

	bool RunOpenFileDialog(const EditorDialogs::FileDialogDesc& desc, Vector<str>& outPaths, str&) {
		const str startFolder = ResolveStartFolder(desc.physicalFolder);
		void (^present)() = ^{
		  @autoreleasepool {
			  NSOpenPanel* panel = [NSOpenPanel openPanel];
			  panel.canChooseFiles = desc.directories ? NO : YES;
			  panel.canChooseDirectories = desc.directories ? YES : NO;
			  panel.canCreateDirectories = desc.directories ? YES : NO;
			  panel.allowsMultipleSelection = desc.multiple ? YES : NO;
			  if (!desc.title.empty()) {
				  panel.title = [[NSString alloc] initWithBytes:desc.title.data()
														 length:desc.title.size()
													   encoding:NSUTF8StringEncoding];
			  }
			  if (!startFolder.empty()) {
				  NSString* folder = [[NSString alloc] initWithBytes:startFolder.data()
															  length:startFolder.size()
															encoding:NSUTF8StringEncoding];
				  if (folder) {
					  panel.directoryURL = [NSURL fileURLWithPath:folder isDirectory:YES];
				  }
			  }
			  if (!desc.directories && !desc.extensions.empty()) {
				  NSMutableArray<UTType*>* types = [NSMutableArray array];
				  for (const str& ext : desc.extensions) {
					  std::string_view clean = ext;
					  if (!clean.empty() && clean.front() == '.') {
						  clean.remove_prefix(1);
					  }
					  if (clean.empty()) {
						  continue;
					  }
					  NSString* nsExt = [[NSString alloc] initWithBytes:clean.data()
																 length:clean.size()
															   encoding:NSUTF8StringEncoding];
					  UTType* utType = nsExt ? [UTType typeWithFilenameExtension:nsExt] : nil;
					  if (utType) {
						  [types addObject:utType];
					  }
				  }
				  if (types.count > 0) {
					  panel.allowedContentTypes = types;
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
