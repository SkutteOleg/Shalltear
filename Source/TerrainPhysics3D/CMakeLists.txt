if(NOT TARGET Terrain OR NOT TARGET Physics3D)
	return()
endif()

file(GLOB_RECURSE TERRAIN_PHYSICS3D_SOURCES "Private/*.cpp" "Private/*.h")

shalltear_add_package(TerrainPhysics3D SOURCES ${TERRAIN_PHYSICS3D_SOURCES})

target_link_libraries(TerrainPhysics3D PRIVATE Terrain Physics3D)
target_include_directories(TerrainPhysics3D PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Private)

if(SHALLTEAR_BUILD_SHARED)
	file(GLOB_RECURSE TERRAIN_PHYSICS3D_EDITOR_SOURCES
		"${CMAKE_CURRENT_SOURCE_DIR}/../TerrainPhysics3DEditor/Private/*.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/../TerrainPhysics3DEditor/Private/*.h")
	if(NOT TERRAIN_PHYSICS3D_EDITOR_SOURCES)
		message(FATAL_ERROR "Source/TerrainPhysics3DEditor/Private has no sources (package's editor half is missing).")
	endif()
	target_sources(TerrainPhysics3D PRIVATE ${TERRAIN_PHYSICS3D_EDITOR_SOURCES})
	target_link_libraries(TerrainPhysics3D PRIVATE ShalltearEditor)
	target_compile_definitions(TerrainPhysics3D PRIVATE SLT_WITH_EDITOR)
endif()
