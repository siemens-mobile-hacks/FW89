# SPDX-License-Identifier: MIT
enable_language(C)
add_executable(test_sms_store test_sms_store.c "${FW89_ROOT}/services/telephony/src/sms.c"
	"${FW89_ROOT}/services/telephony/src/sms_sort.c"
	"${FW89_ROOT}/services/telephony/src/sms_book.c" "${FW89_ROOT}/services/telephony/src/sms_dat.c"
	"${FW89_ROOT}/lib/safefile/src/safefile.c" "${SIEGSM}/src/sms.c")
target_include_directories(test_sms_store PRIVATE "${FW89_ROOT}/services/telephony/include"
	"${FW89_ROOT}/services/telephony/src" "${FW89_ROOT}/lib/bus/include"
	"${FW89_ROOT}/lib/safefile/include" "${SIEGSM}/include")
target_compile_definitions(test_sms_store PRIVATE SMS_DIR="sms-test" SMS_SYSTEM="system" _POSIX_C_SOURCE=200809L)
target_compile_options(test_sms_store PRIVATE -g -Wall -Wextra -Wpedantic -Werror
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_sms_store PRIVATE -fsanitize=address,undefined -Wl,--wrap=clock_gettime)
target_link_libraries(test_sms_store PRIVATE pthread)
add_test(NAME telephony.sms_store COMMAND test_sms_store)

add_executable(test_sms_sort test_sms_sort.c "${FW89_ROOT}/services/telephony/src/sms_sort.c"
	"${SIEGSM}/src/sms.c")
target_include_directories(test_sms_sort PRIVATE "${FW89_ROOT}/services/telephony/include"
	"${FW89_ROOT}/services/telephony/src" "${SIEGSM}/include")
target_compile_options(test_sms_sort PRIVATE -g -Wall -Wextra -Wpedantic -Werror
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_sms_sort PRIVATE -fsanitize=address,undefined)
add_test(NAME telephony.sms_sort COMMAND test_sms_sort)

add_executable(test_telephony_channels test_channels.c "${FW89_ROOT}/services/telephony/src/channels.c"
	"${FW89_ROOT}/lib/safefile/src/safefile.c")
target_include_directories(test_telephony_channels PRIVATE "${FW89_ROOT}/services/telephony/src"
	"${FW89_ROOT}/lib/safefile/include" "${SIEGSM}/include")
target_compile_definitions(test_telephony_channels PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(test_telephony_channels PRIVATE -g -Wall -Wextra -Wpedantic -Werror
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_telephony_channels PRIVATE -fsanitize=address,undefined)
target_link_libraries(test_telephony_channels PRIVATE pthread)
add_test(NAME telephony.channels COMMAND test_telephony_channels)

add_executable(test_fw89_ussd test_ussd.c "${FW89_ROOT}/services/telephony/src/ussd.c")
target_include_directories(test_fw89_ussd PRIVATE "${FW89_ROOT}/services/telephony/include"
	"${FW89_ROOT}/services/telephony/src" "${FW89_ROOT}/lib/bus/include"
	"${SIEGSM}/include")
target_compile_definitions(test_fw89_ussd PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(test_fw89_ussd PRIVATE -g -Wall -Wextra -Wpedantic -Werror
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_fw89_ussd PRIVATE -fsanitize=address,undefined)
target_link_libraries(test_fw89_ussd PRIVATE pthread)
add_test(NAME telephony.ussd COMMAND test_fw89_ussd)

add_executable(test_fw89_toolkit test_toolkit.c "${FW89_ROOT}/services/telephony/src/toolkit.c"
	"${FW89_ROOT}/services/telephony/src/menu.c")
target_include_directories(test_fw89_toolkit PRIVATE "${FW89_ROOT}/services/telephony/include"
	"${FW89_ROOT}/services/telephony/src" "${FW89_ROOT}/lib/bus/include" "${SIEGSM}/include")
target_compile_definitions(test_fw89_toolkit PRIVATE _DEFAULT_SOURCE)
target_compile_options(test_fw89_toolkit PRIVATE -g -Wall -Wextra -Wpedantic -Werror
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_fw89_toolkit PRIVATE -fsanitize=address,undefined)
target_link_libraries(test_fw89_toolkit PRIVATE pthread)
add_test(NAME telephony.toolkit COMMAND test_fw89_toolkit)

add_executable(test_sms_dat test_sms_dat.c
	"${FW89_ROOT}/services/telephony/src/sms_book.c" "${FW89_ROOT}/services/telephony/src/sms_dat.c"
	"${FW89_ROOT}/lib/safefile/src/safefile.c" "${SIEGSM}/src/sms.c")
target_include_directories(test_sms_dat PRIVATE "${FW89_ROOT}/services/telephony/include"
	"${FW89_ROOT}/services/telephony/src" "${FW89_ROOT}/lib/safefile/include" "${SIEGSM}/include")
target_compile_definitions(test_sms_dat PRIVATE SMS_DIR="sms-test" SMS_SYSTEM="system" _POSIX_C_SOURCE=200809L)
target_compile_options(test_sms_dat PRIVATE -g -Wall -Wextra -Wpedantic -Werror
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_sms_dat PRIVATE -fsanitize=address,undefined)
add_test(NAME telephony.sms_dat COMMAND test_sms_dat)

add_executable(test_telephony_diag test_telephony_diag.c
	"${FW89_ROOT}/services/telephony/src/diag.c")
target_include_directories(test_telephony_diag PRIVATE "${FW89_ROOT}/services/telephony/src"
	"${SIEGSM}/include")
target_compile_options(test_telephony_diag PRIVATE -g -Wall -Wextra -Wpedantic -Werror
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_telephony_diag PRIVATE -fsanitize=address,undefined)
add_test(NAME telephony.diag COMMAND test_telephony_diag)

add_executable(test_status_wake test_status_wake.c)
target_include_directories(test_status_wake PRIVATE "${FW89_ROOT}/services/telephony/src")
target_compile_options(test_status_wake PRIVATE -Wall -Wextra -Werror -UNDEBUG)
target_link_options(test_status_wake PRIVATE -Wl,--wrap=read)
add_test(NAME telephony.status_wake COMMAND test_status_wake)

add_executable(test_telephony_config test_config.c "${FW89_ROOT}/services/telephony/src/config.c"
	"${FW89_ROOT}/lib/safefile/src/safefile.c")
target_include_directories(test_telephony_config PRIVATE "${FW89_ROOT}/services/telephony/src"
	"${FW89_ROOT}/lib/safefile/include")
target_compile_options(test_telephony_config PRIVATE -g -Wall -Wextra -Wpedantic -Werror
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_telephony_config PRIVATE -fsanitize=address,undefined)
add_test(NAME telephony.config COMMAND test_telephony_config)

add_executable(test_telephony_network test_network.c "${FW89_ROOT}/services/telephony/src/config.c"
	"${FW89_ROOT}/lib/safefile/src/safefile.c")
target_include_directories(test_telephony_network PRIVATE "${FW89_ROOT}/lib/safefile/include")
target_include_directories(test_telephony_network PRIVATE "${FW89_ROOT}/services/telephony/include"
	"${FW89_ROOT}/services/telephony/src" "${FW89_ROOT}/lib/bus/include" "${FW89_ROOT}/sdk/include"
	"${SIEGSM}/include")
target_compile_definitions(test_telephony_network PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(test_telephony_network PRIVATE -g -Wall -Wextra -Werror -UNDEBUG
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_telephony_network PRIVATE -Wl,--wrap=telephony_config_line
	-fsanitize=address,undefined)
add_test(NAME telephony.network COMMAND test_telephony_network)

add_executable(test_telephony_status test_status.c)
target_include_directories(test_telephony_status PRIVATE "${FW89_ROOT}/services/telephony/include"
	"${FW89_ROOT}/services/telephony/src" "${FW89_ROOT}/lib/bus/include"
	"${FW89_ROOT}/platform/include" "${SIEGSM}/include")
target_compile_definitions(test_telephony_status PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(test_telephony_status PRIVATE -g -Wall -Wextra -Werror -UNDEBUG
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_telephony_status PRIVATE -fsanitize=address,undefined)
target_link_libraries(test_telephony_status PRIVATE pthread)
add_test(NAME telephony.status COMMAND test_telephony_status)
