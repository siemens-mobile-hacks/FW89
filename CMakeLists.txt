# SPDX-License-Identifier: MIT
#
# FW89's firmware userland, built against NuttX's "make export" and linked into the image
# (doc/architecture.md section 4 "Building an image", doc/development.md "Building FW89").
# tools/fw89.py configures it; it is not meant to be run by hand:
#
#   cmake -S . -B build/<board>/cmake -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/arm-none-eabi.cmake
#     -DFW89_BOARD=<board> -DFW89_OUT=build/<board> -DNUTTX_EXPORT=<unpacked export>
#     -DNUTTX_HEAD_OBJ=<chip head object> -DFW89_LDSCRIPT=<preprocessed ld.script>
#
# Layers (doc/architecture.md#layers): every lib/<name>/, services/<name>/, sdk/, ui/ and
# apps/<name>/ directory with a CMakeLists.txt is added with its layer's rules. Each target gets
# only the include paths of what it links, and tools/check_includes.py runs in front of the
# compiler, so a header the layer may not include fails the build.
cmake_minimum_required(VERSION 3.20)
project(fw89 C ASM)

foreach(var FW89_BOARD FW89_OUT NUTTX_EXPORT NUTTX_HEAD_OBJ FW89_LDSCRIPT)
	if(NOT ${var})
		message(FATAL_ERROR "${var} is not set; build with tools/fw89.py build")
	endif()
endforeach()
set(FW89_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(FW89_PYTHON "${Python3_EXECUTABLE}" CACHE FILEPATH "Python for tools/check_includes.py")

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Headers: the export's (NuttX's libc and POSIX) and GCC's own (stddef.h, stdarg.h, float.h,
# stdatomic.h), nothing from newlib.
execute_process(COMMAND ${CMAKE_C_COMPILER} -print-file-name=include
	OUTPUT_VARIABLE gcc_include OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
include_directories(SYSTEM "${NUTTX_EXPORT}/include")
# GCC's directory goes in as an option: CMake drops it from include_directories() as one of the
# compiler's implicit directories, which -nostdinc removes. It follows the export's.
add_compile_options(-nostdinc "SHELL:-isystem ${gcc_include}")
add_compile_definitions(__NuttX__)

# __FILE__ in the Osmocom logs and asserts: no folders of the machine that builds.
add_compile_options("-fmacro-prefix-map=${FW89_ROOT}/=" "-fmacro-prefix-map=${CMAKE_BINARY_DIR}/="
	"-fmacro-prefix-map=${FW89_ROOT}/build/osmocom-src/=")
# ccache passes the compiler the paths relative to this directory (tools/fw89.py, compiler_launcher):
# the same names for them. The last option that matches counts.
file(RELATIVE_PATH image "${FW89_ROOT}/build" "${FW89_OUT}")
file(RELATIVE_PATH from_out "${CMAKE_BINARY_DIR}" "${FW89_OUT}")
file(RELATIVE_PATH from_build "${CMAKE_BINARY_DIR}" "${FW89_ROOT}/build")
file(RELATIVE_PATH from_root "${CMAKE_BINARY_DIR}" "${FW89_ROOT}")
foreach(var image from_out from_build from_root)
	string(REGEX REPLACE "/+$" "" ${var} "${${var}}")
endforeach()
add_compile_options("-fmacro-prefix-map=${from_out}/=build/${image}/" "-fmacro-prefix-map=${from_build}/=build/"
	"-fmacro-prefix-map=${from_build}/osmocom-src/=" "-fmacro-prefix-map=${from_root}/="
	"-fdebug-prefix-map=${FW89_ROOT}=.")

# All application images include the console. The small S66 cable targets have
# their own diagnostics and fit in 8 MiB of RAM.
set(CMAKE_BUILD_TYPE Firmware)
set(CMAKE_C_FLAGS_FIRMWARE "-Os -g")
if(NOT FW89_BOARD STREQUAL "s66" AND NOT (FW89_BOARD STREQUAL "sgold" AND FW89_RAMBOOT))
	set(FW89_DIAGNOSTICS ON)
	set(CMAKE_C_FLAGS_FIRMWARE "-Og -g -DFW89_DIAGNOSTICS=1 -DSIEGSM_DEBUG=1")
endif()

# Targets compiled as ARM instead of Thumb: everything defined under third_party/codecs/,
# plus the targets named here.
set(FW89_ARM_CODE)

# The SDK headers, the only FW89 headers apps see (sdk/README.md).
add_library(fw89_sdk INTERFACE)
target_include_directories(fw89_sdk INTERFACE "${FW89_ROOT}/sdk/include")

# platform/'s public headers. platform/ itself is compiled into NuttX's chip library
# (os/nuttx/arch/pmb887x/Make.defs), which the image links.
add_subdirectory(platform/lz4)
add_library(fw89_platform INTERFACE)
target_include_directories(fw89_platform INTERFACE "${FW89_ROOT}/platform/include"
	"${FW89_ROOT}/third_party/siegsm/include")

function(fw89_targets_in dir out)
	get_directory_property(targets DIRECTORY "${dir}" BUILDSYSTEM_TARGETS)
	get_directory_property(subdirs DIRECTORY "${dir}" SUBDIRECTORIES)
	foreach(sub IN LISTS subdirs)
		fw89_targets_in("${sub}" more)
		list(APPEND targets ${more})
	endforeach()
	set(${out} ${targets} PARENT_SCOPE)
endfunction()

# Adds a directory; its own targets get the layer's warnings and include check. Targets whose
# sources are third-party code (under third_party/) are left as they are.
function(fw89_add_layer dir layer)
	# services/init starts the UI: the init layer is services plus ui/include (check_includes.py).
	if(dir STREQUAL "services/init")
		set(layer init)
	endif()
	add_subdirectory("${dir}")
	fw89_targets_in("${CMAKE_CURRENT_SOURCE_DIR}/${dir}" targets)
	foreach(t IN LISTS targets)
		get_target_property(type ${t} TYPE)
		if(type STREQUAL "INTERFACE_LIBRARY" OR type STREQUAL "UTILITY")
			continue()
		endif()
		get_target_property(srcs ${t} SOURCES)
		get_target_property(srcdir ${t} SOURCE_DIR)
		list(GET srcs 0 first)
		cmake_path(ABSOLUTE_PATH first BASE_DIRECTORY "${srcdir}" NORMALIZE)
		cmake_path(IS_PREFIX FW89_ROOT_THIRD_PARTY "${first}" third_party)
		# FW89_THIRD_PARTY: third-party code built from a patched copy in the build tree.
		get_target_property(marked ${t} FW89_THIRD_PARTY)
		if(third_party OR marked)
			continue()
		endif()
		set_target_properties(${t} PROPERTIES C_COMPILER_LAUNCHER
			"${FW89_PYTHON};${FW89_ROOT}/tools/check_includes.py;--layer;${layer};--root;${FW89_ROOT};--nuttx-include;${NUTTX_EXPORT}/include;--")
		target_compile_options(${t} PRIVATE -Wall -Wextra -Werror)
	endforeach()
endfunction()
set(FW89_ROOT_THIRD_PARTY "${FW89_ROOT}/third_party")

if(FW89_BOARD MATCHES "^sgold2-" OR (FW89_BOARD STREQUAL "sgold" AND NOT FW89_RAMBOOT))
	add_library(fw89_usb STATIC hal/src/usb/usb.c)
	target_include_directories(fw89_usb PRIVATE hal/include hal/regs "${FW89_OUT}/gen"
		third_party/bsp third_party/bsp/lib/gen PUBLIC lib/usb/include)
endif()

function(fw89_add_layer_dirs pattern layer)
	file(GLOB lists CONFIGURE_DEPENDS RELATIVE "${FW89_ROOT}" "${FW89_ROOT}/${pattern}/CMakeLists.txt")
	list(SORT lists)
	foreach(l IN LISTS lists)
		cmake_path(GET l PARENT_PATH dir)
		fw89_add_layer("${dir}" ${layer})
	endforeach()
endfunction()

if(FW89_BOARD STREQUAL "sgold")
	add_compile_definitions(FW89_SGOLD_FULL=1)
	set(FW89_SGOLD_FULL ON)
	# With -Og it is larger than the SGOLD phones' 5.75 MiB for code (os/nuttx/boards/pmb887x/scripts/ld.script).
	string(REPLACE "-Og" "-Os" CMAKE_C_FLAGS_FIRMWARE "${CMAKE_C_FLAGS_FIRMWARE}")
endif()

# Bluetooth, decided at run time by the board's data; the 8 MiB cable image has no room for it.
if(NOT FW89_BOARD STREQUAL "s66" AND NOT (FW89_SGOLD_FULL AND FW89_RAMBOOT))
	set(FW89_BLUETOOTH ON)
	add_compile_definitions(FW89_BLUETOOTH=1)
endif()

if(FW89_BOARD STREQUAL "s66")
	set(FW89_SGOLD_SHELL ON)
	add_compile_definitions(FW89_SGOLD_SHELL)
	fw89_add_layer(lib/text lib)
	fw89_add_layer(lib/bus lib)
	fw89_add_layer(lib/zones lib)
	fw89_add_layer(lib/safefile lib)
	fw89_add_layer(services/audiod services)
	fw89_add_layer(sdk sdk)
	fw89_add_layer(ui ui)
	fw89_add_layer(services/init init)
else()
# The decoders: third_party/codecs/ defines the decoder libraries (as ARM code, above);
# services/audiod/ (found by the services glob) builds the registry on top of them.
# pvmp3 and PV aacdec are C++ (no exceptions, RTTI or C++ runtime); the image still links as C.
if(EXISTS "${FW89_ROOT}/third_party/codecs/CMakeLists.txt")
	enable_language(CXX)
	set(CMAKE_CXX_FLAGS_FIRMWARE "${CMAKE_C_FLAGS_FIRMWARE}")
	# Speed matters more than size for the decoders, in application images too.
	set(FW89_CODEC_FLAGS -O2)
	add_subdirectory(third_party/codecs)
	fw89_targets_in("${FW89_ROOT}/third_party/codecs" codec_targets)
	list(APPEND FW89_ARM_CODE ${codec_targets})
endif()

# Registry order for the SDK and Other. Keypad positions live in ui/appmgr/appmgr.c.
set(FW89_APP_ORDER music files apps agave j2me terminal messages simmenu developer settings about pictures video viewer
	calculator calendar notes converter date_calc stopwatch countdown alarm calls recorder screenrec disk_usage gallery world_time contacts shortcuts)
set_property(GLOBAL PROPERTY FW89_APPS)
if(FW89_BOARD MATCHES "^(sgold2-240x320|el71|e71)$")
	set(FW89_DIRECT_CAMERA ON)
endif()
# The SGOLD phones' camera is behind their display bridge; the 8 MiB cable image has no room for it.
if(FW89_DIRECT_CAMERA OR FW89_BOARD MATCHES "^(sgold2-132x176|s75)$" OR
		(FW89_SGOLD_FULL AND NOT FW89_RAMBOOT))
	set(FW89_HAS_CAMERA ON)
endif()
# Apps that are UI-app packages in the apps area instead of code in the image (D131): the image
# keeps a stub of each (ui/appmgr/packaged.c), and the build leaves OUT/packages/<name>.elf, which
# the flasher preinstalls.
set(FW89_PACKAGED_APPS "default" CACHE STRING "Apps built as packages: default, none or a list")
# fw89_app(NAME [BOARD_SOURCES...] [HIDDEN] [PACKAGE_LIBS TARGETS...]): PACKAGE_LIBS are the libraries the
# app's package carries, which the image then goes without (D131). HIDDEN: its package isn't listed
# in the Apps menu, as it is opened from elsewhere.
function(fw89_app name)
	set(manifest "${CMAKE_CURRENT_SOURCE_DIR}/fw89.json")
	if(NOT EXISTS "${manifest}")
		set(manifest "${CMAKE_CURRENT_SOURCE_DIR}/${name}/fw89.json")
	endif()
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${manifest}")
	file(READ "${manifest}" project)
	string(JSON id GET "${project}" name)
	string(JSON schema GET "${project}" schema)
	string(JSON firmware GET "${project}" build firmware)
	if(NOT id STREQUAL name OR NOT schema EQUAL 1 OR NOT firmware)
		message(FATAL_ERROR "Invalid firmware manifest for ${name}: ${manifest}")
	endif()
	string(JSON version GET "${project}" version)
	string(JSON title_type TYPE "${project}" title)
	if(title_type STREQUAL "OBJECT")
		string(JSON title GET "${project}" title en)
	else()
		string(JSON title GET "${project}" title)
	endif()
	string(JSON count LENGTH "${project}" build sources)
	math(EXPR last "${count} - 1")
	set(sources)
	foreach(i RANGE ${last})
		string(JSON src GET "${project}" build sources ${i})
		file(RELATIVE_PATH src "${CMAKE_CURRENT_SOURCE_DIR}" "${FW89_ROOT}/${src}")
		list(APPEND sources "${src}")
	endforeach()
	cmake_parse_arguments(A "HIDDEN" "" "PACKAGE_LIBS" ${ARGN})
	set(hidden)
	if(A_HIDDEN)
		set(hidden HIDDEN)
	endif()
	if(name IN_LIST FW89_PACKAGED)
		set_property(GLOBAL PROPERTY FW89_MANIFEST_${name} "${manifest}")
		fw89_app_package(${name} "${version}" "${title}" ${sources} ${A_UNPARSED_ARGUMENTS} ${hidden} LIBS ${A_PACKAGE_LIBS})
		set_property(GLOBAL APPEND PROPERTY FW89_APPS ${name})
		return()
	endif()
	add_library(fw89_app_${name} STATIC ${sources} ${A_UNPARSED_ARGUMENTS})
	target_link_libraries(fw89_app_${name} PRIVATE fw89_sdk)
	target_compile_definitions(fw89_app_${name} PRIVATE FW89_BUILTIN_APP="${name}")
	set_property(GLOBAL APPEND PROPERTY FW89_APPS ${name})
endfunction()

# RAM-boot payloads (tools/fw89.py build --ram, doc/ramboot.md): every layer sees FW89_RAMBOOT, as
# hal/ and platform/ do through the NuttX board's Make.defs.
option(FW89_RAMBOOT "RAM-boot payload" OFF)
# Settings > Storage > Erase drives: installed images with a storage stack (not the S66 shell).
if(NOT FW89_RAMBOOT AND NOT FW89_SGOLD_SHELL)
	set(FW89_ERASE_DRIVES ON)
	add_compile_definitions(FW89_ERASE_DRIVES=1)
endif()
# FFmpeg as the "ffmpeg" library package instead of in the image (D111; services/video): the
# installed S66 image doesn't fit its flash with it (D114), and every image
# with an apps area has it so (D131; the EL71 benchmark found it as fast from apps flash).
# RAM boots leave it out too: ffmpeg.pkg89 then runs from the card.
if(NOT FW89_SGOLD_SHELL)
	set(FW89_VIDEO_FFMPEG_PACKAGE ON)
endif()
if(FW89_PACKAGED_APPS STREQUAL "default")
	# RAM-boot payloads have no apps area: only Java and Agave, the biggest, are left out, and their
	# packages run from the card. The S66 shell has neither, the 8 MiB SGOLD RAM boot no network.
	if(FW89_RAMBOOT AND NOT FW89_SGOLD_SHELL)
		set(FW89_PACKAGED j2me)
	elseif(NOT FW89_SGOLD_SHELL)
		set(FW89_PACKAGED music j2me pictures video viewer pdfviewer archives camera calculator calendar notes converter date_calc stopwatch countdown alarm gallery world_time recorder screenrec disk_usage)
	else()
		set(FW89_PACKAGED)
	endif()
	if(NOT FW89_SGOLD_SHELL AND NOT (FW89_SGOLD_FULL AND FW89_RAMBOOT))
		list(APPEND FW89_PACKAGED agave)
	endif()
	# Built but not preinstalled: the 8 MiB apps area has no room for them beside the others.
	if(FW89_SGOLD_FULL)
		set(FW89_PACKAGES_ON_REQUEST cjkfont ffmpeg-extra ssh)
	endif()
elseif(FW89_PACKAGED_APPS STREQUAL "none")
	set(FW89_PACKAGED)
else()
	set(FW89_PACKAGED ${FW89_PACKAGED_APPS})
endif()
# The video engine in the video package as its "videoengine" library (D131): the image keeps
# services/video's shim, which opens it while a video plays.
if("video" IN_LIST FW89_PACKAGED AND FW89_VIDEO_FFMPEG_PACKAGE)
	set(FW89_VIDEO_ENGINE_PACKAGE ON)
	set(FW89_VIDEO_CORE fw89_video_shim)
elseif(FW89_SGOLD_FULL AND FW89_RAMBOOT)
	# The 8 MiB S66 RAM image has no video app and no room for FFmpeg: the shim answers -ENOPKG.
	set(FW89_VIDEO_CORE fw89_video_shim)
else()
	set(FW89_VIDEO_CORE fw89_video)
endif()
# The Java VM in the j2me package as its "javavm" library (D131; services/java): javad stays.
if("j2me" IN_LIST FW89_PACKAGED)
	set(FW89_JAVA_PACKAGE ON)
endif()
# CJK glyphs (cjkfont, D131) and predictive dictionaries (t9en and t9ru, D139).
if(NOT FW89_RAMBOOT AND NOT FW89_SGOLD_SHELL)
	set(FW89_CJK_PACKAGE ON)
	set(FW89_T9_PACKAGES ON)
endif()
# The icon packs as the "icons" package's files (ui/theme/icons.c); a RAM boot has them on /rom.
if(NOT FW89_RAMBOOT AND NOT FW89_SGOLD_SHELL)
	set(FW89_ICONS_PACKAGE ON)
endif()
# Ogg Vorbis and AMR-WB in the "codecs" library package (D131; services/audiod/decoder), and on
# SGOLD2 the other codecs the image can do without: SGOLD's packages have only 8 MiB (D114).
if(NOT FW89_RAMBOOT AND NOT FW89_SGOLD_SHELL)
	set(FW89_DEC_LIBRARY ON)
	if(NOT FW89_SGOLD_FULL)
		set(FW89_CODEC_LIBRARIES ON)
	endif()
endif()
# Package code receives the callbacks at load time. Built-ins call the manager directly.
if(NOT FW89_SGOLD_FULL AND NOT FW89_SGOLD_SHELL)
	foreach(t fw89_codec_amrnb fw89_codec_amrwb fw89_codec_voaacenc)
		target_include_directories(${t} PRIVATE "${FW89_ROOT}/platform/include")
		target_compile_definitions(${t} PRIVATE FW89_CODEC_FILTER)
	endforeach()
	if(FW89_CODEC_LIBRARIES)
		target_compile_definitions(fw89_codec_amrwb PRIVATE FW89_PACKAGE_PITCH)
		target_compile_definitions(fw89_codec_voaacenc PRIVATE FW89_PACKAGE_CORR)
	endif()
endif()
# What installed packages link to stays at fixed addresses (tools/sdk/slots.py).
if(NOT FW89_RAMBOOT AND NOT FW89_SGOLD_SHELL)
	set(FW89_SLOTS ON)
endif()
if(FW89_RAMBOOT)
	add_compile_definitions(FW89_RAMBOOT=1)
	if(FW89_SGOLD_FULL)
		# The 8 MiB S66 shares the in-RAM image with the Java heap and native reserve.
		set(FW89_DEC_VORBIS OFF)
		set(FW89_DEC_FLAC OFF)
	endif()
endif()

# Telephony (D30, D64, D66): installed firmware and the SGOLD2 RAM boot.
# The Osmocom upper stack (third_party/siegsm/third_party/osmocom) runs the mobile app
# with the modem app's GPRS stack in it (GSM service and GPRS data), started by
# services/telephony. A firmware with it is AGPL-3.0 as a whole.
option(FW89_TELEPHONY "Link the Osmocom stack and services/telephony (every fw89.py image)" OFF)
if(FW89_SGOLD_SHELL OR (FW89_SGOLD_FULL AND NOT FW89_TELEPHONY))
	add_compile_definitions(FW89_NO_PHONE=1)
endif()
if(FW89_TELEPHONY)
	# The in-process stack with FW89's NuttX port of it (doc/gsm.md).
	set(OSMO_PORT inproc)
	set(SIEGSM_OSMO_PORT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/os/nuttx/siegsm")
	add_subdirectory(third_party/siegsm)
	# Keep Osmocom's definitions distinct from NuttX crypto and Dropbear.
	target_compile_definitions(osmo_gsm PRIVATE aes_encrypt=osmo_aes_encrypt)
	target_compile_definitions(osmo_vty PRIVATE print_version=osmo_print_version)
endif()

# J2ME (D16, D61, D66): every tools/fw89.py build of FW89's userland has it. It links
# phoneME's CLDC VM (GPL-2.0-only) as tools/java/build_phoneme.py built it into FW89_PHONEME
# for this board, with javad (services/java), the VM's host. Such an image is GPL-2.0 as a
# whole.
option(FW89_JAVA "Link phoneME's CLDC VM and javad (every fw89.py build of FW89's userland)" OFF)
set(FW89_PHONEME "" CACHE PATH "tools/java/build_phoneme.py's output for this board")
if(FW89_JAVA)
	if(NOT FW89_PHONEME)
		message(FATAL_ERROR "FW89_PHONEME is not set; tools/fw89.py builds it")
	endif()
	add_compile_definitions(FW89_JAVA=1)
	add_subdirectory(third_party/j2me)
endif()

# Mbed TLS as FW89 builds it (third_party/tls: the configuration and the sources of the
# submodule third_party/mbedtls), for the SDK's TLS client (sdk/src/tls.c). Its target is
# defined under third_party/, so it gets neither the layer check nor -Werror.
add_subdirectory(third_party/tls)
# The handshake's curve arithmetic: Thumb is half the speed of ARM code for it, on a phone that
# waits for the handshake (tlsbench on a real EL71).
list(APPEND FW89_ARM_CODE fw89_mbedtls)
# The camera's picture and video encoders (services/encode, D140): ARM code, as the codecs.
list(APPEND FW89_ARM_CODE fw89_encode)

# FFmpeg's demuxers and decoders for the video player (D77, doc/video.md): LGPL-2.1-or-later,
# vendored by tools/video/vendor_ffmpeg.py; ARM code, as the audio codecs.
add_subdirectory(third_party/ffmpeg)
list(APPEND FW89_ARM_CODE fw89_ffmpeg fw89_ffmpeg_extra)

# libjpeg-turbo's decoder (pictures, covers, Java; third_party/libjpeg-turbo, defined where
# services/mediad includes it): ARM code is smaller than Thumb-1 for it, and faster.
list(APPEND FW89_ARM_CODE fw89_jpeg)

# ARM tinfl cuts game PNG startup time even with Thumb code elsewhere.
list(APPEND FW89_ARM_CODE fw89_miniz fw89_picture)

fw89_add_layer_dirs("lib/*" lib)
fw89_add_layer_dirs("services/*" services)
fw89_add_layer_dirs("sdk" sdk)
fw89_add_layer_dirs("ui" ui)
fw89_add_layer_dirs("apps/*" apps)

get_property(found GLOBAL PROPERTY FW89_APPS)
if(FW89_SGOLD_FULL)
	if(NOT FW89_TELEPHONY)
		list(REMOVE_ITEM found calls messages simmenu)
	endif()
endif()
if(FW89_SGOLD_FULL AND FW89_RAMBOOT)
	# Keep room for Music on the 8 MiB cable target. Java's package loads there, but leaves too
	# little memory for a MIDlet's heap (doc/java.md, "MIDlet heap on the S66").
	list(REMOVE_ITEM found usb j2me terminal video calculator calendar notes converter date_calc stopwatch countdown alarm gallery world_time recorder screenrec disk_usage)
endif()
if(NOT TARGET fw89_bluetooth)
	list(REMOVE_ITEM found btreceive)
endif()
list(SORT found)
set(apps)
foreach(app IN LISTS FW89_APP_ORDER found)
	if(app IN_LIST found AND NOT app IN_LIST apps)
		list(APPEND apps ${app})
	endif()
endforeach()
fw89_ui_apps_table("${CMAKE_CURRENT_BINARY_DIR}/apps_table.c" ${apps} PACKAGED ${FW89_PACKAGED})
target_sources(fw89_ui PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/apps_table.c")
list(REMOVE_ITEM apps ${FW89_PACKAGED})
foreach(app IN LISTS apps)
	target_link_libraries(fw89_ui PRIVATE fw89_app_${app})
endforeach()

endif()

foreach(t IN LISTS FW89_ARM_CODE)
	get_target_property(type ${t} TYPE)
	if(NOT type STREQUAL "INTERFACE_LIBRARY")
		target_compile_options(${t} PRIVATE -marm)
	endif()
endforeach()

# The image: the chip's head object first, then FW89's objects, then one group with FW89's and
# NuttX's libraries (they refer to each other: NuttX calls fw89_main, FW89 calls libc).
file(GLOB nuttx_libs CONFIGURE_DEPENDS "${NUTTX_EXPORT}/libs/*.a")
list(SORT nuttx_libs)
list(JOIN nuttx_libs "\" \"" nuttx_libs_quoted)
# Images with an apps area keep what packages link to at fixed addresses (sdk/slots.txt).
set(slots_link)
set(slots_deps)
if(FW89_SLOTS)
	# Everything else keeps its place too, from one version to the next (doc/image-layout.md).
	set(FW89_LAYOUT_DIR "${FW89_ROOT}/sdk/layout" CACHE PATH "Core layout input directory")
	set(layout "${FW89_LAYOUT_DIR}/${FW89_BOARD}.txt")
	set(erase_block 0x20000)
	if(FW89_BOARD STREQUAL "sgold2-240x320")
		set(erase_block 0x40000)
	endif()
	set(slots_deps "${FW89_ROOT}/tools/sdk/slots.py" "${FW89_ROOT}/tools/sdk/layout.py"
		"${FW89_ROOT}/sdk/layout-order.txt" "${FW89_ROOT}/sdk/slots.txt"
		"${FW89_OUT}/sdk/exports.txt" "${FW89_OUT}/sdk/exports-firmware.txt")
	file(GLOB layout_input CONFIGURE_DEPENDS "${layout}")
	list(APPEND slots_deps ${layout_input})
	set(slots_link "\"${FW89_PYTHON}\" \"${FW89_ROOT}/tools/sdk/slots.py\" link --layout \"${layout}\" --block ${erase_block} --out \"${FW89_OUT}/sdk/slots\" --ldscript \"${FW89_LDSCRIPT}\" --names \"${FW89_OUT}/sdk/exports.txt\" \"${FW89_OUT}/sdk/exports-firmware.txt\" --")
endif()
set(CMAKE_C_LINK_EXECUTABLE
	"${slots_link} <CMAKE_C_COMPILER> <FLAGS> <CMAKE_C_LINK_FLAGS> <LINK_FLAGS> \"${NUTTX_HEAD_OBJ}\" <OBJECTS> -o <TARGET> -Wl,--start-group <LINK_LIBRARIES> \"${nuttx_libs_quoted}\" -Wl,--end-group")

set(image fw89-${FW89_BOARD})
add_executable(fw89_image os/nuttx/adapters/card_attributes.c)
target_link_libraries(fw89_image PRIVATE fw89_init)

# Route debug handler output from firmware, UI and app commands to the calling console.
foreach(target fw89_init fw89_ui)
	target_compile_definitions(${target} PRIVATE $<$<BOOL:${FW89_DIAGNOSTICS}>:printf=ui_console_printf>)
endforeach()
foreach(app IN LISTS apps)
	target_compile_definitions(fw89_app_${app} PRIVATE $<$<BOOL:${FW89_DIAGNOSTICS}>:printf=ui_console_printf>)
endforeach()
set_target_properties(fw89_image PROPERTIES
	OUTPUT_NAME ${image}
	SUFFIX .elf
	RUNTIME_OUTPUT_DIRECTORY "${FW89_OUT}"
	LINK_DEPENDS "${FW89_LDSCRIPT};${NUTTX_HEAD_OBJ};${nuttx_libs};${slots_deps}")
target_link_options(fw89_image PRIVATE
	-nostdlib -nostartfiles
	-T${FW89_LDSCRIPT}
	-Wl,--entry=__start
	-Wl,--gc-sections
	-Wl,-Map=${FW89_OUT}/${image}.map)
set_target_properties(fw89_image PROPERTIES LINKER_LANGUAGE C)

# The default packages of this build (tools/image_files.py): OUT/packages keeps the files of apps
# that were packages in an earlier one.
get_property(files GLOBAL PROPERTY FW89_PACKAGE_FILES)
list(JOIN files "\n" files)
file(GENERATE OUTPUT "${FW89_OUT}/packages/packages.txt" CONTENT "${files}\n")

# The store also offers optional packages. Map each artifact to its source manifest.
get_property(store GLOBAL PROPERTY FW89_STORE)
if(NOT store)
	set(store "{}")
endif()
file(GENERATE OUTPUT "${FW89_OUT}/packages/store.json" CONTENT "${store}\n")
