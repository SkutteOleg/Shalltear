if(NOT SHALLTEAR_BUILD_SHARED OR NOT TARGET Terrain)
	return()
endif()

file(GLOB_RECURSE TERRAIN_SCRIPT_MODULE_SOURCES "Private/*.cpp" "Private/*.h")

add_library(ShalltearTerrainScriptModule SHARED ${TERRAIN_SCRIPT_MODULE_SOURCES})

target_link_libraries(ShalltearTerrainScriptModule PRIVATE ShalltearCore Terrain)
