if(NOT SHALLTEAR_BUILD_SHARED OR NOT TARGET CSharp OR NOT TARGET Terrain)
	return()
endif()

file(GLOB_RECURSE TERRAIN_EDITOR_CSHARP_SOURCES "Private/*.cpp" "Private/*.h")

shalltear_add_package(TerrainEditorCSharp SOURCES ${TERRAIN_EDITOR_CSHARP_SOURCES})

target_link_libraries(TerrainEditorCSharp PRIVATE Terrain CSharp)
target_include_directories(TerrainEditorCSharp PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}/Private
	${CMAKE_SOURCE_DIR}/Source/CSharp/Private)
