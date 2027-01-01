# SPDX-License-Identifier: MIT
enable_language(C)
include("${FW89_ROOT}/services/bluetooth/sbc.cmake")
add_executable(test_bluetooth test_bluetooth.c
	"${FW89_ROOT}/services/bluetooth/src/sbc_encoder.c" "${sbc}/src/bits.c"
	"${FW89_ROOT}/services/bluetooth/src/audio.c"
	"${FW89_ROOT}/services/bluetooth/src/avrcp.c" "${FW89_ROOT}/services/bluetooth/src/remote.c"
	"${FW89_ROOT}/services/bluetooth/src/speaker.c"
	"${FW89_ROOT}/sdk/src/bluetooth.c" "${FW89_ROOT}/services/bluetooth/src/service.c"
	"${FW89_ROOT}/services/audiod/src/headset.c"
	"${FW89_ROOT}/services/bluetooth/src/link.c"
	"${FW89_ROOT}/services/bluetooth/src/sdp.c"
	"${FW89_ROOT}/services/bluetooth/src/rfcomm.c"
	"${FW89_ROOT}/services/bluetooth/src/inbox.c"
	"${FW89_ROOT}/services/bluetooth/src/bluemoon.c")
target_include_directories(test_bluetooth PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${sbc}/include" "${sbc}/src" "${FW89_ROOT}/sdk/include"
	"${FW89_ROOT}/services/bluetooth/src"
	"${FW89_ROOT}/services/audiod/include"
	"${FW89_ROOT}/services/bluetooth/include" "${FW89_ROOT}/platform/include")
target_compile_definitions(test_bluetooth PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE FW89_SDK_BLUETOOTH PAN_FILE="test-pan.bin"
	SSH_KEY_MODE="test-pan.bin.ssh" INBOX_CARD="test-card" INBOX_PHONE="test-phone")
target_compile_options(test_bluetooth PRIVATE -Wall -Wextra -Werror -UNDEBUG)
target_link_libraries(test_bluetooth PRIVATE pthread fw89_aacenc fw89_safefile fw89_obex fw89_text)
target_link_options(test_bluetooth PRIVATE -fsanitize=address,undefined -Wl,--wrap=clock_gettime)
add_test(NAME bluetooth.controller COMMAND test_bluetooth)

add_executable(test_bluetooth_link test_link.c
	"${FW89_ROOT}/services/bluetooth/src/sbc_encoder.c" "${sbc}/src/bits.c"
	"${FW89_ROOT}/services/bluetooth/src/audio.c"
	"${FW89_ROOT}/services/bluetooth/src/avrcp.c" "${FW89_ROOT}/services/bluetooth/src/remote.c"
	"${FW89_ROOT}/services/bluetooth/src/speaker.c"
	"${FW89_ROOT}/services/bluetooth/src/sdp.c"
	"${FW89_ROOT}/services/bluetooth/src/rfcomm.c"
	"${FW89_ROOT}/services/bluetooth/src/inbox.c")
target_include_directories(test_bluetooth_link PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${sbc}/include" "${sbc}/src"
	"${FW89_ROOT}/services/bluetooth/src" "${FW89_ROOT}/services/bluetooth/include"
	"${FW89_ROOT}/platform/include")
target_compile_definitions(test_bluetooth_link PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE
	INBOX_CARD="link-card" INBOX_PHONE="link-phone")
target_compile_options(test_bluetooth_link PRIVATE -Wall -Wextra -Werror -UNDEBUG
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_libraries(test_bluetooth_link PRIVATE m pthread fw89_aacenc fw89_safefile fw89_obex fw89_text)
target_link_options(test_bluetooth_link PRIVATE -fsanitize=address,undefined)
add_test(NAME bluetooth.link COMMAND test_bluetooth_link)
foreach(t test_bluetooth test_bluetooth_link)
	target_include_directories(${t} PRIVATE "${FW89_ROOT}/services/storaged/include" "${FW89_ROOT}/lib/bus/include")
endforeach()

add_executable(test_bluetooth_pan test_pan.c "${FW89_ROOT}/services/bluetooth/src/pan.c")
target_include_directories(test_bluetooth_pan PRIVATE "${FW89_ROOT}/services/bluetooth/include"
	"${FW89_ROOT}/platform/include")
target_compile_definitions(test_bluetooth_pan PRIVATE FW89_DIAGNOSTICS=1 printf=pan_test_printf)
target_compile_options(test_bluetooth_pan PRIVATE -Wall -Wextra -Werror -UNDEBUG
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_bluetooth_pan PRIVATE -fsanitize=address,undefined)
add_test(NAME bluetooth.pan COMMAND test_bluetooth_pan)

# The SGOLD phones' controller, played by the test on a clock of its own.
add_executable(test_bluetooth_bluemoon test_bluemoon.c "${FW89_ROOT}/services/bluetooth/src/bluemoon.c")
target_include_directories(test_bluetooth_bluemoon PRIVATE "${FW89_ROOT}/services/bluetooth/src"
	"${FW89_ROOT}/platform/include")
target_compile_definitions(test_bluetooth_bluemoon PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(test_bluetooth_bluemoon PRIVATE -Wall -Wextra -Werror -UNDEBUG
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_bluetooth_bluemoon PRIVATE -fsanitize=address,undefined
	-Wl,--wrap=clock_gettime -Wl,--wrap=nanosleep)
add_test(NAME bluetooth.bluemoon COMMAND test_bluetooth_bluemoon)

add_executable(test_bluetooth_ssh_library test_ssh_library.c
	"${FW89_ROOT}/services/bluetooth/src/ssh_library.c")
target_include_directories(test_bluetooth_ssh_library PRIVATE "${FW89_ROOT}/services/bluetooth/include"
	"${FW89_ROOT}/platform/include")
target_compile_options(test_bluetooth_ssh_library PRIVATE -Wall -Wextra -Werror -UNDEBUG
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_bluetooth_ssh_library PRIVATE -fsanitize=address,undefined)
add_test(NAME bluetooth.ssh_library COMMAND test_bluetooth_ssh_library)
