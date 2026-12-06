# SPDX-License-Identifier: MIT
#
# apps/hello: the SDK's sample app (sdk/README.md), in debug builds only. Like every app it sees
# only sdk/include/fw89 and POSIX (tools/check_includes.py, layer "apps").
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
	fw89_app(hello hello.c)
endif()
