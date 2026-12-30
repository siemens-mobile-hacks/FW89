# SPDX-License-Identifier: MIT
#
# services/java: javad, FW89's host of the CLDC 1.1 VM (doc/java.md). The output buffer is always
# built (the SDK reads it); the daemon and the VM exist only with FW89_JAVA (every
# tools/fw89.py build of FW89's userland), which needs tools/java/build_phoneme.py's products in
# FW89_PHONEME.
add_library(fw89_java_core STATIC src/output.c src/frame.c src/runpath.c)
target_link_libraries(fw89_java_core PUBLIC fw89_bus PRIVATE fw89_platform)
target_include_directories(fw89_java_core PUBLIC include)
target_compile_definitions(fw89_java_core PRIVATE _POSIX_C_SOURCE=200809L)
if(FW89_JAVA_PACKAGE)
	target_compile_definitions(fw89_java_core PUBLIC FW89_JAVA_PACKAGE=1)
endif()
# A MIDlet's frame is copied here at every flush (doc/java.md "Speed", D88).
set_source_files_properties(src/frame.c PROPERTIES COMPILE_OPTIONS "-marm;-O2")

if(FW89_JAVA)
	include("${FW89_ROOT}/third_party/libjpeg-turbo/fw89_jpeg.cmake")
	# The core already links libjpeg-turbo for pictures. Export the MIDP ARGB decoder
	# to javavm so it can use that copy.
	target_sources(fw89_java_core PRIVATE src/jpeg.c)
	target_link_libraries(fw89_java_core PRIVATE fw89_jpeg)
	set(vm_sources src/javacall.c src/vm.c src/midp.c src/socket_stubs.c src/digest.c
		src/cxx_runtime.c src/keyscan.c src/gfx.c src/gfx_kni.c src/inflate.c src/m3g.c
		src/m3g_kni.c)
	if(FW89_JAVA_PACKAGE)
		# The VM in the j2me package as its "javavm" library (D131, sdk/CMakeLists.txt): javad
		# opens it for each run (src/vm_library.c).
		add_library(fw89_javad STATIC src/javad.c src/vm_library.c)
		add_library(fw89_javavm STATIC ${vm_sources})
		target_compile_options(fw89_javavm PRIVATE -marm)
		set(vm fw89_javavm)
	else()
		add_library(fw89_javad STATIC src/javad.c ${vm_sources})
		set(vm fw89_javad)
	endif()
	target_link_libraries(fw89_javad PUBLIC fw89_java_core PRIVATE fw89_platform fw89_safefile)
	target_compile_definitions(fw89_javad PRIVATE _POSIX_C_SOURCE=200809L)
	target_link_libraries(${vm} PUBLIC fw89_java_core PRIVATE fw89_phoneme fw89_platform fw89_lodepng
		fw89_miniz fw89_midi fw89_tags fw89_mbedtls fw89_safefile)
	target_include_directories(${vm} PRIVATE "${FW89_PHONEME}/include" "${FW89_PHONEME}/javacall-inc"
	"${FW89_ROOT}/services/powerd/include" "${FW89_ROOT}/services/audiod/include")
	target_compile_definitions(${vm} PRIVATE _POSIX_C_SOURCE=200809L)
	# Scan the constant pools and bytecodes of every class before starting the MIDlet.
	set_source_files_properties(src/keyscan.c PROPERTIES COMPILE_OPTIONS "-marm;-O2")
	# currentTimeMillis and the VM scheduler both use this time conversion.
	# ARM has a long multiply for constant division that Thumb-1 lacks.
	set_source_files_properties(src/javacall.c PROPERTIES COMPILE_OPTIONS "-marm;-O2")
	# The VM's interpreter enters a native with a plain "mov pc" (ARMv5 does not switch to
	# Thumb there), so the natives are ARM code whatever state the image is compiled in; the
	# rest is reached through normal calls, which interwork.
	set_source_files_properties(src/midp.c src/socket_stubs.c src/digest.c PROPERTIES COMPILE_OPTIONS "-marm")
	# The drawing natives and their loops (doc/java.md "Speed"): ARM at -O2 in every build;
	# -fwrapv gives C Java's int arithmetic, and no contraction keeps the doubles Java's.
	set_source_files_properties(src/gfx_kni.c PROPERTIES COMPILE_OPTIONS "-marm;-O2")
	set_source_files_properties(src/gfx.c PROPERTIES COMPILE_OPTIONS
		"-marm;-O2;-fwrapv;-ffp-contract=off")
	# M3G (doc/java.md "M3G"): the natives and the renderer, ARM at -O2 in every build.
	set_source_files_properties(src/m3g_kni.c PROPERTIES COMPILE_OPTIONS "-marm;-O2")
	set_source_files_properties(src/m3g.c PROPERTIES COMPILE_OPTIONS "-marm;-O2;-fwrapv")
endif()
