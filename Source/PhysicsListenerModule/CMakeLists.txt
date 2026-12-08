file(GLOB_RECURSE PHYSICS_LISTENER_MODULE_SOURCES "Private/*.cpp" "Private/*.h")

add_library(ShalltearPhysicsListenerModule SHARED ${PHYSICS_LISTENER_MODULE_SOURCES})

shalltear_link_test_module(ShalltearPhysicsListenerModule ShalltearCore Physics3D)
