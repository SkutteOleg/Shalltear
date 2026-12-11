if(NOT SHALLTEAR_ANDROID_ABI)
	if(DEFINED ENV{SHALLTEAR_ANDROID_ABI})
		set(SHALLTEAR_ANDROID_ABI "$ENV{SHALLTEAR_ANDROID_ABI}")
	else()
		set(SHALLTEAR_ANDROID_ABI arm64-v8a)
	endif()
endif()
set(SHALLTEAR_ANDROID_ABI "${SHALLTEAR_ANDROID_ABI}" CACHE STRING "Android ABI (arm64-v8a or x86_64)")

if(NOT SHALLTEAR_ANDROID_TOOLS)
	if(DEFINED ENV{SHALLTEAR_ANDROID_TOOLS})
		set(SHALLTEAR_ANDROID_TOOLS "$ENV{SHALLTEAR_ANDROID_TOOLS}")
	else()
		get_filename_component(SHALLTEAR_ANDROID_TOOLS "${CMAKE_CURRENT_LIST_DIR}/../../External/Prebuilt/android" ABSOLUTE)
	endif()
endif()
set(SHALLTEAR_ANDROID_TOOLS "${SHALLTEAR_ANDROID_TOOLS}" CACHE PATH "Android tools at the required versions (sysroot + target pack)")
set(SHALLTEAR_ANDROID_NDK "${SHALLTEAR_ANDROID_NDK}" CACHE PATH "Android NDK at the required version (default: SHALLTEAR_ANDROID_TOOLS/ndk/<version>)")
# loaded by try_compile projects too (without cache)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES SHALLTEAR_ANDROID_ABI SHALLTEAR_ANDROID_TOOLS SHALLTEAR_ANDROID_NDK)

if(SHALLTEAR_ANDROID_ABI STREQUAL "arm64-v8a")
	set(slt_processor aarch64)
elseif(SHALLTEAR_ANDROID_ABI STREQUAL "x86_64")
	set(slt_processor x86_64)
else()
	message(FATAL_ERROR "Shalltear: SHALLTEAR_ANDROID_ABI is '${SHALLTEAR_ANDROID_ABI}'. Use arm64-v8a or x86_64.")
endif()

file(READ "${CMAKE_CURRENT_LIST_DIR}/AndroidVersions.json" slt_versions)
string(JSON slt_minAPI GET "${slt_versions}" minAPI)
string(JSON slt_ndkVersion GET "${slt_versions}" ndk version)
set(SHALLTEAR_ANDROID_TRIPLE ${slt_processor}-linux-android${slt_minAPI})

if(CMAKE_HOST_WIN32)
	set(slt_hostTag windows-x86_64)
	set(slt_exe ".exe")
elseif(CMAKE_HOST_APPLE)
	set(slt_hostTag darwin-x86_64)
	set(slt_exe "")
else()
	set(slt_hostTag linux-x86_64)
	set(slt_exe "")
endif()
if(SHALLTEAR_ANDROID_NDK)
	set(slt_ndk "${SHALLTEAR_ANDROID_NDK}")
else()
	set(slt_ndk "${SHALLTEAR_ANDROID_TOOLS}/ndk/${slt_ndkVersion}")
endif()
set(slt_sysroot "${slt_ndk}/toolchains/llvm/prebuilt/${slt_hostTag}/sysroot")
set(SHALLTEAR_ANDROID_PACK "${SHALLTEAR_ANDROID_TOOLS}/pack/${SHALLTEAR_ANDROID_ABI}")

if(NOT EXISTS "${SHALLTEAR_ANDROID_PACK}/include/c++/v1/__config_site" OR NOT EXISTS "${slt_sysroot}/usr/include")
	message(FATAL_ERROR
		"Shalltear: the Android target pack was not found at ${SHALLTEAR_ANDROID_PACK}.\n"
		"  Fix: python Scripts/fetch_prebuilt.py --toolchain --android --accept-android-sdk-license")
endif()

set(CMAKE_SYSTEM_NAME Android)
# CMake's NDK logic skipped at version 1
set(CMAKE_SYSTEM_VERSION 1)
set(CMAKE_SYSTEM_PROCESSOR ${slt_processor})

if(NOT CMAKE_CXX_COMPILER)
	foreach(slt_toolchainCandidate
		"${CMAKE_CURRENT_LIST_DIR}/../../../../Toolchain/LLVM/bin"
		"${CMAKE_CURRENT_LIST_DIR}/../../../../../Toolchain/LLVM/bin"
		"${CMAKE_CURRENT_LIST_DIR}/../../../../../../Toolchain/LLVM/bin"
		"${CMAKE_CURRENT_LIST_DIR}/../../External/Prebuilt/llvm-mingw/bin")
		get_filename_component(slt_toolchainBin "${slt_toolchainCandidate}" ABSOLUTE)
		if(EXISTS "${slt_toolchainBin}/clang++${slt_exe}")
			set(CMAKE_CXX_COMPILER "${slt_toolchainBin}/clang++${slt_exe}")
			break()
		endif()
	endforeach()
	if(NOT CMAKE_CXX_COMPILER)
		set(CMAKE_CXX_COMPILER clang++)
	endif()
endif()
if(NOT CMAKE_C_COMPILER)
	get_filename_component(slt_compilerBin "${CMAKE_CXX_COMPILER}" DIRECTORY)
	if(slt_compilerBin AND EXISTS "${slt_compilerBin}/clang${slt_exe}")
		set(CMAKE_C_COMPILER "${slt_compilerBin}/clang${slt_exe}")
	else()
		set(CMAKE_C_COMPILER clang)
	endif()
endif()
if(CMAKE_GENERATOR MATCHES "Ninja" AND NOT CMAKE_MAKE_PROGRAM)
	foreach(slt_ninjaCandidate
		"${CMAKE_CURRENT_LIST_DIR}/../../../../Toolchain/Ninja/ninja${slt_exe}"
		"${CMAKE_CURRENT_LIST_DIR}/../../../../../Toolchain/Ninja/ninja${slt_exe}"
		"${CMAKE_CURRENT_LIST_DIR}/../../../../../../Toolchain/Ninja/ninja${slt_exe}"
		"${CMAKE_CURRENT_LIST_DIR}/../../External/Prebuilt/ninja/ninja${slt_exe}")
		get_filename_component(slt_ninja "${slt_ninjaCandidate}" ABSOLUTE)
		if(EXISTS "${slt_ninja}")
			set(CMAKE_MAKE_PROGRAM "${slt_ninja}" CACHE FILEPATH "")
			break()
		endif()
	endforeach()
endif()

set(CMAKE_C_COMPILER_TARGET ${SHALLTEAR_ANDROID_TRIPLE})
set(CMAKE_CXX_COMPILER_TARGET ${SHALLTEAR_ANDROID_TRIPLE})
set(CMAKE_SYSROOT "${slt_sysroot}")

# archives get linked into a shared library (player)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# host toolchain's libc++ headers (MinGW __config_site) searched 1st
set(CMAKE_CXX_FLAGS_INIT "-nostdinc++")
set(CMAKE_CXX_STANDARD_INCLUDE_DIRECTORIES "${SHALLTEAR_ANDROID_PACK}/include/c++/v1")

foreach(slt_kind EXE SHARED MODULE)
	set(CMAKE_${slt_kind}_LINKER_FLAGS_INIT
		"-fuse-ld=lld -nostdlib++ -Wl,-z,max-page-size=16384 -Wl,--no-undefined -Wl,--build-id=sha1")
endforeach()
set(CMAKE_CXX_STANDARD_LIBRARIES_INIT "\"${SHALLTEAR_ANDROID_PACK}/lib/libc++.a\"")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
