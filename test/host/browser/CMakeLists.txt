# SPDX-License-Identifier: MIT
#
# The browser's own logic that needs no UI, with ASan and UBSan: URLs (apps/browser/url.c),
# HTML to text (apps/browser/html.c) and the HTTP client (apps/browser/fetch.c) against the
# phone's test server (services/init/src/httpd.c), and over HTTPS: fetch.c on the SDK's TLS client
# (sdk/src/tls.c, Mbed TLS from third_party/tls, the Mozilla root bundle) against a Python TLS
# server (tls_server.py) with the test certificates test/fixtures/tls/gen.py makes here.
enable_language(C)
set(BROWSER_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)

add_executable(test_browser test_browser.c "${FW89_ROOT}/apps/browser/charset.c"
	"${FW89_ROOT}/apps/browser/url.c"
	"${FW89_ROOT}/apps/browser/html.c")
set_target_properties(test_browser PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_browser PRIVATE "${FW89_ROOT}/sdk/include" "${FW89_ROOT}/apps/browser")
target_compile_definitions(test_browser PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_browser PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${BROWSER_SANITIZE})
target_link_options(test_browser PRIVATE ${BROWSER_SANITIZE})
add_test(NAME apps.test_browser COMMAND test_browser)
set_tests_properties(apps.test_browser PROPERTIES ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")

# Mbed TLS as the firmware builds it, and the root bundle the client verifies against.
add_subdirectory("${FW89_ROOT}/third_party/tls" "${CMAKE_CURRENT_BINARY_DIR}/mbedtls")
fw89_tls_roots(FW89_TLS_ROOTS_C)
target_compile_options(fw89_mbedtls PRIVATE -O1 -g)

# The test certificates (made at build time; the openssl command).
set(TLS_FIXTURES "${CMAKE_CURRENT_BINARY_DIR}/tls-fixtures")
add_custom_command(OUTPUT "${TLS_FIXTURES}/manifest.json"
	COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/test/fixtures/tls/gen.py" "${TLS_FIXTURES}"
	DEPENDS "${FW89_ROOT}/test/fixtures/tls/gen.py" VERBATIM
	COMMENT "Test certificates (test/fixtures/tls/gen.py)")

add_executable(test_fetch test_fetch.c "${FW89_ROOT}/apps/browser/fetch.c"
	"${FW89_ROOT}/apps/browser/url.c" "${FW89_ROOT}/services/init/src/httpd.c"
	"${FW89_ROOT}/services/init/src/httpd_tls.c" "${FW89_ROOT}/sdk/src/tls.c" ${FW89_TLS_ROOTS_C}
	"${TLS_FIXTURES}/manifest.json")
set_target_properties(test_fetch PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_fetch PRIVATE "${FW89_ROOT}/apps/browser"
	"${FW89_ROOT}/services/init/src" "${FW89_ROOT}/sdk/include" "${FW89_ROOT}/platform/include"
	"${CMAKE_CURRENT_BINARY_DIR}" "${FW89_ROOT}/sdk/src")
target_compile_definitions(test_fetch PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE
	FETCH_TIMEOUT_MS=1500 FW89_DEBUG=1 PYTHON="${FW89_PYTHON}" TLS_SERVER="${CMAKE_CURRENT_SOURCE_DIR}/tls_server.py"
	TLS_FIXTURES="${TLS_FIXTURES}")
target_compile_options(test_fetch PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${BROWSER_SANITIZE})
target_link_options(test_fetch PRIVATE ${BROWSER_SANITIZE} -Wl,--wrap=time,--wrap=send)
find_package(Threads REQUIRED)
target_link_libraries(test_fetch PRIVATE fw89_mbedtls Threads::Threads)
add_test(NAME apps.test_fetch COMMAND test_fetch)
set_tests_properties(apps.test_fetch PROPERTIES TIMEOUT 120 ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")

add_executable(test_tls_memory test_tls_memory.c ${FW89_TLS_ROOTS_C})
set_target_properties(test_tls_memory PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_tls_memory PRIVATE "${FW89_ROOT}/sdk/include"
	"${FW89_ROOT}/platform/include" "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(test_tls_memory PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_tls_memory PRIVATE -g -O1 -Wall -Wextra -Wshadow -Werror
	${BROWSER_SANITIZE})
target_link_options(test_tls_memory PRIVATE ${BROWSER_SANITIZE} -Wl,--wrap=calloc)
target_link_libraries(test_tls_memory PRIVATE fw89_mbedtls Threads::Threads)
add_test(NAME apps.test_tls_memory COMMAND test_tls_memory)
set_tests_properties(apps.test_tls_memory PROPERTIES ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")

add_test(NAME apps.tls_roots_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/tls/gen_roots.py"
	--check)
add_test(NAME apps.tls_fixtures_check COMMAND "${FW89_PYTHON}"
	"${FW89_ROOT}/test/fixtures/tls/gen.py" --check)

add_executable(test_catalog test_catalog.c "${FW89_ROOT}/ui/sdk/catalog.c"
	"${FW89_ROOT}/ui/theme/json.c")
target_include_directories(test_catalog PRIVATE "${FW89_ROOT}/ui/include" "${FW89_ROOT}/sdk/include")
target_compile_options(test_catalog PRIVATE -Wall -Wextra -Werror ${BROWSER_SANITIZE})
target_link_options(test_catalog PRIVATE ${BROWSER_SANITIZE})
target_link_libraries(test_catalog PRIVATE fw89_text)
add_test(NAME apps.test_catalog COMMAND test_catalog)

add_executable(test_download test_download.c)
target_include_directories(test_download PRIVATE "${FW89_ROOT}/sdk/include")
target_compile_options(test_download PRIVATE -Wall -Wextra -Werror ${BROWSER_SANITIZE})
target_link_options(test_download PRIVATE ${BROWSER_SANITIZE})
target_link_libraries(test_download PRIVATE fw89_mbedtls)
add_test(NAME apps.test_download COMMAND test_download)
