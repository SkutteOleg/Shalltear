file(GLOB_RECURSE TERRAIN_SOURCES "Private/*.cpp" "Private/*.h")

shalltear_add_package(Terrain SOURCES ${TERRAIN_SOURCES})

target_include_directories(Terrain PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Private)

if(SHALLTEAR_BUILD_SHARED)
	file(GLOB_RECURSE TERRAIN_EDITOR_SOURCES
		"${CMAKE_CURRENT_SOURCE_DIR}/../TerrainEditor/Private/*.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/../TerrainEditor/Private/*.h")
	if(NOT TERRAIN_EDITOR_SOURCES)
		message(FATAL_ERROR "Source/TerrainEditor/Private has no sources (package's editor half is missing).")
	endif()
	target_sources(Terrain PRIVATE ${TERRAIN_EDITOR_SOURCES})
	target_link_libraries(Terrain PRIVATE TerrainTools ShalltearEditor)
	target_compile_definitions(Terrain PRIVATE SLT_WITH_EDITOR)
	target_include_directories(Terrain PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/../TerrainEditor/Private
		${CMAKE_SOURCE_DIR}/Source/TerrainTools/Private)
endif()
