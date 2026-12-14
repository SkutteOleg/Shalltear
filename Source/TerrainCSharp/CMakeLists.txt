if(NOT TARGET CSharp OR NOT TARGET Terrain)
	return()
endif()

file(GLOB_RECURSE TERRAIN_CSHARP_SOURCES "Private/*.cpp" "Private/*.h")

shalltear_add_package(TerrainCSharp SOURCES ${TERRAIN_CSHARP_SOURCES})

target_link_libraries(TerrainCSharp PRIVATE Terrain CSharp)
target_include_directories(TerrainCSharp PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}/Private
	${CMAKE_SOURCE_DIR}/Source/CSharp/Private)
