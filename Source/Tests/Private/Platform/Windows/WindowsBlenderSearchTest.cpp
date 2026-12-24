#include "TestsPCH.h"

#if defined(SHALLTEAR_SHARED)

#include "BlendImport.h"
#include "TestPlatform.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	fs::path MakeRoot() {
		static std::atomic<u64> counter{0};
		const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
		const fs::path root = fs::temp_directory_path() / ("shalltear_blendwin_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
		fs::create_directories(root);
		return root;
	}

	void WriteStub(const fs::path& path) {
		fs::create_directories(path.parent_path());
		std::ofstream(path, std::ios::binary) << "x";
	}

} // anonymous namespace

TEST(WindowsBlenderSearchTest, NewestInstallFolderFirst) {
	const fs::path root = MakeRoot();
	for (const char* version : {"Blender 4.9", "Blender 5.0", "Blender 4.10"}) {
		WriteStub(root / "Program Files" / "Blender Foundation" / version / "blender.exe");
	}
	const str programFiles = TestPlatform::GetEnvironment("ProgramFiles");
	const str programFilesX86 = TestPlatform::GetEnvironment("ProgramFiles(x86)");
	TestPlatform::SetEnvironment("ProgramFiles", (root / "Program Files").string());
	TestPlatform::SetEnvironment("ProgramFiles(x86)", (root / "x86").string());
	Vector<str> candidates;
	BlendImport::AppendInstallLocations(candidates);
	TestPlatform::SetEnvironment("ProgramFiles", programFiles);
	TestPlatform::SetEnvironment("ProgramFiles(x86)", programFilesX86);

	const str prefix = root.generic_string();
	std::vector<str> ours;
	for (const str& candidate : candidates) {
		if (candidate.starts_with(prefix)) {
			ours.push_back(candidate.substr(prefix.size()));
		}
	}
	const std::vector<str> expected{"/Program Files/Blender Foundation/Blender 5.0/blender.exe",
									"/Program Files/Blender Foundation/Blender 4.10/blender.exe",
									"/Program Files/Blender Foundation/Blender 4.9/blender.exe",
									"/x86/Steam/steamapps/common/Blender/blender.exe"};
	EXPECT_EQ(ours, expected);
	std::error_code ec;
	fs::remove_all(root, ec);
}

#endif
