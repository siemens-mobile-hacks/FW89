# SPDX-License-Identifier: MIT
#
# lib/cardfat: a memory card's new file system. Used by the host tests and the firmware build.
add_library(fw89_cardfat STATIC src/cardfat.c)
target_include_directories(fw89_cardfat PUBLIC include)
set_target_properties(fw89_cardfat PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
