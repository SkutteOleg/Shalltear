set(SHALLTEAR_MACOS_TRIPLE arm64-apple-macos14.0)

if(NOT CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
	set(CMAKE_SYSTEM_NAME Darwin)
	set(CMAKE_SYSTEM_PROCESSOR arm64)
endif()
set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "macOS target architecture")
set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0" CACHE STRING "Minimum macOS deployment target")

find_program(SHALLTEAR_XCRUN NAMES xcrun PATHS /usr/bin NO_DEFAULT_PATH)
if(NOT SHALLTEAR_XCRUN)
	set(SHALLTEAR_XCRUN xcrun)
endif()

if(NOT SHALLTEAR_MACOS_SDK_PATH)
	execute_process(
		COMMAND "${SHALLTEAR_XCRUN}" --sdk macosx --show-sdk-path
		OUTPUT_VARIABLE SHALLTEAR_MACOS_SDK_PATH
		OUTPUT_STRIP_TRAILING_WHITESPACE
		ERROR_QUIET
		RESULT_VARIABLE slt_sdkResult)
	if(NOT slt_sdkResult EQUAL 0 OR NOT EXISTS "${SHALLTEAR_MACOS_SDK_PATH}")
		message(FATAL_ERROR
			"Shalltear: xcrun --sdk macosx --show-sdk-path failed.\n"
			"  Install Xcode and select it with xcode-select.")
	endif()
endif()
set(SHALLTEAR_MACOS_SDK_PATH "${SHALLTEAR_MACOS_SDK_PATH}" CACHE PATH "macOS SDK path")
set(CMAKE_OSX_SYSROOT "${SHALLTEAR_MACOS_SDK_PATH}" CACHE PATH "macOS sysroot")
# loaded by try_compile projects too (without cache)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES SHALLTEAR_MACOS_SDK_PATH)

if(NOT CMAKE_C_COMPILER)
	execute_process(
		COMMAND "${SHALLTEAR_XCRUN}" --sdk macosx --find clang
		OUTPUT_VARIABLE CMAKE_C_COMPILER
		OUTPUT_STRIP_TRAILING_WHITESPACE
		ERROR_QUIET)
	if(NOT CMAKE_C_COMPILER)
		set(CMAKE_C_COMPILER clang)
	endif()
endif()
if(NOT CMAKE_CXX_COMPILER)
	execute_process(
		COMMAND "${SHALLTEAR_XCRUN}" --sdk macosx --find clang++
		OUTPUT_VARIABLE CMAKE_CXX_COMPILER
		OUTPUT_STRIP_TRAILING_WHITESPACE
		ERROR_QUIET)
	if(NOT CMAKE_CXX_COMPILER)
		set(CMAKE_CXX_COMPILER clang++)
	endif()
endif()
if(NOT CMAKE_OBJCXX_COMPILER)
	set(CMAKE_OBJCXX_COMPILER "${CMAKE_CXX_COMPILER}")
endif()

if(CMAKE_GENERATOR MATCHES "Ninja" AND NOT CMAKE_MAKE_PROGRAM)
	foreach(slt_ninjaCandidate
		"${CMAKE_CURRENT_LIST_DIR}/../../../../Toolchain/Ninja/ninja"
		"${CMAKE_CURRENT_LIST_DIR}/../../../../../Toolchain/Ninja/ninja"
		"${CMAKE_CURRENT_LIST_DIR}/../../../../../../Toolchain/Ninja/ninja"
		"${CMAKE_CURRENT_LIST_DIR}/../../External/Prebuilt/ninja/ninja")
		get_filename_component(slt_ninja "${slt_ninjaCandidate}" ABSOLUTE)
		if(EXISTS "${slt_ninja}")
			set(CMAKE_MAKE_PROGRAM "${slt_ninja}" CACHE FILEPATH "")
			break()
		endif()
	endforeach()
endif()

set(CMAKE_C_COMPILER_TARGET ${SHALLTEAR_MACOS_TRIPLE})
set(CMAKE_CXX_COMPILER_TARGET ${SHALLTEAR_MACOS_TRIPLE})
set(CMAKE_OBJCXX_COMPILER_TARGET ${SHALLTEAR_MACOS_TRIPLE})

set(SHALLTEAR_MACOS_TOOLCHAIN ON CACHE INTERNAL "Configured with Shalltear macOS arm64 toolchain")

if(NOT DEFINED SHALLTEAR_RHI_BACKEND)
	set(SHALLTEAR_RHI_BACKEND Metal CACHE STRING "RHI backend: Vulkan, Metal or WebGPU")
endif()
