# SPDX-License-Identifier: MIT
#
# The browser's own logic that needs no UI, with ASan and UBSan: URLs (apps/browser/url.c),
# HTML to text (apps/browser/html.c) and the HTTP client (apps/browser/fetch.c) against the
# phone's test server (services/init/src/httpd.c).
enable_language(C)
set(BROWSER_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)

add_executable(test_browser test_browser.c "${FW89_ROOT}/apps/browser/url.c"
	"${FW89_ROOT}/apps/browser/html.c")
set_target_properties(test_browser PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_browser PRIVATE "${FW89_ROOT}/apps/browser")
target_compile_definitions(test_browser PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_browser PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${BROWSER_SANITIZE})
target_link_options(test_browser PRIVATE ${BROWSER_SANITIZE})
add_test(NAME apps.test_browser COMMAND test_browser)
set_tests_properties(apps.test_browser PROPERTIES ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")

add_executable(test_fetch test_fetch.c "${FW89_ROOT}/apps/browser/fetch.c" "${FW89_ROOT}/apps/browser/url.c"
	"${FW89_ROOT}/services/init/src/httpd.c")
set_target_properties(test_fetch PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_fetch PRIVATE "${FW89_ROOT}/apps/browser"
	"${FW89_ROOT}/services/init/src")
target_compile_definitions(test_fetch PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE
	FETCH_TIMEOUT_MS=1500)
target_compile_options(test_fetch PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${BROWSER_SANITIZE})
target_link_options(test_fetch PRIVATE ${BROWSER_SANITIZE})
find_package(Threads REQUIRED)
target_link_libraries(test_fetch PRIVATE Threads::Threads)
add_test(NAME apps.test_fetch COMMAND test_fetch)
set_tests_properties(apps.test_fetch PROPERTIES ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
