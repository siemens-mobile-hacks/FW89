# SPDX-License-Identifier: MIT
enable_language(C)
add_executable(test_sms_store test_sms_store.c "${FW89_ROOT}/services/telephony/src/sms.c"
	"${FW89_ROOT}/lib/safefile/src/safefile.c" "${SIEGSM}/src/sms.c")
target_include_directories(test_sms_store PRIVATE "${FW89_ROOT}/services/telephony/include"
	"${FW89_ROOT}/services/telephony/src" "${FW89_ROOT}/lib/bus/include"
	"${FW89_ROOT}/lib/safefile/include" "${SIEGSM}/include"
	"${SIEGSM}/third_party/osmocom/port/nuttx/api")
target_compile_definitions(test_sms_store PRIVATE SMS_DIR="sms-test" _POSIX_C_SOURCE=200809L)
target_compile_options(test_sms_store PRIVATE -g -Wall -Wextra -Wpedantic -Werror
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_sms_store PRIVATE -fsanitize=address,undefined)
target_link_libraries(test_sms_store PRIVATE pthread)
add_test(NAME telephony.sms_store COMMAND test_sms_store)
