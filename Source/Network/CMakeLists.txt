file(GLOB_RECURSE NETWORK_SOURCES "Private/*.cpp" "Private/*.mm" "Private/*.h")
shalltear_select_platform_sources(NETWORK_SOURCES)

shalltear_add_package(Network SOURCES ${NETWORK_SOURCES})

target_include_directories(Network PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Private)

if(WIN32)
	target_link_libraries(Network PRIVATE ws2_32 winhttp secur32 crypt32 ncrypt)
elseif(APPLE)
	set(NETWORK_MBEDTLS_DIR ${CMAKE_SOURCE_DIR}/External/Submodules/mbedtls)
	if(NOT EXISTS ${NETWORK_MBEDTLS_DIR}/CMakeLists.txt)
		message(FATAL_ERROR "External/Submodules/mbedtls is missing. Run `git submodule update --init --recursive`.")
	endif()
	set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
	set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
	set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
	set(USE_STATIC_MBEDTLS_LIBRARY ON CACHE BOOL "" FORCE)
	set(USE_SHARED_MBEDTLS_LIBRARY OFF CACHE BOOL "" FORCE)
	set(DISABLE_PACKAGE_CONFIG_AND_INSTALL ON CACHE BOOL "" FORCE)
	set(sltWarningsAsErrors ${CMAKE_COMPILE_WARNING_AS_ERROR})
	set(CMAKE_COMPILE_WARNING_AS_ERROR OFF)
	add_subdirectory(${NETWORK_MBEDTLS_DIR} ${CMAKE_BINARY_DIR}/External/mbedtls EXCLUDE_FROM_ALL)
	set(CMAKE_COMPILE_WARNING_AS_ERROR ${sltWarningsAsErrors})
	target_link_libraries(Network PRIVATE
		mbedtls
		mbedx509
		mbedcrypto
		"-framework Foundation"
		"-framework CoreFoundation"
		"-framework Security")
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
