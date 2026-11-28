function(shalltear_add_android_dex TARGET_NAME)
	cmake_parse_arguments(SLT_DEX "" "SOURCE_DIR;DEX;JAR" "" ${ARGN})

	file(READ "${CMAKE_SOURCE_DIR}/CMake/Toolchains/AndroidVersions.json" slt_versions)
	string(JSON slt_minAPI GET "${slt_versions}" minAPI)
	string(JSON slt_jdkVersion GET "${slt_versions}" jdk version)
	string(JSON slt_buildToolsVersion GET "${slt_versions}" buildTools version)
	string(JSON slt_platformAPI GET "${slt_versions}" platform api)
	if(CMAKE_HOST_WIN32)
		set(slt_exe ".exe")
	else()
		set(slt_exe "")
	endif()

	set(slt_jdkBin "${SHALLTEAR_ANDROID_TOOLS}/jdk/${slt_jdkVersion}/bin")
	set(slt_androidJar "${SHALLTEAR_ANDROID_TOOLS}/platforms/android-${slt_platformAPI}/android.jar")
	set(slt_d8Jar "${SHALLTEAR_ANDROID_TOOLS}/build-tools/${slt_buildToolsVersion}/lib/d8.jar")
	foreach(slt_tool "${slt_jdkBin}/javac${slt_exe}" "${slt_jdkBin}/jar${slt_exe}" "${slt_jdkBin}/java${slt_exe}" "${slt_androidJar}" "${slt_d8Jar}")
		if(NOT EXISTS "${slt_tool}")
			message(FATAL_ERROR
				"Shalltear: ${slt_tool} was not found.\n"
				"  Fix: python Scripts/fetch_prebuilt.py --android --accept-android-sdk-license")
		endif()
	endforeach()

	file(GLOB_RECURSE slt_sources CONFIGURE_DEPENDS "${SLT_DEX_SOURCE_DIR}/*.java")
	set(slt_work "${CMAKE_BINARY_DIR}/Android/${TARGET_NAME}")
	get_filename_component(slt_dexDir "${SLT_DEX_DEX}" DIRECTORY)
	get_filename_component(slt_jarDir "${SLT_DEX_JAR}" DIRECTORY)
	add_custom_command(
		OUTPUT "${SLT_DEX_DEX}" "${SLT_DEX_JAR}"
		COMMAND "${CMAKE_COMMAND}" -E rm -rf "${slt_work}"
		COMMAND "${CMAKE_COMMAND}" -E make_directory "${slt_work}/classes" "${slt_work}/dex" "${slt_dexDir}" "${slt_jarDir}"
		COMMAND "${slt_jdkBin}/javac${slt_exe}" --release 11 -Xlint:all -Werror -encoding UTF-8
			-classpath "${slt_androidJar}" -d "${slt_work}/classes" ${slt_sources}
		COMMAND "${slt_jdkBin}/jar${slt_exe}" --create --file "${SLT_DEX_JAR}" -C "${slt_work}/classes" .
		COMMAND "${slt_jdkBin}/java${slt_exe}" -cp "${slt_d8Jar}" com.android.tools.r8.D8 --release --min-api ${slt_minAPI}
			--lib "${slt_androidJar}" --output "${slt_work}/dex" "${SLT_DEX_JAR}"
		COMMAND "${CMAKE_COMMAND}" -E copy "${slt_work}/dex/classes.dex" "${SLT_DEX_DEX}"
		DEPENDS ${slt_sources} "${CMAKE_SOURCE_DIR}/CMake/Toolchains/AndroidVersions.json"
		COMMENT "Building ${TARGET_NAME} (javac -> jar -> d8)"
		VERBATIM)
	add_custom_target(${TARGET_NAME} ALL DEPENDS "${SLT_DEX_DEX}" "${SLT_DEX_JAR}")
	# bin/Android as in a build tree (read by editor)
	install(FILES "${SLT_DEX_DEX}" "${SLT_DEX_JAR}" DESTINATION bin/Android)
endfunction()
