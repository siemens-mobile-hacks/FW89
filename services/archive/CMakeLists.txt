# SPDX-License-Identifier: MIT
set(vendor "${FW89_ROOT}/third_party")
file(GLOB readers CONFIGURE_DEPENDS "${vendor}/libarchive/*.c" "${vendor}/zlib/*.c" "${vendor}/bzip2/*.c")
add_library(fw89_readers STATIC ${readers} "${vendor}/zstd/zstddeclib.c")
# Create ZIP offers Store and Deflate. Keep bzip2 for reading ZIP members and streams.
set_source_files_properties("${vendor}/libarchive/archive_write_set_format_zip.c"
    PROPERTIES COMPILE_DEFINITIONS FW89_ZIP_WRITER)
# Keep one implementation each of Huffman decoding and sequence decoding.
set_source_files_properties("${vendor}/zstd/zstddeclib.c" PROPERTIES COMPILE_DEFINITIONS
    "HUF_FORCE_DECOMPRESS_X1;ZSTD_FORCE_DECOMPRESS_SEQUENCES_LONG;ZSTD_NO_INLINE")
target_include_directories(fw89_readers PUBLIC "${vendor}/libarchive" PRIVATE
    "${vendor}/bzip2" "${vendor}/zlib" "${vendor}/zstd")
target_compile_definitions(fw89_readers PRIVATE HAVE_CONFIG_H _DEFAULT_SOURCE NDEBUG)
target_compile_options(fw89_readers PRIVATE -Os -w -ffunction-sections -fdata-sections)
target_link_options(fw89_readers INTERFACE -Wl,--gc-sections)
add_library(fw89_archive STATIC reader.c writer.c)
target_include_directories(fw89_archive PUBLIC include)
target_compile_definitions(fw89_archive PRIVATE _POSIX_C_SOURCE=200809L)
target_link_libraries(fw89_archive PRIVATE fw89_readers fw89_text)
