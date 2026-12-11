# SPDX-License-Identifier: MIT
#
# The Osmocom stack as FW89 patches it (third_party/osmocom/patches).
add_test(NAME osmocom.ms_capability COMMAND "${FW89_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/test_ms_capability.py")
