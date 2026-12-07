file(GLOB_RECURSE NETWORK_SOURCES "Private/*.cpp" "Private/*.h")
shalltear_select_platform_sources(NETWORK_SOURCES)

shalltear_add_package(Network SOURCES ${NETWORK_SOURCES})

target_include_directories(Network PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Private)

if(WIN32)
	target_link_libraries(Network PRIVATE ws2_32 winhttp secur32 crypt32 ncrypt)
else()
	target_link_libraries(Network PRIVATE ${CMAKE_DL_LIBS})
endif()

if(EMSCRIPTEN)
	set(sltNetworkHost ${CMAKE_CURRENT_SOURCE_DIR}/Private/Platform/Web/WebNetworkHost.js)
	target_link_options(Network INTERFACE $<BUILD_INTERFACE:--js-library=${sltNetworkHost}>
		$<INSTALL_INTERFACE:--js-library=$<INSTALL_PREFIX>/bin/Web/WebNetworkHost.js>)
	set_property(TARGET Network APPEND PROPERTY INTERFACE_LINK_DEPENDS $<BUILD_INTERFACE:${sltNetworkHost}>)
	install(FILES ${sltNetworkHost} DESTINATION bin/Web)
endif()

if(ANDROID)
	include(${CMAKE_SOURCE_DIR}/CMake/ShalltearAndroidDex.cmake)
	shalltear_add_android_dex(ShalltearNetworkDex
		SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/Private/Platform/Android/Java
		DEX ${CMAKE_BINARY_DIR}/bin/Android/Network.dex
		JAR ${CMAKE_BINARY_DIR}/bin/Android/Network.jar)
endif()
