if(NOT SHALLTEAR_WEB_TOOLS)
	if(DEFINED ENV{SHALLTEAR_WEB_TOOLS})
		set(SHALLTEAR_WEB_TOOLS "$ENV{SHALLTEAR_WEB_TOOLS}")
	else()
		get_filename_component(SHALLTEAR_WEB_TOOLS "${CMAKE_CURRENT_LIST_DIR}/../../External/Prebuilt/web" ABSOLUTE)
	endif()
endif()
set(SHALLTEAR_WEB_TOOLS "${SHALLTEAR_WEB_TOOLS}" CACHE PATH "Web tools at WebVersions.json's versions")
# loaded by try_compile projects too (without cache)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES SHALLTEAR_WEB_TOOLS)

file(READ "${CMAKE_CURRENT_LIST_DIR}/WebVersions.json" slt_versions)
string(JSON slt_emscriptenVersion GET "${slt_versions}" emscripten version)
string(JSON slt_pythonVersion GET "${slt_versions}" python version)
string(JSON slt_dawnTag GET "${slt_versions}" dawn tag)

set(slt_emscripten "${SHALLTEAR_WEB_TOOLS}/emscripten/${slt_emscriptenVersion}/emscripten")
set(SHALLTEAR_WEB_BINDINGS "${SHALLTEAR_WEB_TOOLS}/emdawnwebgpu/${slt_dawnTag}")
set(slt_python "${SHALLTEAR_WEB_TOOLS}/python/${slt_pythonVersion}/python.exe")
if(NOT EXISTS "${slt_emscripten}/.emscripten" OR NOT EXISTS "${SHALLTEAR_WEB_BINDINGS}/emdawnwebgpu.port.py"
	OR (CMAKE_HOST_WIN32 AND NOT EXISTS "${slt_python}"))
	message(FATAL_ERROR
		"Shalltear: the Web tools were not found at ${SHALLTEAR_WEB_TOOLS}.\n"
		"  Fix: python Scripts/fetch_prebuilt.py --toolchain --web")
endif()

# configuration + Python of these tools (not a shell's emsdk or PATH)
set(slt_toolEnvironment "EM_CONFIG=${slt_emscripten}/.emscripten")
if(CMAKE_HOST_WIN32)
	list(APPEND slt_toolEnvironment "EMSDK_PYTHON=${slt_python}")
endif()
foreach(slt_variable IN LISTS slt_toolEnvironment)
	string(REGEX MATCH "^([^=]+)=(.*)$" slt_match "${slt_variable}")
	set(ENV{${CMAKE_MATCH_1}} "${CMAKE_MATCH_2}")
endforeach()
foreach(slt_language C CXX)
	set(CMAKE_${slt_language}_COMPILER_LAUNCHER "${CMAKE_COMMAND};-E;env;${slt_toolEnvironment}")
	set(CMAKE_${slt_language}_LINKER_LAUNCHER "${CMAKE_COMMAND};-E;env;${slt_toolEnvironment}")
endforeach()

set(EMSCRIPTEN_SYSTEM_PROCESSOR wasm32)
include("${slt_emscripten}/cmake/Modules/Platform/Emscripten.cmake")
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CMAKE_CURRENT_LIST_DIR}/WebRules.cmake")
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)

if(CMAKE_HOST_WIN32)
	set(slt_exe ".exe")
else()
	set(slt_exe "")
endif()

get_filename_component(slt_ninja "${CMAKE_CURRENT_LIST_DIR}/../../External/Prebuilt/ninja/ninja${slt_exe}" ABSOLUTE)
if(CMAKE_GENERATOR MATCHES "Ninja" AND NOT CMAKE_MAKE_PROGRAM AND EXISTS "${slt_ninja}")
	set(CMAKE_MAKE_PROGRAM "${slt_ninja}" CACHE FILEPATH "")
endif()

set(slt_codeFlags "-pthread -fwasm-exceptions -msimd128")
set(CMAKE_C_FLAGS_INIT "${slt_codeFlags}")
# C++ only (port refused in a C link)
# port always built -O2 (Debug asserts embed tool paths)
set(CMAKE_CXX_FLAGS_INIT
	"${slt_codeFlags} \"--use-port=${SHALLTEAR_WEB_BINDINGS}/emdawnwebgpu.port.py:cpp_bindings=false:opt_level=2\"")
# -sGROWABLE_ARRAYBUFFERS=2 not in Firefox 153
set(slt_growthWarning "-Wno-pthreads-mem-growth")
set(CMAKE_EXE_LINKER_FLAGS_INIT
	"-sPROXY_TO_PTHREAD -sOFFSCREENCANVAS_SUPPORT \"-sOFFSCREENCANVASES_TO_PTHREAD=#canvas\" -sJSPI \
-sENVIRONMENT=web,worker -sALLOW_MEMORY_GROWTH -sMAXIMUM_MEMORY=2GB -sSTACK_SIZE=1MB ${slt_growthWarning}")

# defaults a web tree can't change (other values refused by the root)
if(NOT DEFINED SHALLTEAR_BUILD_SHARED)
	set(SHALLTEAR_BUILD_SHARED OFF CACHE BOOL "Build engine modules as shared libs (.dll)")
endif()
if(NOT DEFINED SHALLTEAR_RHI_BACKEND)
	set(SHALLTEAR_RHI_BACKEND WebGPU CACHE STRING "RHI backend: Vulkan or WebGPU")
endif()
if(NOT DEFINED SHALLTEAR_CSHARP)
	set(SHALLTEAR_CSHARP AUTO CACHE STRING "C# scripting: AUTO, ON or OFF")
endif()
