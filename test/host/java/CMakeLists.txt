# SPDX-License-Identifier: MIT
#
# FW89's MIDP 2.0 classes on the host's JDK (test_midp.py): the Java of services/java/midp with
# the natives of test/host/java, a whole MIDlet (test/java/hello.jar) through the application
# manager, its screen against a golden. Needs JDK 8 (JDK_DIR); skipped without one.
add_test(NAME java.test_midp
	COMMAND "${FW89_PYTHON}" -B test_midp.py
	WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_tests_properties(java.test_midp PROPERTIES SKIP_RETURN_CODE 77
	ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")

add_test(NAME java.test_java_play
	COMMAND "${FW89_PYTHON}" -B test_java_play.py
	WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

# Every phone has its com.siemens.OSVersion (services/java/src/stock_version.h).
add_test(NAME java.test_stock_version
	COMMAND "${FW89_PYTHON}" -B test_stock_version.py
	WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

# M3G on the host's JDK (test_m3g_java.py): the class library and services/java/src/m3g.c
# behind JNI (m3g_jni.c) run test/java/m3g.jar; its checks pass and its frames are the
# emulator's (test/emu/java_m3g.py). Needs JDK 8 and zlib; skipped without the JDK.
add_test(NAME java.test_m3g_java
	COMMAND "${FW89_PYTHON}" -B test_m3g_java.py
	WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_tests_properties(java.test_m3g_java PROPERTIES SKIP_RETURN_CODE 77
	ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")

# javad's stop of a MIDlet (test_javad.c): services/java/src/javad.c on lib/bus, with stubs for
# the VM.
enable_language(C)
find_package(Threads REQUIRED)
add_executable(test_javad test_javad.c "${FW89_ROOT}/services/java/src/javad.c"
	"${FW89_ROOT}/services/java/src/runpath.c")
set_target_properties(test_javad PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_definitions(test_javad PRIVATE _POSIX_C_SOURCE=200809L)
target_include_directories(test_javad PRIVATE "${FW89_ROOT}/services/java/include"
	"${FW89_ROOT}/services/java/src" "${FW89_ROOT}/platform/include")
target_compile_options(test_javad PRIVATE -g -O1 -Wall -Wextra -Werror
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_javad PRIVATE -fsanitize=address,undefined
	-Wl,--wrap=access,--wrap=pthread_mutex_unlock)
target_link_libraries(test_javad PRIVATE fw89_bus fw89_safefile Threads::Threads)
add_test(NAME java.test_javad COMMAND test_javad)

# A stop that comes while the VM's library is being opened (test_vm_library.c): javad.c and
# vm_library.c with a model of the library.
add_executable(test_vm_library test_vm_library.c "${FW89_ROOT}/services/java/src/javad.c"
	"${FW89_ROOT}/services/java/src/vm_library.c" "${FW89_ROOT}/services/java/src/runpath.c")
set_target_properties(test_vm_library PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_definitions(test_vm_library PRIVATE _POSIX_C_SOURCE=200809L)
target_include_directories(test_vm_library PRIVATE "${FW89_ROOT}/services/java/include"
	"${FW89_ROOT}/services/java/src" "${FW89_ROOT}/platform/include")
target_compile_options(test_vm_library PRIVATE -g -O1 -Wall -Wextra -Werror
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_vm_library PRIVATE -fsanitize=address,undefined
	-Wl,--wrap=access,--wrap=pthread_create)
target_link_libraries(test_vm_library PRIVATE fw89_bus fw89_safefile Threads::Threads)
add_test(NAME java.test_vm_library COMMAND test_vm_library)

# The MIDP PNG reader and the keypad scan inflate bounded zlib and raw streams.
add_library(java_test_inflate STATIC "${FW89_ROOT}/services/java/src/inflate.c"
	"${FW89_ROOT}/third_party/miniz/miniz.c")
target_include_directories(java_test_inflate PUBLIC "${FW89_ROOT}/services/java/src"
	PRIVATE "${FW89_ROOT}/third_party/miniz")
target_compile_definitions(java_test_inflate PRIVATE MINIZ_NO_STDIO MINIZ_NO_ARCHIVE_APIS
	MINIZ_NO_DEFLATE_APIS MINIZ_NO_ZLIB_APIS MINIZ_NO_TIME MINIZ_NO_MALLOC NDEBUG)
target_compile_options(java_test_inflate PUBLIC -g -O1 -fsanitize=address,undefined
	-fno-sanitize-recover=all)
target_link_options(java_test_inflate PUBLIC -fsanitize=address,undefined)
add_executable(test_java_inflate test_inflate.c)
target_link_libraries(test_java_inflate PRIVATE java_test_inflate)
add_test(NAME java.inflate COMMAND test_java_inflate)

# The natives (test_natives.c): midp.c, gfx_kni.c and m3g_kni.c on a KNI (kni/) whose arrays
# move at every allocation on the Java heap, and the output buffer.
add_executable(test_natives test_natives.c "${FW89_ROOT}/services/java/src/midp.c"
	"${FW89_ROOT}/services/java/src/gfx_kni.c" "${FW89_ROOT}/services/java/src/gfx.c"
	"${FW89_ROOT}/services/java/src/m3g_kni.c" "${FW89_ROOT}/services/java/src/m3g.c"
	"${FW89_ROOT}/services/java/src/output.c" "${FW89_ROOT}/third_party/lodepng/lodepng.c")
set_target_properties(test_natives PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_definitions(test_natives PRIVATE _GNU_SOURCE)
target_include_directories(test_natives PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/kni"
	"${FW89_ROOT}/services/java/include" "${FW89_ROOT}/services/java/src"
	"${FW89_ROOT}/services/powerd/include" "${FW89_ROOT}/services/audiod/include"
	"${FW89_ROOT}/lib/midi/include" "${FW89_ROOT}/lib/tags/include"
	"${FW89_ROOT}/platform/include" "${FW89_ROOT}/third_party/lodepng")
target_compile_options(test_natives PRIVATE -g -O1 -fwrapv -Wall -Wextra -Werror)
target_link_options(test_natives PRIVATE -Wl,--wrap=access)
target_link_libraries(test_natives PRIVATE java_test_inflate fw89_bus Threads::Threads m)
add_test(NAME java.test_natives COMMAND test_natives)

# Which phones a suite was written for (test_keyscan.c): services/java/src/keyscan.c on jars
# the test makes.
add_executable(test_keyscan test_keyscan.c "${FW89_ROOT}/services/java/src/keyscan.c"
	"${FW89_ROOT}/third_party/lodepng/lodepng.c")
set_target_properties(test_keyscan PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_definitions(test_keyscan PRIVATE _POSIX_C_SOURCE=200809L)
target_include_directories(test_keyscan PRIVATE "${FW89_ROOT}/services/java/src"
	"${FW89_ROOT}/third_party/lodepng")
set_source_files_properties(test_keyscan.c "${FW89_ROOT}/services/java/src/keyscan.c"
	PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
target_link_libraries(test_keyscan PRIVATE java_test_inflate)
add_test(NAME java.test_keyscan COMMAND test_keyscan)

# JPEG for Image.createImage (test_jpeg.c): services/java/src/jpeg.c on libjpeg-turbo, on
# data/*.jpg.
include("${FW89_ROOT}/third_party/libjpeg-turbo/fw89_jpeg.cmake")
add_executable(test_jpeg test_jpeg.c "${FW89_ROOT}/services/java/src/jpeg.c")
set_target_properties(test_jpeg PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_definitions(test_jpeg PRIVATE DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
target_include_directories(test_jpeg PRIVATE "${FW89_ROOT}/services/java/src")
target_link_libraries(test_jpeg PRIVATE fw89_jpeg)
set_source_files_properties(test_jpeg.c "${FW89_ROOT}/services/java/src/jpeg.c"
	PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
target_compile_options(test_jpeg PRIVATE -g -O1 -fsanitize=address,undefined
	-fno-sanitize-recover=all)
target_link_options(test_jpeg PRIVATE -fsanitize=address,undefined)
add_test(NAME java.test_jpeg COMMAND test_jpeg)

# M3G's renderer (test_m3g.c): services/java/src/m3g.c against a reference in doubles and the
# formulas of JSR-184.
add_executable(test_m3g test_m3g.c "${FW89_ROOT}/services/java/src/m3g.c")
set_target_properties(test_m3g PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_m3g PRIVATE "${FW89_ROOT}/services/java/src")
set_source_files_properties(test_m3g.c "${FW89_ROOT}/services/java/src/m3g.c"
	PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
target_compile_options(test_m3g PRIVATE -g -O1 -fwrapv -fsanitize=address,undefined
	-fno-sanitize-recover=all)
target_link_options(test_m3g PRIVATE -fsanitize=address,undefined)
target_link_libraries(test_m3g PRIVATE m)
add_test(NAME java.test_m3g COMMAND test_m3g)

add_executable(test_java_frame test_frame.c "${FW89_ROOT}/services/java/src/frame.c")
set_target_properties(test_java_frame PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_definitions(test_java_frame PRIVATE _POSIX_C_SOURCE=200809L)
target_include_directories(test_java_frame PRIVATE "${FW89_ROOT}/services/java/include"
	"${FW89_ROOT}/platform/include")
target_compile_options(test_java_frame PRIVATE -g -O1 -Wall -Wextra -Werror
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_java_frame PRIVATE -fsanitize=address,undefined -Wl,--wrap=pthread_cond_wait)
target_link_libraries(test_java_frame PRIVATE fw89_bus Threads::Threads)
add_test(NAME java.test_frame COMMAND test_java_frame)
set_tests_properties(java.test_frame PROPERTIES TIMEOUT 10)

# The natives' bounds checks and the uncaught-exception line, under ASan and UBSan.
add_executable(test_java_span test_span.c)
set_target_properties(test_java_span PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_java_span PRIVATE "${FW89_ROOT}/services/java/src")
target_compile_options(test_java_span PRIVATE -g -O1 -Wall -Wextra -Werror
	-fsanitize=address,undefined -fno-sanitize-recover=undefined)
target_link_options(test_java_span PRIVATE -fsanitize=address,undefined)
add_test(NAME java.test_span COMMAND test_java_span)

add_executable(test_vm_heap test_vm_heap.c)
set_target_properties(test_vm_heap PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_vm_heap PRIVATE "${FW89_ROOT}/services/java/include"
	"${FW89_ROOT}/services/java/src" "${FW89_ROOT}/platform/include")
target_compile_options(test_vm_heap PRIVATE -g -O1 -Wall -Wextra -Werror
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_vm_heap PRIVATE -fsanitize=address,undefined)
target_link_libraries(test_vm_heap PRIVATE fw89_bus)
add_test(NAME java.test_vm_heap COMMAND test_vm_heap)

add_executable(test_vm_heap_sgold test_vm_heap.c)
set_target_properties(test_vm_heap_sgold PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_vm_heap_sgold PRIVATE "${FW89_ROOT}/services/java/include"
	"${FW89_ROOT}/services/java/src" "${FW89_ROOT}/platform/include")
target_compile_options(test_vm_heap_sgold PRIVATE -g -O1 -Wall -Wextra -Werror
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_vm_heap_sgold PRIVATE -fsanitize=address,undefined)
target_link_libraries(test_vm_heap_sgold PRIVATE fw89_bus)
target_compile_definitions(test_vm_heap_sgold PRIVATE FW89_SGOLD_FULL=1)
add_test(NAME java.test_vm_heap_sgold COMMAND test_vm_heap_sgold)

foreach(test blend triangle ellipse)
	add_executable(test_${test} test_${test}.c "${FW89_ROOT}/services/java/src/gfx.c")
	target_include_directories(test_${test} PRIVATE "${FW89_ROOT}/services/java/src")
	target_compile_options(test_${test} PRIVATE -O2 -fwrapv -ffp-contract=off)
	target_link_libraries(test_${test} PRIVATE m)
	add_test(NAME java.${test} COMMAND test_${test})
endforeach()

# The Nano J2ME package's files and HTTP requests (test_nano.c): packages/nano/port.c and network.c with
# Nano's sources and the package's patches, but interp.patch, whose loops are ARM code.
set(NANO_DIR "${FW89_ROOT}/packages/nano")
set(NANO_INPUTS "${NANO_DIR}/upstream.tar.gz" "${NANO_DIR}/gfx.patch" "${NANO_DIR}/heap.patch"
	"${NANO_DIR}/rms.patch" "${NANO_DIR}/http.patch")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${NANO_INPUTS})
set(nano_hash "")
foreach(input ${NANO_INPUTS})
	file(SHA256 "${input}" hash)
	string(SHA256 nano_hash "${nano_hash}${hash}")
endforeach()
string(SUBSTRING "${nano_hash}" 0 12 nano_hash)
set(nano "${CMAKE_CURRENT_BINARY_DIR}/nano-${nano_hash}")
if(NOT EXISTS "${nano}/ready")
	file(GLOB old "${CMAKE_CURRENT_BINARY_DIR}/nano-*")
	file(REMOVE_RECURSE ${old})
	file(MAKE_DIRECTORY "${nano}")
	execute_process(COMMAND tar xzf "${NANO_DIR}/upstream.tar.gz" WORKING_DIRECTORY "${nano}"
		COMMAND_ERROR_IS_FATAL ANY)
	foreach(patch gfx:gfx heap:core rms:midp http:midp)
		string(REPLACE ":" ";" patch "${patch}")
		list(GET patch 0 name)
		list(GET patch 1 dir)
		execute_process(COMMAND patch --batch -s -d "${nano}/src/${dir}" -p0
			-i "${NANO_DIR}/${name}.patch" COMMAND_ERROR_IS_FATAL ANY)
	endforeach()
	file(TOUCH "${nano}/ready")
endif()
file(READ "${nano}/CMakeLists.txt" nano_sources)
string(FIND "${nano_sources}" "\nset(NJ_SOURCES" start)
string(SUBSTRING "${nano_sources}" ${start} -1 nano_sources)
string(FIND "${nano_sources}" "\n)" end)
string(SUBSTRING "${nano_sources}" 0 ${end} nano_sources)
string(REGEX MATCHALL "\n  src/[a-z0-9_/]+\\.c" nano_sources "${nano_sources}")
list(FILTER nano_sources EXCLUDE REGEX "src/client/")
list(TRANSFORM nano_sources REPLACE "^\n  " "${nano}/")
add_library(test_nano_vm STATIC EXCLUDE_FROM_ALL ${nano_sources})
target_include_directories(test_nano_vm PUBLIC "${nano}/include" "${FW89_ROOT}/sdk/include"
	PRIVATE "${nano}/src/core" "${nano}/src/port/posix")
target_compile_definitions(test_nano_vm PRIVATE NJ_ENABLE_SYSTEM_AMR=0 NJ_ENABLE_SAX=1
	NJ_ENABLE_MEDIA=1 NJ_ENABLE_JPEG=1 NJ_ENABLE_M4V=1 NJ_MAX_HEAP=1048576)
set_source_files_properties("${nano}/src/midp/nj_lib_datagram.c" PROPERTIES
	COMPILE_DEFINITIONS NJ_USE_LIBC=0)
target_compile_options(test_nano_vm PRIVATE -g -O1 -w)
add_executable(test_nano test_nano.c "${NANO_DIR}/port.c" "${NANO_DIR}/network.c"
	"${FW89_ROOT}/apps/market/url.c" "${FW89_ROOT}/sdk/src/fs.c")
set_target_properties(test_nano PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_nano PRIVATE "${NANO_DIR}" "${FW89_ROOT}/sdk/src"
	"${FW89_ROOT}/platform/include")
target_compile_definitions(test_nano PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_nano PRIVATE -g -O1 -Wall -Wextra -Werror -fno-builtin
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_nano PRIVATE -fsanitize=address,undefined
	-Wl,--wrap=rename,--wrap=unlink,--wrap=open,--wrap=write,--wrap=fwrite)
target_link_libraries(test_nano PRIVATE test_nano_vm fw89_safefile fw89_path fw89_text
	Threads::Threads m)
add_test(NAME java.test_nano
	COMMAND "${FW89_PYTHON}" -B test_nano.py "$<TARGET_FILE:test_nano>"
		"${CMAKE_CURRENT_BINARY_DIR}/nano-work"
	WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_tests_properties(java.test_nano PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300
	ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
