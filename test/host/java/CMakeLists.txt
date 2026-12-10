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
