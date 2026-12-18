#include "TestsPCH.h"

#if defined(SHALLTEAR_SHARED)

#include "BlendImport.h"
#include "TestPlatform.h"

#include <vector>

using namespace Shalltear;

TEST(LinuxBlenderSearchTest, PathThenKnownInstalls) {
	const str home = TestPlatform::GetEnvironment("HOME");
	const str path = TestPlatform::GetEnvironment("PATH");
	TestPlatform::SetEnvironment("HOME", "/home/someone");
	TestPlatform::SetEnvironment("PATH", "/opt/first:/opt/second");
	Vector<str> candidates;
	BlendImport::AppendInstallLocations(candidates);
	TestPlatform::SetEnvironment("HOME", home);
	TestPlatform::SetEnvironment("PATH", path);

	const std::vector<str> found(candidates.begin(), candidates.end());
	const std::vector<str> expected{"/opt/first/blender",
									"/opt/second/blender",
									"/snap/bin/blender",
									"/var/lib/flatpak/exports/bin/org.blender.Blender",
									"/home/someone/.local/share/flatpak/exports/bin/org.blender.Blender",
									"/home/someone/.local/share/Steam/steamapps/common/Blender/blender",
									"/home/someone/.steam/steam/steamapps/common/Blender/blender"};
	EXPECT_EQ(found, expected);
}

#endif
