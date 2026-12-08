file(GLOB_RECURSE HOT_RELOAD_MODULE_SOURCES "Private/*.cpp" "Private/*.h")

add_library(ShalltearHotReloadModuleV1 SHARED ${HOT_RELOAD_MODULE_SOURCES})
shalltear_link_test_module(ShalltearHotReloadModuleV1 ShalltearCore)

add_library(ShalltearHotReloadModuleV2 SHARED ${HOT_RELOAD_MODULE_SOURCES})
shalltear_link_test_module(ShalltearHotReloadModuleV2 ShalltearCore)
target_compile_definitions(ShalltearHotReloadModuleV2 PRIVATE SLT_HOTRELOAD_V2)

add_library(ShalltearHotReloadModuleBad SHARED ${HOT_RELOAD_MODULE_SOURCES})
shalltear_link_test_module(ShalltearHotReloadModuleBad ShalltearCore)
target_compile_definitions(ShalltearHotReloadModuleBad PRIVATE SLT_HOTRELOAD_BAD)

add_library(ShalltearHotReloadModuleGone SHARED ${HOT_RELOAD_MODULE_SOURCES})
shalltear_link_test_module(ShalltearHotReloadModuleGone ShalltearCore)
target_compile_definitions(ShalltearHotReloadModuleGone PRIVATE SLT_HOTRELOAD_GONE)

add_library(ShalltearHotReloadModuleAbi SHARED ${HOT_RELOAD_MODULE_SOURCES})
shalltear_link_test_module(ShalltearHotReloadModuleAbi ShalltearCore)
target_compile_definitions(ShalltearHotReloadModuleAbi PRIVATE SLT_MODULE_ABI_HASH=0xBADABBADABBADD00ull)

if(SHALLTEAR_BUILD_SHARED)
    foreach(flavor V1 V2)
        target_link_libraries(ShalltearHotReloadModule${flavor} PRIVATE ShalltearEditor)
        target_compile_definitions(ShalltearHotReloadModule${flavor} PRIVATE SLT_WITH_EDITOR)
    endforeach()
endif()
