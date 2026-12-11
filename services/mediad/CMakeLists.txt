# SPDX-License-Identifier: MIT
#
# services/mediad core (POSIX only) and the two cover-art decoders it uses.
add_library(fw89_tjpgd STATIC "${FW89_ROOT}/third_party/tjpgd/tjpgd.c")
target_include_directories(fw89_tjpgd PUBLIC "${FW89_ROOT}/third_party/tjpgd")
# -fwrapv: a damaged JPEG overflows the IDCT's int arithmetic; wrapped, the result only goes
# through BYTECLIP's masked table (ARM code is the same).
target_compile_options(fw89_tjpgd PRIVATE -w -fwrapv)

add_library(fw89_lodepng STATIC "${FW89_ROOT}/third_party/lodepng/lodepng.c")
target_include_directories(fw89_lodepng PUBLIC "${FW89_ROOT}/third_party/lodepng")
target_compile_definitions(fw89_lodepng PUBLIC
	LODEPNG_NO_COMPILE_ENCODER LODEPNG_NO_COMPILE_DISK LODEPNG_NO_COMPILE_ANCILLARY_CHUNKS
	LODEPNG_NO_COMPILE_CPP LODEPNG_NO_COMPILE_ALLOCATORS)
target_compile_options(fw89_lodepng PRIVATE -w)

# miniz for its streaming inflate (tinfl) only: the PNG decoder of the pictures.
add_library(fw89_miniz STATIC "${FW89_ROOT}/third_party/miniz/miniz.c")
target_include_directories(fw89_miniz PUBLIC "${FW89_ROOT}/third_party/miniz")
target_compile_definitions(fw89_miniz PUBLIC MINIZ_NO_STDIO MINIZ_NO_ARCHIVE_APIS
	MINIZ_NO_DEFLATE_APIS MINIZ_NO_ZLIB_APIS MINIZ_NO_TIME MINIZ_NO_MALLOC PRIVATE NDEBUG)
target_compile_options(fw89_miniz PRIVATE -w)

# Pictures (mediad/picture.h): TJpgDec, stb_image, simplewebp and tinfl behind one call. The
# third-party headers are compiled into src/picture/stb.c and webp.c.
add_library(fw89_picture STATIC
	src/picture/jpeg.c
	src/picture/picture.c
	src/picture/png.c
	src/picture/probe.c
	src/picture/small.c
	src/picture/stb.c
	src/picture/webp.c
)
target_include_directories(fw89_picture PUBLIC include PRIVATE "${FW89_ROOT}/third_party/stb"
	"${FW89_ROOT}/third_party/simplewebp")
target_link_libraries(fw89_picture PRIVATE fw89_tjpgd fw89_miniz)
set_target_properties(fw89_picture PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_definitions(fw89_picture PRIVATE _POSIX_C_SOURCE=200809L)
# As TJpgDec's: damaged data overflows the IDCTs' int arithmetic, whose results are clamped.
set_source_files_properties(src/picture/stb.c src/picture/webp.c PROPERTIES COMPILE_OPTIONS -fwrapv)

add_library(fw89_mediad STATIC
	src/index_build.c
	src/index_read.c
	src/mem.c
	src/playlist.c
	src/queue.c
	src/scan.c
	src/service.c
	src/thumbs.c
)
target_include_directories(fw89_mediad PUBLIC include)
target_link_libraries(fw89_mediad PUBLIC fw89_tags fw89_bus PRIVATE fw89_path fw89_safefile fw89_text fw89_tjpgd fw89_lodepng
	fw89_picture)
set_target_properties(fw89_mediad PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_definitions(fw89_mediad PRIVATE _POSIX_C_SOURCE=200809L)

# The service thread (mediad/daemon.h): the bus, the scan between requests, audiod as the player.
add_library(fw89_mediad_daemon STATIC src/daemon.c)
target_link_libraries(fw89_mediad_daemon PUBLIC fw89_mediad fw89_bus PRIVATE fw89_audiod
	fw89_settings)
target_include_directories(fw89_mediad_daemon PRIVATE src
	"${FW89_ROOT}/services/storaged/include" "${FW89_ROOT}/platform/include")
set_target_properties(fw89_mediad_daemon PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON
	C_EXTENSIONS OFF)
target_compile_definitions(fw89_mediad_daemon PRIVATE _POSIX_C_SOURCE=200809L)
