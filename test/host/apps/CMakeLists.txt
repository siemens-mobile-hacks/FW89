# SPDX-License-Identifier: MIT
#
# Apps' own logic that needs no UI, with ASan and UBSan: the Files app's operation thread
# (apps/files/fop.c), and the viewer's (apps/viewer/tv.c).
enable_language(C)
find_package(Threads REQUIRED)
set(APPS_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)

add_executable(test_fop test_fop.c "${FW89_ROOT}/apps/files/fop.c" "${FW89_ROOT}/sdk/src/text.c")
set_target_properties(test_fop PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_fop PRIVATE "${FW89_ROOT}/apps/files" "${FW89_ROOT}/sdk/include")
# ASan's frames are several times the ARM ones: a FOP_DEPTH_MAX deep copy needs more than 16 KiB.
target_compile_definitions(test_fop PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE
	FOP_STACK_SIZE=262144)
target_compile_options(test_fop PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${APPS_SANITIZE})
target_link_options(test_fop PRIVATE ${APPS_SANITIZE} -Wl,--wrap=unlink,--wrap=lstat,--wrap=read,--wrap=fsync,--wrap=mkdir,--wrap=opendir,--wrap=closedir,--wrap=readdir,--wrap=rename,--wrap=write,--wrap=rmdir,--wrap=open)
target_link_libraries(test_fop PRIVATE fw89_text Threads::Threads)
add_test(NAME apps.test_fop COMMAND test_fop "${CMAKE_CURRENT_BINARY_DIR}/work")
set_tests_properties(apps.test_fop PROPERTIES ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")

# Installing .jar files (apps/files/jarinst.c), with every call that changes the disk failing in turn.
add_executable(test_jarinst test_jarinst.c "${FW89_ROOT}/apps/files/jarinst.c" "${FW89_ROOT}/apps/files/fop.c"
	"${FW89_ROOT}/sdk/src/jar.c" "${FW89_ROOT}/sdk/src/jar_icon.c" "${FW89_ROOT}/sdk/src/text.c")
set_target_properties(test_jarinst PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_jarinst PRIVATE "${FW89_ROOT}/apps/files" "${FW89_ROOT}/sdk/include")
target_compile_definitions(test_jarinst PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE FOP_STACK_SIZE=262144)
target_compile_options(test_jarinst PRIVATE -g -O1 -Wall -Wextra -Werror ${APPS_SANITIZE})
target_link_options(test_jarinst PRIVATE ${APPS_SANITIZE} -Wl,--wrap=unlink,--wrap=fsync,--wrap=mkdir,--wrap=rename,--wrap=write,--wrap=rmdir,--wrap=open)
target_link_libraries(test_jarinst PRIVATE fw89_text fw89_path Threads::Threads)
add_test(NAME apps.jarinst COMMAND test_jarinst "${CMAKE_CURRENT_BINARY_DIR}/work-jarinst")

add_executable(test_files_confirm test_files_confirm.c)
target_include_directories(test_files_confirm PRIVATE "${FW89_ROOT}/apps/files" "${FW89_ROOT}/sdk/include")
target_compile_options(test_files_confirm PRIVATE -g -O1 -Wall -Wextra -Werror ${APPS_SANITIZE})
target_link_options(test_files_confirm PRIVATE ${APPS_SANITIZE})
add_test(NAME apps.files_confirm COMMAND test_files_confirm)

# The media apps on stand-ins for the SDK (sdk_stand_in.h): the Music app's lists when the library
# is numbered again, a file opened while another song plays, and the files the Video and Pictures
# apps open; what Gallery says without a picture; Gallery's and the Files grid's workers.
add_executable(test_music_library test_music_library.c "${FW89_ROOT}/apps/music/library.c"
	"${FW89_ROOT}/apps/files/file_actions.c")
add_executable(test_music_app test_music_app.c)
add_executable(test_video_app test_video_app.c)
add_executable(test_pictures_app test_pictures_app.c)
add_executable(test_gallery_app test_gallery_app.c)
add_executable(test_files_grid test_files_grid.c)
foreach(t music_library music_app video_app pictures_app gallery_app files_grid)
	set_target_properties(test_${t} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(test_${t} PRIVATE "${FW89_ROOT}/apps/music"
		"${FW89_ROOT}/apps/video" "${FW89_ROOT}/apps/pictures" "${FW89_ROOT}/sdk/include")
	target_compile_definitions(test_${t} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
	target_compile_options(test_${t} PRIVATE -g -O1 -Wall -Wextra -Wshadow -Werror
		${APPS_SANITIZE})
	target_link_options(test_${t} PRIVATE ${APPS_SANITIZE})
	target_link_libraries(test_${t} PRIVATE Threads::Threads)
	add_test(NAME apps.test_${t} COMMAND test_${t} "${CMAKE_CURRENT_BINARY_DIR}/work-${t}")
	set_tests_properties(apps.test_${t} PROPERTIES TIMEOUT 60 ENVIRONMENT
		"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
endforeach()

# What the Pictures viewer shows, with the phone's decoders, against an exact reduction.
add_executable(pictures_view pictures_view.c "${FW89_ROOT}/sdk/src/picture.c")
set_target_properties(pictures_view PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(pictures_view PRIVATE "${FW89_ROOT}/apps/pictures"
	"${FW89_ROOT}/sdk/include")
target_compile_definitions(pictures_view PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(pictures_view PRIVATE -g -O1 -Wall -Wextra -Wshadow -Werror
	${APPS_SANITIZE})
target_link_options(pictures_view PRIVATE ${APPS_SANITIZE})
target_link_libraries(pictures_view PRIVATE fw89_mediad Threads::Threads)
add_test(NAME apps.pictures_view COMMAND "${FW89_PYTHON}" -B -m unittest -v pictures_view
	WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_tests_properties(apps.pictures_view PROPERTIES TIMEOUT 300 ENVIRONMENT
	"PICTURES_VIEW=$<TARGET_FILE:pictures_view>;FW89_APPS_WORK=${CMAKE_CURRENT_BINARY_DIR};ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")

# One video at a time: who waits for whom (sdk/src/video.c without the engine).
add_executable(test_video_open test_video_open.c)
set_target_properties(test_video_open PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_video_open PRIVATE "${FW89_ROOT}/sdk/include" "${FW89_ROOT}/sdk/src"
	"${FW89_ROOT}/services/video/include" "${FW89_ROOT}/lib/bus/include")
target_compile_definitions(test_video_open PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_video_open PRIVATE -g -O1 -Wall -Wextra -Wshadow -Werror
	-ffunction-sections -fdata-sections)
target_link_options(test_video_open PRIVATE -Wl,--gc-sections)
target_link_libraries(test_video_open PRIVATE Threads::Threads)
add_test(NAME apps.video_open COMMAND test_video_open)
set_tests_properties(apps.video_open PROPERTIES TIMEOUT 60)

# The organizer apps that keep files, on the same stand-ins and the SDK's own files (fw89/fs.h).
foreach(t notes messages_app calendar_app calculator_app cellmon archives_app pdfviewer_app folder_name open_file datetime)
	add_executable(test_${t} test_${t}.c "${FW89_ROOT}/sdk/src/fs.c"
		"${FW89_ROOT}/lib/safefile/src/safefile.c" "${FW89_ROOT}/lib/path/src/path.c")
	set_target_properties(test_${t} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	string(REPLACE "_app" "" id ${t})
	target_compile_definitions(test_${t} PRIVATE FW89_BUILTIN_APP="${id}")
	target_include_directories(test_${t} PRIVATE "${FW89_ROOT}/apps/notes" "${FW89_ROOT}/apps/messages"
		"${FW89_ROOT}/apps/settings" "${FW89_ROOT}/apps/organizer" "${FW89_ROOT}/apps/pdfviewer" "${FW89_ROOT}/apps/cellmon"
		"${FW89_ROOT}/sdk/include" "${FW89_ROOT}/sdk/src"
		"${FW89_ROOT}/lib/safefile/include" "${FW89_ROOT}/lib/path/include")
	target_compile_definitions(test_${t} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
	target_compile_options(test_${t} PRIVATE -g -O1 -Wall -Wextra -Werror ${APPS_SANITIZE})
	target_link_options(test_${t} PRIVATE ${APPS_SANITIZE})
	target_link_libraries(test_${t} PRIVATE Threads::Threads)
	add_test(NAME apps.test_${t} COMMAND test_${t} "${CMAKE_CURRENT_BINARY_DIR}/work-${t}")
	set_tests_properties(apps.test_${t} PROPERTIES TIMEOUT 300)
endforeach()

# The browser's screens, from the sources as tools/agave/build.py ports them.
set(agave "${FW89_ROOT}/third_party/fw89-agave")
if(EXISTS "${agave}/src/app.c")
	set(ported "${CMAKE_CURRENT_BINARY_DIR}/agave")
	set(port "${FW89_ROOT}/tools/agave/sdk-1.patch")
	file(GLOB agave_sources CONFIGURE_DEPENDS "${agave}/src/*")
	add_custom_command(OUTPUT "${ported}/src/app.c" "${ported}/src/url.c"
		COMMAND "${CMAKE_COMMAND}" -E rm -rf "${ported}"
		COMMAND "${CMAKE_COMMAND}" -E copy_directory "${agave}/src" "${ported}/src"
		COMMAND "${CMAKE_COMMAND}" -E copy "${agave}/fw89.json" "${ported}/"
		COMMAND patch -d "${ported}" -p1 -s -i "${port}"
		DEPENDS ${agave_sources} "${agave}/fw89.json" "${port}" VERBATIM)
	add_executable(test_agave_app test_agave_app.c "${ported}/src/app.c" "${ported}/src/url.c")
	set_source_files_properties("${ported}/src/app.c" PROPERTIES HEADER_FILE_ONLY ON)
	target_include_directories(test_agave_app PRIVATE "${ported}/src" "${FW89_ROOT}/sdk/include"
		"${FW89_ROOT}/sdk/src")
	target_compile_definitions(test_agave_app PRIVATE FW89_APP_VERSION="1")
	target_compile_options(test_agave_app PRIVATE -Wall -Wextra -Werror -O1 -ffunction-sections
		-fdata-sections ${APPS_SANITIZE})
	target_link_options(test_agave_app PRIVATE -Wl,--gc-sections ${APPS_SANITIZE})
	target_link_libraries(test_agave_app PRIVATE Threads::Threads)
	add_test(NAME apps.agave_app COMMAND test_agave_app)
endif()

target_include_directories(test_folder_name PRIVATE "${FW89_ROOT}/ui/include")
target_sources(test_notes PRIVATE "${FW89_ROOT}/sdk/src/text.c")
target_link_libraries(test_notes PRIVATE fw89_text Threads::Threads)
target_sources(test_messages_app PRIVATE "${FW89_ROOT}/apps/messages/links.c")
target_link_libraries(test_open_file PRIVATE fw89_tags)
target_include_directories(test_open_file PRIVATE "${FW89_ROOT}/services/mediad/include")
target_sources(test_calculator_app PRIVATE "${FW89_ROOT}/apps/organizer/engine.c")
target_link_libraries(test_calculator_app PRIVATE m)

# The viewer's logic (apps/viewer/tv.c): text detection, decoding, wrapping and hex rows.
add_executable(test_tv test_tv.c "${FW89_ROOT}/apps/viewer/tv.c")
set_target_properties(test_tv PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_tv PRIVATE "${FW89_ROOT}/apps/viewer")
target_compile_definitions(test_tv PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_tv PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
	${APPS_SANITIZE})
target_link_options(test_tv PRIVATE ${APPS_SANITIZE})
add_test(NAME apps.test_tv COMMAND test_tv "${CMAKE_CURRENT_BINARY_DIR}/work-tv")
set_tests_properties(apps.test_tv PROPERTIES ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=1:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")

# The viewer with its card going to a PC and coming back (apps/viewer/viewer.c, included).
add_executable(test_viewer_app test_viewer_app.c "${FW89_ROOT}/apps/viewer/tv.c")
set_target_properties(test_viewer_app PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_viewer_app PRIVATE "${FW89_ROOT}/apps/viewer" "${FW89_ROOT}/sdk/include")
target_compile_definitions(test_viewer_app PRIVATE FW89_BUILTIN_APP="viewer" _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_viewer_app PRIVATE -g -O1 -Wall -Wextra -Werror ${APPS_SANITIZE})
target_link_options(test_viewer_app PRIVATE ${APPS_SANITIZE})
add_test(NAME apps.test_viewer_app COMMAND test_viewer_app "${CMAKE_CURRENT_BINARY_DIR}/work-viewer")

# The archive readers and PDF Viewer's job (apps/pdfviewer/pdfjob.c): "--drop" holds the
# job's open (fopen) to drop it meanwhile, and joins its thread (pthread_create).
add_executable(test_documents documents.c "${FW89_ROOT}/apps/pdfviewer/pdf.c" "${FW89_ROOT}/apps/pdfviewer/pdfdraw.c"
	"${FW89_ROOT}/apps/pdfviewer/pdfjob.c" "${FW89_ROOT}/sdk/src/picture.c"
	"${FW89_ROOT}/sdk/src/archive.c" "${FW89_ROOT}/sdk/src/inflate.c")
target_include_directories(test_documents PRIVATE "${FW89_ROOT}/apps/pdfviewer" "${FW89_ROOT}/sdk/include")
target_compile_options(test_documents PRIVATE -g -O1 -Wall -Wextra -Werror ${APPS_SANITIZE})
target_link_options(test_documents PRIVATE ${APPS_SANITIZE}
	-Wl,--wrap=fopen,--wrap=pdf_read_page,--wrap=pthread_create,--wrap=read
	-Wl,--wrap=write,--wrap=open,--wrap=mkdir,--wrap=lstat)
target_link_libraries(test_documents PRIVATE fw89_archive fw89_miniz fw89_mediad)
add_test(NAME apps.documents COMMAND "${FW89_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/documents.py"
	$<TARGET_FILE:test_documents>)
set_tests_properties(apps.documents PROPERTIES TIMEOUT 120)

add_executable(test_calculator test_calculator.c "${FW89_ROOT}/apps/organizer/engine.c")
target_link_libraries(test_calculator PRIVATE m)
add_executable(test_calendar test_calendar.c)
foreach(app calculator calendar)
	target_include_directories(test_${app} PRIVATE "${FW89_ROOT}/apps/organizer")
	target_compile_options(test_${app} PRIVATE -Wall -Wextra -Werror ${APPS_SANITIZE})
	target_link_options(test_${app} PRIVATE ${APPS_SANITIZE})
	add_test(NAME apps.${app} COMMAND test_${app})
endforeach()

# The Java programs' icons (sdk/src/jar_icon.c) from damaged jars, and Apps' cache of them.
add_executable(test_jar_icon test_jar_icon.c "${FW89_ROOT}/apps/apps/icon.c" "${FW89_ROOT}/apps/apps/work.c"
	"${FW89_ROOT}/sdk/src/jar.c" "${FW89_ROOT}/sdk/src/jar_icon.c")
set_target_properties(test_jar_icon PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_jar_icon PRIVATE "${FW89_ROOT}/apps/apps" "${FW89_ROOT}/sdk/include")
target_compile_definitions(test_jar_icon PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_jar_icon PRIVATE -g -O1 -Wall -Wextra -Werror ${APPS_SANITIZE})
target_link_options(test_jar_icon PRIVATE ${APPS_SANITIZE} -Wl,--wrap=open)
target_link_libraries(test_jar_icon PRIVATE Threads::Threads)
add_test(NAME apps.jar_icon COMMAND test_jar_icon)
set_tests_properties(apps.jar_icon PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=1")

add_executable(test_java_uninstall test_java_uninstall.c "${FW89_ROOT}/apps/apps/uninstall.c"
	"${FW89_ROOT}/sdk/src/jar.c" "${FW89_ROOT}/apps/files/fop.c"
	"${FW89_ROOT}/sdk/src/text.c")
set_target_properties(test_java_uninstall PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_java_uninstall PRIVATE "${FW89_ROOT}/apps/apps" "${FW89_ROOT}/sdk/include")
target_compile_definitions(test_java_uninstall PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_java_uninstall PRIVATE -g -O1 -Wall -Wextra -Werror ${APPS_SANITIZE})
target_link_options(test_java_uninstall PRIVATE ${APPS_SANITIZE} -Wl,--wrap=unlink)
target_link_libraries(test_java_uninstall PRIVATE fw89_text Threads::Threads)
add_test(NAME apps.java_uninstall COMMAND test_java_uninstall "${CMAKE_CURRENT_BINARY_DIR}/java-uninstall")

# The list of Java programs and its files (sdk/src/jars.c). The wraps count the .jad files read and
# make a folder fail or the card go during a walk.
add_executable(test_jars test_jars.c "${FW89_ROOT}/sdk/src/jars.c" "${FW89_ROOT}/sdk/src/jar.c"
	"${FW89_ROOT}/apps/files/fop.c" "${FW89_ROOT}/sdk/src/text.c")
set_target_properties(test_jars PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_jars PRIVATE "${FW89_ROOT}/sdk/include" "${FW89_ROOT}/sdk/src"
	"${FW89_ROOT}/platform/include")
target_compile_definitions(test_jars PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_jars PRIVATE -g -O1 -Wall -Wextra -Werror ${APPS_SANITIZE})
target_link_options(test_jars PRIVATE ${APPS_SANITIZE}
	-Wl,--wrap=fopen,--wrap=opendir,--wrap=stat)
target_link_libraries(test_jars PRIVATE fw89_text Threads::Threads fw89_safefile fw89_path fw89_bus)
add_test(NAME apps.jars COMMAND test_jars "${CMAKE_CURRENT_BINARY_DIR}/jars")

# The file of their icons (sdk/src/jar_icons.c), with a model of the decoder. The wraps count the
# files put in place and make a write fail.
add_executable(test_jar_icons test_jar_icons.c "${FW89_ROOT}/sdk/src/jar_icons.c"
	"${FW89_ROOT}/sdk/src/jars.c" "${FW89_ROOT}/sdk/src/jar.c" "${FW89_ROOT}/apps/files/fop.c"
	"${FW89_ROOT}/sdk/src/text.c")
set_target_properties(test_jar_icons PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_jar_icons PRIVATE "${FW89_ROOT}/sdk/include" "${FW89_ROOT}/sdk/src"
	"${FW89_ROOT}/platform/include")
target_compile_definitions(test_jar_icons PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE QUIET_MS=20)
target_compile_options(test_jar_icons PRIVATE -g -O1 -Wall -Wextra -Werror ${APPS_SANITIZE})
target_link_options(test_jar_icons PRIVATE ${APPS_SANITIZE} -Wl,--wrap=rename,--wrap=write)
target_link_libraries(test_jar_icons PRIVATE fw89_text Threads::Threads fw89_safefile fw89_path fw89_bus)
add_test(NAME apps.jar_icons COMMAND test_jar_icons "${CMAKE_CURRENT_BINARY_DIR}/jar-icons")
set_tests_properties(apps.jar_icons PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=1")

# The drives of Files (apps/files/drives.c, included).
add_executable(test_files_drives test_files_drives.c)
set_target_properties(test_files_drives PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_files_drives PRIVATE "${FW89_ROOT}/apps/files" "${FW89_ROOT}/sdk/include")
target_compile_definitions(test_files_drives PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_files_drives PRIVATE -g -O1 -Wall -Wextra -Werror ${APPS_SANITIZE})
target_link_options(test_files_drives PRIVATE ${APPS_SANITIZE})
add_test(NAME apps.files_drives COMMAND test_files_drives)

# Their order (apps/files/files.c, included; without what the test doesn't call).
add_executable(test_files_order test_files_order.c)
set_target_properties(test_files_order PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_files_order PRIVATE "${FW89_ROOT}/apps/files" "${FW89_ROOT}/sdk/include")
target_compile_definitions(test_files_order PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_files_order PRIVATE -O1 -Wall -Wextra -Werror -ffunction-sections -fdata-sections)
target_link_options(test_files_order PRIVATE -Wl,--gc-sections)
add_test(NAME apps.files_order COMMAND test_files_order)

# A crash's text made dense for the screen (apps/developer/dense.c).
add_executable(test_dense test_dense.c "${FW89_ROOT}/apps/developer/dense.c")
set_target_properties(test_dense PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_dense PRIVATE "${FW89_ROOT}/apps/developer")
target_compile_options(test_dense PRIVATE -g -O1 -Wall -Wextra -Werror ${APPS_SANITIZE})
target_link_options(test_dense PRIVATE ${APPS_SANITIZE})
add_test(NAME apps.dense COMMAND test_dense)

# The SIM card's bytes in words (apps/developer/sim_decode.c).
add_executable(test_sim_decode test_sim_decode.c "${FW89_ROOT}/apps/developer/sim_decode.c")
set_target_properties(test_sim_decode PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_sim_decode PRIVATE "${FW89_ROOT}/apps/developer" "${FW89_ROOT}/sdk/include")
target_compile_options(test_sim_decode PRIVATE -g -O1 -Wall -Wextra -Werror ${APPS_SANITIZE})
target_link_options(test_sim_decode PRIVATE ${APPS_SANITIZE})
add_test(NAME apps.sim_decode COMMAND test_sim_decode)

# How long until an alarm rings (apps/alarm/alarm.c, included), against ui/sdk/alarm_time.h. The app's
# screens and the SDK they call are left out by the linker, which AddressSanitizer's globals prevent.
add_executable(test_alarm_app test_alarm_app.c)
set_target_properties(test_alarm_app PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_alarm_app PRIVATE "${FW89_ROOT}/apps/alarm" "${FW89_ROOT}/ui/sdk"
	"${FW89_ROOT}/sdk/include")
target_compile_definitions(test_alarm_app PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_alarm_app PRIVATE -g -O1 -Wall -Wextra -Werror -ffunction-sections
	-fdata-sections -fsanitize=undefined -fno-sanitize-recover=all)
target_link_options(test_alarm_app PRIVATE -fsanitize=undefined -Wl,--gc-sections)
add_test(NAME apps.test_alarm_app COMMAND test_alarm_app)

# The Camera app's recording states (apps/camera/camera.c, included), the SDK replaced.
add_executable(test_camera_app test_camera_app.c)
set_target_properties(test_camera_app PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_camera_app PRIVATE "${FW89_ROOT}/apps/camera" "${FW89_ROOT}/sdk/include")
target_compile_definitions(test_camera_app PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_camera_app PRIVATE -g -O1 -Wall -Wextra -Werror ${APPS_SANITIZE})
target_link_options(test_camera_app PRIVATE ${APPS_SANITIZE} -Wl,--wrap=pthread_create)
target_link_libraries(test_camera_app PRIVATE Threads::Threads)
add_test(NAME apps.camera COMMAND test_camera_app "${CMAKE_CURRENT_BINARY_DIR}/work-camera")
set_tests_properties(apps.camera PROPERTIES TIMEOUT 60)

# Its settings (apps/camera/prefs.c, included) with the still sizes and formats of other phones.
add_executable(test_camera_prefs test_camera_prefs.c)
target_include_directories(test_camera_prefs PRIVATE "${FW89_ROOT}/apps/camera"
	"${FW89_ROOT}/sdk/include" "${FW89_ROOT}/test/host/lib")
target_compile_options(test_camera_prefs PRIVATE -Wall -Wextra -Werror ${APPS_SANITIZE})
target_link_options(test_camera_prefs PRIVATE ${APPS_SANITIZE})
add_test(NAME apps.camera_prefs COMMAND test_camera_prefs)

# The Apps list and its packages (apps.c and packages.c, included) during a store job.
add_executable(test_apps_app test_apps_app.c)
set_target_properties(test_apps_app PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_apps_app PRIVATE "${FW89_ROOT}/sdk/include" "${FW89_ROOT}/apps/apps")
target_compile_definitions(test_apps_app PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_apps_app PRIVATE -g -O1 -Wall -Wextra -Werror ${APPS_SANITIZE})
target_link_options(test_apps_app PRIVATE ${APPS_SANITIZE})
add_test(NAME apps.test_apps_app COMMAND test_apps_app)

# Disk usage's tree (apps/disk_usage/tree.c), and the voice recorder's file
# read back with the player's decoder (apps/recorder/wav.c).
add_executable(test_disk_tree test_disk_tree.c "${FW89_ROOT}/apps/disk_usage/tree.c"
	"${FW89_ROOT}/lib/path/src/path.c" "${FW89_ROOT}/sdk/src/fs.c"
	"${FW89_ROOT}/lib/safefile/src/safefile.c")
target_include_directories(test_disk_tree PRIVATE "${FW89_ROOT}/apps/disk_usage"
	"${FW89_ROOT}/sdk/src" "${FW89_ROOT}/lib/path/include" "${FW89_ROOT}/lib/safefile/include")
add_executable(test_recorder_wav test_recorder_wav.c "${FW89_ROOT}/apps/recorder/wav.c"
	"${FW89_ROOT}/sdk/src/ima.c" "${FW89_ROOT}/services/encode/src/ima.c")
target_include_directories(test_recorder_wav PRIVATE "${FW89_ROOT}/apps/recorder"
	"${FW89_ROOT}/services/encode/include")
target_link_libraries(test_recorder_wav PRIVATE fw89_audiod_decoder m)
# Both apps (disk_usage.c and recorder.c, included): the card going while Disk usage is behind
# another app, and which recording the recorder's list focuses.
add_executable(test_disk_usage_app test_disk_usage_app.c "${FW89_ROOT}/apps/disk_usage/tree.c"
	"${FW89_ROOT}/apps/files/fop.c" "${FW89_ROOT}/sdk/src/text.c")
target_include_directories(test_disk_usage_app PRIVATE "${FW89_ROOT}/apps/disk_usage")
target_link_options(test_disk_usage_app PRIVATE -Wl,--wrap=readdir)
target_link_libraries(test_disk_usage_app PRIVATE fw89_text)
add_executable(test_recorder_app test_recorder_app.c "${FW89_ROOT}/apps/recorder/wav.c"
	"${FW89_ROOT}/sdk/src/ima.c" "${FW89_ROOT}/services/encode/src/ima.c")
target_include_directories(test_recorder_app PRIVATE "${FW89_ROOT}/apps/recorder"
	"${FW89_ROOT}/services/encode/include")
target_link_libraries(test_recorder_app PRIVATE fw89_text)
# What the screen recorder says and lists (screenrec.c, included).
add_executable(test_screenrec_app test_screenrec_app.c)
foreach(t disk_tree recorder_wav disk_usage_app recorder_app screenrec_app)
	set_target_properties(test_${t} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(test_${t} PRIVATE "${FW89_ROOT}/sdk/include")
	target_compile_definitions(test_${t} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
	target_compile_options(test_${t} PRIVATE -g -O1 -Wall -Wextra -Wshadow -Werror
		${APPS_SANITIZE})
	target_link_options(test_${t} PRIVATE ${APPS_SANITIZE})
	target_link_libraries(test_${t} PRIVATE Threads::Threads)
	add_test(NAME apps.test_${t} COMMAND test_${t} "${CMAKE_CURRENT_BINARY_DIR}/work-${t}")
	set_tests_properties(apps.test_${t} PROPERTIES TIMEOUT 60)
endforeach()

add_executable(test_files_tags test_files_tags.c "${FW89_ROOT}/sdk/src/fs.c"
	"${FW89_ROOT}/lib/safefile/src/safefile.c" "${FW89_ROOT}/lib/path/src/path.c")
target_include_directories(test_files_tags PRIVATE "${FW89_ROOT}/sdk/include" "${FW89_ROOT}/sdk/src"
	"${FW89_ROOT}/lib/safefile/include" "${FW89_ROOT}/lib/path/include")
target_compile_options(test_files_tags PRIVATE -Wall -Wextra -Werror -O1 -ffunction-sections -fdata-sections)
target_link_options(test_files_tags PRIVATE -Wl,--gc-sections,--wrap=rename,--wrap=unlink,--wrap=fsync)
target_link_libraries(test_files_tags PRIVATE Threads::Threads)
add_test(NAME apps.files_tags COMMAND test_files_tags "${CMAKE_CURRENT_BINARY_DIR}/roundtrip.mp3")

# The addresses and phone numbers that Messages finds in a text.
add_executable(test_message_links test_message_links.c "${FW89_ROOT}/apps/messages/links.c")
set_target_properties(test_message_links PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_message_links PRIVATE "${FW89_ROOT}/apps/messages")
target_compile_definitions(test_message_links PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(test_message_links PRIVATE -g -O1 -Wall -Wextra -Wshadow -Werror ${APPS_SANITIZE})
target_link_options(test_message_links PRIVATE ${APPS_SANITIZE})
add_test(NAME apps.message_links COMMAND test_message_links)
