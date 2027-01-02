# SPDX-License-Identifier: MIT
#
# The SDK outside the UI (sdk/src: settings, files, surfaces, sound, media, version) on the host, with
# ASan and UBSan, and the function table's check (tools/sdk/gen_api_table.py). The UI calls are
# tested by the walks in test/host/ui (test/ui/*.walk), which also link the whole table.
enable_language(C)
find_package(Threads REQUIRED)
set(SDK_WARNINGS -Wall -Wextra -Wpedantic -Wshadow -Werror)
set(SDK_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)

add_executable(test_sdk test_sdk.c
	"${FW89_ROOT}/sdk/src/app_path.c"
	"${FW89_ROOT}/sdk/src/audio.c"
	"${FW89_ROOT}/sdk/src/pcm.c"
	"${FW89_ROOT}/sdk/src/fs.c"
	"${FW89_ROOT}/sdk/src/inflate.c"
	"${FW89_ROOT}/sdk/src/jar.c"
	"${FW89_ROOT}/sdk/src/jars.c"
	"${FW89_ROOT}/sdk/src/media.c"
	"${FW89_ROOT}/sdk/src/port.c"
	"${FW89_ROOT}/sdk/src/settings.c"
	"${FW89_ROOT}/sdk/src/surface.c"
	"${FW89_ROOT}/sdk/src/telephony.c"
	"${FW89_ROOT}/sdk/src/text.c")
set_target_properties(test_sdk PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_sdk PRIVATE "${FW89_ROOT}/sdk/include" "${FW89_ROOT}/sdk/src"
	"${FW89_ROOT}/test/host/lib" "${FW89_ROOT}/platform/include" "${FW89_ROOT}/services/telephony/include"
	"${FW89_ROOT}/services/mediad/src" "${FW89_ROOT}/services/audiod/src")
target_compile_definitions(test_sdk PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_sdk PRIVATE -g -O1 ${SDK_WARNINGS} ${SDK_SANITIZE})
target_link_options(test_sdk PRIVATE ${SDK_SANITIZE} -Wl,--wrap=rename)
target_link_libraries(test_sdk PRIVATE fw89_settings fw89_safefile fw89_path fw89_text fw89_bus
	fw89_audiod fw89_mediad fw89_miniz Threads::Threads)
add_test(NAME sdk.test_sdk COMMAND test_sdk "${CMAKE_CURRENT_BINARY_DIR}/work")
set_tests_properties(sdk.test_sdk PROPERTIES ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")

# The cell monitor's lines (apps/cellmon): sdk/src/cell.c alone, with no stack behind it.
add_executable(test_cell test_cell.c "${FW89_ROOT}/sdk/src/cell.c")
set_target_properties(test_cell PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_cell PRIVATE "${FW89_ROOT}/sdk/include" "${FW89_ROOT}/test/host/lib")
target_compile_definitions(test_cell PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(test_cell PRIVATE -g -O1 ${SDK_WARNINGS} ${SDK_SANITIZE})
target_link_options(test_cell PRIVATE ${SDK_SANITIZE})
add_test(NAME sdk.test_cell COMMAND test_cell)
set_tests_properties(sdk.test_cell PROPERTIES ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")

# The installed packages as a user sees them, on a store of the test's.
add_executable(test_store_packages test_store_packages.c "${FW89_ROOT}/sdk/src/store_packages.c")
set_target_properties(test_store_packages PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_store_packages PRIVATE "${FW89_ROOT}/sdk/include"
	"${FW89_ROOT}/test/host/lib")
target_compile_definitions(test_store_packages PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(test_store_packages PRIVATE -g -O1 ${SDK_WARNINGS} ${SDK_SANITIZE})
target_link_options(test_store_packages PRIVATE ${SDK_SANITIZE})
add_test(NAME sdk.test_store_packages COMMAND test_store_packages)
set_tests_properties(sdk.test_store_packages PROPERTIES ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")

# Who hears how a store job ended. store.c is included by the test, which has no job to run.
add_executable(test_store_run test_store_run.c)
set_target_properties(test_store_run PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_store_run PRIVATE "${FW89_ROOT}/sdk/include" "${FW89_ROOT}/sdk/src"
	"${FW89_ROOT}/platform/include" "${FW89_ROOT}/services/mediad/src")
target_compile_definitions(test_store_run PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_store_run PRIVATE -g -O1 ${SDK_WARNINGS} ${SDK_SANITIZE})
target_link_options(test_store_run PRIVATE ${SDK_SANITIZE})
target_link_libraries(test_store_run PRIVATE fw89_safefile fw89_path fw89_text Threads::Threads)
add_test(NAME sdk.test_store_run COMMAND test_store_run)
set_tests_properties(sdk.test_store_run PROPERTIES ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")

# The contacts' store and vCards. contacts.c is included by the test, which restarts it.
add_executable(test_contacts test_contacts.c "${FW89_ROOT}/sdk/src/vcard.c"
	"${FW89_ROOT}/sdk/src/fs.c")
set_target_properties(test_contacts PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_contacts PRIVATE "${FW89_ROOT}/sdk/include" "${FW89_ROOT}/sdk/src"
	"${FW89_ROOT}/platform/include")
target_compile_definitions(test_contacts PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_contacts PRIVATE -g -O1 ${SDK_WARNINGS} ${SDK_SANITIZE})
target_link_options(test_contacts PRIVATE ${SDK_SANITIZE})
target_link_libraries(test_contacts PRIVATE fw89_safefile fw89_path fw89_text)
add_test(NAME sdk.test_contacts COMMAND test_contacts "${CMAKE_CURRENT_BINARY_DIR}/contacts-work")
set_tests_properties(sdk.test_contacts PROPERTIES ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")

add_executable(test_threads test_threads.c "${FW89_ROOT}/sdk/src/threads.c")
set_target_properties(test_threads PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_threads PRIVATE "${FW89_ROOT}/sdk/src" "${FW89_ROOT}/test/host/lib")
target_compile_definitions(test_threads PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_threads PRIVATE -g -O1 ${SDK_WARNINGS} ${SDK_SANITIZE})
target_link_options(test_threads PRIVATE ${SDK_SANITIZE})
target_link_libraries(test_threads PRIVATE Threads::Threads)
add_test(NAME sdk.test_threads COMMAND test_threads)

add_test(NAME sdk.api_table_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/sdk/gen_api_table.py" --check)
# The slots of the exports were not changed by hand (sdk/slots.txt).
add_test(NAME sdk.slots_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/sdk/slots.py" check)
add_test(NAME sdk.api_table_self_test
	COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/sdk/gen_api_table.py" --self-test)

# An app may include any public header alone (fw89/fw89.h).
file(GLOB_RECURSE public_headers CONFIGURE_DEPENDS RELATIVE "${FW89_ROOT}/sdk/include"
	"${FW89_ROOT}/sdk/include/fw89/*.h")
set(header_srcs)
foreach(header ${public_headers})
	string(MAKE_C_IDENTIFIER "${header}" id)
	set(src "${CMAKE_CURRENT_BINARY_DIR}/headers/${id}.c")
	file(CONFIGURE OUTPUT "${src}" CONTENT "#include <${header}>\ntypedef int ${id}_alone;\n")
	list(APPEND header_srcs "${src}")
endforeach()
add_library(sdk_headers_alone OBJECT ${header_srcs})
set_target_properties(sdk_headers_alone PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_include_directories(sdk_headers_alone PRIVATE "${FW89_ROOT}/sdk/include")
target_compile_options(sdk_headers_alone PRIVATE ${SDK_WARNINGS})

# The packages' zip reader: one flipped bit in a stored or deflated member is found.
add_executable(test_pkgzip test_pkgzip.c "${FW89_ROOT}/sdk/src/pkgzip.c")
set_target_properties(test_pkgzip PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_pkgzip PRIVATE "${FW89_ROOT}/sdk/src" "${FW89_ROOT}/test/host/lib")
target_compile_definitions(test_pkgzip PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(test_pkgzip PRIVATE -g -O1 ${SDK_WARNINGS} ${SDK_SANITIZE})
target_link_options(test_pkgzip PRIVATE ${SDK_SANITIZE})
target_link_libraries(test_pkgzip PRIVATE fw89_miniz)
add_test(NAME sdk.test_pkgzip COMMAND test_pkgzip "${CMAKE_CURRENT_BINARY_DIR}/pkgzip.zip")
set_tests_properties(sdk.test_pkgzip PROPERTIES ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")

add_executable(test_sdk_work test_work.c "${FW89_ROOT}/ui/sdk/work.c")
set_target_properties(test_sdk_work PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_include_directories(test_sdk_work PRIVATE "${FW89_ROOT}/ui/include" "${FW89_ROOT}/sdk/include")
target_compile_definitions(test_sdk_work PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(test_sdk_work PRIVATE ${SDK_WARNINGS} ${SDK_SANITIZE})
target_link_options(test_sdk_work PRIVATE ${SDK_SANITIZE})
target_link_libraries(test_sdk_work PRIVATE fw89_safefile Threads::Threads)
add_test(NAME sdk_work COMMAND test_sdk_work)
