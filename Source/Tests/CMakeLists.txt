set(GTEST_SUBMODULE_DIR ${CMAKE_SOURCE_DIR}/External/Submodules/googletest)
if(NOT EXISTS ${GTEST_SUBMODULE_DIR}/CMakeLists.txt)
    message(FATAL_ERROR
        "googletest submodule is missing. Run:\n"
        "    git submodule update --init --recursive")
endif()

set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)

set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)

set(sltWarningsAsErrors ${CMAKE_COMPILE_WARNING_AS_ERROR})
set(CMAKE_COMPILE_WARNING_AS_ERROR OFF)
add_subdirectory(${GTEST_SUBMODULE_DIR} ${CMAKE_BINARY_DIR}/External/googletest EXCLUDE_FROM_ALL)
set(CMAKE_COMPILE_WARNING_AS_ERROR ${sltWarningsAsErrors})
if(EMSCRIPTEN)
    # -Wundef in gtest's port header for Emscripten (no death tests there)
    get_target_property(sltGtestIncludes gtest INTERFACE_INCLUDE_DIRECTORIES)
    set_target_properties(gtest PROPERTIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${sltGtestIncludes}")
    target_compile_options(gtest PRIVATE -Wno-undef)
endif()

include(GoogleTest)

file(GLOB_RECURSE TEST_SOURCES "Private/*.cpp" "Private/*.mm" "Private/*.h")
shalltear_select_platform_sources(TEST_SOURCES)
if(NOT TARGET CSharp)
    list(FILTER TEST_SOURCES EXCLUDE REGEX "/(CSharp|ManagedCodeGate|WinAOTCRTBridge)[^/]*$")
endif()

add_executable(ShalltearTests ${TEST_SOURCES})
shalltear_add_executable_manifest(ShalltearTests)

target_link_libraries(ShalltearTests
    PRIVATE
        ShalltearCore
        ShalltearEditor
        ImportPipeline
        Graphs
        NodeShader
        GTest::gtest
)

if(NOT EMSCRIPTEN AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    add_executable(ShalltearToolStandIn Helpers/ToolStandIn.c)
    add_dependencies(ShalltearTests ShalltearToolStandIn)
endif()

target_include_directories(ShalltearTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Private)

target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/Core/Private)
target_include_directories(ShalltearTests PRIVATE $<TARGET_PROPERTY:freetype,INTERFACE_INCLUDE_DIRECTORIES>)

target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/Editor/Private)

target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/ImportPipeline/Private)

target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/ImportPipelineEditor/Private)

target_include_directories(ShalltearTests PRIVATE
    ${CMAKE_SOURCE_DIR}/Source/Graphs/Private
    ${CMAKE_SOURCE_DIR}/Source/NodeShader/Private)

if(WIN32)
    set(sltTestHostTarget "Windows")
    set(sltTestPlayerSuffix ".exe")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    set(sltTestHostTarget "MacOS")
    set(sltTestPlayerSuffix "")
elseif(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(sltTestHostTarget "iOS")
    set(sltTestPlayerSuffix "")
else()
    set(sltTestHostTarget "${CMAKE_SYSTEM_NAME}")
    set(sltTestPlayerSuffix ".${CMAKE_SYSTEM_PROCESSOR}")
endif()
set(sltTestExeSuffix "${CMAKE_EXECUTABLE_SUFFIX}")
set(sltTestDLLSuffix "${CMAKE_SHARED_LIBRARY_SUFFIX}")
if(EMSCRIPTEN)
    # engine's suffixes on Emscripten (.js is a loader, not a tool)
    set(sltTestExeSuffix "")
    set(sltTestDLLSuffix ".wasm")
endif()
if(SHALLTEAR_LINUX_PACK)
    target_compile_definitions(ShalltearTests PRIVATE SLT_TEST_LINUX_PACK="${SHALLTEAR_LINUX_PACK}")
endif()
target_compile_definitions(ShalltearTests PRIVATE
    SHALLTEAR_LOG_STRIP_LEVEL=0
    SLT_TEST_DLL_SUFFIX="${sltTestDLLSuffix}"
    SLT_TEST_EXE_SUFFIX="${sltTestExeSuffix}"
    SLT_TEST_HOST_TARGET="${sltTestHostTarget}"
    SLT_TEST_PLAYER_SUFFIX="${sltTestPlayerSuffix}")
if(NOT WIN32 AND NOT EMSCRIPTEN)
    # probes exported for test modules to find by name
    set_target_properties(ShalltearTests PROPERTIES ENABLE_EXPORTS ON)
endif()

if(APPLE)
    target_link_libraries(ShalltearTests PRIVATE "-framework Foundation" "-framework CoreText" "-framework CoreGraphics")
    if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
        target_link_libraries(ShalltearTests PRIVATE "-framework UIKit" "-framework QuartzCore")
    else()
        target_link_libraries(ShalltearTests PRIVATE "-framework AppKit")
    endif()
endif()

if(NOT SHALLTEAR_DISABLE_PCH)
    target_precompile_headers(ShalltearTests PRIVATE Private/TestsPCH.h)
endif()

if(TARGET Physics3D)
    if(SHALLTEAR_BUILD_SHARED)
        add_dependencies(ShalltearTests Physics3D)
    else()
        target_link_libraries(ShalltearTests PRIVATE Physics3D)
        target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/Physics3D/Private)
    endif()

    if(SHALLTEAR_PHYSICS_BACKEND STREQUAL "stub")
        target_compile_definitions(ShalltearTests PRIVATE SHALLTEAR_PHYSICS_BACKEND_STUB)
    endif()
endif()

if(TARGET Animation)
    if(SHALLTEAR_BUILD_SHARED)
        add_dependencies(ShalltearTests Animation)
        target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/Animation/Public)
    else()
        target_link_libraries(ShalltearTests PRIVATE Animation)
        target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/Animation/Private)
    endif()
endif()

if(TARGET PostProcessing)
    if(SHALLTEAR_BUILD_SHARED)
        add_dependencies(ShalltearTests PostProcessing)
        target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/PostProcessing/Public)
    else()
        target_link_libraries(ShalltearTests PRIVATE PostProcessing)
        target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/PostProcessing/Private)
    endif()
endif()

if(TARGET Audio)
    if(SHALLTEAR_BUILD_SHARED)
        add_dependencies(ShalltearTests Audio)
    else()
        target_link_libraries(ShalltearTests PRIVATE Audio)
        target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/Audio/Private)
    endif()
endif()

if(TARGET VisualEffects)
    if(SHALLTEAR_BUILD_SHARED)
        add_dependencies(ShalltearTests VisualEffects)
        target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/VisualEffects/Public)
    else()
        target_link_libraries(ShalltearTests PRIVATE VisualEffects)
        target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/VisualEffects/Private)
    endif()
endif()

if(TARGET Network)
    target_link_libraries(ShalltearTests PRIVATE Network)
    target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/Network/Private)
endif()

if(TARGET TerrainTools)
    target_link_libraries(ShalltearTests PRIVATE TerrainTools)
    target_include_directories(ShalltearTests PRIVATE
        ${CMAKE_SOURCE_DIR}/Source/TerrainTools/Private
        ${CMAKE_SOURCE_DIR}/Source/Terrain/Private)
endif()

if(TARGET Terrain)
    if(SHALLTEAR_BUILD_SHARED)
        add_dependencies(ShalltearTests Terrain)
        target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/Terrain/Public)
    else()
        target_link_libraries(ShalltearTests PRIVATE Terrain)
    endif()
endif()

if(TARGET TerrainPhysics3D)
    if(SHALLTEAR_BUILD_SHARED)
        add_dependencies(ShalltearTests TerrainPhysics3D)
        target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/TerrainPhysics3D/Public)
    else()
        target_link_libraries(ShalltearTests PRIVATE TerrainPhysics3D)
        target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/TerrainPhysics3D/Private)
    endif()
endif()

if(TARGET CSharp)
    if(SHALLTEAR_BUILD_SHARED)
        add_dependencies(ShalltearTests CSharp)
        target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/CSharpEditor/Private)
    else()
        target_link_libraries(ShalltearTests PRIVATE CSharp)
    endif()
    target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/CSharp/Private)
endif()
foreach(sltBridge Physics3DCSharp AudioCSharp AnimationCSharp NetworkCSharp PostProcessingCSharp VisualEffectsCSharp ImportPipelineCSharp TerrainCSharp TerrainPhysics3DCSharp TerrainEditorCSharp)
    if(TARGET ${sltBridge})
        if(SHALLTEAR_BUILD_SHARED)
            add_dependencies(ShalltearTests ${sltBridge})
        else()
            target_link_libraries(ShalltearTests PRIVATE ${sltBridge})
        endif()
    endif()
endforeach()
if(TARGET CSharpNative)
    add_dependencies(ShalltearTests CSharpNative)
endif()
if(TARGET CSharpConformanceAOT)
    add_dependencies(ShalltearTests CSharpConformanceAOT)
    target_compile_definitions(ShalltearTests PRIVATE SLT_TEST_CSHARP_AOT)
endif()

if(TARGET ShalltearSampleModule)
    add_dependencies(ShalltearTests ShalltearSampleModule)
endif()
if(TARGET ShalltearHotReloadModuleV1)
    add_dependencies(ShalltearTests
        ShalltearHotReloadModuleV1
        ShalltearHotReloadModuleV2
        ShalltearHotReloadModuleBad
        ShalltearHotReloadModuleAbi
        ShalltearHotReloadModuleGone)
endif()
if(TARGET ShalltearPhysicsListenerModule)
    add_dependencies(ShalltearTests ShalltearPhysicsListenerModule)
endif()
if(TARGET ShalltearPhysicsScriptModule)
    add_dependencies(ShalltearTests ShalltearPhysicsScriptModule)
endif()
if(TARGET ShalltearAudioScriptModuleV1)
    add_dependencies(ShalltearTests ShalltearAudioScriptModuleV1 ShalltearAudioScriptModuleV2)
    target_include_directories(ShalltearTests PRIVATE ${CMAKE_SOURCE_DIR}/Source/AudioScriptModule/Private)
endif()
if(TARGET ShalltearVisualEffectsScriptModule)
    add_dependencies(ShalltearTests ShalltearVisualEffectsScriptModule)
endif()
if(TARGET ShalltearTerrainScriptModule)
    add_dependencies(ShalltearTests ShalltearTerrainScriptModule)
endif()

if(ANDROID)
    # -fPIE objects can't link into a library (local-exec TLS, PC32 relocations)
    target_compile_options(ShalltearTests PRIVATE -fPIC)
    add_library(ShalltearTestsPackage SHARED $<TARGET_OBJECTS:ShalltearTests>)
    get_target_property(sltTestLibraries ShalltearTests LINK_LIBRARIES)
    target_link_libraries(ShalltearTestsPackage PRIVATE ${sltTestLibraries})
    target_link_options(ShalltearTestsPackage PRIVATE "-Wl,-u,JNI_OnLoad")
    set_target_properties(ShalltearTestsPackage PROPERTIES OUTPUT_NAME "ShalltearTests" PREFIX "lib"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
    add_dependencies(ShalltearTestsPackage ShalltearPlayerDex)
endif()

if(EMSCRIPTEN)
    # exit code posted by page, files packed by Scripts/web_run.py
    target_link_options(ShalltearTests PRIVATE -sEXIT_RUNTIME -sFORCE_FILESYSTEM
        --pre-js=${CMAKE_CURRENT_SOURCE_DIR}/Web/TestsFolder.js
        --pre-js=${CMAKE_CURRENT_SOURCE_DIR}/Web/TestsConsole.js
        --js-library=${CMAKE_CURRENT_SOURCE_DIR}/Web/TestsHost.js)
    set_property(TARGET ShalltearTests APPEND PROPERTY LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/Web/TestsFolder.js
        ${CMAKE_CURRENT_SOURCE_DIR}/Web/TestsConsole.js ${CMAKE_CURRENT_SOURCE_DIR}/Web/TestsHost.js)
    add_custom_command(TARGET ShalltearTests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_CURRENT_SOURCE_DIR}/Web/index.html ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/index.html)
elseif(NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    gtest_discover_tests(ShalltearTests
        DISCOVERY_MODE PRE_TEST
        WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    )
endif()
