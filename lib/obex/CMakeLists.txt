# SPDX-License-Identifier: MIT
#
# lib/obex: the Siemens FlexMem OBEX server, its AT command interpreter and BFB framing (doc/obex.md).
# POSIX only: services/obexd runs it on the serial port, test/host/lib tests it on the host.
add_library(fw89_obex STATIC
	src/bfb.c
	src/link.c
	src/packet.c
	src/server.c
)
target_include_directories(fw89_obex PUBLIC include)
target_link_libraries(fw89_obex PUBLIC fw89_text PRIVATE fw89_path)
set_target_properties(fw89_obex PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_definitions(fw89_obex PRIVATE _POSIX_C_SOURCE=200809L)
