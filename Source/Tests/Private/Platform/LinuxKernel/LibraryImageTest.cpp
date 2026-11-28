#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TestPlatform.h"

#include "Platform/LinuxKernel/KernelTestPlatform.h"

#include "Platform/LinuxKernel/LinuxImages.h"

#include <filesystem>

#include <dlfcn.h>

using namespace Shalltear;

TEST(LibraryImageTest, SecondOpenFindsTheSameImage) {
	const str path = "./ShalltearSampleModule" SLT_TEST_DLL_SUFFIX;
	if (!std::filesystem::exists(path)) {
		GTEST_SKIP() << path << " not found";
	}
	void* first = ::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
	ASSERT_NE(first, nullptr) << ::dlerror();
	void* second = ::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
	ASSERT_NE(second, nullptr) << ::dlerror();

	void* image = Platform::GetImageOfHandle(first, path);
	ASSERT_NE(image, nullptr);
	EXPECT_EQ(Platform::GetImageOfHandle(second, path), image);
	void* entry = ::dlsym(first, "SampleModuleGetTypeCount");
	ASSERT_NE(entry, nullptr);
	EXPECT_EQ(TestPlatform::ImageOf(entry), image);
	EXPECT_NE(TestPlatform::ImageOf(reinterpret_cast<const void*>(&TestPlatform::ImageOf)), image);

	::dlclose(second);
	::dlclose(first);
}

TEST(LibraryImageTest, OpenByNameFindsTheImage) {
	const char* name = TestPlatform::Kernel::SystemLibraryName();
	void* handle = ::dlopen(name, RTLD_NOW | RTLD_NOLOAD);
	ASSERT_NE(handle, nullptr) << ::dlerror();

	void* image = Platform::GetImageOfHandle(handle, name);
	EXPECT_NE(image, nullptr);
	EXPECT_EQ(image, TestPlatform::GetSystemImage());
	EXPECT_EQ(image, TestPlatform::ImageOf(::dlsym(handle, "getpid")));

	::dlclose(handle);
}

#endif
