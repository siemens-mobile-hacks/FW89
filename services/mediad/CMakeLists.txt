# SPDX-License-Identifier: MIT
#
# services/mediad core (POSIX only) and the decoders it uses: libjpeg-turbo for JPEG (pictures,
# covers), lodepng for covers' PNG.
include("${FW89_ROOT}/third_party/libjpeg-turbo/fw89_jpeg.cmake")

add_library(fw89_lodepng STATIC "${FW89_ROOT}/third_party/lodepng/lodepng.c")
target_include_directories(fw89_lodepng PUBLIC "${FW89_ROOT}/third_party/lodepng")
target_compile_definitions(fw89_lodepng PUBLIC
	LODEPNG_NO_COMPILE_ENCODER LODEPNG_NO_COMPILE_DISK LODEPNG_NO_COMPILE_ANCILLARY_CHUNKS
	LODEPNG_NO_COMPILE_CPP LODEPNG_NO_COMPILE_ALLOCATORS)
target_compile_options(fw89_lodepng PRIVATE -w)

# tdefl compresses screenshots with its smaller work buffers.
# tinfl decodes PNGs in Pictures and J2ME. Large sprite sheets benefit from
# optimizing its Huffman loop even in debug builds. The host runs the phone's 32-bit loop too.
add_library(fw89_miniz STATIC "${FW89_ROOT}/third_party/miniz/miniz.c")
target_include_directories(fw89_miniz PUBLIC "${FW89_ROOT}/third_party/miniz")
target_compile_definitions(fw89_miniz PUBLIC MINIZ_NO_STDIO
	TINFL_USE_64BIT_BITBUF=0 TDEFL_LESS_MEMORY=1 MINIZ_NO_ZLIB_APIS MINIZ_NO_TIME MINIZ_NO_MALLOC PRIVATE NDEBUG)
target_compile_options(fw89_miniz PRIVATE -w ${FW89_CODEC_FLAGS})

# Pictures (mediad/picture.h): libjpeg-turbo, stb_image, simplewebp and tinfl behind one call. The
# third-party headers are compiled into src/picture/stb.c and webp.c.
add_library(fw89_picture STATIC
	src/picture/gif.c
	src/picture/jpeg.c
	src/picture/picture.c
	src/picture/png.c
	src/picture/png_write.c
	src/picture/probe.c
	src/picture/raw.c
	src/picture/small.c
	src/picture/stb.c
	src/picture/webp.c
)
target_include_directories(fw89_picture PUBLIC include PRIVATE "${FW89_ROOT}/third_party/stb"
	"${FW89_ROOT}/third_party/simplewebp")
target_link_libraries(fw89_picture PRIVATE fw89_jpeg fw89_miniz)
set_target_properties(fw89_picture PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_definitions(fw89_picture PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(fw89_picture PRIVATE ${FW89_CODEC_FLAGS})
# Damaged data overflows the IDCTs' int arithmetic, whose results are clamped.
set_source_files_properties(src/picture/stb.c src/picture/webp.c PROPERTIES COMPILE_OPTIONS -fwrapv)

add_library(fw89_mediad STATIC
	src/cover.c
	src/folder.c
	src/index_build.c
	src/index_read.c
	src/mem.c
	src/playlist.c
	src/queue.c
	src/scan.c
	src/service.c
	src/thumbs.c
	src/writer.c
)
target_include_directories(fw89_mediad PUBLIC include)
target_link_libraries(fw89_mediad PUBLIC fw89_tags fw89_bus PRIVATE fw89_path fw89_safefile fw89_text fw89_jpeg fw89_lodepng
	fw89_picture)
set_target_properties(fw89_mediad PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_definitions(fw89_mediad PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)

# The service thread (mediad/daemon.h): the bus, the scan between requests, audiod as the player.
add_library(fw89_mediad_daemon STATIC src/daemon.c)
target_link_libraries(fw89_mediad_daemon PUBLIC fw89_mediad fw89_bus PRIVATE fw89_audiod fw89_safefile
	fw89_settings)
target_include_directories(fw89_mediad_daemon PRIVATE src
	"${FW89_ROOT}/services/storaged/include" "${FW89_ROOT}/platform/include")
set_target_properties(fw89_mediad_daemon PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON
	C_EXTENSIONS OFF)
target_compile_definitions(fw89_mediad_daemon PRIVATE _POSIX_C_SOURCE=200809L)
