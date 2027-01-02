# SPDX-License-Identifier: MIT
if(FW89_SGOLD_SHELL)
	add_library(fw89_miniz STATIC "${FW89_ROOT}/third_party/miniz/miniz.c")
	target_include_directories(fw89_miniz PUBLIC "${FW89_ROOT}/third_party/miniz")
	target_compile_definitions(fw89_miniz PUBLIC MINIZ_NO_STDIO MINIZ_NO_ARCHIVE_APIS
		MINIZ_NO_DEFLATE_APIS MINIZ_NO_ZLIB_APIS MINIZ_NO_TIME MINIZ_NO_MALLOC PRIVATE NDEBUG)
	target_compile_options(fw89_miniz PRIVATE -w)
	add_library(fw89_sdk_impl STATIC src/port.c src/inflate.c src/audio.c src/telephony.c
		src/program.c src/store.c src/store_packages.c)
	# The shell keeps its apps built in and has no apps area (D131): the module loader and the
	# store take their variants without one.
	set_source_files_properties(src/program.c src/store.c PROPERTIES COMPILE_OPTIONS "-U__NuttX__")
	target_include_directories(fw89_sdk_impl PRIVATE "${FW89_ROOT}/services/audiod/include"
		"${FW89_ROOT}/services/telephony/include" "${FW89_ROOT}/platform/include"
		"${FW89_ROOT}/lib/safefile/include")
	target_link_libraries(fw89_sdk_impl PRIVATE fw89_sdk fw89_miniz fw89_bus fw89_audiod)
	return()
endif()
#
# sdk/: the SDK's implementation outside ui/ (sdk/README.md). Its public headers are the
# fw89_sdk interface target of the top-level CMakeLists.txt; the UI calls (fw89/ui.h, the
# timers, events and phone settings) are implemented in ui/, which links this library.
# src/tls.c is the TLS client of fw89/tls.h on Mbed TLS (third_party/tls, third_party/mbedtls),
# with the root bundle of assets/tls/cacert.pem as the build generates it. src/inflate.c is
# fw89_inflate on miniz's tinfl (fw89_miniz, services/mediad).
# The build fails when sdk/fw89_api_table.h no longer matches the headers.
set(stamp "${CMAKE_CURRENT_BINARY_DIR}/api_table.checked")
file(GLOB headers CONFIGURE_DEPENDS "${FW89_ROOT}/sdk/include/fw89/*.h"
	"${FW89_ROOT}/sdk/include/fw89/system/*.h")
add_custom_command(OUTPUT "${stamp}"
	COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/sdk/gen_api_table.py" --check
	COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
	DEPENDS "${FW89_ROOT}/tools/sdk/gen_api_table.py" "${FW89_ROOT}/sdk/fw89_api_table.h" ${headers}
	COMMENT "SDK function table check" VERBATIM)
add_custom_target(fw89_sdk_api_check DEPENDS "${stamp}")

# The firmware's export table for modules (D111, sdk/guide.md): every SDK function and the C
# library names of sdk/exports-libc.txt. The build also leaves OUT/sdk/ for tools/sdk/fw89pkg.py,
# a module build's whole input: the exported names (exports.txt), the headers (include/: NuttX's
# libc and POSIX and the SDK's) and sdk.json with the compiler flags.
set(exports_c "${CMAKE_CURRENT_BINARY_DIR}/exports.c")
set(sdk_out "${FW89_OUT}/sdk")
set(slots_arg)
if(FW89_SLOTS)
	set(slots_arg --slots)
endif()
add_custom_command(OUTPUT "${exports_c}" "${sdk_out}/exports.txt" "${sdk_out}/exports-firmware.txt"
	COMMAND "${CMAKE_COMMAND}" -E make_directory "${sdk_out}"
	COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/sdk/gen_api_table.py" --exports-c "${exports_c}"
		--exports-txt "${sdk_out}/exports.txt" --firmware-txt "${sdk_out}/exports-firmware.txt"
		${slots_arg}
	DEPENDS "${FW89_ROOT}/tools/sdk/gen_api_table.py" "${FW89_ROOT}/sdk/exports-libc.txt"
		"${FW89_ROOT}/sdk/exports-firmware.txt" ${headers}
	COMMENT "SDK export table" VERBATIM)
add_custom_command(OUTPUT "${sdk_out}/include.stamp"
	COMMAND "${CMAKE_COMMAND}" -E rm -rf "${sdk_out}/include"
	COMMAND "${CMAKE_COMMAND}" -E copy_directory "${NUTTX_EXPORT}/include" "${sdk_out}/include"
	COMMAND "${CMAKE_COMMAND}" -E copy_directory "${FW89_ROOT}/sdk/include" "${sdk_out}/include"
	COMMAND "${CMAKE_COMMAND}" -E touch "${sdk_out}/include.stamp"
	DEPENDS ${headers} "${NUTTX_EXPORT}/include/nuttx/config.h"
	COMMENT "SDK headers" VERBATIM)
add_custom_target(fw89_sdk_dir ALL DEPENDS "${sdk_out}/include.stamp" "${sdk_out}/exports.txt")
file(GENERATE OUTPUT "${sdk_out}/sdk.json" CONTENT "{
  \"image\": \"${FW89_BOARD}\",
  \"exports\": \"exports.txt\",
  \"include\": [\"include\", \"${gcc_include}\"],
  \"cflags\": [\"-mcpu=arm926ej-s\", \"-mfloat-abi=soft\", \"-marm\", \"-Os\", \"-g\",
    \"-ffunction-sections\", \"-fdata-sections\", \"-fno-common\", \"-nostdinc\",
    \"-fno-unwind-tables\", \"-fno-asynchronous-unwind-tables\", \"-fno-exceptions\",
    \"-D__NuttX__\", \"-DFW89_MODULE=1\"]
}
")

# The SDK templates (sdk/templates) are built with the image, so they keep building:
# OUT/sdk/examples/*.elf, textutil.so and shout.pkg89.
set(examples "${sdk_out}/examples")
set(fw89pkg "${FW89_PYTHON}" "${FW89_ROOT}/tools/sdk/fw89pkg.py")
set(templates "${FW89_ROOT}/sdk/templates")
set(example_outputs)
function(fw89_sdk_example name src)
	cmake_parse_arguments(E "LIBRARY" "DIR" "LIBS" ${ARGN})
	set(ext .elf)
	if(E_LIBRARY)
		set(ext .so)
	endif()
	if(NOT E_DIR)
		set(E_DIR "${templates}")
	endif()
	set(lib_args)
	set(lib_deps)
	foreach(lib IN LISTS E_LIBS)
		list(APPEND lib_args --lib "${examples}/${lib}.so")
		list(APPEND lib_deps "${examples}/${lib}.so")
	endforeach()
	add_custom_command(OUTPUT "${examples}/${name}${ext}"
		COMMAND "${CMAKE_COMMAND}" -E make_directory "${examples}"
		COMMAND ${fw89pkg} cc --sdk "${sdk_out}" -Wall -Wextra -Werror -c "${E_DIR}/${src}"
			-o "${examples}/${name}.o"
		COMMAND ${fw89pkg} elf --sdk "${sdk_out}" ${lib_args} -o "${examples}/${name}${ext}"
			"${examples}/${name}.o"
		DEPENDS "${E_DIR}/${src}" "${sdk_out}/include.stamp" "${sdk_out}/exports.txt"
			"${FW89_ROOT}/tools/sdk/fw89pkg.py" "${FW89_ROOT}/sdk/elf/module.ld" ${lib_deps}
		COMMENT "SDK example ${name}" VERBATIM)
	set(example_outputs ${example_outputs} "${examples}/${name}${ext}" PARENT_SCOPE)
endfunction()
foreach(template console ui-app package)
	set(project_dir "${templates}/${template}")
	file(READ "${project_dir}/fw89.json" project)
	string(JSON name GET "${project}" name)
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${project_dir}/fw89.json")
	set(outputs "${examples}/${name}.elf" "${examples}/${name}.pkg89")
	if(template STREQUAL "package")
		list(APPEND outputs "${examples}/textutil.so")
	endif()
	file(GLOB_RECURSE inputs CONFIGURE_DEPENDS "${project_dir}/*.c" "${project_dir}/*.h" "${project_dir}/*.txt")
	add_custom_command(OUTPUT ${outputs}
		COMMAND ${fw89pkg} build "${project_dir}" --sdk "${sdk_out}" --modules-dir "${examples}"
			-o "${examples}/${name}.pkg89"
		DEPENDS ${inputs} "${project_dir}/fw89.json" "${sdk_out}/include.stamp" "${sdk_out}/exports.txt"
			"${FW89_ROOT}/tools/sdk/fw89pkg.py" "${FW89_ROOT}/tools/sdk/project.py" "${FW89_ROOT}/sdk/elf/module.ld"
		COMMENT "SDK example ${name}" VERBATIM)
	list(APPEND example_outputs ${outputs})
endforeach()
# Programs of the emulator tests (test/emu/programs_test.py).
foreach(prog fault spin huge leak hot folders paths)
	fw89_sdk_example(${prog} ${prog}.c DIR "${FW89_ROOT}/test/emu/programs")
endforeach()
fw89_sdk_example(folderlib folderlib.c LIBRARY DIR "${FW89_ROOT}/test/emu/programs")
fw89_sdk_example(folders2 folders2.c DIR "${FW89_ROOT}/test/emu/programs" LIBS folderlib)
add_custom_target(fw89_sdk_examples ALL DEPENDS ${example_outputs})

# An app of apps/ as a UI-app package (FW89_PACKAGED_APPS, D131): OUT/packages/<name>.elf, built
# with the SDK as a developer's app is.
add_custom_target(fw89_packages ALL)

# Packages with a separate host notice file. Keep their .pkg89 names for upgrades.
file(STRINGS "${FW89_ROOT}/tools/licenses/licenses.toml" _notice_lines REGEX "^package = ")
set(FW89_PACKAGE_NOTICES)
foreach(_l IN LISTS _notice_lines)
	string(REGEX MATCHALL "\"[^\"]+\"" _ps "${_l}")
	foreach(_p IN LISTS _ps)
		string(REPLACE "\"" "" _p "${_p}")
		list(APPEND FW89_PACKAGE_NOTICES ${_p})
	endforeach()
endforeach()
list(REMOVE_DUPLICATES FW89_PACKAGE_NOTICES)
# The apps' packages are made in their own directories.
set(FW89_PACKAGE_NOTICES "${FW89_PACKAGE_NOTICES}" CACHE INTERNAL "")

# fw89pkg.py's --title option for package or module NAME of the image (sdk/guide.md, "Packages"):
# its friendly name, English in every UI language (D111): an app's [NAME] name in
# assets/strings/en.toml, else TEXT. Sets OUT.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${FW89_ROOT}/assets/strings/en.toml")
function(fw89_package_title name out)
	set(text "${ARGN}")
	file(READ "${FW89_ROOT}/assets/strings/en.toml" toml)
	if(toml MATCHES "\n\\[${name}\\]\n([^[]*)")
		if(CMAKE_MATCH_1 MATCHES "(^|\n)name = \"([^\"\n]*)\"")
			set(text "${CMAKE_MATCH_2}")
		endif()
	endif()
	if(text)
		set(${out} --title "${text}" PARENT_SCOPE)
	else()
		set(${out} "" PARENT_SCOPE)
	endif()
endfunction()

# The platform build owns the artifact list, including libraries and optional packages.
function(fw89_package_file name version file)
	if(NOT name IN_LIST FW89_PACKAGES_ON_REQUEST)
		set_property(GLOBAL APPEND PROPERTY FW89_PACKAGE_FILES "${file}")
	endif()
	get_property(manifest GLOBAL PROPERTY FW89_MANIFEST_${name})
	if(NOT manifest)
		set(manifest "${FW89_ROOT}/packages/${name}/fw89.json")
	endif()
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${manifest}")
	file(READ "${manifest}" project)
	string(JSON id GET "${project}" name)
	string(JSON declared GET "${project}" version)
	if(NOT id STREQUAL name OR NOT declared STREQUAL version)
		message(FATAL_ERROR "${manifest} does not describe ${name} ${version}")
	endif()
	string(JSON count ERROR_VARIABLE missing LENGTH "${project}" platforms)
	if(NOT missing)
		set(platforms)
		math(EXPR last "${count} - 1")
		foreach(i RANGE ${last})
			string(JSON platform GET "${project}" platforms ${i})
			list(APPEND platforms "${platform}")
		endforeach()
		if(NOT FW89_BOARD IN_LIST platforms)
			return()
		endif()
	endif()
	file(RELATIVE_PATH path "${FW89_ROOT}" "${manifest}")
	get_property(store GLOBAL PROPERTY FW89_STORE)
	if(NOT store)
		set(store "{}")
	endif()
	string(JSON store SET "${store}" "${file}" "\"${path}\"")
	set_property(GLOBAL PROPERTY FW89_STORE "${store}")
endfunction()

# Finishes package NAME from its module ELF (VERSION): a standalone module or a .pkg89
# with its other modules and resources. Sets OUT to that file and adds its name to the image's default packages
# (FW89_PACKAGE_FILES, OUT/packages/packages.txt). The files of the global property
# FW89_PACKAGE_RES_<name> go into it too: /app/share/<name> on the phone.
function(fw89_package_finish name elf version out)
	set(dir "${FW89_OUT}/packages")
	get_property(extra GLOBAL PROPERTY FW89_PACKAGE_EXTRA_${name})
	get_property(files GLOBAL PROPERTY FW89_PACKAGE_RES_${name})
	if(NOT name IN_LIST FW89_PACKAGE_NOTICES AND NOT extra AND NOT files)
		get_filename_component(file "${elf}" NAME)
		fw89_package_file("${name}" "${version}" "${file}")
		set(${out} "${elf}" PARENT_SCOPE)
		return()
	endif()
	set(res)
	set(limits)
	if(name MATCHES "^(t9en|t9ru|j2me|codecs)$")
		set(limits --sdk-min 1.0)
	endif()
	if(name IN_LIST FW89_PACKAGE_NOTICES)
		set(lic_args)
		if(FW89_SGOLD_FULL)
			set(lic_args --sgold)
		endif()
		set(lic "${FW89_OUT}/notices/${name}.txt")
		add_custom_command(OUTPUT "${lic}"
			COMMAND "${CMAKE_COMMAND}" -E make_directory "${FW89_OUT}/notices"
			COMMAND ${FW89_PYTHON} "${FW89_ROOT}/tools/licenses/gen_licenses.py"
				--package ${name} ${lic_args} --out "${lic}"
			DEPENDS "${FW89_ROOT}/tools/licenses/licenses.toml" "${FW89_ROOT}/tools/licenses/gen_licenses.py"
			COMMENT "Package notices ${name}" VERBATIM)
		add_custom_target(fw89_notices_${name} DEPENDS "${lic}")
		add_dependencies(fw89_packages fw89_notices_${name})
	endif()
	foreach(f IN LISTS files)
		get_filename_component(base "${f}" NAME)
		list(APPEND res --res "${base}=${f}")
	endforeach()
	add_custom_command(OUTPUT "${dir}/${name}.pkg89"
		COMMAND "${CMAKE_COMMAND}" -E rm -f "${dir}/${name}.elf" "${dir}/${name}.so"
		COMMAND ${FW89_PYTHON} "${FW89_ROOT}/tools/sdk/fw89pkg.py" pkg -o "${dir}/${name}.pkg89"
			--name ${name} --version ${version} ${limits} ${res} "${elf}" ${extra}
		DEPENDS "${elf}" ${extra} ${files} "${FW89_ROOT}/tools/sdk/fw89pkg.py"
		COMMENT "Package ${name}.pkg89" VERBATIM)
	fw89_package_file("${name}" "${version}" "${name}.pkg89")
	set(${out} "${dir}/${name}.pkg89" PARENT_SCOPE)
endfunction()
# A package's module over an erase block keeps its functions where they are from one version to the
# next, as the image does: the store then writes only the blocks that differ (doc/image-layout.md).
function(fw89_module_layout module args_out dep_out)
	set(file "${FW89_ROOT}/sdk/layout/${FW89_BOARD}.${module}.txt")
	set(args --layout "${file}" --layout-out "${FW89_OUT}/packages/layout/${module}.txt")
	if(module MATCHES "^(archives|javavm|codecs|videoengine)$")
		list(APPEND args --compact-layout)
	endif()
	set(${args_out} ${args} PARENT_SCOPE)
	set(dep "${FW89_ROOT}/tools/sdk/layout.py")
	if(EXISTS "${file}")
		list(APPEND dep "${file}")
	endif()
	set(${dep_out} ${dep} PARENT_SCOPE)
endfunction()

function(fw89_app_package name version app_title)
	cmake_parse_arguments(P "HIDDEN" "" "LIBS" ${ARGN})
	set(hidden)
	if(P_HIDDEN)
		set(hidden --hidden)
	endif()
	set(dir "${FW89_OUT}/packages")
	set(objs)
	set(lib_objs)
	# The image's build conditions the apps test, as their built-in copies see them: a debug
	# image's test hooks, the SGOLD phones' folders.
	set(app_defs -DFW89_WIDGET_PACKAGE=1)
	if(FW89_DIAGNOSTICS)
		list(APPEND app_defs -DFW89_DIAGNOSTICS=1)
	endif()
	if(FW89_SGOLD_FULL)
		list(APPEND app_defs -DFW89_SGOLD_FULL=1)
	endif()
	foreach(lib IN LISTS P_LIBS)
		# Modules are ARM code; the image's own code may be Thumb.
		target_compile_options(${lib} PRIVATE -marm)
		list(APPEND lib_objs "$<TARGET_FILE:${lib}>")
	endforeach()
	foreach(src IN LISTS P_UNPARSED_ARGUMENTS)
		get_filename_component(stem "${src}" NAME_WE)
		get_source_file_property(generated "${src}" OBJECT_DEPENDS)
		if(NOT generated)
			set(generated)
		endif()
		set(obj "${dir}/obj/${name}/${stem}.o")
		add_custom_command(OUTPUT "${obj}"
			COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}/obj/${name}"
			COMMAND ${FW89_PYTHON} "${FW89_ROOT}/tools/sdk/fw89pkg.py" cc --sdk "${FW89_OUT}/sdk"
				-Wall -Wextra -Werror ${app_defs} "-I${CMAKE_CURRENT_BINARY_DIR}" -MD -MF "${obj}.d" -c "${CMAKE_CURRENT_SOURCE_DIR}/${src}"
				-o "${obj}"
			DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${src}" ${generated} "${FW89_OUT}/sdk/include.stamp"
				"${FW89_ROOT}/tools/sdk/fw89pkg.py"
			DEPFILE "${obj}.d"
			COMMENT "Package ${name}: ${src}" VERBATIM)
		list(APPEND objs "${obj}")
	endforeach()
	set(elf "${dir}/${name}.elf")
	get_property(extra GLOBAL PROPERTY FW89_PACKAGE_EXTRA_${name})
	if(name IN_LIST FW89_PACKAGE_NOTICES OR extra)
		set(elf "${dir}/obj/${name}/${name}.elf")
	endif()
	set(title --title "${app_title}")
	set(uses)
	get_property(used GLOBAL PROPERTY FW89_PACKAGE_USES_${name})
	foreach(lib IN LISTS used)
		list(APPEND uses --uses ${lib})
	endforeach()
	set(places)
	set(places_dep)
	if(name STREQUAL "archives")
		fw89_module_layout(${name} places places_dep)
	endif()
	add_custom_command(OUTPUT "${elf}"
		COMMAND ${FW89_PYTHON} "${FW89_ROOT}/tools/sdk/fw89pkg.py" elf --sdk "${FW89_OUT}/sdk" ${places}
			--name ${name} --version ${version} --kind ui --entry fw89_app_${name} --firmware ${title} ${hidden} ${uses}
			-o "${elf}" ${objs} ${lib_objs}
		COMMAND_EXPAND_LISTS
		DEPENDS ${objs} ${P_LIBS} ${places_dep} "${FW89_OUT}/sdk/exports.txt" "${FW89_OUT}/sdk/exports-firmware.txt"
			"${FW89_ROOT}/sdk/elf/module.ld"
		COMMENT "Package ${name}.elf" VERBATIM)
	fw89_package_finish(${name} "${elf}" ${version} final)
	add_custom_target(fw89_package_${name} DEPENDS "${final}")
	add_dependencies(fw89_package_${name} fw89_sdk_dir)
	get_property(extra_target GLOBAL PROPERTY FW89_PACKAGE_EXTRA_TARGET_${name})
	if(extra_target)
		add_dependencies(fw89_package_${name} ${extra_target})
	endif()
	add_dependencies(fw89_packages fw89_package_${name})
endfunction()

# FFmpeg as the "ffmpeg" library package (FW89_VIDEO_FFMPEG_PACKAGE, D111): a default package. Its
# HEVC, Theora, VP6 and AC-3 decoders are the "ffmpeg-extra" one, linked to this very build of the
# first (doc/video.md, "Two packages").
if(FW89_VIDEO_FFMPEG_PACKAGE AND TARGET fw89_ffmpeg)
	set(dir "${FW89_OUT}/packages")
	set(elf "${dir}/obj/ffmpeg/ffmpeg.so")
	fw89_package_title(ffmpeg title "FFmpeg video decoders")
	fw89_module_layout(ffmpeg places places_dep)
	# About 60 KiB of SDRAM while the library is open on SGOLD2. See doc/video.md.
	set(ffmpeg_hot)
	set(ffmpeg_hot_args)
	if(FW89_BOARD MATCHES "^sgold2-")
		set(ffmpeg_hot "${FW89_ROOT}/third_party/ffmpeg/package/sgold2.hot")
		set(ffmpeg_hot_args --hot "${ffmpeg_hot}")
	endif()
	add_custom_command(OUTPUT "${elf}"
		COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}/obj/ffmpeg"
		COMMAND ${fw89pkg} cc --sdk "${sdk_out}" -Wall -Werror
			-include "${FW89_FFMPEG_BUILD_H}"
			-c "${FW89_ROOT}/third_party/ffmpeg/package/package.c" -o "${dir}/obj/ffmpeg/package.o"
		COMMAND ${fw89pkg} elf --sdk "${sdk_out}" ${title} ${ffmpeg_hot_args} ${places} -o "${elf}"
			"${dir}/obj/ffmpeg/package.o" "$<TARGET_OBJECTS:fw89_ffmpeg>"
		COMMAND_EXPAND_LISTS
		DEPENDS fw89_ffmpeg "${FW89_FFMPEG_BUILD_H}" ${ffmpeg_hot} ${places_dep}
			"${FW89_ROOT}/third_party/ffmpeg/package/package.c" "${FW89_ROOT}/third_party/ffmpeg/package/exports_extra.h"
			"${sdk_out}/include.stamp" "${sdk_out}/exports.txt" "${FW89_ROOT}/tools/sdk/fw89pkg.py"
			"${FW89_ROOT}/sdk/elf/module.ld"
		COMMENT "Package ffmpeg.so" VERBATIM)
	fw89_package_finish(ffmpeg "${elf}" 9.1 final)
	add_custom_target(fw89_package_ffmpeg DEPENDS "${final}")
	add_dependencies(fw89_package_ffmpeg fw89_sdk_dir fw89_ffmpeg_build)
	add_dependencies(fw89_packages fw89_package_ffmpeg)

	set(base "${elf}")
	set(elf "${dir}/obj/ffmpeg-extra/ffmpeg-extra.so")
	fw89_package_title(ffmpeg-extra title "Extra video codecs")
	fw89_module_layout(ffmpeg-extra places places_dep)
	add_custom_command(OUTPUT "${elf}"
		COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}/obj/ffmpeg-extra"
		COMMAND ${fw89pkg} cc --sdk "${sdk_out}" -Wall -Werror
			-c "${FW89_ROOT}/third_party/ffmpeg/package/package_extra.c" -o "${dir}/obj/ffmpeg-extra/package.o"
		COMMAND ${fw89pkg} elf --sdk "${sdk_out}" ${title} --lib "${base}" ${places} -o "${elf}"
			"${dir}/obj/ffmpeg-extra/package.o" "$<TARGET_OBJECTS:fw89_ffmpeg_extra>"
		COMMAND_EXPAND_LISTS
		DEPENDS fw89_ffmpeg_extra "${base}" ${places_dep}
			"${FW89_ROOT}/third_party/ffmpeg/package/package_extra.c" "${FW89_ROOT}/third_party/ffmpeg/package/extra.h"
			"${sdk_out}/include.stamp" "${sdk_out}/exports.txt" "${FW89_ROOT}/tools/sdk/fw89pkg.py"
			"${FW89_ROOT}/sdk/elf/module.ld"
		COMMENT "Package ffmpeg-extra.so" VERBATIM)
	fw89_package_finish(ffmpeg-extra "${elf}" 9.1 final)
	add_custom_target(fw89_package_ffmpeg-extra DEPENDS "${final}")
	add_dependencies(fw89_package_ffmpeg-extra fw89_package_ffmpeg)
	add_dependencies(fw89_packages fw89_package_ffmpeg-extra)
endif()

# The video engine as the video package's "videoengine" library (FW89_VIDEO_ENGINE_PACKAGE, D131),
# with Opus and lib/tags' frame.c; fw89_app_package bundles it with the player.
if(FW89_VIDEO_ENGINE_PACKAGE)
	set(dir "${FW89_OUT}/packages")
	set(elf "${dir}/obj/video/videoengine.so")
	set(engine_defs)
	if(FW89_DIAGNOSTICS)
		set(engine_defs -DFW89_DIAGNOSTICS=1)
	endif()
	foreach(lib fw89_video fw89_video_names fw89_codec_opus)
		target_compile_options(${lib} PRIVATE -marm)
	endforeach()
	fw89_package_title(videoengine title "Video engine")
	fw89_module_layout(videoengine places places_dep)
	add_custom_command(OUTPUT "${elf}"
		COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}/obj/video"
		COMMAND ${fw89pkg} cc --sdk "${sdk_out}" -Wall -Werror ${engine_defs}
			-c "${FW89_ROOT}/services/video/src/package.c" -o "${dir}/obj/video/package.o"
		COMMAND ${fw89pkg} elf --sdk "${sdk_out}" --firmware ${title}
			--hot "${FW89_ROOT}/services/video/videoengine.hot" --uses ffmpeg ${places}
			-o "${elf}" "${dir}/obj/video/package.o"
			"$<TARGET_FILE:fw89_video>" "$<TARGET_FILE:fw89_video_names>"
			"$<TARGET_FILE:fw89_codec_opus>"
			"$<TARGET_FILE:fw89_tags>"
		DEPENDS ${places_dep} fw89_video fw89_video_names fw89_codec_opus fw89_tags
			"${FW89_ROOT}/services/video/src/package.c" "${FW89_ROOT}/services/video/videoengine.hot"
			"${sdk_out}/include.stamp"
			"${sdk_out}/exports.txt" "${sdk_out}/exports-firmware.txt"
			"${FW89_ROOT}/tools/sdk/fw89pkg.py"
			"${FW89_ROOT}/sdk/elf/module.ld"
		COMMENT "Package video: videoengine.so" VERBATIM)
	add_custom_target(fw89_videoengine_elf DEPENDS "${elf}")
	add_dependencies(fw89_videoengine_elf fw89_sdk_dir)
	set_property(GLOBAL PROPERTY FW89_PACKAGE_EXTRA_video "${elf}")
	set_property(GLOBAL PROPERTY FW89_PACKAGE_USES_video videoengine)
	set_property(GLOBAL PROPERTY FW89_PACKAGE_EXTRA_TARGET_video fw89_videoengine_elf)
endif()

# The Java VM as the j2me package's "javavm" library (FW89_JAVA_PACKAGE, D131), with phoneME and
# the pieces of Mbed TLS its digests use; fw89_app_package bundles it with the Java app.
if(TARGET fw89_javavm)
	set(dir "${FW89_OUT}/packages")
	set(elf "${dir}/obj/j2me/javavm.so")
	file(GLOB rom_objects CONFIGURE_DEPENDS "${FW89_PHONEME}/lib/ROMImage*.o")
	set(P "${FW89_PHONEME}/lib")
	set(phoneme "${P}/NativesTable.o" ${rom_objects} "${P}/libjvm.a" "${P}/libpcsl_memory.a"
		"${P}/libpcsl_print.a" "${P}/libpcsl_string.a" "${P}/libpcsl_file.a")
	foreach(lib fw89_lodepng fw89_miniz fw89_mbedtls)
		target_compile_options(${lib} PRIVATE -marm)
	endforeach()
	fw89_package_title(javavm title "Java virtual machine")
	fw89_module_layout(javavm places places_dep)
	add_custom_command(OUTPUT "${elf}"
		COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}/obj/j2me"
		COMMAND ${fw89pkg} cc --sdk "${sdk_out}" -Wall -Werror
			-c "${FW89_ROOT}/services/java/src/package.c" -o "${dir}/obj/j2me/package.o"
		COMMAND ${fw89pkg} elf --sdk "${sdk_out}" --firmware ${title}
			--hot "${FW89_ROOT}/services/java/javavm.hot" ${places}
			-o "${elf}" "${dir}/obj/j2me/package.o"
			"$<TARGET_FILE:fw89_javavm>" ${phoneme} "$<TARGET_FILE:fw89_lodepng>"
			"$<TARGET_FILE:fw89_miniz>" "$<TARGET_FILE:fw89_mbedtls>"
		DEPENDS ${places_dep} fw89_javavm fw89_lodepng fw89_miniz fw89_mbedtls ${phoneme}
			"${FW89_ROOT}/services/java/src/package.c" "${FW89_ROOT}/services/java/javavm.hot"
			"${sdk_out}/include.stamp"
			"${sdk_out}/exports.txt" "${sdk_out}/exports-firmware.txt"
			"${FW89_ROOT}/tools/sdk/fw89pkg.py"
			"${FW89_ROOT}/sdk/elf/module.ld"
		COMMENT "Package j2me: javavm.so" VERBATIM)
	add_custom_target(fw89_javavm_elf DEPENDS "${elf}")
	add_dependencies(fw89_javavm_elf fw89_sdk_dir)
	set_property(GLOBAL PROPERTY FW89_PACKAGE_EXTRA_j2me "${elf}")
	set_property(GLOBAL PROPERTY FW89_PACKAGE_RES_j2me "${FW89_ROOT}/build/midp20/midp20.jar")
	set_property(GLOBAL PROPERTY FW89_PACKAGE_USES_j2me javavm)
	set_property(GLOBAL PROPERTY FW89_PACKAGE_EXTRA_TARGET_j2me fw89_javavm_elf)
endif()

# The "codecs" package (D131), whose libraries the image opens for a stream: Ogg Vorbis and AMR-WB,
# and with FW89_CODEC_LIBRARIES dr_flac, PacketVideo's AAC and MP3 decoders and the AAC encoder.
if(TARGET fw89_audiod_codecs)
	set(dir "${FW89_OUT}/packages")
	set(codec_elfs)
	file(READ "${FW89_ROOT}/packages/codecs/fw89.json" codecs_manifest)
	string(JSON codecs_version GET "${codecs_manifest}" version)
	# NAME, its package.c and .hot (or none), its TITLE, and its archives.
	function(fw89_codec_library name src hot title_text)
		set(codec_defines)
		if(name STREQUAL "codecs")
			list(APPEND codec_defines "-DFW89_CODECS_VERSION=\"${codecs_version}\"")
		endif()
		if(FW89_CODEC_LIBRARIES)
			list(APPEND codec_defines -DFW89_AUDIO_FILTER_EXPORT)
		endif()
		set(elf "${dir}/obj/codecs/${name}.so")
		set(archives)
		foreach(lib IN LISTS ARGN)
			target_compile_options(${lib} PRIVATE -marm)
			list(APPEND archives "$<TARGET_FILE:${lib}>")
		endforeach()
		set(hot_args)
		if(hot)
			set(hot_args --hot "${hot}")
		endif()
		fw89_package_title(${name} title "${title_text}")
		fw89_module_layout(${name} places places_dep)
		add_custom_command(OUTPUT "${elf}"
			COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}/obj/codecs"
			COMMAND ${fw89pkg} cc --sdk "${sdk_out}" -Wall -Werror
				${codec_defines} -c "${src}" -o "${dir}/obj/codecs/${name}.o"
			COMMAND ${fw89pkg} elf --sdk "${sdk_out}" --firmware ${title}
				${hot_args} ${places} -o "${elf}" "${dir}/obj/codecs/${name}.o" ${archives}
			DEPENDS ${ARGN} "${src}" ${hot} ${places_dep} "${sdk_out}/include.stamp"
				"${sdk_out}/exports.txt" "${sdk_out}/exports-firmware.txt"
				"${FW89_ROOT}/tools/sdk/fw89pkg.py"
				"${FW89_ROOT}/sdk/elf/module.ld"
			COMMENT "Package codecs: ${name}.so" VERBATIM)
		set(codec_elfs ${codec_elfs} "${elf}" PARENT_SCOPE)
	endfunction()
	set(dec "${FW89_ROOT}/services/audiod/decoder")
	fw89_codec_library(codecs "${dec}/src/package.c" "${dec}/codecs.hot" "Audio codecs"
		fw89_audiod_codecs fw89_codec_amrwb)
	fw89_codec_library(vorbisdec "${dec}/src/package_vorbisdec.c" "${dec}/vorbisdec.hot"
		"Vorbis decoder" fw89_audiod_vorbisdec fw89_codec_tremor)
	if(FW89_CODEC_LIBRARIES)
		fw89_codec_library(flacdec "${dec}/src/package_flacdec.c" "${dec}/flacdec.hot" "FLAC decoder"
			fw89_audiod_flacdec fw89_codec_drflac)
		fw89_codec_library(aacdec "${dec}/src/package_aacdec.c" "${dec}/aacdec.hot" "HE-AAC decoder"
			fw89_audiod_aacdec fw89_codec_pvaac)
		fw89_codec_library(mp3dec "${dec}/src/package_mp3dec.c" "${dec}/mp3dec.hot" "MPEG-2.5 decoder"
			fw89_audiod_mp3dec fw89_codec_pvmp3)
		set(enc "${FW89_ROOT}/services/audiod/encoder")
		fw89_codec_library(aacenc "${enc}/src/package.c" "${enc}/aacenc.hot" "AAC encoder"
			fw89_aacenc_lib fw89_codec_voaacenc)
	endif()
	list(POP_FRONT codec_elfs elf)
	set_property(GLOBAL PROPERTY FW89_PACKAGE_EXTRA_codecs ${codec_elfs})
	fw89_package_finish(codecs "${elf}" "${codecs_version}" final)
	add_custom_target(fw89_package_codecs DEPENDS "${final}")
	add_dependencies(fw89_package_codecs fw89_sdk_dir)
	add_dependencies(fw89_packages fw89_package_codecs)
endif()

# The SSH server as the "ssh" library package (D219, doc/pan-ssh.md): Dropbear and NSH from NuttX's
# libapps.a, opened by services/bluetooth while the server runs.
if(TARGET fw89_bluetooth)
	set(dir "${FW89_OUT}/packages")
	set(elf "${dir}/obj/ssh/ssh.so")
	set(libapps "${NUTTX_EXPORT}/libs/libapps.a")
	fw89_package_title(ssh title "SSH server")
	fw89_module_layout(ssh places places_dep)
	# NuttX appends objects to libapps.a in parallel build order.
	add_custom_command(OUTPUT "${elf}"
		COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}/obj/ssh"
		COMMAND ${fw89pkg} cc --sdk "${sdk_out}" -Wall -Werror -I "${FW89_ROOT}/platform/include"
			-c "${FW89_ROOT}/os/nuttx/adapters/ssh.c" -o "${dir}/obj/ssh/ssh.o"
		COMMAND ${fw89pkg} elf --sdk "${sdk_out}" --firmware --sort-members ${title} ${places} -o "${elf}"
			"${dir}/obj/ssh/ssh.o" "${libapps}"
		DEPENDS "${libapps}" ${places_dep} "${FW89_ROOT}/os/nuttx/adapters/ssh.c"
			"${FW89_ROOT}/platform/include/platform/ssh.h" "${sdk_out}/include.stamp"
			"${sdk_out}/exports.txt" "${sdk_out}/exports-firmware.txt"
			"${FW89_ROOT}/tools/sdk/fw89pkg.py" "${FW89_ROOT}/sdk/elf/module.ld"
		COMMENT "Package ssh.so" VERBATIM)
	fw89_package_finish(ssh "${elf}" 1.0 final)
	add_custom_target(fw89_package_ssh DEPENDS "${final}")
	add_dependencies(fw89_package_ssh fw89_sdk_dir)
	add_dependencies(fw89_packages fw89_package_ssh)
endif()

fw89_tls_roots(FW89_TLS_ROOTS_C)
add_library(fw89_sdk_impl STATIC
	"${exports_c}"
	src/api_table.c
	src/app_path.c
	src/audio.c
	src/pcm.c
	src/cell.c
	src/contacts.c
	src/bluetooth.c
	src/fs.c
	src/ima.c
	src/download.c
	src/log_zip.c
	src/gzip.c
	src/inflate.c
	src/jar.c
	src/jar_icon.c
	src/jar_icons.c
	src/jars.c
	src/java.c
	src/picture.c
	src/media.c
	src/port.c
	src/program.c
	src/threads.c
	src/settings.c
	src/pkgzip.c
	src/store.c
	src/rate.c
	src/release.c
	src/release_json.c
	src/update_state.c
	src/store_packages.c
	src/surface.c
	src/telephony.c
	src/text.c
	src/tls.c
	src/vcard.c
	src/video.c
	${FW89_TLS_ROOTS_C}
)
add_dependencies(fw89_sdk_impl fw89_sdk_api_check)
if(FW89_SLOTS)
	target_compile_definitions(fw89_sdk_impl PRIVATE FW89_SLOTS)
endif()
target_include_directories(fw89_sdk_impl PUBLIC src PRIVATE . "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(fw89_sdk_impl PUBLIC fw89_sdk PRIVATE fw89_settings fw89_safefile fw89_path
	fw89_text fw89_bus fw89_audiod fw89_mediad fw89_platform fw89_java_core PRIVATE fw89_mbedtls
	fw89_miniz fw89_picture ${FW89_VIDEO_CORE} fw89_elfload fw89_appstore)
# fw89/archive.h: the archives package carries it when it is one (D131), the image then has
# only src/archive_none.c.
add_library(fw89_sdk_archive STATIC src/archive.c)
target_link_libraries(fw89_sdk_archive PRIVATE fw89_sdk fw89_archive)
if("archives" IN_LIST FW89_PACKAGED)
	target_sources(fw89_sdk_impl PRIVATE src/archive_none.c)
else()
	target_link_libraries(fw89_sdk_impl PRIVATE fw89_sdk_archive)
endif()
if(FW89_SGOLD_FULL AND FW89_RAMBOOT) # no apps/market
	target_sources(fw89_sdk_impl PRIVATE src/fetch_none.c)
endif()
if(FW89_TELEPHONY)
	target_compile_definitions(fw89_sdk_impl PRIVATE FW89_SDK_MESSAGING)
	target_link_libraries(fw89_sdk_impl PRIVATE fw89_telephony_if)
else()
	# telephony.c compiles without the stack too: the headers alone
	target_include_directories(fw89_sdk_impl PRIVATE "${FW89_ROOT}/services/telephony/include")
endif()
target_compile_definitions(fw89_sdk_impl PRIVATE _POSIX_C_SOURCE=200809L)
if(TARGET fw89_bluetooth)
	target_link_libraries(fw89_sdk_impl PRIVATE fw89_bluetooth fw89_audiod_headset)
	target_compile_definitions(fw89_sdk_impl PRIVATE FW89_SDK_BLUETOOTH)
endif()

if(FW89_CODEC_LIBRARIES)
	target_compile_definitions(fw89_sdk_impl PRIVATE FW89_CODEC_LIBRARIES)
	target_link_libraries(fw89_sdk_impl PRIVATE fw89_aacenc)
endif()
target_sources(fw89_sdk_impl PRIVATE src/camera.c src/screenrec.c)
target_link_libraries(fw89_sdk_impl PRIVATE fw89_encode fw89_aacenc)
if(FW89_HAS_CAMERA)
	target_compile_definitions(fw89_sdk_impl PRIVATE FW89_HAS_CAMERA)
	target_link_libraries(fw89_sdk_impl PRIVATE fw89_aacenc)
endif()
