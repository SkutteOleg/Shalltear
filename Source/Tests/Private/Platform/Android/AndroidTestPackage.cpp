#include "TestsPCH.h"

#include "TestHelperProcess.h"

#include "Shalltear/Core/FileSystem.h"

#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>

#include <android/log.h>
#include <stdlib.h>
#include <unistd.h>

namespace {

	void ForwardLines(int descriptor) {
		std::string pending;
		char chunk[4096];
		for (;;) {
			const ssize_t count = ::read(descriptor, chunk, sizeof(chunk));
			if (count <= 0) {
				break;
			}
			pending.append(chunk, static_cast<size_t>(count));
			for (size_t end = pending.find('\n'); end != std::string::npos; end = pending.find('\n')) {
				::__android_log_write(ANDROID_LOG_INFO, "ShalltearTests", pending.substr(0, end).c_str());
				pending.erase(0, end + 1);
			}
		}
		if (!pending.empty()) {
			::__android_log_write(ANDROID_LOG_INFO, "ShalltearTests", pending.c_str());
		}
		::close(descriptor);
	}

} // namespace

extern "C" int ShalltearPlayerMain(int argc, char** argv) {
	const std::string files = Shalltear::FileSystem::GetUserDataDirectory().ToString();
	if (!files.empty()) {
		std::error_code error;
		std::filesystem::create_directories(files + "/tmp", error);
		::setenv("TMPDIR", (files + "/tmp").c_str(), 1);
		if (std::filesystem::is_directory(files + "/checkout", error)) {
			std::filesystem::current_path(files + "/checkout", error);
		}
	}
	int ends[2];
	if (::pipe(ends) != 0) {
		return Shalltear::TestHelpers::RunTestBinary(argc, argv);
	}
	std::fflush(stdout);
	std::fflush(stderr);
	const int savedOut = ::dup(STDOUT_FILENO);
	const int savedError = ::dup(STDERR_FILENO);
	::dup2(ends[1], STDOUT_FILENO);
	::dup2(ends[1], STDERR_FILENO);
	::close(ends[1]);
	std::thread forwarder(ForwardLines, ends[0]);
	const int code = Shalltear::TestHelpers::RunTestBinary(argc, argv);
	std::fflush(stdout);
	std::fflush(stderr);
	::dup2(savedOut, STDOUT_FILENO);
	::dup2(savedError, STDERR_FILENO);
	::close(savedOut);
	::close(savedError);
	forwarder.join();
	return code;
}
