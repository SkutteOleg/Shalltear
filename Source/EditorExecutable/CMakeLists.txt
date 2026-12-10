file(GLOB_RECURSE EDITOR_EXECUTABLE_SOURCES "Private/*.cpp" "Private/*.h")

if(WIN32)
    list(APPEND EDITOR_EXECUTABLE_SOURCES Shalltear.rc)
elseif(APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(SHALLTEAR_MACOS_ICON "${CMAKE_CURRENT_SOURCE_DIR}/Shalltear.icns")
    list(APPEND EDITOR_EXECUTABLE_SOURCES "${SHALLTEAR_MACOS_ICON}")
    set_source_files_properties("${SHALLTEAR_MACOS_ICON}" PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
endif()

add_executable(ShalltearEditorExecutable ${EDITOR_EXECUTABLE_SOURCES})
shalltear_add_executable_manifest(ShalltearEditorExecutable)

set_target_properties(ShalltearEditorExecutable PROPERTIES OUTPUT_NAME Shalltear)

target_link_libraries(ShalltearEditorExecutable PRIVATE ShalltearEditor)

set_target_properties(ShalltearEditorExecutable PROPERTIES WIN32_EXECUTABLE ON)
if(WIN32 AND NOT MINGW)
    target_link_options(ShalltearEditorExecutable PRIVATE "-Wl,/ENTRY:mainCRTStartup")
elseif(APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set_target_properties(ShalltearEditorExecutable PROPERTIES
        MACOSX_BUNDLE ON
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in"
        MACOSX_BUNDLE_BUNDLE_NAME "Shalltear"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.shalltear.editor"
        MACOSX_BUNDLE_ICON_FILE "Shalltear"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        BUILD_WITH_INSTALL_RPATH OFF
        BUILD_RPATH "@loader_path;@loader_path/../Frameworks;@loader_path/../../.."
        INSTALL_RPATH "@loader_path;@loader_path/../Frameworks"
    )
endif()
