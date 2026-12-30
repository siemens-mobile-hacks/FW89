# SPDX-License-Identifier: MIT
#
# services/encode on the host: JPEG and BMP of camera frames (siecamera's format 2) decoded with
# Pillow, and recordings (MPEG-4 Part 2, H.264, AAC in fragmented MP4) decoded with FFmpeg.
enable_language(C)
set(siecamera "${FW89_ROOT}/third_party/siecamera")
set(FW89_ENCODE_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all)
add_subdirectory("${FW89_ROOT}/services/encode" "${CMAKE_CURRENT_BINARY_DIR}/lib-encode")
target_compile_options(fw89_encode PRIVATE -g -O2 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${FW89_ENCODE_SANITIZE})

function(fw89_encode_tool name)
	add_executable(${name} ${ARGN})
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_compile_options(${name} PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		-UNDEBUG ${FW89_ENCODE_SANITIZE})
	target_link_options(${name} PRIVATE ${FW89_ENCODE_SANITIZE})
	target_link_libraries(${name} PRIVATE fw89_encode)
endfunction()

fw89_encode_tool(test_encode test_encode.c "${siecamera}/src/siecamera_frame.c")
target_include_directories(test_encode PRIVATE "${siecamera}/include")
set(encode_jpegs "${CMAKE_CURRENT_BINARY_DIR}/jpeg")
file(MAKE_DIRECTORY "${encode_jpegs}")
add_test(NAME encode.jpeg_bmp COMMAND test_encode "${encode_jpegs}")
add_test(NAME encode.jpeg_decode
	COMMAND "${FW89_PYTHON}" -I "${CMAKE_CURRENT_SOURCE_DIR}/check_jpeg.py" "${encode_jpegs}")
set_tests_properties(encode.jpeg_decode PROPERTIES DEPENDS encode.jpeg_bmp)

fw89_encode_tool(encode_mp4mux mp4mux.c)
add_test(NAME encode.mp4 COMMAND "${FW89_PYTHON}" -I "${CMAKE_CURRENT_SOURCE_DIR}/check_mp4.py"
	$<TARGET_FILE:encode_mp4mux> "${CMAKE_CURRENT_BINARY_DIR}/mp4")
set_tests_properties(encode.mp4 PROPERTIES SKIP_RETURN_CODE 77)

fw89_encode_tool(encode_m4venc m4venc.c)
add_test(NAME encode.m4v COMMAND "${FW89_PYTHON}" -I "${CMAKE_CURRENT_SOURCE_DIR}/check_m4v.py"
	$<TARGET_FILE:encode_m4venc> "${CMAKE_CURRENT_BINARY_DIR}/m4v")
set_tests_properties(encode.m4v PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME encode.h264 COMMAND "${FW89_PYTHON}" -I "${CMAKE_CURRENT_SOURCE_DIR}/check_h264.py"
	$<TARGET_FILE:encode_m4venc> "${CMAKE_CURRENT_BINARY_DIR}/h264")
set_tests_properties(encode.h264 PROPERTIES SKIP_RETURN_CODE 77)

# A recording (enc_rec) with the real AAC encoder: A/V sync, a variable frame rate, a cut file.
if(NOT TARGET fw89_aacenc)
	add_subdirectory("${FW89_ROOT}/services/audiod/encoder" "${CMAKE_CURRENT_BINARY_DIR}/lib-aacenc")
endif()
fw89_encode_tool(encode_recmux recmux.c)
target_link_libraries(encode_recmux PRIVATE fw89_aacenc m)
add_test(NAME encode.rec COMMAND "${FW89_PYTHON}" -I "${CMAKE_CURRENT_SOURCE_DIR}/check_rec.py"
	$<TARGET_FILE:encode_recmux> "${CMAKE_CURRENT_BINARY_DIR}/rec")
set_tests_properties(encode.rec PROPERTIES SKIP_RETURN_CODE 77)

fw89_encode_tool(test_camera_record camera_record.c "${FW89_ROOT}/sdk/src/camera.c")
target_compile_definitions(test_camera_record PRIVATE FW89_HAS_CAMERA _POSIX_C_SOURCE=200809L)
target_include_directories(test_camera_record PRIVATE "${FW89_ROOT}/sdk/include"
	"${FW89_ROOT}/platform/include")
target_compile_options(test_camera_record PRIVATE -ffunction-sections -fdata-sections)
target_link_options(test_camera_record PRIVATE -Wl,--gc-sections,--wrap=clock_gettime)
target_link_libraries(test_camera_record PRIVATE fw89_aacenc m)
add_test(NAME encode.camera_record COMMAND test_camera_record
	"${CMAKE_CURRENT_BINARY_DIR}/camera-record.avi")

fw89_encode_tool(test_screenrec screenrec.c "${FW89_ROOT}/sdk/src/screenrec.c"
	"${FW89_ROOT}/services/audiod/src/capture.c")
target_include_directories(test_screenrec PRIVATE "${FW89_ROOT}/sdk/include"
	"${FW89_ROOT}/services/audiod/include")
target_link_libraries(test_screenrec PRIVATE fw89_aacenc m pthread)
add_test(NAME encode.screenrec COMMAND "${FW89_PYTHON}" -I "${CMAKE_CURRENT_SOURCE_DIR}/check_screenrec.py"
	$<TARGET_FILE:test_screenrec> "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(encode.screenrec PROPERTIES SKIP_RETURN_CODE 77)
