# SPDX-License-Identifier: MIT
#
# apps/uidemo: the UI framework's demo and golden-test app, in debug builds only.
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
	fw89_app(uidemo uidemo.c)
endif()
