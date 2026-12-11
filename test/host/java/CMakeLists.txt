# SPDX-License-Identifier: MIT
#
# FW89's MIDP 2.0 classes on the host's JDK (test_midp.py): the Java of services/java/midp with
# the natives of test/host/java, a whole MIDlet (test/java/hello.jar) through the application
# manager, its screen against a golden. Needs JDK 8 (JDK_DIR); skipped without one.
add_test(NAME java.test_midp
	COMMAND "${FW89_PYTHON}" -B test_midp.py
	WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_tests_properties(java.test_midp PROPERTIES SKIP_RETURN_CODE 77
	ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")

# javad's stop of a MIDlet (test_javad.c): services/java/src/javad.c on lib/bus, with stubs for
# the VM.
enable_language(C)
find_package(Threads REQUIRED)
add_executable(test_javad test_javad.c "${FW89_ROOT}/services/java/src/javad.c")
set_target_properties(test_javad PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_definitions(test_javad PRIVATE _POSIX_C_SOURCE=200809L)
target_include_directories(test_javad PRIVATE "${FW89_ROOT}/services/java/include"
	"${FW89_ROOT}/services/java/src")
target_compile_options(test_javad PRIVATE -g -O1 -Wall -Wextra -Werror
	-fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(test_javad PRIVATE -fsanitize=address,undefined
	-Wl,--wrap=access,--wrap=pthread_mutex_unlock)
target_link_libraries(test_javad PRIVATE fw89_bus Threads::Threads)
add_test(NAME java.test_javad COMMAND test_javad)
