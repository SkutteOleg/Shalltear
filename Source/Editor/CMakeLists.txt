file(GLOB_RECURSE EDITOR_SOURCES "Private/*.cpp" "Private/*.mm" "Private/*.h" "Public/*.h")
shalltear_select_platform_sources(EDITOR_SOURCES)

add_library(ShalltearEditor ${SHALLTEAR_LIB_TYPE} ${EDITOR_SOURCES})

set_target_properties(ShalltearEditor PROPERTIES LINKER_LANGUAGE CXX)

target_compile_definitions(ShalltearEditor PRIVATE SHALLTEAR_EDITOR_BUILD)

target_include_directories(ShalltearEditor
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/Public>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/Private
)

if(NOT SHALLTEAR_DISABLE_PCH)
    target_precompile_headers(ShalltearEditor PRIVATE Private/EditorPCH.h)
endif()

target_link_libraries(ShalltearEditor PUBLIC ShalltearCore)

if(NOT EMSCRIPTEN AND NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(SPIRV_CROSS_SUBMODULE_DIR ${CMAKE_SOURCE_DIR}/External/Submodules/SPIRV-Cross)
    if(EXISTS ${SPIRV_CROSS_SUBMODULE_DIR}/CMakeLists.txt)
        set(SPIRV_CROSS_CLI OFF CACHE BOOL "" FORCE)
        set(SPIRV_CROSS_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
        set(SPIRV_CROSS_ENABLE_GLSL ON CACHE BOOL "" FORCE)
        set(SPIRV_CROSS_ENABLE_HLSL OFF CACHE BOOL "" FORCE)
        set(SPIRV_CROSS_ENABLE_MSL ON CACHE BOOL "" FORCE)
        set(SPIRV_CROSS_ENABLE_CPP OFF CACHE BOOL "" FORCE)
        set(SPIRV_CROSS_ENABLE_REFLECT OFF CACHE BOOL "" FORCE)
        set(SPIRV_CROSS_ENABLE_C_API OFF CACHE BOOL "" FORCE)
        set(SPIRV_CROSS_ENABLE_UTIL OFF CACHE BOOL "" FORCE)
        set(SPIRV_CROSS_SKIP_INSTALL ON CACHE BOOL "" FORCE)
        set(SPIRV_CROSS_FORCE_PIC ON CACHE BOOL "" FORCE)
        set(SPIRV_CROSS_WERROR OFF CACHE BOOL "" FORCE)

        set(sltEditorWarningsAsErrors ${CMAKE_COMPILE_WARNING_AS_ERROR})
        set(CMAKE_COMPILE_WARNING_AS_ERROR OFF)
        add_subdirectory(${SPIRV_CROSS_SUBMODULE_DIR} ${CMAKE_BINARY_DIR}/External/SPIRV-Cross EXCLUDE_FROM_ALL)
        set(CMAKE_COMPILE_WARNING_AS_ERROR ${sltEditorWarningsAsErrors})

        target_link_libraries(ShalltearEditor PRIVATE spirv-cross-msl)
        target_compile_definitions(ShalltearEditor PRIVATE SHALLTEAR_WITH_SPIRV_CROSS=1)
    endif()
endif()

if(WIN32)
    target_link_libraries(ShalltearEditor PRIVATE ole32 uuid ws2_32)
elseif(APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    target_link_libraries(ShalltearEditor PRIVATE "-framework AppKit" "-framework Foundation" "-framework UniformTypeIdentifiers")
endif()
