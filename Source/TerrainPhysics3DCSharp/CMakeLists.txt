if(NOT TARGET CSharp OR NOT TARGET TerrainPhysics3D)
	return()
endif()

file(GLOB_RECURSE TERRAIN_PHYSICS3D_CSHARP_SOURCES "Private/*.cpp" "Private/*.h")

shalltear_add_package(TerrainPhysics3DCSharp SOURCES ${TERRAIN_PHYSICS3D_CSHARP_SOURCES})

target_link_libraries(TerrainPhysics3DCSharp PRIVATE TerrainPhysics3D Terrain Physics3D CSharp)
target_include_directories(TerrainPhysics3DCSharp PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}/Private
	${CMAKE_SOURCE_DIR}/Source/CSharp/Private)
