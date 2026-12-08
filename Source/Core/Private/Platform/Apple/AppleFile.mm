#include "Platform/NativeFile.h"

#include "Shalltear/Core/Log.h"

#include <TargetConditionals.h>

#if !TARGET_OS_IPHONE
#import <CoreServices/CoreServices.h>
#endif

#include <cstring>
#include <filesystem>
#include <mutex>

#include <sys/stat.h>

namespace Shalltear::Platform {

	u64 GetFileCreationTimeUnix(const str& utf8Path) {
		struct stat status{};
		if (::stat(utf8Path.c_str(), &status) != 0) {
			return 0;
		}
		const timespec& stamp = status.st_birthtimespec.tv_sec > 0 ? status.st_birthtimespec : status.st_mtimespec;
		return stamp.tv_sec > 0 ? static_cast<u64>(stamp.tv_sec) : 0;
	}

#if !TARGET_OS_IPHONE

	struct DirectoryWatcher {
		Path directory;
		str requestedPrefix;
		str canonicalPrefix;
		FileWatcher::Callback onEvent;
		FSEventStreamRef stream = nullptr;
		dispatch_queue_t queue = nullptr;

		DirectoryWatcher(const Path& dir, FileWatcher::Callback cb) : directory(dir), onEvent(std::move(cb)) {
			requestedPrefix = directory.ToString();
			while (requestedPrefix.size() > 1 && requestedPrefix.back() == '/') {
				requestedPrefix.pop_back();
			}

			std::error_code ec;
			const std::filesystem::path resolved = std::filesystem::weakly_canonical(std::filesystem::path(requestedPrefix), ec);
			canonicalPrefix = ec ? requestedPrefix : resolved.generic_string();
			while (canonicalPrefix.size() > 1 && canonicalPrefix.back() == '/') {
				canonicalPrefix.pop_back();
			}

			CFStringRef pathRef = CFStringCreateWithBytes(
				kCFAllocatorDefault,
				reinterpret_cast<const UInt8*>(canonicalPrefix.data()),
				static_cast<CFIndex>(canonicalPrefix.size()),
				kCFStringEncodingUTF8,
				false);
			if (!pathRef) {
				return;
			}
			CFArrayRef paths = CFArrayCreate(kCFAllocatorDefault, reinterpret_cast<const void**>(&pathRef), 1, &kCFTypeArrayCallBacks);
			CFRelease(pathRef);
			if (!paths) {
				return;
			}

			FSEventStreamContext context{};
			context.info = this;

			constexpr FSEventStreamCreateFlags FLAGS =
				kFSEventStreamCreateFlagFileEvents | kFSEventStreamCreateFlagNoDefer | kFSEventStreamCreateFlagIgnoreSelf;
			// note: keep IgnoreSelf OFF because tests modify files from the same process
			constexpr FSEventStreamCreateFlags ACTIVE_FLAGS = FLAGS & ~kFSEventStreamCreateFlagIgnoreSelf;

			stream = FSEventStreamCreate(
				kCFAllocatorDefault,
				&DirectoryWatcher::OnEvents,
				&context,
				paths,
				kFSEventStreamEventIdSinceNow,
				0.02,
				ACTIVE_FLAGS);
			CFRelease(paths);

			if (!stream) {
				SLT_LOG_WARN("FileSystem", "FileWatcher: FSEventStreamCreate failed for {}", requestedPrefix);
				return;
			}

			queue = dispatch_queue_create("shalltear.filewatcher", DISPATCH_QUEUE_SERIAL);
			FSEventStreamSetDispatchQueue(stream, queue);
			if (!FSEventStreamStart(stream)) {
				SLT_LOG_WARN("FileSystem", "FileWatcher: FSEventStreamStart failed for {}", requestedPrefix);
				FSEventStreamInvalidate(stream);
				FSEventStreamRelease(stream);
				stream = nullptr;
			}
		}

		~DirectoryWatcher() {
			if (stream) {
				FSEventStreamStop(stream);
				FSEventStreamInvalidate(stream);
				FSEventStreamRelease(stream);
				stream = nullptr;
			}
			if (queue) {
				// drain any callback already in flight before freeing this watcher
				dispatch_sync(queue, ^{});
				queue = nullptr;
			}
		}

		str RemapPath(const char* rawPath) const {
			if (!rawPath) {
				return {};
			}
			std::string_view view(rawPath);
			if (view == canonicalPrefix) {
				return requestedPrefix;
			}
			if (view.starts_with(canonicalPrefix) && view.size() > canonicalPrefix.size() && view[canonicalPrefix.size()] == '/') {
				return requestedPrefix + str(view.substr(canonicalPrefix.size()));
			}
			return str(view);
		}

		void Emit(const str& fullPath, FileAction action) const {
			if (onEvent && !fullPath.empty()) {
				onEvent(Path(fullPath), action);
			}
		}

		static void OnEvents(ConstFSEventStreamRef, void* info, size_t count, void* eventPaths,
							 const FSEventStreamEventFlags eventFlags[], const FSEventStreamEventId[]) {
			auto* self = static_cast<DirectoryWatcher*>(info);
			auto* paths = static_cast<char**>(eventPaths);
			for (size_t i = 0; i < count; ++i) {
				const FSEventStreamEventFlags flags = eventFlags[i];
				if (flags & (kFSEventStreamEventFlagMustScanSubDirs | kFSEventStreamEventFlagUserDropped | kFSEventStreamEventFlagKernelDropped)) {
					SLT_LOG_WARN("FileSystem", "FileWatcher: notification overflow, events were dropped ({})", self->requestedPrefix);
					continue;
				}
				const str remapped = self->RemapPath(paths[i]);
				if (remapped == self->requestedPrefix) {
					continue;
				}

				std::error_code ec;
				const bool exists = std::filesystem::exists(std::filesystem::path(paths[i]), ec);

				if (flags & kFSEventStreamEventFlagItemRenamed) {
					self->Emit(remapped, FileAction::Renamed);
				} else if (flags & kFSEventStreamEventFlagItemRemoved) {
					self->Emit(remapped, exists ? FileAction::Modified : FileAction::Removed);
				} else if (flags & kFSEventStreamEventFlagItemCreated) {
					self->Emit(remapped, FileAction::Added);
				} else if (flags & (kFSEventStreamEventFlagItemModified | kFSEventStreamEventFlagItemInodeMetaMod |
									kFSEventStreamEventFlagItemChangeOwner | kFSEventStreamEventFlagItemXattrMod)) {
					self->Emit(remapped, FileAction::Modified);
				}
			}
		}
	};

	DirectoryWatcher* StartDirectoryWatcher(const Path& directory, FileWatcher::Callback callback) {
		return new DirectoryWatcher(directory, std::move(callback));
	}

	void StopDirectoryWatcher(DirectoryWatcher* watcher) {
		delete watcher;
	}

#else

	struct DirectoryWatcher {};

	DirectoryWatcher* StartDirectoryWatcher(const Path&, FileWatcher::Callback) {
		return nullptr;
	}

	void StopDirectoryWatcher(DirectoryWatcher* watcher) {
		delete watcher;
	}

#endif

} // namespace Shalltear::Platform
