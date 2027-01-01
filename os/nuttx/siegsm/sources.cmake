# SPDX-License-Identifier: MIT
# FW89's sources in SieGSM's osmo_core (SIEGSM_OSMO_PORT_DIR, third_party/siegsm/doc/api.md 4.1):
# NuttX's libc gaps, the TUN, and DNS servers to NuttX's resolver.
set(SIEGSM_OSMO_PORT_SOURCES "${CMAKE_CURRENT_LIST_DIR}/osmo_nuttx.c"
	"${CMAKE_CURRENT_LIST_DIR}/osmo_tun.c" "${CMAKE_CURRENT_LIST_DIR}/net.c")
set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/net.c" PROPERTIES
	INCLUDE_DIRECTORIES "${CMAKE_CURRENT_LIST_DIR}/../../../platform/include")
