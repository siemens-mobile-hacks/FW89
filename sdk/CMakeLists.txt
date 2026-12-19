# SPDX-License-Identifier: MIT
if(FW89_SGOLD_SHELL)
	add_library(fw89_lodepng STATIC "${FW89_ROOT}/third_party/lodepng/lodepng.c")
	target_include_directories(fw89_lodepng PUBLIC "${FW89_ROOT}/third_party/lodepng")
	target_compile_definitions(fw89_lodepng PUBLIC LODEPNG_NO_COMPILE_ENCODER
		LODEPNG_NO_COMPILE_DISK LODEPNG_NO_COMPILE_ANCILLARY_CHUNKS LODEPNG_NO_COMPILE_CPP)
	target_compile_options(fw89_lodepng PRIVATE -w)
	add_library(fw89_sdk_impl STATIC src/port.c src/inflate.c src/audio.c src/telephony.c)
	target_include_directories(fw89_sdk_impl PRIVATE "${FW89_ROOT}/services/audiod/include"
		"${FW89_ROOT}/services/telephony/include" "${FW89_ROOT}/platform/include")
	target_link_libraries(fw89_sdk_impl PRIVATE fw89_sdk fw89_lodepng fw89_bus fw89_audiod)
	return()
endif()
#
# sdk/: the SDK's implementation outside ui/ (sdk/README.md). Its public headers are the
# fw89_sdk interface target of the top-level CMakeLists.txt; the UI calls (fw89/ui.h, the
# timers, events and phone settings) are implemented in ui/, which links this library.
# src/tls.c is the TLS client of fw89/tls.h on Mbed TLS (third_party/tls, third_party/mbedtls),
# with the root bundle of assets/tls/cacert.pem as the build generates it. src/inflate.c is
# fw89_inflate on lodepng's inflate (fw89_lodepng, services/mediad).
# The build fails when sdk/fw89_api_table.h no longer matches the headers.
set(stamp "${CMAKE_CURRENT_BINARY_DIR}/api_table.checked")
file(GLOB headers CONFIGURE_DEPENDS "${FW89_ROOT}/sdk/include/fw89/*.h")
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
add_custom_command(OUTPUT "${exports_c}" "${sdk_out}/exports.txt"
	COMMAND "${CMAKE_COMMAND}" -E make_directory "${sdk_out}"
	COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/sdk/gen_api_table.py" --exports-c "${exports_c}"
		--exports-txt "${sdk_out}/exports.txt"
	DEPENDS "${FW89_ROOT}/tools/sdk/gen_api_table.py" "${FW89_ROOT}/sdk/exports-libc.txt" ${headers}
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
# OUT/sdk/examples/*.elf and shout.pkg89.
set(examples "${sdk_out}/examples")
set(fw89pkg "${FW89_PYTHON}" "${FW89_ROOT}/tools/sdk/fw89pkg.py")
set(templates "${FW89_ROOT}/sdk/templates")
set(example_outputs)
function(fw89_sdk_example name src)
	cmake_parse_arguments(E "" "DIR" "LIBS" ${ARGN})
	if(NOT E_DIR)
		set(E_DIR "${templates}")
	endif()
	set(lib_args)
	set(lib_deps)
	foreach(lib IN LISTS E_LIBS)
		list(APPEND lib_args --lib "${examples}/${lib}.elf")
		list(APPEND lib_deps "${examples}/${lib}.elf")
	endforeach()
	add_custom_command(OUTPUT "${examples}/${name}.elf"
		COMMAND "${CMAKE_COMMAND}" -E make_directory "${examples}"
		COMMAND ${fw89pkg} cc --sdk "${sdk_out}" -Wall -Wextra -Werror -c "${E_DIR}/${src}"
			-o "${examples}/${name}.o"
		COMMAND ${fw89pkg} elf --sdk "${sdk_out}" ${lib_args} -o "${examples}/${name}.elf"
			"${examples}/${name}.o"
		DEPENDS "${E_DIR}/${src}" "${sdk_out}/include.stamp" "${sdk_out}/exports.txt"
			"${FW89_ROOT}/tools/sdk/fw89pkg.py" "${FW89_ROOT}/sdk/elf/module.ld" ${lib_deps}
		COMMENT "SDK example ${name}" VERBATIM)
	set(example_outputs ${example_outputs} "${examples}/${name}.elf" PARENT_SCOPE)
endfunction()
fw89_sdk_example(hello console/hello.c)
fw89_sdk_example(counter ui-app/counter.c)
fw89_sdk_example(textutil library/textutil.c)
fw89_sdk_example(shout package/shout.c LIBS textutil)
# Programs of the emulator tests (test/emu/programs_test.py).
foreach(prog fault spin huge leak hot)
	fw89_sdk_example(${prog} ${prog}.c DIR "${FW89_ROOT}/test/emu/programs")
endforeach()
add_custom_command(OUTPUT "${examples}/shout.pkg89"
	COMMAND ${fw89pkg} pkg -o "${examples}/shout.pkg89" --name shout --version 1.0
		--res "motd.txt=${templates}/package/motd.txt" "${examples}/textutil.elf"
		"${examples}/shout.elf"
	DEPENDS "${examples}/textutil.elf" "${examples}/shout.elf" "${templates}/package/motd.txt"
	COMMENT "SDK example shout.pkg89" VERBATIM)
add_custom_target(fw89_sdk_examples ALL DEPENDS ${example_outputs} "${examples}/shout.pkg89")

# An app of apps/ as a UI-app package (FW89_PACKAGED_APPS, D127): OUT/packages/<name>.elf, built
# with the SDK as a developer's app is.
add_custom_target(fw89_packages ALL)

# The packages that carry licence texts (tools/licenses/licenses.toml, "package"): there
# OUT/packages/<name>.pkg89, the module with share/LICENSES.txt, which About lists once installed.
file(STRINGS "${FW89_ROOT}/tools/licenses/licenses.toml" _notice_lines REGEX "^package = ")
set(FW89_PACKAGE_NOTICES)
foreach(_l IN LISTS _notice_lines)
	string(REGEX REPLACE "^package = \"([^\"]+)\".*" "\\1" _p "${_l}")
	list(APPEND FW89_PACKAGE_NOTICES ${_p})
endforeach()
list(REMOVE_DUPLICATES FW89_PACKAGE_NOTICES)
# The apps' packages are made in their own directories.
set(FW89_PACKAGE_NOTICES "${FW89_PACKAGE_NOTICES}" CACHE INTERNAL "")

# Finishes package NAME from its module ELF (VERSION): the .elf itself, or the .pkg89 with its
# licence texts. Sets OUT to what the image's default packages take.
function(fw89_package_finish name elf version out)
	set(dir "${FW89_OUT}/packages")
	if(NOT name IN_LIST FW89_PACKAGE_NOTICES)
		set(${out} "${elf}" PARENT_SCOPE)
		return()
	endif()
	set(lic "${dir}/obj/${name}/LICENSES.txt")
	add_custom_command(OUTPUT "${dir}/${name}.pkg89"
		COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}/obj/${name}"
		COMMAND ${FW89_PYTHON} "${FW89_ROOT}/tools/licenses/gen_licenses.py" --package ${name}
			--out "${lic}"
		COMMAND "${CMAKE_COMMAND}" -E rm -f "${dir}/${name}.elf"
		COMMAND ${FW89_PYTHON} "${FW89_ROOT}/tools/sdk/fw89pkg.py" pkg -o "${dir}/${name}.pkg89"
			--name ${name} --version ${version} --res "LICENSES.txt=${lic}" "${elf}"
		DEPENDS "${elf}" "${FW89_ROOT}/tools/licenses/licenses.toml"
			"${FW89_ROOT}/tools/licenses/gen_licenses.py" "${FW89_ROOT}/tools/sdk/fw89pkg.py"
		COMMENT "Package ${name}.pkg89" VERBATIM)
	set(${out} "${dir}/${name}.pkg89" PARENT_SCOPE)
endfunction()
function(fw89_app_package name)
	cmake_parse_arguments(P "" "" "LIBS" ${ARGN})
	set(dir "${FW89_OUT}/packages")
	set(objs)
	set(lib_objs)
	# The image's build conditions the apps test, as their built-in copies see them: a debug
	# image's test hooks, the SGOLD phones' folders.
	set(debug_defs)
	if(CMAKE_BUILD_TYPE STREQUAL "Debug")
		list(APPEND debug_defs -DFW89_DEBUG=1)
	endif()
	if(FW89_SGOLD_FULL)
		list(APPEND debug_defs -DFW89_SGOLD_FULL=1)
	endif()
	foreach(lib IN LISTS P_LIBS)
		# Modules are ARM code; the image's own code may be Thumb.
		target_compile_options(${lib} PRIVATE -marm)
		list(APPEND lib_objs "$<TARGET_FILE:${lib}>")
	endforeach()
	foreach(src IN LISTS P_UNPARSED_ARGUMENTS)
		get_filename_component(stem "${src}" NAME_WE)
		set(obj "${dir}/obj/${name}/${stem}.o")
		add_custom_command(OUTPUT "${obj}"
			COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}/obj/${name}"
			COMMAND ${FW89_PYTHON} "${FW89_ROOT}/tools/sdk/fw89pkg.py" cc --sdk "${FW89_OUT}/sdk"
				-Wall -Wextra -Werror ${debug_defs} -MD -MF "${obj}.d" -c "${CMAKE_CURRENT_SOURCE_DIR}/${src}"
				-o "${obj}"
			DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${src}" "${FW89_OUT}/sdk/include.stamp"
				"${FW89_ROOT}/tools/sdk/fw89pkg.py"
			DEPFILE "${obj}.d"
			COMMENT "Package ${name}: ${src}" VERBATIM)
		list(APPEND objs "${obj}")
	endforeach()
	set(elf "${dir}/${name}.elf")
	if(name IN_LIST FW89_PACKAGE_NOTICES)
		set(elf "${dir}/obj/${name}/${name}.elf")
	endif()
	add_custom_command(OUTPUT "${elf}"
		COMMAND ${FW89_PYTHON} "${FW89_ROOT}/tools/sdk/fw89pkg.py" elf --sdk "${FW89_OUT}/sdk"
			--name ${name} --version 1.0 --kind ui --entry fw89_app_${name} -o "${elf}"
			${objs} ${lib_objs}
		COMMAND_EXPAND_LISTS
		DEPENDS ${objs} ${P_LIBS} "${FW89_OUT}/sdk/exports.txt" "${FW89_ROOT}/sdk/elf/module.ld"
		COMMENT "Package ${name}.elf" VERBATIM)
	fw89_package_finish(${name} "${elf}" 1.0 final)
	add_custom_target(fw89_package_${name} DEPENDS "${final}")
	add_dependencies(fw89_package_${name} fw89_sdk_dir)
	add_dependencies(fw89_packages fw89_package_${name})
endfunction()

# FFmpeg as the "ffmpeg" library package (FW89_VIDEO_FFMPEG_PACKAGE, D111): a default package.
if(FW89_VIDEO_FFMPEG_PACKAGE AND TARGET fw89_ffmpeg)
	set(dir "${FW89_OUT}/packages")
	set(elf "${dir}/obj/ffmpeg/ffmpeg.elf")
	add_custom_command(OUTPUT "${elf}"
		COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}/obj/ffmpeg"
		COMMAND ${fw89pkg} cc --sdk "${sdk_out}" -Wall -Werror
			-c "${FW89_ROOT}/third_party/ffmpeg/package/package.c" -o "${dir}/obj/ffmpeg/package.o"
		COMMAND ${fw89pkg} elf --sdk "${sdk_out}" -o "${elf}"
			"${dir}/obj/ffmpeg/package.o" "$<TARGET_OBJECTS:fw89_ffmpeg>"
		COMMAND_EXPAND_LISTS
		DEPENDS fw89_ffmpeg "${FW89_ROOT}/third_party/ffmpeg/package/package.c"
			"${sdk_out}/include.stamp" "${sdk_out}/exports.txt" "${FW89_ROOT}/tools/sdk/fw89pkg.py"
		COMMENT "Package ffmpeg.elf" VERBATIM)
	fw89_package_finish(ffmpeg "${elf}" 9.1 final)
	add_custom_target(fw89_package_ffmpeg DEPENDS "${final}")
	add_dependencies(fw89_package_ffmpeg fw89_sdk_dir)
	add_dependencies(fw89_packages fw89_package_ffmpeg)
endif()

fw89_tls_roots(FW89_TLS_ROOTS_C)
add_library(fw89_sdk_impl STATIC
	"${exports_c}"
	src/api_table.c
	src/audio.c
	src/cell.c
	src/bluetooth.c
	src/fs.c
	src/inflate.c
	src/java.c
	src/picture.c
	src/media.c
	src/port.c
	src/program.c
	src/settings.c
	src/store.c
	src/surface.c
	src/telephony.c
	src/text.c
	src/tls.c
	src/video.c
	${FW89_TLS_ROOTS_C}
)
add_dependencies(fw89_sdk_impl fw89_sdk_api_check)
target_include_directories(fw89_sdk_impl PUBLIC src PRIVATE . "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(fw89_sdk_impl PUBLIC fw89_sdk PRIVATE fw89_settings fw89_safefile fw89_path
	fw89_text fw89_bus fw89_audiod fw89_mediad fw89_platform fw89_java_core PRIVATE fw89_mbedtls
	fw89_lodepng fw89_picture fw89_video fw89_elfload fw89_appstore)
# fw89/archive.h: the documents package carries it when it is one (D127), the image then has
# only src/archive_none.c.
add_library(fw89_sdk_archive STATIC src/archive.c)
target_link_libraries(fw89_sdk_archive PRIVATE fw89_sdk fw89_archive)
if("documents" IN_LIST FW89_PACKAGED)
	target_sources(fw89_sdk_impl PRIVATE src/archive_none.c)
else()
	target_link_libraries(fw89_sdk_impl PRIVATE fw89_sdk_archive)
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
	target_link_libraries(fw89_sdk_impl PRIVATE fw89_bluetooth)
	target_compile_definitions(fw89_sdk_impl PRIVATE FW89_SDK_BLUETOOTH)
endif()
