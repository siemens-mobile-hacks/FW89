# SPDX-License-Identifier: MIT
#
# FW89's link of phoneME (third_party/phoneme: GPL-2.0-only, with Sun's "Assembly Exception" for
# Sun's own binary modules only; D61). tools/java/build_phoneme.py builds it for the board into
# FW89_PHONEME with phoneME's own build system, against NuttX's headers: the CLDC HotSpot VM
# (libjvm.a, the ROMized CLDC 1.1 class library in ROMImage*.o, the native methods in
# NativesTable.o) and the PCSL libraries the VM's javacall port needs (doc/java.md). The code
# is third-party: it gets neither the layer check nor -Werror. tools/fw89.py builds it into
# every image of the fw89 configuration (D61, D66), so each image is GPL-2.0 as a whole.
set(P "${FW89_PHONEME}")
file(GLOB rom_objects CONFIGURE_DEPENDS "${P}/lib/ROMImage*.o")
add_library(fw89_phoneme INTERFACE)
target_include_directories(
	fw89_phoneme INTERFACE "${P}/include" "${P}/javacall-inc" "${P}/pcsl-inc")
target_link_libraries(fw89_phoneme INTERFACE
	"${P}/lib/libjvm.a" "${P}/lib/NativesTable.o" ${rom_objects}
	"${P}/lib/libpcsl_memory.a" "${P}/lib/libpcsl_print.a" "${P}/lib/libpcsl_string.a"
	"${P}/lib/libpcsl_file.a")
