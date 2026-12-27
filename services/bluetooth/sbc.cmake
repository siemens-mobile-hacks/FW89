# SPDX-License-Identifier: MIT
# The 4- and 8-band synthesis DCTs shift a possibly negative sum left by 13.
# The sum fits in 18 signed bits. Multiplication has defined C17 semantics.
set(sbc "${FW89_ROOT}/third_party/libsbc")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${sbc}/src/sbc.c")
file(READ "${sbc}/src/sbc.c" source)
string(REPLACE ") << 13;" ") * 8192;" source "${source}")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/sbc.c" CONTENT "${source}" @ONLY)
unset(source)
