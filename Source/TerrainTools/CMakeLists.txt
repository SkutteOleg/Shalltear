file(GLOB_RECURSE TERRAINTOOLS_SOURCES "Private/*.cpp" "Private/*.h")

shalltear_add_package(TerrainTools SOURCES ${TERRAINTOOLS_SOURCES})

target_compile_definitions(TerrainTools PRIVATE SHALLTEAR_TERRAINTOOLS_BUILD)
target_include_directories(TerrainTools PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}/Private
	${CMAKE_SOURCE_DIR}/Source/Terrain/Private)
