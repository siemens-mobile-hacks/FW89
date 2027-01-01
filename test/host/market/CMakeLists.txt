# SPDX-License-Identifier: MIT
#
# The app store's logic that needs no UI, with ASan and UBSan: URLs (apps/market/url.c) and the HTTP
# client (apps/market/fetch.c) against the phone's test server (services/init/src/httpd.c), and over
# HTTPS: fetch.c on the SDK's TLS client (sdk/src/tls.c, Mbed TLS from third_party/tls, the Mozilla
# root bundle) against a Python TLS server (tls_server.py) with the test certificates
# test/fixtures/tls/gen.py makes here; and the store's catalog and downloads (ui/sdk, sdk).
enable_language(C)
set(MARKET_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)

add_executable(test_url test_url.c "${FW89_ROOT}/apps/market/url.c"
	"${FW89_ROOT}/apps/market/endpoint.c")
set_target_properties(test_url PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_url PRIVATE "${FW89_ROOT}/sdk/include" "${FW89_ROOT}/apps/market")
target_compile_definitions(test_url PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_url PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${MARKET_SANITIZE})
target_link_options(test_url PRIVATE ${MARKET_SANITIZE})
add_test(NAME apps.test_url COMMAND test_url)
set_tests_properties(apps.test_url PROPERTIES ENVIRONMENT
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

add_executable(test_fetch test_fetch.c "${FW89_ROOT}/sdk/src/log_zip.c" "${FW89_ROOT}/sdk/src/gzip.c" "${FW89_ROOT}/apps/market/fetch.c"
	"${FW89_ROOT}/apps/market/url.c" "${FW89_ROOT}/services/init/src/httpd.c"
	"${FW89_ROOT}/services/init/src/httpd_tls.c" "${FW89_ROOT}/sdk/src/tls.c" ${FW89_TLS_ROOTS_C}
	"${TLS_FIXTURES}/manifest.json")
set_target_properties(test_fetch PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_fetch PRIVATE "${FW89_ROOT}/services/init/src" "${FW89_ROOT}/sdk/include" "${FW89_ROOT}/platform/include"
	"${CMAKE_CURRENT_BINARY_DIR}" "${FW89_ROOT}/sdk/src")
target_compile_definitions(test_fetch PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE
	MARKET_LOG_PARENT="./" FETCH_TIMEOUT_MS=1500 FETCH_RESUME_MS=500 FETCH_RESUME_WAIT_MS=300 FW89_DIAGNOSTICS=1 PYTHON="${FW89_PYTHON}" TLS_SERVER="${CMAKE_CURRENT_SOURCE_DIR}/tls_server.py"
	TLS_FIXTURES="${TLS_FIXTURES}")
target_compile_options(test_fetch PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${MARKET_SANITIZE})
target_link_options(test_fetch PRIVATE ${MARKET_SANITIZE} -Wl,--wrap=time,--wrap=send)
find_package(Threads REQUIRED)
target_link_libraries(test_fetch PRIVATE fw89_miniz fw89_mbedtls Threads::Threads)
add_test(NAME apps.test_fetch COMMAND test_fetch)
set_tests_properties(apps.test_fetch PROPERTIES TIMEOUT 120 ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")

add_executable(test_tls_memory test_tls_memory.c ${FW89_TLS_ROOTS_C})
set_target_properties(test_tls_memory PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_tls_memory PRIVATE "${FW89_ROOT}/sdk/include"
	"${FW89_ROOT}/platform/include" "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(test_tls_memory PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_tls_memory PRIVATE -g -O1 -Wall -Wextra -Wshadow -Werror
	${MARKET_SANITIZE})
target_link_options(test_tls_memory PRIVATE ${MARKET_SANITIZE} -Wl,--wrap=calloc)
target_link_libraries(test_tls_memory PRIVATE fw89_mbedtls Threads::Threads)
add_test(NAME apps.test_tls_memory COMMAND test_tls_memory)
set_tests_properties(apps.test_tls_memory PROPERTIES ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")

add_test(NAME apps.tls_roots_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/tls/gen_roots.py"
	--check)
add_test(NAME apps.tls_fixtures_check COMMAND "${FW89_PYTHON}"
	"${FW89_ROOT}/test/fixtures/tls/gen.py" --check)

add_executable(test_catalog test_catalog.c "${FW89_ROOT}/ui/sdk/catalog.c")
target_include_directories(test_catalog PRIVATE "${FW89_ROOT}/ui/include" "${FW89_ROOT}/sdk/include")
target_compile_options(test_catalog PRIVATE -Wall -Wextra -Werror ${MARKET_SANITIZE})
target_link_options(test_catalog PRIVATE ${MARKET_SANITIZE})
target_link_libraries(test_catalog PRIVATE fw89_text)
add_test(NAME apps.test_catalog COMMAND test_catalog)

add_executable(test_download test_download.c "${FW89_ROOT}/sdk/src/pkgzip.c")
target_include_directories(test_download PRIVATE "${FW89_ROOT}/sdk/include" "${FW89_ROOT}/platform/include")
target_compile_options(test_download PRIVATE -Wall -Wextra -Werror ${MARKET_SANITIZE})
target_link_options(test_download PRIVATE ${MARKET_SANITIZE})
target_link_libraries(test_download PRIVATE fw89_mbedtls fw89_miniz)
add_test(NAME apps.test_download COMMAND test_download)

add_executable(test_rate test_rate.c "${FW89_ROOT}/sdk/src/rate.c")
target_include_directories(test_rate PRIVATE "${FW89_ROOT}/sdk/include")
target_compile_options(test_rate PRIVATE -Wall -Wextra -Wshadow -Werror ${MARKET_SANITIZE})
target_link_options(test_rate PRIVATE ${MARKET_SANITIZE})
add_test(NAME apps.test_rate COMMAND test_rate)

add_executable(test_release test_release.c "${FW89_ROOT}/sdk/src/release.c"
    "${FW89_ROOT}/sdk/src/release_json.c"
    "${FW89_ROOT}/sdk/src/update_state.c" "${FW89_ROOT}/lib/appstore/src/release.c"
    "${FW89_ROOT}/lib/appstore/src/appstore.c" "${FW89_ROOT}/lib/appstore/src/relocs.c"
    "${FW89_ROOT}/lib/elfload/src/elfload.c")
target_include_directories(test_release PRIVATE "${FW89_ROOT}/sdk/include" "${FW89_ROOT}/sdk/src"
    "${FW89_ROOT}/lib/appstore/include" "${FW89_ROOT}/lib/elfload/include")
target_compile_definitions(test_release PRIVATE _POSIX_C_SOURCE=200809L FW89_RELEASE_TEST)
target_compile_options(test_release PRIVATE -Wall -Wextra -Werror ${MARKET_SANITIZE})
target_link_options(test_release PRIVATE ${MARKET_SANITIZE})
target_link_libraries(test_release PRIVATE fw89_text fw89_miniz fw89_mbedtls fw89_safefile Threads::Threads)
add_test(NAME apps.test_release COMMAND "${FW89_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/test_release.py"
    $<TARGET_FILE:test_release>)

# The Store itself (market.c and download.c, included) without the UI.
add_executable(test_market_app test_market_app.c "${FW89_ROOT}/sdk/src/pkgzip.c" "${FW89_ROOT}/apps/market/url.c"
	"${FW89_ROOT}/sdk/src/rate.c"
	"${FW89_ROOT}/apps/market/endpoint.c")
set_target_properties(test_market_app PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_market_app PRIVATE "${FW89_ROOT}/test/host/apps" "${FW89_ROOT}/apps/market"
	"${FW89_ROOT}/sdk/include" "${FW89_ROOT}/platform/include")
target_compile_definitions(test_market_app PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_market_app PRIVATE -g -O1 -Wall -Wextra -Werror ${MARKET_SANITIZE})
target_link_options(test_market_app PRIVATE ${MARKET_SANITIZE})
target_link_libraries(test_market_app PRIVATE fw89_mbedtls fw89_miniz)
add_test(NAME apps.test_market_app COMMAND test_market_app)

add_executable(test_store_space test_store_space.c "${FW89_ROOT}/lib/appstore/src/relocs.c"
	"${FW89_ROOT}/lib/appstore/src/release.c" "${FW89_ROOT}/lib/elfload/src/elfload.c")
set_target_properties(test_store_space PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_store_space PRIVATE "${FW89_ROOT}/lib/appstore/src"
	"${FW89_ROOT}/lib/appstore/include" "${FW89_ROOT}/lib/elfload/include")
target_compile_definitions(test_store_space PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_store_space PRIVATE -g -O1 -Wall -Wextra -Werror
	-ffunction-sections ${MARKET_SANITIZE})
target_link_options(test_store_space PRIVATE ${MARKET_SANITIZE} -Wl,--gc-sections)
target_link_libraries(test_store_space PRIVATE fw89_miniz)
add_test(NAME apps.test_store_space COMMAND test_store_space)
set_tests_properties(apps.test_store_space PROPERTIES TIMEOUT 120 ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
