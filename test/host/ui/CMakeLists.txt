# SPDX-License-Identifier: MIT
#
# The UI on the host: per board, ui_host_<board> renders test/ui/shell.walk
# (the shell around Developer and a stand-in Messages: the switcher, the HUD, END, the power
# screens; "shell-") and test/ui/idle.walk (the idle screen, menu and keypad lock; "idle-")
# off-screen and compares each screenshot with test/host/ui/goldens/<board>/ exactly; the
# multi-tap logic has a unit test; the generators' --check modes run; on the S75, ui_noblend_s75
# checks that no text or icon pixel is blended (D35). Built with ASan and UBSan (LVGL without),
# with sdk/src and the lib/ libraries it uses.
#   build/host/ui/ui_host_<board> --walk test/ui/shell.walk --out DIR --prefix shell- --goldens DIR
#   --update
# rewrites the goldens (each test's own --prefix, as ctest -V shows it).
# test/ui/calls.walk (the dialler and the call screens, "call-") runs with a stand-in for
# services/telephony on the host bus ("svc telephony", "saw" in runner.c); so does
# test/ui/power-menu.walk (the idle screen's Phone menu, GSM off and on, END held: "power-") and
# test/ui/developer.walk (Developer → System log and Logging: "developer-").
# ui_settings_<board> has the apps settings and about and renders test/ui/settings.walk
# ("settings-"), with the licence data tools/licenses makes for the board's density (no NuttX
# objects on the host, so only NuttX's general notices). ui.licenses.<board> unpacks every
# packed licence text and compares it with the plain one (test_licenses.c).
enable_language(C)
find_package(Threads REQUIRED)
set(Python3_EXECUTABLE "${FW89_PYTHON}")
include("${FW89_ROOT}/ui/ui.cmake")

set(UI_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
set(UI_WARNINGS -Wall -Wextra -Werror)

fw89_ui_lvgl(ui_host_lvgl)
target_compile_definitions(ui_host_lvgl PUBLIC FW89_HOST)
target_compile_options(ui_host_lvgl PRIVATE -O1 -g)

add_library(ui_host_png STATIC "${FW89_ROOT}/third_party/lodepng/lodepng.c")
target_include_directories(ui_host_png PUBLIC "${FW89_ROOT}/third_party/lodepng")
# With mediad's allocator, as in the firmware.
target_compile_definitions(ui_host_png PUBLIC LODEPNG_NO_COMPILE_CPP LODEPNG_NO_COMPILE_ALLOCATORS)
target_compile_options(ui_host_png PRIVATE -O2 -w)

if(NOT TARGET fw89_text)
	add_subdirectory("${FW89_ROOT}/lib/text" "${CMAKE_CURRENT_BINARY_DIR}/lib-text")
endif()

# The SDK's TLS client (sdk/src/tls.c, in sdk_srcs below) needs Mbed TLS and the root bundle as
# the firmware builds them, and the RTC's state (platform/rtc.h: the runner's).
add_subdirectory("${FW89_ROOT}/third_party/tls" "${CMAKE_CURRENT_BINARY_DIR}/mbedtls")
fw89_tls_roots(FW89_TLS_ROOTS_C)
set(ui_link fw89_freetype fw89_zones fw89_archive fw89_text fw89_settings fw89_safefile fw89_path fw89_bus fw89_audiod fw89_mediad fw89_picture
	fw89_video fw89_mbedtls fw89_miniz fw89_encode fw89_aacenc Threads::Threads)
# The SDK's Java calls (sdk/src/java.c) read javad's frame and output buffers directly; the
# runner stands in for the panel (display_get_info).
set(ui_srcs_extra ${FW89_TLS_ROOTS_C}
	"${FW89_ROOT}/services/java/src/frame.c" "${FW89_ROOT}/services/java/src/output.c"
	"${FW89_ROOT}/services/java/src/runpath.c"
	# The CPU widget's load from platform/cpu's counters (the runner stands in for the counters).
	"${FW89_ROOT}/platform/cpu/cpu_policy.c"
	# The SDK's IMA ADPCM block (sdk/src/ima.c).
	"${FW89_ROOT}/services/encode/src/ima.c")

# Bluetooth's part of the shell, on stand-ins for the service.
set(ui_bluetooth_srcs bluetooth.c inbox.c "${FW89_ROOT}/ui/appmgr/bluetooth.c"
	"${FW89_ROOT}/ui/appmgr/bt_receive.c")

set(ui_shortcuts_srcs "${FW89_ROOT}/apps/shortcuts/shortcuts.c"
	"${FW89_ROOT}/apps/shortcuts/speed.c")

fw89_ui_apps_table("${CMAKE_CURRENT_BINARY_DIR}/apps_table.c" developer agave messages
	terminal market apps music files settings about simmenu cellmon camera usb btreceive shortcuts)
fw89_ui_apps_table("${CMAKE_CURRENT_BINARY_DIR}/apps_table_settings.c" settings about music files)
fw89_ui_apps_table("${CMAKE_CURRENT_BINARY_DIR}/apps_table_pictures.c" pictures shortcuts alarm music files)
fw89_ui_apps_table("${CMAKE_CURRENT_BINARY_DIR}/apps_table_organizer.c" countdown world_time date_calc calendar contacts notes converter)
fw89_ui_apps_table("${CMAKE_CURRENT_BINARY_DIR}/apps_table_contacts.c" messages calls shortcuts contacts
	music files)
fw89_ui_apps_table("${CMAKE_CURRENT_BINARY_DIR}/apps_table_video.c" video)
fw89_ui_apps_table("${CMAKE_CURRENT_BINARY_DIR}/apps_table_viewer.c" viewer)
fw89_ui_apps_table("${CMAKE_CURRENT_BINARY_DIR}/apps_table_terminal.c" terminal)
fw89_ui_apps_table("${CMAKE_CURRENT_BINARY_DIR}/apps_table_j2me.c" j2me)
fw89_ui_apps_table("${CMAKE_CURRENT_BINARY_DIR}/apps_table_apps.c" apps j2me model market viewer
	PACKAGED viewer)
fw89_ui_apps_table("${CMAKE_CURRENT_BINARY_DIR}/apps_table_market.c" market model)
fw89_ui_apps_table("${CMAKE_CURRENT_BINARY_DIR}/apps_table_menu.c" settings about apps contacts
	alarm shortcuts music files j2me model)
fw89_ui_apps_table("${CMAKE_CURRENT_BINARY_DIR}/apps_table_icon_art.c" icon_art)
fw89_ui_apps_table("${CMAKE_CURRENT_BINARY_DIR}/apps_table_editor.c" editor)
fw89_ui_apps_table("${CMAKE_CURRENT_BINARY_DIR}/apps_table_camera.c" camera camera_model)
fw89_ui_apps_table("${CMAKE_CURRENT_BINARY_DIR}/apps_table_disk.c" disk files j2me gallery pictures screenrec)
file(GLOB sdk_srcs "${FW89_ROOT}/sdk/src/*.c")
# The apps with files of their own, as CMakeLists.txt's fw89_app names them (fw89_app_get_path).
foreach(src files/browser messages/messages notes/notes organizer/calculator organizer/calendar viewer/viewer)
	string(REGEX REPLACE "^(organizer/|)([a-z]+).*" "\\2" id ${src})
	set_source_files_properties("${FW89_ROOT}/apps/${src}.c" PROPERTIES
		COMPILE_DEFINITIONS "FW89_BUILTIN_APP=\"${id}\"")
endforeach()
set_source_files_properties("${FW89_ROOT}/sdk/templates/launcher/src/main.c" PROPERTIES
	COMPILE_DEFINITIONS "FW89_BUILTIN_APP=\"sample_launcher\"")
# Stubs for an image whose archives package carries the archive readers (D131).
list(FILTER sdk_srcs EXCLUDE REGEX "/(archive|fetch)_none\\.c$")

# The time zones of apps/organizer/world_time.c, as its own CMakeLists.txt makes them.
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/zones/zones.inc"
	COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/zones"
	COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/apps/organizer/zones.py"
		"${CMAKE_CURRENT_BINARY_DIR}/zones/zones.inc"
	DEPENDS "${FW89_ROOT}/apps/organizer/zones.py" VERBATIM)
# The clock of these is the runner's, so that the screenshots repeat in any year.
set_source_files_properties("${FW89_ROOT}/apps/organizer/world_time.c"
	"${FW89_ROOT}/ui/appmgr/state.c"
	"${FW89_ROOT}/apps/developer/sim_text.c" PROPERTIES
	COMPILE_DEFINITIONS time=ui_test_time)
add_custom_target(ui_zones DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/zones/zones.inc")

foreach(board el71 s75)
	set(gen "${CMAKE_CURRENT_BINARY_DIR}/gen-${board}")
	get_property(before DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
	set(board_gen "${CMAKE_CURRENT_BINARY_DIR}/board-${board}")
	execute_process(COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/boardgen/boardgen.py"
		--board ${board} --out "${board_gen}" COMMAND_ERROR_IS_FATAL ANY OUTPUT_QUIET)
	fw89_ui_generate("${gen}" ${board})
	add_library(ui_host_assets_${board} STATIC ${FW89_UI_ASSETS})
	target_include_directories(ui_host_assets_${board} PUBLIC "${gen}")
	target_link_libraries(ui_host_assets_${board} PUBLIC ui_host_lvgl)
	target_compile_options(ui_host_assets_${board} PRIVATE -w)

	set(name ui_host_${board})
	add_executable(${name} runner.c launcher.c module_start.c update_page.c
		"${FW89_ROOT}/sdk/templates/launcher/src/main.c" charge_model.c sim_model.c "${FW89_ROOT}/apps/developer/developer.c"
		"${FW89_ROOT}/apps/developer/sim.c" "${FW89_ROOT}/apps/developer/sim_text.c"
		"${FW89_ROOT}/apps/developer/sim_decode.c"
		"${FW89_ROOT}/apps/developer/dense.c"
		"${FW89_ROOT}/apps/usb/usb.c" ${ui_shortcuts_srcs}
		"${FW89_ROOT}/apps/btreceive/btreceive.c" ${ui_bluetooth_srcs}
		${FW89_UI_SOURCES} ${sdk_srcs}
		${ui_srcs_extra} "${CMAKE_CURRENT_BINARY_DIR}/apps_table.c" "${gen}/ui_tokens.h")
	set_target_properties(${name} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${name} PRIVATE "${FW89_ROOT}/ui/include" "${FW89_ROOT}/sdk/include"
		"${FW89_ROOT}/sdk" "${FW89_ROOT}/sdk/src" "${FW89_ROOT}/services/storaged/include" "${gen}"
		"${CMAKE_CURRENT_BINARY_DIR}" # tls_roots.h, as the firmware's build directory has it
		"${FW89_ROOT}/services/audiod/include" "${FW89_ROOT}/services/mediad/include"
		"${FW89_ROOT}/services/powerd/include" "${FW89_ROOT}/services/telephony/include"
		"${FW89_ROOT}/services/java/include"
		"${FW89_ROOT}/platform/include" "${FW89_ROOT}/services/init/src"
		"${FW89_ROOT}/services/encode/include" "${FW89_ROOT}/services/bluetooth/include"
		"${FW89_ROOT}/lib/upd89/include")
	target_compile_definitions(${name} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE FW89_UI_BLUETOOTH)
	target_compile_options(${name} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(${name} PRIVATE ${UI_SANITIZE}
		-Wl,--wrap=fw89_ussd_start,--wrap=fw89_ussd_get_result,--wrap=fw89_ussd_reply,--wrap=fw89_ussd_cancel
		-Wl,--wrap=ui_power_charge_diag,--wrap=fw89_sim_info,--wrap=fw89_sim_read
		-Wl,--wrap=fw89_store_find,--wrap=fw89_store_item
		-Wl,--wrap=module_load,--wrap=module_unload,--wrap=module_entry,--wrap=module_name,--wrap=module_code)
	target_link_libraries(${name} PRIVATE ui_host_assets_${board} ui_host_lvgl ui_host_png
		${ui_link})
	add_dependencies(${name} fw89_build_info_${board})
	if(board STREQUAL "s75")
		set(density compact)
	else()
		set(density regular)
	endif()
	# Every text an image of this density holds, packed and plain: ui.licenses.<board> unpacks
	# each with the firmware's fw89_inflate and compares.
	set(lic_all "${CMAKE_CURRENT_BINARY_DIR}/licenses-all-${board}")
	set(lic_args --density ${density} --out "${lic_all}" --plain --java)
	if(EXISTS "${FW89_ROOT}/build/osmocom-src")
		list(APPEND lic_args --telephony --osmocom "${FW89_ROOT}/build/osmocom-src")
	endif()
	add_custom_command(OUTPUT "${lic_all}/fw89_licenses.c" "${lic_all}/fw89_licenses_plain.c"
			"${lic_all}/fw89_licenses.h"
		COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/licenses/gen_licenses.py" ${lic_args}
		DEPENDS "${FW89_ROOT}/tools/licenses/gen_licenses.py"
			"${FW89_ROOT}/tools/licenses/licenses.toml" "${FW89_ROOT}/THIRD_PARTY.md"
		COMMENT "Licences (${density}, all, packed and plain)" VERBATIM)
	add_executable(test_licenses_${board} test_licenses.c "${FW89_ROOT}/sdk/src/inflate.c"
		"${lic_all}/fw89_licenses.c" "${lic_all}/fw89_licenses_plain.c")
	set_target_properties(test_licenses_${board} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(test_licenses_${board} PRIVATE "${FW89_ROOT}/sdk/include" "${lic_all}")
	target_compile_options(test_licenses_${board} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(test_licenses_${board} PRIVATE ${UI_SANITIZE})
	target_link_libraries(test_licenses_${board} PRIVATE fw89_miniz)
	add_test(NAME ui.licenses.${board} COMMAND test_licenses_${board})
	set(sname ui_settings_${board})
	add_executable(${sname} runner.c softkey_apps.c phone_settings.c song.c ${FW89_UI_SOURCES} ${sdk_srcs}
		"${FW89_ROOT}/apps/settings/settings.c" "${FW89_ROOT}/apps/settings/keys.c"
		"${FW89_ROOT}/apps/settings/datetime.c"
		"${FW89_ROOT}/apps/settings/themes.c" "${FW89_ROOT}/apps/settings/profiles.c"
		"${FW89_ROOT}/apps/settings/icon_packs.c" "${FW89_ROOT}/apps/settings/fonts.c"
		"${FW89_ROOT}/apps/settings/bluetooth.c"
		"${FW89_ROOT}/apps/settings/phone.c" "${FW89_ROOT}/apps/settings/network.c" phone_model.c
		"${FW89_ROOT}/apps/about/about.c" "${FW89_ROOT}/apps/settings/battery.c" ${ui_srcs_extra}
		"${CMAKE_CURRENT_BINARY_DIR}/apps_table_settings.c" "${gen}/ui_tokens.h")
	add_dependencies(${sname} fw89_build_info_${board})
	set_target_properties(${sname} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	get_target_property(dirs ${name} INCLUDE_DIRECTORIES)
	set(font_test test_fonts_${board})
	add_executable(${font_test} test_fonts.c "${FW89_ROOT}/ui/theme/fonts.c"
		"${FW89_ROOT}/ui/theme/theme.c" "${gen}/ui_tokens.h")
	target_include_directories(${font_test} PRIVATE ${dirs})
	target_compile_definitions(${font_test} PRIVATE FONT_DIR="${CMAKE_CURRENT_BINARY_DIR}/fonts-${board}")
	target_compile_options(${font_test} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE} -ffunction-sections)
	target_link_options(${font_test} PRIVATE ${UI_SANITIZE} -Wl,--gc-sections)
	target_link_libraries(${font_test} PRIVATE ui_host_assets_${board} ui_host_lvgl ${ui_link})
	add_test(NAME ui.fonts.${board} COMMAND ${font_test} "${FW89_ROOT}/assets/fonts/sans-regular.ttf"
		"${FW89_ROOT}/assets/fonts/jp-regular-1.ttf")
	target_include_directories(${sname} PRIVATE ${dirs})
	set(schemes "${CMAKE_CURRENT_BINARY_DIR}/schemes-${board}")
	set(icon_rom "${CMAKE_CURRENT_BINARY_DIR}/icon-rom-${board}")
	fw89_icon_packs(rom_packs "${icon_rom}" ${board})
	fw89_ui_large_icons("${icon_rom}/large.icons" "${gen}" ${board})
	add_custom_target(ui_icon_packs_${board} DEPENDS ${rom_packs} "${icon_rom}/large.icons")
	add_dependencies(${sname} ui_icon_packs_${board})
	target_compile_definitions(${sname} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE
		SCHEMES_DIR="${schemes}" ICONS_DIR="${schemes}/icons" ICONS_ROM_DIR="${icon_rom}")
	target_compile_options(${sname} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(${sname} PRIVATE ${UI_SANITIZE} -Wl,--wrap=fw89_system_setting_set,--wrap=settings_open,--wrap=settings_set_int,--wrap=settings_set_bool,--wrap=fw89_system_speed_held,--wrap=fw89_system_setting_get,--wrap=fw89_system_setting_reset_all,--wrap=fw89_fs_space,--wrap=ui_theme_store,--wrap=ui_icons_store,--wrap=fw89_wallpaper_set)
	target_link_options(${sname} PRIVATE -Wl,--wrap=fw89_sim_get_lock_state,--wrap=fw89_sim_fixed_dialing_count
		-Wl,--wrap=fw89_sim_fixed_dialing_get_entry,--wrap=fw89_sim_fixed_dialing_set_enabled,--wrap=fw89_sim_fixed_dialing_set_entry
		-Wl,--wrap=phone_access_get,--wrap=phone_access_set,--wrap=phone_network_search,--wrap=phone_network_choose
		-Wl,--wrap=phone_network_automatic,--wrap=phone_network_cancel,--wrap=phone_networks,--wrap=phone_network_get)
	target_link_libraries(${sname} PRIVATE ui_host_assets_${board} ui_host_lvgl ui_host_png
		${ui_link})
	target_sources(${sname} PRIVATE ${ui_bluetooth_srcs} ssh_package.c widgets.c)
	target_link_options(${sname} PRIVATE -Wl,--wrap=fw89_store_widgets,--wrap=fw89_store_revision)
	target_include_directories(${sname} PRIVATE "${FW89_ROOT}/services/bluetooth/include")
	target_compile_definitions(${sname} PRIVATE FW89_UI_BLUETOOTH)
	target_link_options(${sname} PRIVATE
		-Wl,--wrap=fw89_bluetooth_is_supported,--wrap=fw89_bluetooth_get_radio_status,--wrap=fw89_bluetooth_devices
		-Wl,--wrap=fw89_bluetooth_set_enabled,--wrap=fw89_bluetooth_start_search,--wrap=fw89_bluetooth_stop_search
		-Wl,--wrap=fw89_bluetooth_start,--wrap=fw89_bluetooth_disconnect,--wrap=fw89_bluetooth_ssh_control,--wrap=fw89_store_has
		-Wl,--wrap=fw89_bluetooth_bond,--wrap=fw89_bluetooth_mode,--wrap=fw89_bluetooth_options
		-Wl,--wrap=fw89_bluetooth_preferences,--wrap=fw89_bluetooth_bonds,--wrap=fw89_bluetooth_details,--wrap=fw89_bluetooth_local)
	add_test(NAME ui.bluetooth.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/bluetooth.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix bluetooth-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	set_tests_properties(ui.bluetooth.${board} PROPERTIES ENVIRONMENT
		"FW89_TEST_BT=1;ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	add_test(NAME ui.incoming.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/incoming.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix incoming-)
	set_tests_properties(ui.incoming.${board} PROPERTIES ENVIRONMENT
		"FW89_TEST_OFFER=1;ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	add_test(NAME ui.paired.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/paired.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix paired-)
	set_tests_properties(ui.paired.${board} PROPERTIES ENVIRONMENT
		"FW89_TEST_BT=1;FW89_TEST_PAIRED=1;ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	add_test(NAME ui.bluetooth_names.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/bluetooth-names.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix bluetooth-names-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	set_tests_properties(ui.bluetooth_names.${board} PROPERTIES ENVIRONMENT
		"FW89_TEST_BT=1;FW89_TEST_PAIRED=names;ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	add_test(NAME ui.phone.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/phone.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix phone-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.network_end.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/network-end.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix network-end-)
	add_test(NAME ui.widgets.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/widgets.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/widgets-${board}" --data)
	if(board STREQUAL "s75")
		add_test(NAME ui.square_widgets.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/square-widgets.walk"
			--out "${CMAKE_CURRENT_BINARY_DIR}/square-widgets-${board}" --data)
		set_tests_properties(ui.square_widgets.${board} PROPERTIES ENVIRONMENT
			"FW89_TEST_SQUARE=1;ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	endif()
	add_test(NAME ui.missed_widget.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/missed-widget.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/missed-widget-${board}" --data --prefix missed-widget-)
	add_test(NAME ui.pinned_widget.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/pinned-widget.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/pinned-widget-${board}" --data --prefix pinned-widget-)
	add_test(NAME ui.auto_answer.${board} COMMAND ${sname}
		--walk "${FW89_ROOT}/test/ui/auto-answer.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix answer-)
	set_tests_properties(ui.phone.${board} ui.network_end.${board} ui.widgets.${board} ui.missed_widget.${board} ui.pinned_widget.${board} ui.auto_answer.${board} PROPERTIES ENVIRONMENT
		"ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	add_test(NAME ui.history.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/history.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix history-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	set_tests_properties(ui.history.${board} PROPERTIES ENVIRONMENT
		"ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	add_test(NAME ui.battery_unknown.${board} COMMAND ${sname}
		--walk "${FW89_ROOT}/test/ui/battery-unknown.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix battery-unknown-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	set_tests_properties(ui.battery_unknown.${board} PROPERTIES ENVIRONMENT
		"ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	add_test(NAME ui.live_rows.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/live-rows.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix live-rows-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	set_tests_properties(ui.live_rows.${board} PROPERTIES ENVIRONMENT
		"FW89_TEST_CARD=1;ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	add_test(NAME ui.settings.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/settings.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix settings-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	if(board STREQUAL "s75")
		add_test(NAME ui.square.s75 COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/square.walk"
			--out "${CMAKE_CURRENT_BINARY_DIR}/shots-square"
			--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/square")
		set(square_tests ui.square.s75)
	endif()
	add_test(NAME ui.card_format.${board} COMMAND ${sname}
		--walk "${FW89_ROOT}/test/ui/card-format.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix card-format-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	set_tests_properties(ui.card_format.${board} PROPERTIES ENVIRONMENT
		"ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=halt_on_error=1")
	add_test(NAME ui.headset.${board} COMMAND ${sname}
		--walk "${FW89_ROOT}/test/ui/headset.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix headset-)
	add_test(NAME ui.slider.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/slider.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix slider-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	set_tests_properties(ui.slider.${board} PROPERTIES ENVIRONMENT
		"FW89_TEST_SLIDER=1;ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	add_test(NAME ui.settings_full.${board} COMMAND ${sname}
		--walk "${FW89_ROOT}/test/ui/settings-full.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-full-${board}" --prefix settings-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	set_tests_properties(ui.settings_full.${board} PROPERTIES ENVIRONMENT
		"FW89_TEST_SETTINGS_FULL=1;ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=halt_on_error=1")
	set(full_screens ${board})
	if(board STREQUAL "s75")
		list(APPEND full_screens square)
	endif()
	foreach(screen ${full_screens})
		foreach(lang en ru)
			foreach(walk settings-full vibration-sgold)
				string(REPLACE "-" "_" walk_id ${walk})
				add_test(NAME ui.texts_${lang}_${walk_id}.${screen} COMMAND ${sname} --texts ${lang}
					--walk "${FW89_ROOT}/test/ui/${walk}.walk" --data
					--out "${CMAKE_CURRENT_BINARY_DIR}/texts-${lang}-${walk}-${screen}")
				set_tests_properties(ui.texts_${lang}_${walk_id}.${screen} PROPERTIES ENVIRONMENT
					"$<$<STREQUAL:${screen},square>:FW89_TEST_SQUARE=1>;$<$<STREQUAL:${walk},settings-full>:FW89_TEST_SETTINGS_FULL=1>;ASAN_OPTIONS=detect_leaks=0")
			endforeach()
		endforeach()
	endforeach()
	# The colour schemes (test/ui/themes.walk), installed in a directory of the build that the tests
	# with a list of them don't use at once.
	add_test(NAME ui.themes_clean.${board} COMMAND "${CMAKE_COMMAND}" -E rm -rf "${schemes}")
	add_test(NAME ui.themes.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/themes.walk"
		--root "${FW89_ROOT}" --out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix themes-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	set_tests_properties(ui.themes_clean.${board} PROPERTIES FIXTURES_SETUP schemes_${board}
		RESOURCE_LOCK schemes_${board})
	set_tests_properties(ui.themes.${board} ui.settings.${board} PROPERTIES
		FIXTURES_REQUIRED schemes_${board} RESOURCE_LOCK schemes_${board})
	# The icon packs (test/ui/icons.walk), likewise.
	add_test(NAME ui.icons_clean.${board} COMMAND "${CMAKE_COMMAND}" -E rm -rf "${schemes}/icons")
	add_test(NAME ui.icons.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/icons.walk"
		--root "${FW89_ROOT}" --out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix icons-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	set_tests_properties(ui.icons_clean.${board} PROPERTIES FIXTURES_SETUP icon_packs_${board}
		RESOURCE_LOCK schemes_${board})
	set_tests_properties(ui.icons.${board} PROPERTIES
		FIXTURES_REQUIRED icon_packs_${board} RESOURCE_LOCK schemes_${board})
	# The packs' pictures and choice without Settings (icon_art.c), with the real settings store.
	set(iname ui_icon_art_${board})
	set(iart "${CMAKE_CURRENT_BINARY_DIR}/icon-art-${board}")
	add_executable(${iname} runner.c icon_art.c ${FW89_UI_SOURCES} ${sdk_srcs} ${ui_srcs_extra}
		"${CMAKE_CURRENT_BINARY_DIR}/apps_table_icon_art.c" "${gen}/ui_tokens.h")
	add_dependencies(${iname} fw89_build_info_${board})
	set_target_properties(${iname} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${iname} PRIVATE ${dirs})
	target_compile_definitions(${iname} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE
		ICONS_DIR="${iart}/icons" SCHEMES_DIR="${iart}/themes" TEST_SETTINGS_DIR="${iart}"
		ICONS_ROM_DIR="${icon_rom}")
	add_dependencies(${iname} ui_icon_packs_${board})
	target_compile_options(${iname} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(${iname} PRIVATE ${UI_SANITIZE}
		-Wl,--wrap=settings_open,--wrap=lv_draw_image,--wrap=ui_pack_pixels)
	target_link_libraries(${iname} PRIVATE ui_host_assets_${board} ui_host_lvgl ui_host_png
		${ui_link})
	add_test(NAME ui.icon_art_clean.${board} COMMAND "${CMAKE_COMMAND}" -E rm -rf "${iart}")
	add_test(NAME ui.icon_art.${board} COMMAND ${iname} --walk "${FW89_ROOT}/test/ui/icon-art.walk"
		--root "${FW89_ROOT}" --out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix icon-art-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	set_tests_properties(ui.icon_art_clean.${board} PROPERTIES FIXTURES_SETUP icon_art_${board})
	set_tests_properties(ui.icon_art.${board} PROPERTIES FIXTURES_REQUIRED icon_art_${board}
		ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	# The prose editor with T9 and the terminal's line (test/ui/editor.walk, editor.c).
	set(ename ui_editor_${board})
	add_executable(${ename} runner.c editor.c phone_settings.c ${FW89_UI_SOURCES} ${sdk_srcs}
		${ui_srcs_extra} "${CMAKE_CURRENT_BINARY_DIR}/apps_table_editor.c" "${gen}/ui_tokens.h")
	add_dependencies(${ename} fw89_build_info_${board})
	set_target_properties(${ename} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${ename} PRIVATE ${dirs})
	target_compile_definitions(${ename} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
	target_compile_options(${ename} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(${ename} PRIVATE ${UI_SANITIZE} -Wl,--wrap=fw89_system_setting_set,--wrap=settings_open,--wrap=settings_set_int,--wrap=settings_set_bool,--wrap=fw89_system_speed_held,--wrap=fw89_system_setting_get,--wrap=fw89_system_setting_reset_all,--wrap=fw89_fs_space,--wrap=ui_theme_store,--wrap=ui_icons_store,--wrap=fw89_wallpaper_set)
	target_link_libraries(${ename} PRIVATE ui_host_assets_${board} ui_host_lvgl ui_host_png
		${ui_link})
	add_test(NAME ui.editor.${board} COMMAND ${ename} --walk "${FW89_ROOT}/test/ui/editor.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}")
	add_test(NAME ui.next_word.${board} COMMAND ${ename} --walk "${FW89_ROOT}/test/ui/next-word.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}")
	add_test(NAME ui.letter_keys.${board} COMMAND ${ename} --walk "${FW89_ROOT}/test/ui/letter-keys.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}")
	set_tests_properties(ui.editor.${board} ui.next_word.${board} ui.letter_keys.${board} PROPERTIES ENVIRONMENT
		"ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	# The Camera on camera_model.c's camera.
	set(cam ui_camera_${board})
	file(GLOB camera_srcs "${FW89_ROOT}/apps/camera/*.c")
	add_executable(${cam} runner.c camera_model.c ${camera_srcs} ${FW89_UI_SOURCES}
		${sdk_srcs} ${ui_srcs_extra} "${CMAKE_CURRENT_BINARY_DIR}/apps_table_camera.c"
		"${gen}/ui_tokens.h")
	add_dependencies(${cam} fw89_build_info_${board})
	set_target_properties(${cam} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${cam} PRIVATE ${dirs})
	target_compile_definitions(${cam} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
	target_compile_options(${cam} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(${cam} PRIVATE ${UI_SANITIZE}
		-Wl,--wrap=fw89_camera_open,--wrap=fw89_camera_close,--wrap=fw89_camera_abort
		-Wl,--wrap=fw89_camera_size,--wrap=fw89_camera_video_size,--wrap=fw89_camera_zoom
		-Wl,--wrap=fw89_camera_aim,--wrap=fw89_camera_exposure,--wrap=fw89_camera_has_flash,--wrap=camera_ms
		-Wl,--wrap=fw89_camera_view,--wrap=fw89_camera_shoot,--wrap=fw89_camera_record_start
		-Wl,--wrap=fw89_camera_record_view,--wrap=fw89_camera_record_sound
		-Wl,--wrap=fw89_camera_record_progress,--wrap=fw89_camera_record_stop
		-Wl,--wrap=photo_create,--wrap=photo_finish,--wrap=pthread_create)
	target_link_libraries(${cam} PRIVATE ui_host_assets_${board} ui_host_lvgl ui_host_png
		${ui_link})
	add_test(NAME ui.camera.${board} COMMAND ${cam} --walk "${FW89_ROOT}/test/ui/camera.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/camera-${board}" --data --prefix camera-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	set_tests_properties(ui.camera.${board} PROPERTIES ENVIRONMENT
		"ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	foreach(lang en ru)
		add_test(NAME ui.texts_${lang}_camera.${board} COMMAND ${cam} --texts ${lang}
			--walk "${FW89_ROOT}/test/ui/camera.walk" --data
			--out "${CMAKE_CURRENT_BINARY_DIR}/texts-${lang}-camera-${board}")
		set_tests_properties(ui.texts_${lang}_camera.${board} PROPERTIES ENVIRONMENT
			"ASAN_OPTIONS=detect_leaks=0")
	endforeach()
	if(board STREQUAL "s75")
		add_test(NAME ui.square_camera.s75 COMMAND ${cam} --walk "${FW89_ROOT}/test/ui/camera.walk"
			--out "${CMAKE_CURRENT_BINARY_DIR}/camera-square" --data --prefix camera-
			--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/square")
		set_tests_properties(ui.square_camera.s75 PROPERTIES ENVIRONMENT
			"FW89_TEST_SQUARE=1;ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=halt_on_error=1")
	endif()
	# Files on two drives of disk_model.c's: copies onto something that is there already.
	set(dname ui_files_${board})
	file(GLOB files_srcs "${FW89_ROOT}/apps/files/*.c")
	add_executable(${dname} runner.c disk_model.c ${FW89_UI_SOURCES} ${sdk_srcs} ${files_srcs}
		"${FW89_ROOT}/apps/gallery/gallery.c" "${FW89_ROOT}/apps/pictures/pictures.c"
		"${FW89_ROOT}/apps/screenrec/screenrec.c"
		${ui_srcs_extra} "${CMAKE_CURRENT_BINARY_DIR}/apps_table_disk.c" "${gen}/ui_tokens.h")
	add_dependencies(${dname} fw89_build_info_${board})
	set_target_properties(${dname} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${dname} PRIVATE ${dirs})
	target_compile_definitions(${dname} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE FW89_DIAGNOSTICS
		FOP_STACK_SIZE=262144 DISK_MODEL_DIR="${CMAKE_CURRENT_BINARY_DIR}/disk-${board}"
		TEST_PICTURES="${FW89_ROOT}/test/ui/pictures")
	target_compile_options(${dname} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(${dname} PRIVATE ${UI_SANITIZE}
		"-Wl,--wrap=open,--wrap=fopen,--wrap=stat,--wrap=lstat,--wrap=mkdir,--wrap=rmdir,--wrap=unlink"
		"-Wl,--wrap=write,--wrap=fsync,--wrap=rename,--wrap=opendir,--wrap=readdir,--wrap=closedir"
		"-Wl,--wrap=fw89_fs_space,--wrap=fw89_bluetooth_is_supported,--wrap=fw89_bluetooth_get_radio_status"
		"-Wl,--wrap=fw89_bluetooth_details,--wrap=fw89_bluetooth_bonds,--wrap=fw89_bluetooth_start"
		"-Wl,--wrap=fw89_bluetooth_preferences,--wrap=fw89_bluetooth_transfer"
		"-Wl,--wrap=java_running,--wrap=java_end"
		"-Wl,--wrap=fw89_store_available,--wrap=fw89_store_is_library")
	target_link_libraries(${dname} PRIVATE ui_host_assets_${board} ui_host_lvgl ui_host_png
		${ui_link})
	add_test(NAME ui.files_gallery.${board} COMMAND "${Python3_EXECUTABLE}"
		"${CMAKE_CURRENT_SOURCE_DIR}/files_gallery.py" $<TARGET_FILE:${dname}>)
	set_tests_properties(ui.files_gallery.${board} PROPERTIES ENVIRONMENT
		"ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=halt_on_error=1")
	add_test(NAME ui.files_browser.${board} COMMAND ${dname}
		--walk "${FW89_ROOT}/test/ui/files-browser.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/browser-${board}")
	foreach(lang en ru)
		add_test(NAME ui.texts_${lang}_files_browser.${board} COMMAND ${dname} --texts ${lang}
			--walk "${FW89_ROOT}/test/ui/files-browser.walk"
			--out "${CMAKE_CURRENT_BINARY_DIR}/texts-${lang}-files-browser-${board}")
		set_tests_properties(ui.texts_${lang}_files_browser.${board} PROPERTIES ENVIRONMENT
			"ASAN_OPTIONS=detect_leaks=0;DISK_MODEL_DIR=${CMAKE_CURRENT_BINARY_DIR}/disk-browser-${lang}-${board}")
	endforeach()
	set_tests_properties(ui.files_browser.${board} PROPERTIES ENVIRONMENT
		"ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=halt_on_error=1;DISK_MODEL_DIR=${CMAKE_CURRENT_BINARY_DIR}/disk-browser-${board}")
	foreach(walk onto select install drives panels stack paste list off gone)
		add_test(NAME ui.files_${walk}.${board} COMMAND ${dname}
			--walk "${FW89_ROOT}/test/ui/files-${walk}.walk"
			--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix files-${walk}-
			--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
		set_tests_properties(ui.files_${walk}.${board} PROPERTIES ENVIRONMENT
			"ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98;DISK_MODEL_DIR=${CMAKE_CURRENT_BINARY_DIR}/disk-${walk}-${board}")
		foreach(lang en ru)
			add_test(NAME ui.texts_${lang}_files_${walk}.${board} COMMAND ${dname} --texts ${lang}
				--walk "${FW89_ROOT}/test/ui/files-${walk}.walk"
				--out "${CMAKE_CURRENT_BINARY_DIR}/texts-${lang}-files-${walk}-${board}")
			set_tests_properties(ui.texts_${lang}_files_${walk}.${board} PROPERTIES ENVIRONMENT
				"ASAN_OPTIONS=detect_leaks=0;DISK_MODEL_DIR=${CMAKE_CURRENT_BINARY_DIR}/disk-${walk}-${lang}-${board}")
		endforeach()
	endforeach()
	# Gallery, Pictures and the screen recorder, on the same drives.
	foreach(walk gallery screenrec)
		add_test(NAME ui.${walk}.${board} COMMAND ${dname}
			--walk "${FW89_ROOT}/test/ui/${walk}.walk"
			--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix ${walk}-
			--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
		set_tests_properties(ui.${walk}.${board} PROPERTIES ENVIRONMENT
			"ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=halt_on_error=1;DISK_MODEL_DIR=${CMAKE_CURRENT_BINARY_DIR}/disk-${walk}-${board}")
		foreach(lang en ru)
			add_test(NAME ui.texts_${lang}_${walk}.${board} COMMAND ${dname} --texts ${lang}
				--walk "${FW89_ROOT}/test/ui/${walk}.walk"
				--out "${CMAKE_CURRENT_BINARY_DIR}/texts-${lang}-${walk}-${board}")
			set_tests_properties(ui.texts_${lang}_${walk}.${board} PROPERTIES ENVIRONMENT
				"ASAN_OPTIONS=detect_leaks=0;DISK_MODEL_DIR=${CMAKE_CURRENT_BINARY_DIR}/disk-${walk}-${lang}-${board}")
		endforeach()
		if(board STREQUAL s75)
			add_test(NAME ui.square_${walk}.s75 COMMAND ${dname}
				--walk "${FW89_ROOT}/test/ui/${walk}.walk"
				--out "${CMAKE_CURRENT_BINARY_DIR}/shots-square" --prefix ${walk}-
				--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/square")
			set_tests_properties(ui.square_${walk}.s75 PROPERTIES ENVIRONMENT
				"FW89_TEST_SQUARE=1;ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=halt_on_error=1;DISK_MODEL_DIR=${CMAKE_CURRENT_BINARY_DIR}/disk-${walk}-square")
		endif()
	endforeach()
	# The folder picker through Settings → Storage → Screenshots (test/ui/folder-pick.walk).
	add_test(NAME ui.folder_pick.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/folder-pick.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix folder-pick-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	# *#06# in the dialler opens About with the IMEI (the runner's "imei" lines): host only.
	add_test(NAME ui.imei.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/imei.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix imei-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	# The status bar's CPU widget, with the runner's counters ("cpu" lines): host only.
	add_test(NAME ui.cpu.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/cpu.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix cpu-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	# The battery's percentage, the setting and the bar with it.
	add_test(NAME ui.percent.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/percent.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix percent-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	# The updater's screen in both languages; the SGOLD's 130x130 too.
	set(update_screens ${board})
	if(board STREQUAL "s75")
		list(APPEND update_screens square)
	endif()
	foreach(screen ${update_screens})
		add_test(NAME ui.update_page.${screen} COMMAND ${name} --walk "${FW89_ROOT}/test/ui/update-page.walk"
			--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${screen}" --prefix update-page-)
		set_tests_properties(ui.update_page.${screen} PROPERTIES ENVIRONMENT
			"$<$<STREQUAL:${screen},square>:FW89_TEST_SQUARE=1>;ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=halt_on_error=1")
	endforeach()
	add_test(NAME ui.launcher.${board} COMMAND ${name} --walk "${FW89_ROOT}/test/ui/launcher.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}")
	add_test(NAME ui.marquee.${board} COMMAND ${name} --walk "${FW89_ROOT}/test/ui/marquee.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}")
	add_test(NAME ui.home_package.${board} COMMAND ${name} --data --walk "${FW89_ROOT}/test/ui/home-package.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/home-package-${board}" --prefix home-package-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.modules.${board} COMMAND ${name} --walk "${FW89_ROOT}/test/ui/modules.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}")
	add_test(NAME ui.shell.${board} COMMAND ${name} --walk "${FW89_ROOT}/test/ui/shell.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix shell-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.errors.${board} COMMAND ${name} --walk "${FW89_ROOT}/test/ui/errors.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix errors-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.usb.${board} COMMAND ${name} --walk "${FW89_ROOT}/test/ui/usb.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix usb-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.bt_receive.${board} COMMAND ${name} --walk "${FW89_ROOT}/test/ui/bt-receive.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix bt-receive-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.idle.${board} COMMAND ${name} --walk "${FW89_ROOT}/test/ui/idle.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix idle-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.idle_keys.${board} COMMAND ${name} --walk "${FW89_ROOT}/test/ui/idle-keys.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix idle-keys-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.battery.${board} COMMAND ${name} --walk "${FW89_ROOT}/test/ui/battery.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix battery-)
	add_test(NAME ui.ussd.${board} COMMAND ${name} --walk "${FW89_ROOT}/test/ui/ussd.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix ussd-)
	add_test(NAME ui.simcode.${board} COMMAND ${name} --walk "${FW89_ROOT}/test/ui/simcode.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix simcode-)
	add_test(NAME ui.calls.${board} COMMAND ${name} --walk "${FW89_ROOT}/test/ui/calls.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix call-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.power.${board} COMMAND ${name} --walk "${FW89_ROOT}/test/ui/power-menu.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix power-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.developer.${board} COMMAND ${name} --walk "${FW89_ROOT}/test/ui/developer.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix developer-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	# The picture viewer (apps/pictures) on the pictures in test/ui/pictures ("{root}").
	set(pname ui_pictures_${board})
	add_executable(${pname} runner.c softkey_apps.c ${FW89_UI_SOURCES} ${sdk_srcs}
		"${FW89_ROOT}/apps/pictures/pictures.c" "${FW89_ROOT}/apps/files/file_actions.c"
		${ui_shortcuts_srcs}
		"${FW89_ROOT}/apps/alarm/alarm.c" ${ui_srcs_extra}
		"${CMAKE_CURRENT_BINARY_DIR}/apps_table_pictures.c" "${gen}/ui_tokens.h")
	add_dependencies(${pname} fw89_build_info_${board})
	set_target_properties(${pname} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${pname} PRIVATE ${dirs})
	target_compile_definitions(${pname} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
	target_compile_options(${pname} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(${pname} PRIVATE ${UI_SANITIZE})
	target_link_libraries(${pname} PRIVATE ui_host_assets_${board} ui_host_lvgl ui_host_png
		${ui_link})
	add_test(NAME ui.speed.${board} COMMAND ${pname} --walk "${FW89_ROOT}/test/ui/speed.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/speed-${board}")
	set_tests_properties(ui.speed.${board} PROPERTIES ENVIRONMENT
		"ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	add_test(NAME ui.alarm.${board} COMMAND ${pname} --walk "${FW89_ROOT}/test/ui/alarm.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/alarm-${board}" --data --prefix alarm-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.alarm_states.${board} COMMAND ${pname}
		--walk "${FW89_ROOT}/test/ui/alarm_states.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/alarm-states-${board}" --data --prefix alarm-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.sound.${board} COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/sound.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/sound-${board}" --data --prefix sound-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.headset_volume.${board} COMMAND ${sname}
		--walk "${FW89_ROOT}/test/ui/headset_volume.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/headset-volume-${board}" --data --prefix headset-volume-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	set_tests_properties(ui.alarm.${board} ui.alarm_states.${board} ui.sound.${board}
		ui.headset_volume.${board} PROPERTIES ENVIRONMENT
		"ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	add_test(NAME ui.pictures.${board} COMMAND ${pname} --walk "${FW89_ROOT}/test/ui/pictures.walk"
		--root "${FW89_ROOT}" --out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix pictures-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	# The Info screen shows the pictures' dates: fixed ones after a checkout.
	set_tests_properties(ui.pictures.${board} PROPERTIES FIXTURES_REQUIRED ui_pictures_mtime)
	# Contacts, and their names in the calls, Messages (on sms.c's mailbox) and speed dial.
	set(cname ui_contacts_${board})
	add_executable(${cname} runner.c contact_photo.c softkey_apps.c sms.c ${FW89_UI_SOURCES} ${sdk_srcs}
		"${FW89_ROOT}/apps/contacts/contacts.c" "${FW89_ROOT}/apps/messages/messages.c" "${FW89_ROOT}/apps/messages/links.c"
		"${FW89_ROOT}/apps/calls/calls.c"
		${ui_shortcuts_srcs} ${ui_srcs_extra}
		"${CMAKE_CURRENT_BINARY_DIR}/apps_table_contacts.c" "${gen}/ui_tokens.h")
	add_dependencies(${cname} fw89_build_info_${board})
	set_target_properties(${cname} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${cname} PRIVATE ${dirs})
	target_sources(${cname} PRIVATE ${ui_bluetooth_srcs})
	target_include_directories(${cname} PRIVATE "${FW89_ROOT}/services/bluetooth/include")
	target_compile_definitions(${cname} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE FW89_UI_BLUETOOTH)
	target_compile_options(${cname} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(${cname} PRIVATE ${UI_SANITIZE}
		-Wl,--wrap=fw89_ussd_start,--wrap=fw89_ussd_get_result,--wrap=fw89_ussd_reply,--wrap=fw89_ussd_cancel
		-Wl,--wrap=fw89_sms_get_by_index,--wrap=fw89_sms_get_by_id,--wrap=fw89_sms_get_text,--wrap=fw89_sms_mark_read
		-Wl,--wrap=fw89_sms_get_length
		-Wl,--wrap=fw89_sms_submit_parts,--wrap=fw89_picture_pick
		-Wl,--wrap=fw89_sms_delete,--wrap=fw89_sms_is_waiting_for_space
		-Wl,--wrap=fw89_sms_get_mailbox_counts,--wrap=fw89_sms_get_flash_message)
	target_link_libraries(${cname} PRIVATE ui_host_assets_${board} ui_host_lvgl ui_host_png
		${ui_link})
	add_test(NAME ui.alerts.${board} COMMAND ${cname} --walk "${FW89_ROOT}/test/ui/alerts.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/alerts-${board}" --data --prefix alerts-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.contacts.${board} COMMAND ${cname} --walk "${FW89_ROOT}/test/ui/contacts.walk"
		--root "${FW89_ROOT}" --out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix contacts-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.contacts_file.${board} COMMAND "${Python3_EXECUTABLE}"
		"${CMAKE_CURRENT_SOURCE_DIR}/contacts_file.py"
		"${CMAKE_CURRENT_BINARY_DIR}/contacts-full-${board}/contacts.vcf")
	add_test(NAME ui.contacts_full.${board} COMMAND ${cname} --walk "${FW89_ROOT}/test/ui/contacts-full.walk"
		--root "${CMAKE_CURRENT_BINARY_DIR}/contacts-full-${board}"
		--out "${CMAKE_CURRENT_BINARY_DIR}/contacts-full-out-${board}" --data)
	set_tests_properties(ui.contacts_file.${board} PROPERTIES FIXTURES_SETUP ui_contacts_${board})
	set_tests_properties(ui.contacts_full.${board} PROPERTIES FIXTURES_REQUIRED ui_contacts_${board})
	add_test(NAME ui.messages.${board} COMMAND ${cname} --walk "${FW89_ROOT}/test/ui/messages.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/messages-${board}" --data --prefix messages-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.second_call.${board} COMMAND ${cname} --walk "${FW89_ROOT}/test/ui/second-call.walk"
		--root "${FW89_ROOT}" --out "${CMAKE_CURRENT_BINARY_DIR}/second-${board}" --prefix second-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.call_keys.${board} COMMAND ${cname} --walk "${FW89_ROOT}/test/ui/call-keys.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/call-keys-${board}" --prefix call-keys-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.call_list.${board} COMMAND ${cname} --walk "${FW89_ROOT}/test/ui/call-list.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix call-list-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.tones.${board} COMMAND ${cname} --walk "${FW89_ROOT}/test/ui/tones.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/tones-${board}" --prefix tones-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.call_lost.${board} COMMAND ${cname} --walk "${FW89_ROOT}/test/ui/call-lost.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/lost-${board}" --prefix call-lost-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	# Other pages' walks on the square panel; ui.square.s75 has the shell's and the settings'.
	if(board STREQUAL "s75")
		foreach(walk errors shell editor tones)
			set(file "${walk}.walk")
			set(target ${name})
			if(walk STREQUAL "editor")
				set(file square-editor.walk)
				set(target ${ename})
			elseif(walk STREQUAL "tones")
				set(target ${cname})
			endif()
			add_test(NAME ui.square_${walk}.s75 COMMAND ${target} --walk "${FW89_ROOT}/test/ui/${file}"
				--out "${CMAKE_CURRENT_BINARY_DIR}/shots-square-${walk}" --prefix ${walk}-
				--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/square")
			list(APPEND square_tests ui.square_${walk}.s75)
		endforeach()
		add_test(NAME ui.contacts_no_slot.s75 COMMAND ${cname}
			--walk "${FW89_ROOT}/test/ui/contacts-no-slot.walk"
			--out "${CMAKE_CURRENT_BINARY_DIR}/contacts-no-slot" --prefix contacts-no-slot-
			--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/square")
		list(APPEND square_tests ui.contacts_no_slot.s75)
		# The SL65 (130x130).
		add_test(NAME ui.square_slider.s75 COMMAND ${sname} --walk "${FW89_ROOT}/test/ui/slider.walk"
			--out "${CMAKE_CURRENT_BINARY_DIR}/shots-square-slider" --prefix slider-
			--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/square")
		set_tests_properties(ui.square_slider.s75 PROPERTIES ENVIRONMENT
			"FW89_TEST_SQUARE=1;FW89_TEST_SLIDER=1;ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=halt_on_error=1")
		set_tests_properties(${square_tests} PROPERTIES ENVIRONMENT
			"FW89_TEST_SQUARE=1;ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=halt_on_error=1")
	endif()
	set_tests_properties(ui.contacts.${board} ui.alerts.${board} ui.messages.${board} ui.call_list.${board}
		ui.second_call.${board} ui.call_keys.${board} ui.call_lost.${board} ui.tones.${board} PROPERTIES ENVIRONMENT
		"ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	# The text and hex viewer (apps/viewer) on the samples in test/ui/viewer ("{root}").
	set(tname ui_viewer_${board})
	add_executable(${tname} runner.c ${FW89_UI_SOURCES} ${sdk_srcs}
		"${FW89_ROOT}/apps/viewer/viewer.c" "${FW89_ROOT}/apps/viewer/tv.c" ${ui_srcs_extra}
		"${CMAKE_CURRENT_BINARY_DIR}/apps_table_viewer.c" "${gen}/ui_tokens.h")
	add_dependencies(${tname} fw89_build_info_${board})
	set_target_properties(${tname} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${tname} PRIVATE ${dirs})
	target_compile_definitions(${tname} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
	target_compile_options(${tname} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(${tname} PRIVATE ${UI_SANITIZE})
	target_link_libraries(${tname} PRIVATE ui_host_assets_${board} ui_host_lvgl ui_host_png
		${ui_link})
	add_test(NAME ui.viewer.${board} COMMAND ${tname} --walk "${FW89_ROOT}/test/ui/viewer.walk"
		--root "${FW89_ROOT}" --out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix viewer-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	set(tname ui_terminal_${board})
	add_executable(${tname} runner.c ${FW89_UI_SOURCES} ${sdk_srcs}
		"${FW89_ROOT}/apps/terminal/terminal.c" ${ui_srcs_extra}
		"${CMAKE_CURRENT_BINARY_DIR}/apps_table_terminal.c" "${gen}/ui_tokens.h")
	add_dependencies(${tname} fw89_build_info_${board})
	set_target_properties(${tname} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${tname} PRIVATE ${dirs})
	target_compile_definitions(${tname} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
	target_compile_options(${tname} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(${tname} PRIVATE ${UI_SANITIZE})
	target_link_libraries(${tname} PRIVATE ui_host_assets_${board} ui_host_lvgl ui_host_png
		${ui_link})
	add_test(NAME ui.terminal.${board} COMMAND ${tname} --walk "${FW89_ROOT}/test/ui/terminal.walk"
		--root "${FW89_ROOT}" --out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix terminal-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.held_keys.${board} COMMAND ${tname} --walk "${FW89_ROOT}/test/ui/held-keys.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}")
	add_test(NAME ui.terminal_paths.${board} COMMAND ${tname} --walk "${FW89_ROOT}/test/ui/terminal-paths.walk"
		--root "${FW89_ROOT}" --out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix terminal-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	# The video player (apps/video) on the clips in test/ui/videos ("{root}"), paused for still
	# frames (its "cue" command).
	set(vname ui_video_${board})
	add_executable(${vname} runner.c ${FW89_UI_SOURCES} ${sdk_srcs}
		"${FW89_ROOT}/apps/video/video.c" "${FW89_ROOT}/apps/files/file_actions.c" ${ui_srcs_extra}
		"${CMAKE_CURRENT_BINARY_DIR}/apps_table_video.c" "${gen}/ui_tokens.h")
	add_dependencies(${vname} fw89_build_info_${board})
	set_target_properties(${vname} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${vname} PRIVATE ${dirs})
	target_compile_definitions(${vname} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
	target_compile_options(${vname} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(${vname} PRIVATE ${UI_SANITIZE})
	target_link_libraries(${vname} PRIVATE ui_host_assets_${board} ui_host_lvgl ui_host_png
		${ui_link})
	add_test(NAME ui.video.${board} COMMAND ${vname} --walk "${FW89_ROOT}/test/ui/video.walk"
		--root "${FW89_ROOT}" --out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix video-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	# Apps on a store and Java programs of apps_model.c's; no VM.
	set(jname ui_apps_${board})
	file(GLOB apps_srcs "${FW89_ROOT}/apps/apps/*.c")
	add_executable(${jname} runner.c apps_model.c ${FW89_UI_SOURCES} ${sdk_srcs} ${apps_srcs}
		"${FW89_ROOT}/apps/j2me/j2me.c" "${FW89_ROOT}/apps/files/fop.c"
		${ui_srcs_extra} "${CMAKE_CURRENT_BINARY_DIR}/apps_table_apps.c" "${gen}/ui_tokens.h")
	add_dependencies(${jname} fw89_build_info_${board})
	set_target_properties(${jname} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${jname} PRIVATE ${dirs})
	target_compile_definitions(${jname} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE FW89_DIAGNOSTICS
		APPS_MODEL_DIR="${CMAKE_CURRENT_BINARY_DIR}/java-${board}")
	target_compile_options(${jname} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(${jname} PRIVATE ${UI_SANITIZE}
		"-Wl,--wrap=fw89_store_available,--wrap=fw89_store_item,--wrap=fw89_store_find,--wrap=fw89_store_run"
		"-Wl,--wrap=fw89_store_count,--wrap=fw89_store_library"
		"-Wl,--wrap=java_running,--wrap=java_data_path,--wrap=unlink,--wrap=fw89_folder_display")
	target_link_libraries(${jname} PRIVATE ui_host_assets_${board} ui_host_lvgl ui_host_png
		${ui_link})
	add_test(NAME ui.apps.${board} COMMAND ${jname} --walk "${FW89_ROOT}/test/ui/apps.walk"
		--root "${FW89_ROOT}" --out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix apps-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	foreach(lang en ru)
		add_test(NAME ui.texts_${lang}_apps.${board} COMMAND ${jname} --texts ${lang}
			--walk "${FW89_ROOT}/test/ui/apps.walk" --root "${FW89_ROOT}"
			--out "${CMAKE_CURRENT_BINARY_DIR}/texts-${lang}-apps-${board}")
		set_tests_properties(ui.texts_${lang}_apps.${board} PROPERTIES ENVIRONMENT
			"ASAN_OPTIONS=detect_leaks=0;APPS_MODEL_DIR=${CMAKE_CURRENT_BINARY_DIR}/java-${lang}-${board}")
	endforeach()
	# The Store's Updates on the server and the update engine of market_model.c. None of its texts may
	# be cut off, in any language on any screen.
	set(mname ui_market_${board})
	add_executable(${mname} runner.c market_model.c ${FW89_UI_SOURCES} ${sdk_srcs}
		"${FW89_ROOT}/apps/market/market.c" "${FW89_ROOT}/apps/market/endpoint.c"
		"${FW89_ROOT}/apps/market/url.c"
		${ui_srcs_extra} "${CMAKE_CURRENT_BINARY_DIR}/apps_table_market.c" "${gen}/ui_tokens.h")
	add_dependencies(${mname} fw89_build_info_${board})
	set_target_properties(${mname} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${mname} PRIVATE ${dirs})
	target_compile_definitions(${mname} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
	target_compile_options(${mname} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(${mname} PRIVATE ${UI_SANITIZE}
		-Wl,--wrap=fw89_build_commit,--wrap=fw89_release_enabled,--wrap=fw89_release_pending
		-Wl,--wrap=fw89_release_cached,--wrap=fw89_release_cancel,--wrap=fw89_release_open
		-Wl,--wrap=fw89_release_free,--wrap=fw89_release_commit,--wrap=fw89_release_check
		-Wl,--wrap=fw89_store_run,--wrap=fw89_store_running,--wrap=fw89_release_running
		-Wl,--wrap=fw89_release_prepare,--wrap=fw89_release_run,--wrap=fw89_release_show
		-Wl,--wrap=sdk_store_screen_closed,--wrap=fw89_download_begin_ram
		-Wl,--wrap=fw89_download_finish,--wrap=fw89_update_read_ram,--wrap=fw89_update_install_ram
		-Wl,--wrap=fw89_update_ready,--wrap=fw89_release_fault,--wrap=fw89_release_offline
		-Wl,--wrap=sdk_release_approved,--wrap=fw89_store_job_get)
	target_link_libraries(${mname} PRIVATE ui_host_assets_${board} ui_host_lvgl ui_host_png
		${ui_link})
	set(market_screens ${board})
	if(board STREQUAL "s75")
		list(APPEND market_screens square)
	endif()
	foreach(screen ${market_screens})
		set(square "$<$<STREQUAL:${screen},square>:FW89_TEST_SQUARE=1>")
		add_test(NAME ui.updates.${screen} COMMAND ${mname} --walk "${FW89_ROOT}/test/ui/updates.walk"
			--out "${CMAKE_CURRENT_BINARY_DIR}/updates-${screen}" --data --prefix updates-
			--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${screen}")
		set_tests_properties(ui.updates.${screen} PROPERTIES ENVIRONMENT
			"${square};ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=halt_on_error=1")
		foreach(lang en ru)
			add_test(NAME ui.texts_${lang}_updates.${screen} COMMAND ${mname} --texts ${lang} --uncut
				--walk "${FW89_ROOT}/test/ui/updates.walk" --data
				--out "${CMAKE_CURRENT_BINARY_DIR}/texts-${lang}-updates-${screen}")
			set_tests_properties(ui.texts_${lang}_updates.${screen} PROPERTIES ENVIRONMENT
				"${square};ASAN_OPTIONS=detect_leaks=0")
		endforeach()
	endforeach()
	# The main menu, Other, speed dial and the picker with the real Settings, About and Apps
	# (menu_model.c: a package and a Java program that come and go).
	set(uname ui_menu_${board})
	add_executable(${uname} runner.c softkey_apps.c menu_model.c phone_settings.c ${FW89_UI_SOURCES}
		${sdk_srcs} ${ui_bluetooth_srcs} ssh_package.c ${apps_srcs}
		"${FW89_ROOT}/apps/files/fop.c"
		${ui_shortcuts_srcs} "${FW89_ROOT}/apps/alarm/alarm.c"
		"${FW89_ROOT}/apps/settings/settings.c" "${FW89_ROOT}/apps/settings/keys.c"
		"${FW89_ROOT}/apps/settings/datetime.c"
		"${FW89_ROOT}/apps/settings/themes.c" "${FW89_ROOT}/apps/settings/profiles.c"
		"${FW89_ROOT}/apps/settings/icon_packs.c" "${FW89_ROOT}/apps/settings/fonts.c" "${FW89_ROOT}/apps/settings/phone.c"
		"${FW89_ROOT}/apps/settings/network.c" "${FW89_ROOT}/apps/settings/bluetooth.c"
		"${FW89_ROOT}/apps/about/about.c" "${FW89_ROOT}/apps/settings/battery.c"
		"${FW89_ROOT}/apps/contacts/contacts.c" ${ui_srcs_extra}
		"${CMAKE_CURRENT_BINARY_DIR}/apps_table_menu.c" "${gen}/ui_tokens.h")
	add_dependencies(${uname} fw89_build_info_${board} ui_icon_packs_${board})
	set_target_properties(${uname} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${uname} PRIVATE ${dirs}
		"${FW89_ROOT}/services/bluetooth/include")
	set(menu_dir "${CMAKE_CURRENT_BINARY_DIR}/menu-${board}")
	target_compile_definitions(${uname} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE
		FW89_UI_BLUETOOTH MENU_MODEL_DIR="${menu_dir}" SCHEMES_DIR="${menu_dir}/themes"
		MENU_MODEL_JAR="${FW89_ROOT}/test/java/icon-jad.jar"
		ICONS_DIR="${menu_dir}/icons" ICONS_ROM_DIR="${icon_rom}")
	target_compile_options(${uname} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(${uname} PRIVATE ${UI_SANITIZE}
		-Wl,--wrap=fw89_system_setting_set,--wrap=settings_open,--wrap=settings_set_int,--wrap=settings_set_bool,--wrap=fw89_system_speed_held,--wrap=fw89_system_setting_get,--wrap=fw89_system_setting_reset_all,--wrap=fw89_fs_space
		-Wl,--wrap=ui_theme_store,--wrap=ui_icons_store,--wrap=fw89_wallpaper_set
		-Wl,--wrap=fw89_bluetooth_is_supported,--wrap=fw89_bluetooth_get_radio_status,--wrap=fw89_bluetooth_devices
		-Wl,--wrap=fw89_bluetooth_set_enabled,--wrap=fw89_bluetooth_start_search,--wrap=fw89_bluetooth_stop_search
		-Wl,--wrap=fw89_bluetooth_start,--wrap=fw89_bluetooth_disconnect,--wrap=fw89_bluetooth_ssh_control,--wrap=fw89_store_has
		-Wl,--wrap=fw89_bluetooth_bond,--wrap=fw89_bluetooth_mode,--wrap=fw89_bluetooth_options
		-Wl,--wrap=fw89_bluetooth_preferences,--wrap=fw89_bluetooth_bonds,--wrap=fw89_bluetooth_details,--wrap=fw89_bluetooth_local
		-Wl,--wrap=fw89_store_item,--wrap=fw89_store_find,--wrap=ui_file_launch,--wrap=safefile_begin)
	target_link_libraries(${uname} PRIVATE ui_host_assets_${board} ui_host_lvgl ui_host_png
		${ui_link})
	set(menu_env "FW89_TEST_BT=1;ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	add_test(NAME ui.menu.${board} COMMAND ${uname} --walk "${FW89_ROOT}/test/ui/menu.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix menu-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.menu_rows.${board} COMMAND ${uname} --redraw
		--walk "${FW89_ROOT}/test/ui/menu-rows.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix menu-rows-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	set_tests_properties(ui.menu.${board} PROPERTIES ENVIRONMENT "${menu_env}")
	add_test(NAME ui.full_disk.${board} COMMAND ${uname} --walk "${FW89_ROOT}/test/ui/full-disk.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/full-disk-${board}" --data --prefix full-disk-)
	set_tests_properties(ui.full_disk.${board} PROPERTIES ENVIRONMENT
		"${menu_env};MENU_MODEL_DIR=${CMAKE_CURRENT_BINARY_DIR}/full-disk-${board}")
	set_tests_properties(ui.menu_rows.${board} PROPERTIES ENVIRONMENT
		"${menu_env};MENU_MODEL_DIR=${CMAKE_CURRENT_BINARY_DIR}/menu-rows-${board}")
	add_test(NAME ui.shortcuts.${board} COMMAND ${uname} --walk "${FW89_ROOT}/test/ui/shortcuts.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix shortcuts-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	set_tests_properties(ui.shortcuts.${board} PROPERTIES ENVIRONMENT
		"${menu_env};MENU_MODEL_DIR=${CMAKE_CURRENT_BINARY_DIR}/shortcuts-${board}")
	# The switcher, Search and Settings, Keys, also with other phones' keys (board_facts.c, FW89_TEST_KEYS) and
	# on a square screen.
	set(looks ${board})
	if(board STREQUAL "s75")
		list(APPEND looks square)
	endif()
	foreach(look ${looks})
		foreach(test switcher search menu-folder keys keys-rules keys-e71 keys-s68 keys-s66 keys-c65 keys-sl65)
			string(REPLACE "-" "_" id ${test})
			set(walk ${test})
			set(env "${menu_env};MENU_MODEL_DIR=${CMAKE_CURRENT_BINARY_DIR}/${test}-${look}")
			if(test MATCHES "^keys-(e71|s68|s66|c65|sl65)$")
				list(APPEND env "FW89_TEST_KEYS=${CMAKE_MATCH_1}")
				if(NOT CMAKE_MATCH_1 STREQUAL "e71")
					set(walk keys-phone)
				endif()
			endif()
			if(look STREQUAL "square")
				set(name_of ui.square_${id}.s75)
				list(APPEND env "FW89_TEST_SQUARE=1")
			else()
				set(name_of ui.${id}.${board})
			endif()
			add_test(NAME ${name_of} COMMAND ${uname} --walk "${FW89_ROOT}/test/ui/${walk}.walk"
				--out "${CMAKE_CURRENT_BINARY_DIR}/shots-${look}" --prefix ${test}-
				--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${look}")
			set_tests_properties(${name_of} PROPERTIES ENVIRONMENT "${env}")
			foreach(lang en ru)
				if(test MATCHES "^(switcher|search|menu-folder|keys|keys-e71)$")
					string(REPLACE "ui." "ui.texts_${lang}_" texts ${name_of})
					add_test(NAME ${texts} COMMAND ${uname} --texts ${lang}
						--walk "${FW89_ROOT}/test/ui/${walk}.walk"
						--out "${CMAKE_CURRENT_BINARY_DIR}/texts-${lang}-${test}-${look}")
					set_tests_properties(${texts} PROPERTIES ENVIRONMENT
						"${env};MENU_MODEL_DIR=${CMAKE_CURRENT_BINARY_DIR}/${test}-${lang}-${look}")
				endif()
			endforeach()
		endforeach()
	endforeach()
	foreach(lang en ru)
		add_test(NAME ui.texts_${lang}_shortcuts.${board} COMMAND ${uname} --texts ${lang}
			--walk "${FW89_ROOT}/test/ui/shortcuts.walk"
			--out "${CMAKE_CURRENT_BINARY_DIR}/texts-${lang}-shortcuts-${board}")
		set_tests_properties(ui.texts_${lang}_shortcuts.${board} PROPERTIES ENVIRONMENT
			"${menu_env};MENU_MODEL_DIR=${CMAKE_CURRENT_BINARY_DIR}/shortcuts-${lang}-${board}")
		add_test(NAME ui.texts_${lang}_menu.${board} COMMAND ${uname} --texts ${lang}
			--walk "${FW89_ROOT}/test/ui/menu.walk"
			--out "${CMAKE_CURRENT_BINARY_DIR}/texts-${lang}-menu-${board}")
		set_tests_properties(ui.texts_${lang}_menu.${board} PROPERTIES ENVIRONMENT
			"${menu_env};MENU_MODEL_DIR=${CMAKE_CURRENT_BINARY_DIR}/menu-${lang}-${board}")
	endforeach()
	# The small apps (apps/organizer): the countdown, which rings, the world time and the dates.
	set(oname ui_organizer_${board})
	add_executable(${oname} runner.c ${FW89_UI_SOURCES} ${sdk_srcs}
		"${FW89_ROOT}/apps/organizer/countdown.c" "${FW89_ROOT}/apps/organizer/world_time.c"
		"${FW89_ROOT}/apps/organizer/date_calc.c" "${FW89_ROOT}/apps/organizer/converter.c" "${FW89_ROOT}/apps/organizer/calendar.c"
		"${FW89_ROOT}/apps/notes/notes.c" "${FW89_ROOT}/apps/contacts/contacts.c"
		${ui_srcs_extra} "${CMAKE_CURRENT_BINARY_DIR}/apps_table_organizer.c" "${gen}/ui_tokens.h")
	add_dependencies(${oname} fw89_build_info_${board} ui_zones)
	set_target_properties(${oname} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${oname} PRIVATE ${dirs} "${CMAKE_CURRENT_BINARY_DIR}/zones")
	target_compile_definitions(${oname} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
	target_compile_options(${oname} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(${oname} PRIVATE ${UI_SANITIZE})
	target_link_libraries(${oname} PRIVATE ui_host_assets_${board} ui_host_lvgl ui_host_png
		${ui_link})
	add_test(NAME ui.ports.${board} COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/ports.py"
		"${CMAKE_CURRENT_BINARY_DIR}" "${board}")
	add_test(NAME ui.organizer.${board} COMMAND ${oname}
		--walk "${FW89_ROOT}/test/ui/organizer.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/organizer-${board}" --data --prefix organizer-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.reminder.${board} COMMAND ${oname}
		--walk "${FW89_ROOT}/test/ui/reminder.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/reminder-${board}" --data --prefix reminder-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	add_test(NAME ui.reminder_widget.${board} COMMAND ${oname}
		--walk "${FW89_ROOT}/test/ui/reminder-widget.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/reminder-widget-${board}" --data --prefix reminder-widget-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	# A full calendar.
	add_test(NAME ui.calendar_file.${board} COMMAND "${Python3_EXECUTABLE}"
		"${FW89_ROOT}/test/host/ui/calendar_file.py"
		"${CMAKE_CURRENT_BINARY_DIR}/calendar-${board}/calendar/events-v2")
	add_test(NAME ui.calendar.${board} COMMAND ${oname} --walk "${FW89_ROOT}/test/ui/calendar.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/calendar-${board}" --data-kept --prefix calendar-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	set_tests_properties(ui.calendar_file.${board} PROPERTIES FIXTURES_SETUP ui_calendar_${board})
	set_tests_properties(ui.calendar.${board} PROPERTIES FIXTURES_REQUIRED ui_calendar_${board})
	# The phone's files over two restarts.
	foreach(walk missed missed-after missed-read)
		string(REPLACE "-" "_" name ${walk})
		set(data --data-kept)
		if(walk STREQUAL "missed")
			set(data --data)
		endif()
		add_test(NAME ui.${name}.${board} COMMAND ${oname} --walk "${FW89_ROOT}/test/ui/${walk}.walk"
			--out "${CMAKE_CURRENT_BINARY_DIR}/missed-${board}" ${data} --prefix missed-
			--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	endforeach()
	set_tests_properties(ui.missed.${board} PROPERTIES FIXTURES_SETUP ui_missed_${board})
	set_tests_properties(ui.missed_after.${board} PROPERTIES FIXTURES_REQUIRED ui_missed_${board}
		FIXTURES_SETUP ui_missed_after_${board})
	set_tests_properties(ui.missed_read.${board} PROPERTIES FIXTURES_REQUIRED ui_missed_after_${board})
	set_tests_properties(ui.missed.${board} ui.missed_after.${board} ui.missed_read.${board}
		ui.organizer.${board} ui.reminder.${board} ui.reminder_widget.${board} ui.calendar.${board} PROPERTIES ENVIRONMENT
		"ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	# Items missed while the notice that counts the rest is up, with a restart in between.
	set(dir "${CMAKE_CURRENT_BINARY_DIR}/missed-more-${board}")
	add_test(NAME ui.missed_more_file.${board} COMMAND "${Python3_EXECUTABLE}"
		"${CMAKE_CURRENT_SOURCE_DIR}/missed_file.py" "${dir}/missed/unseen")
	foreach(walk missed-more-set missed-more missed-more-after missed-read)
		string(REPLACE "-" "_" name ${walk})
		if(walk STREQUAL "missed-read")
			set(name missed_more_read)
		endif()
		set(data --data-kept)
		if(walk STREQUAL "missed-more-set")
			set(data --data)
		endif()
		add_test(NAME ui.${name}.${board} COMMAND ${oname} --walk "${FW89_ROOT}/test/ui/${walk}.walk"
			--out "${dir}" ${data} --prefix missed-
			--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
		set_tests_properties(ui.${name}.${board} PROPERTIES FIXTURES_SETUP ui_${name}_${board} ENVIRONMENT
			"ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	endforeach()
	set_tests_properties(ui.missed_more_file.${board} PROPERTIES
		FIXTURES_REQUIRED ui_missed_more_set_${board} FIXTURES_SETUP ui_missed_more_file_${board})
	set_tests_properties(ui.missed_more.${board} PROPERTIES
		FIXTURES_REQUIRED ui_missed_more_file_${board})
	set_tests_properties(ui.missed_more_after.${board} PROPERTIES
		FIXTURES_REQUIRED ui_missed_more_${board})
	set_tests_properties(ui.missed_more_read.${board} PROPERTIES
		FIXTURES_REQUIRED ui_missed_more_after_${board})
	# Every app started with too little memory (app_memory.c): the allocations of the apps, the
	# UI and the SDK go through its own functions.
	set(mname ui_app_memory_${board})
	file(GLOB app_srcs "${FW89_ROOT}/apps/*/*.c")
	list(FILTER app_srcs EXCLUDE REGEX "/apps/(btreceive|camera)/")
	add_executable(${mname} runner.c app_memory.c ${app_srcs} ${FW89_UI_SOURCES} ${sdk_srcs}
		${ui_srcs_extra} "${gen}/ui_tokens.h")
	add_dependencies(${mname} fw89_build_info_${board} ui_zones)
	set_target_properties(${mname} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${mname} PRIVATE ${dirs}
		"${CMAKE_CURRENT_BINARY_DIR}/zones")
	target_compile_definitions(${mname} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE
		malloc=app_malloc calloc=app_calloc realloc=app_realloc strdup=app_strdup)
	target_compile_options(${mname} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(${mname} PRIVATE ${UI_SANITIZE})
	target_link_libraries(${mname} PRIVATE ui_host_assets_${board} ui_host_lvgl ui_host_png
		${ui_link} m)
	add_test(NAME ui.app_memory.${board} COMMAND ${mname}
		--walk "${FW89_ROOT}/test/ui/app-memory.walk"
		--root "${FW89_ROOT}" --out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix app-memory-)
	add_test(NAME ui.small_apps.${board} COMMAND ${mname} --walk "${FW89_ROOT}/test/ui/small-apps.walk"
		--out "${CMAKE_CURRENT_BINARY_DIR}/small-apps-${board}" --data)
	set_tests_properties(ui.small_apps.${board} PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
	if(board STREQUAL "s75")
		add_test(NAME ui.square_apps.s75 COMMAND ${mname}
			--walk "${FW89_ROOT}/test/ui/square-apps.walk"
			--root "${FW89_ROOT}" --out "${CMAKE_CURRENT_BINARY_DIR}/shots-square-apps" --prefix apps- --data
			--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/square")
		set_tests_properties(ui.square_apps.s75 PROPERTIES ENVIRONMENT
			"FW89_TEST_SQUARE=1;ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=halt_on_error=1")
	endif()
	set(looks "${board}")
	if(board STREQUAL "s75")
		list(APPEND looks square)
	endif()
	foreach(lang en ru)
		foreach(look ${looks})
			set(names_env "ASAN_OPTIONS=detect_leaks=0")
			if(look STREQUAL "square")
				list(APPEND names_env "FW89_TEST_SQUARE=1")
			endif()
			foreach(walk switcher-names small-apps)
				string(REPLACE "-" "_" name ${walk})
				set(test ui.texts_${lang}_${name}.${look})
				add_test(NAME ${test} COMMAND ${mname} --texts ${lang}
					--walk "${FW89_ROOT}/test/ui/${walk}.walk" --root "${FW89_ROOT}" --data
					--out "${CMAKE_CURRENT_BINARY_DIR}/texts-${lang}-${walk}-${look}")
				set_tests_properties(${test} PROPERTIES ENVIRONMENT "${names_env}")
			endforeach()
		endforeach()
	endforeach()
	# A CLDC program's output, with javad and a model of the VM (java_model.c).
	set(oname ui_j2me_output_${board})
	add_executable(${oname} runner.c java_model.c ${FW89_UI_SOURCES} ${sdk_srcs}
		"${FW89_ROOT}/services/java/src/javad.c"
		"${FW89_ROOT}/apps/j2me/j2me.c" ${ui_srcs_extra}
		"${CMAKE_CURRENT_BINARY_DIR}/apps_table_j2me.c" "${gen}/ui_tokens.h")
	add_dependencies(${oname} fw89_build_info_${board})
	set_target_properties(${oname} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(${oname} PRIVATE ${dirs} "${FW89_ROOT}/services/java/src")
	target_compile_definitions(${oname} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
	target_compile_options(${oname} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(${oname} PRIVATE ${UI_SANITIZE} -Wl,--wrap=ui_core_tick,--wrap=access,--wrap=open)
	target_link_libraries(${oname} PRIVATE ui_host_assets_${board} ui_host_lvgl ui_host_png
		${ui_link})
	add_test(NAME ui.j2me_output.${board} COMMAND ${oname}
		--walk "${FW89_ROOT}/test/ui/j2me-output.walk"
		--root "${FW89_ROOT}" --out "${CMAKE_CURRENT_BINARY_DIR}/shots-${board}" --prefix j2me-output-
		--goldens "${CMAKE_CURRENT_SOURCE_DIR}/goldens/${board}")
	# The interface's own texts fit on the screen in every language (runner.c, --texts).
	foreach(lang en ru)
		foreach(walk settings bluetooth bluetooth-names usb sound headset_volume live-rows alarm alarm_states errors shell idle bt-receive themes icons developer call-list contacts messages phone)
			set(texts ui_settings_${board})
			if(walk MATCHES "^(errors|shell|idle|developer|bt-receive|usb)$")
				set(texts ui_host_${board})
			elseif(walk MATCHES "^alarm")
				set(texts ui_pictures_${board})
			elseif(walk MATCHES "^(call-list|contacts|messages)$")
				set(texts ui_contacts_${board})
			endif()
			add_test(NAME ui.texts_${lang}_${walk}.${board} COMMAND ${texts} --texts ${lang}
				--walk "${FW89_ROOT}/test/ui/${walk}.walk" --root "${FW89_ROOT}" --data
				--out "${CMAKE_CURRENT_BINARY_DIR}/texts-${lang}-${walk}-${board}")
			set_tests_properties(ui.texts_${lang}_${walk}.${board} PROPERTIES
				ENVIRONMENT "FW89_TEST_BT=1;$<$<STREQUAL:${walk},bluetooth-names>:FW89_TEST_PAIRED=names>;ASAN_OPTIONS=detect_leaks=0"
				RESOURCE_LOCK schemes_${board}
				DEPENDS "ui.settings.${board};ui.themes.${board};ui.icons.${board}")
		endforeach()
	endforeach()
	set_tests_properties(ui.shell.${board} ui.idle.${board} ui.calls.${board}
	                     ui.settings.${board} ui.folder_pick.${board} ui.cpu.${board} ui.percent.${board} ui.pictures.${board}
	                     ui.apps.${board} ui.j2me_output.${board} ui.viewer.${board} ui.terminal.${board} ui.terminal_paths.${board}
		PROPERTIES ENVIRONMENT
		"ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
	fw89_host_board_sources("${board_gen}" "${before}" PLATFORM)
	# These walks share the Bluetooth-enabled Settings order with the emulator and text checks.
	set_property(TEST ui.settings.${board} ui.themes.${board} ui.icons.${board}
		ui.live_rows.${board} ui.sound.${board} ui.folder_pick.${board} ui.card_format.${board}
		APPEND PROPERTY ENVIRONMENT FW89_TEST_BT=1)
endforeach()
add_test(NAME ui.pictures.touch
	COMMAND "${FW89_PYTHON}" -B "${FW89_ROOT}/test/ui/pictures/make.py" --touch)
set_tests_properties(ui.pictures.touch PROPERTIES FIXTURES_SETUP ui_pictures_mtime)

# No blended text or icon pixels on the S75's pixel fonts (D35).
add_executable(ui_noblend_s75 noblend.c "${FW89_ROOT}/ui/theme/scheme.c"
	"${CMAKE_CURRENT_BINARY_DIR}/gen-s75/ui_tokens.h")
set_target_properties(ui_noblend_s75 PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(ui_noblend_s75 PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/gen-s75"
	"${FW89_ROOT}/ui/include" "${FW89_ROOT}/sdk/include")
target_compile_options(ui_noblend_s75 PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
target_link_options(ui_noblend_s75 PRIVATE ${UI_SANITIZE})
target_link_libraries(ui_noblend_s75 PRIVATE ui_host_assets_s75 ui_host_lvgl fw89_text)
add_test(NAME ui.noblend.s75 COMMAND ui_noblend_s75)
set_tests_properties(ui.noblend.s75 PROPERTIES ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")

foreach(board el71 s75)
	add_executable(test_marquee_strip_${board} test_marquee_strip.c "${FW89_ROOT}/ui/theme/marquee.c")
	set_target_properties(test_marquee_strip_${board} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_include_directories(test_marquee_strip_${board} PRIVATE "${FW89_ROOT}/ui/include")
	target_compile_options(test_marquee_strip_${board} PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
	target_link_options(test_marquee_strip_${board} PRIVATE ${UI_SANITIZE} -Wl,--wrap=lv_draw_image)
	target_link_libraries(test_marquee_strip_${board} PRIVATE ui_host_assets_${board} ui_host_lvgl)
	add_test(NAME ui.marquee_strip.${board} COMMAND test_marquee_strip_${board})
	set_tests_properties(ui.marquee_strip.${board} PROPERTIES ENVIRONMENT
		"ASAN_OPTIONS=detect_leaks=0:exitcode=99;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=98")
endforeach()

# The colour schemes' reader and resolution against the Python model (tools/ui/theme_model.py).
add_executable(scheme_dump scheme_dump.c "${FW89_ROOT}/ui/theme/scheme.c"
	"${CMAKE_CURRENT_BINARY_DIR}/gen-el71/ui_tokens.h")
set_target_properties(scheme_dump PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(scheme_dump PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/gen-el71"
	"${FW89_ROOT}/ui/include" "${FW89_ROOT}/sdk/include")
target_compile_options(scheme_dump PRIVATE -g -O1 ${UI_WARNINGS} -Wpedantic ${UI_SANITIZE})
target_link_options(scheme_dump PRIVATE ${UI_SANITIZE})
target_link_libraries(scheme_dump PRIVATE fw89_text)
add_test(NAME ui.scheme COMMAND "${FW89_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/test_scheme.py"
	$<TARGET_FILE:scheme_dump>)
add_test(NAME ui.theme_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/ui/theme_check.py")

add_executable(test_alarm_time test_alarm_time.c)
set_target_properties(test_alarm_time PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_alarm_time PRIVATE "${FW89_ROOT}/ui/sdk" "${FW89_ROOT}/sdk/include")
target_compile_options(test_alarm_time PRIVATE -g -O1 ${UI_WARNINGS} -Wpedantic ${UI_SANITIZE})
target_link_options(test_alarm_time PRIVATE ${UI_SANITIZE})
add_test(NAME ui.test_alarm_time COMMAND test_alarm_time)
add_executable(test_reminder_time test_reminder_time.c)
set_target_properties(test_reminder_time PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_reminder_time PRIVATE "${FW89_ROOT}/ui/sdk" "${FW89_ROOT}/sdk/include")
target_compile_options(test_reminder_time PRIVATE -g -O1 ${UI_WARNINGS} -Wpedantic ${UI_SANITIZE})
target_link_options(test_reminder_time PRIVATE ${UI_SANITIZE})
add_test(NAME ui.test_reminder_time COMMAND test_reminder_time)

add_executable(test_lock test_lock.c "${FW89_ROOT}/ui/appmgr/lock.c")
set_target_properties(test_lock PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_lock PRIVATE "${FW89_ROOT}/ui/include" "${FW89_ROOT}/sdk/include")
target_compile_options(test_lock PRIVATE -g -O1 ${UI_WARNINGS} -Wpedantic ${UI_SANITIZE})
target_link_options(test_lock PRIVATE ${UI_SANITIZE})
add_test(NAME ui.test_lock COMMAND test_lock)

add_executable(test_update_retry test_update_retry.c)
set_target_properties(test_update_retry PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_options(test_update_retry PRIVATE -g -O1 ${UI_WARNINGS} -Wpedantic ${UI_SANITIZE})
target_link_options(test_update_retry PRIVATE ${UI_SANITIZE})
add_test(NAME ui.test_update_retry COMMAND test_update_retry)

add_executable(test_multitap test_multitap.c "${FW89_ROOT}/ui/textinput/multitap.c")
set_target_properties(test_multitap PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_multitap PRIVATE "${FW89_ROOT}/ui/include")
target_compile_options(test_multitap PRIVATE -g -O1 ${UI_WARNINGS} -Wpedantic ${UI_SANITIZE})
target_link_options(test_multitap PRIVATE ${UI_SANITIZE})
target_link_libraries(test_multitap PRIVATE fw89_text)
add_test(NAME ui.test_multitap COMMAND test_multitap)

add_executable(test_text_ap test_text_ap.c)
set_target_properties(test_text_ap PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_options(test_text_ap PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
target_link_options(test_text_ap PRIVATE ${UI_SANITIZE})
target_link_libraries(test_text_ap PRIVATE ui_host_lvgl)
add_test(NAME ui.test_text_ap COMMAND test_text_ap)

add_executable(test_long_word test_long_word.c)
set_target_properties(test_long_word PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_long_word PRIVATE "${FW89_ROOT}/third_party/lvgl/src")
target_compile_options(test_long_word PRIVATE -g -O1 -w ${UI_SANITIZE})
target_link_options(test_long_word PRIVATE ${UI_SANITIZE})
target_link_libraries(test_long_word PRIVATE ui_host_lvgl)
add_test(NAME ui.test_long_word COMMAND test_long_word)

add_executable(test_erase_eta test_erase_eta.c "${FW89_ROOT}/ui/port/erase_eta.c")
set_target_properties(test_erase_eta PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_erase_eta PRIVATE "${FW89_ROOT}/ui/port")
target_compile_options(test_erase_eta PRIVATE -g -O1 ${UI_WARNINGS} -Wpedantic ${UI_SANITIZE})
target_link_options(test_erase_eta PRIVATE ${UI_SANITIZE})
add_test(NAME ui.test_erase_eta COMMAND test_erase_eta)

# The storage questions of the installed images, with scripted keys and events.
foreach(which test_storage_question test_storage_question_sgold)
add_executable(${which} test_storage_question.c "${FW89_ROOT}/ui/port/sgold_format.c"
	"${FW89_ROOT}/ui/port/erase_eta.c" "${CMAKE_CURRENT_BINARY_DIR}/gen-el71/ui_tokens.h")
set_target_properties(${which} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
get_target_property(dirs ui_host_el71 INCLUDE_DIRECTORIES)
target_include_directories(${which} PRIVATE "${FW89_ROOT}/ui/port" ${dirs})
target_compile_definitions(${which} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE
	FW89_ERASE_DRIVES)
target_compile_options(${which} PRIVATE -g -O1 -UNDEBUG ${UI_WARNINGS} ${UI_SANITIZE})
# LVGL's default font is in the assets, which come before it.
target_link_options(${which} PRIVATE ${UI_SANITIZE} -Wl,-u,ui_font_body
	-Wl,--wrap=bus_call,--wrap=bus_send)
target_link_libraries(${which} PRIVATE ui_host_assets_el71 ui_host_lvgl fw89_bus
	Threads::Threads)
endforeach()
target_compile_definitions(test_storage_question_sgold PRIVATE FW89_SGOLD_FULL)
add_test(NAME ui.test_storage_question_sgold COMMAND test_storage_question_sgold)
add_test(NAME ui.test_storage_question COMMAND test_storage_question)
add_test(NAME ui.test_storage_unopened COMMAND test_storage_question unopened)
add_test(NAME ui.test_storage_readonly COMMAND test_storage_question readonly)
add_test(NAME ui.test_storage_readonly_no_slot COMMAND test_storage_question readonly no-slot)
set_tests_properties(ui.test_storage_question ui.test_storage_question_sgold ui.test_storage_unopened ui.test_storage_readonly ui.test_storage_readonly_no_slot PROPERTIES TIMEOUT 30 ENVIRONMENT
	"ASAN_OPTIONS=detect_leaks=0")

add_test(NAME ui.strings_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/i18n/gen_strings.py" --check)
add_test(NAME ui.string_buffers_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/i18n/check_buffers.py")
add_test(NAME ui.icons_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/ui/gen_icons.py" --check)
add_test(NAME ui.large_icons_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/ui/large_icons.py" --check)
add_test(NAME ui.test_large_icons COMMAND "${FW89_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/test_large_icons.py")
add_test(NAME ui.pixel_icons_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/ui/gen_pixel_icons.py" --check)
add_test(NAME ui.app_icons_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/ui/gen_app_icons.py" --check)
add_test(NAME ui.icon_packs_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/ui/icon_packs.py" --check)
add_test(NAME ui.glyphs_check COMMAND "${FW89_PYTHON}" "${FW89_ROOT}/tools/fonts/check_glyphs.py")

add_executable(test_camera_photo test_camera_photo.c "${FW89_ROOT}/apps/camera/photo.c")
target_include_directories(test_camera_photo PRIVATE "${FW89_ROOT}/apps/camera"
	"${FW89_ROOT}/sdk/include")
target_compile_definitions(test_camera_photo PRIVATE time=camera_test_time)
target_compile_options(test_camera_photo PRIVATE ${UI_WARNINGS} -UNDEBUG ${UI_SANITIZE})
target_link_options(test_camera_photo PRIVATE ${UI_SANITIZE})
add_test(NAME ui.camera_photo COMMAND test_camera_photo)

add_executable(test_t9 test_t9.c "${FW89_ROOT}/ui/textinput/t9.c"
	"${FW89_ROOT}/ui/textinput/t9word.c"
	"${FW89_ROOT}/ui/textinput/multitap.c")
add_dependencies(test_t9 ui_host_assets_el71)
set_target_properties(test_t9 PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_t9 PRIVATE "${FW89_ROOT}/ui/include" "${FW89_ROOT}/sdk/include"
	"${FW89_ROOT}/platform/include" "${CMAKE_CURRENT_BINARY_DIR}/gen-el71")
target_compile_definitions(test_t9 PRIVATE T9_DIR="t9-test")
target_compile_options(test_t9 PRIVATE -g -O1 -UNDEBUG ${UI_WARNINGS} ${UI_SANITIZE})
target_link_options(test_t9 PRIVATE ${UI_SANITIZE})
target_link_libraries(test_t9 PRIVATE fw89_text fw89_safefile)
add_test(NAME ui.test_t9 COMMAND test_t9)

add_executable(test_t9_packages test_t9_packages.c "${FW89_ROOT}/ui/textinput/t9.c")
add_dependencies(test_t9_packages ui_host_assets_el71)
set_target_properties(test_t9_packages PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_t9_packages PRIVATE "${FW89_ROOT}/ui/include" "${FW89_ROOT}/sdk/include"
	"${FW89_ROOT}/ui/textinput" "${FW89_ROOT}/platform/include" "${CMAKE_CURRENT_BINARY_DIR}/gen-el71")
target_compile_definitions(test_t9_packages PRIVATE FW89_T9_PACKAGES T9_DIR="t9-packages-test")
target_compile_options(test_t9_packages PRIVATE -g -O1 -UNDEBUG ${UI_WARNINGS} ${UI_SANITIZE})
target_link_options(test_t9_packages PRIVATE ${UI_SANITIZE})
target_link_libraries(test_t9_packages PRIVATE fw89_text fw89_safefile Threads::Threads)
add_test(NAME ui.test_t9_packages COMMAND test_t9_packages)

add_executable(test_call_log test_call_log.c "${FW89_ROOT}/ui/sdk/call_log.c" "${FW89_ROOT}/sdk/src/fs.c")
set_target_properties(test_call_log PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_call_log PRIVATE "${FW89_ROOT}/sdk/include" "${FW89_ROOT}/sdk/src"
	"${FW89_ROOT}/platform/include")
target_compile_definitions(test_call_log PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_link_libraries(test_call_log PRIVATE fw89_safefile fw89_path fw89_text)
target_compile_options(test_call_log PRIVATE -g -O1 -UNDEBUG ${UI_WARNINGS} ${UI_SANITIZE})
target_link_options(test_call_log PRIVATE ${UI_SANITIZE})
add_test(NAME ui.test_call_log COMMAND test_call_log "${CMAKE_CURRENT_BINARY_DIR}/call-log-work")

add_executable(test_target test_target.c "${FW89_ROOT}/ui/sdk/speed.c"
	"${FW89_ROOT}/ui/sdk/menu_store.c" "${FW89_ROOT}/ui/sdk/target_file.c" "${FW89_ROOT}/sdk/src/fs.c"
	"${FW89_ROOT}/sdk/src/port.c")
set_target_properties(test_target PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(test_target PRIVATE "${FW89_ROOT}/ui/sdk" "${FW89_ROOT}/sdk/include"
	"${FW89_ROOT}/sdk/src" "${FW89_ROOT}/platform/include")
target_compile_definitions(test_target PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_link_libraries(test_target PRIVATE fw89_path fw89_safefile)
target_compile_options(test_target PRIVATE -g -O1 ${UI_WARNINGS} ${UI_SANITIZE})
target_link_options(test_target PRIVATE ${UI_SANITIZE})
add_test(NAME ui.test_target COMMAND test_target "${CMAKE_CURRENT_BINARY_DIR}/target-test")

add_executable(test_history test_history.c "${FW89_ROOT}/ui/sdk/history.c")
target_include_directories(test_history PRIVATE "${FW89_ROOT}/ui/sdk" "${FW89_ROOT}/sdk/include")
target_link_libraries(test_history PRIVATE fw89_safefile)
target_compile_options(test_history PRIVATE ${UI_WARNINGS} ${UI_SANITIZE})
target_link_options(test_history PRIVATE ${UI_SANITIZE})
add_test(NAME ui.test_history COMMAND test_history)

# The icon packs' reader (ui/theme/icon_pack.c).
add_executable(icon_pack_dump icon_pack_dump.c
	"${FW89_ROOT}/ui/theme/icon_pack.c")
set_target_properties(icon_pack_dump PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(icon_pack_dump PRIVATE "${FW89_ROOT}/ui/include" "${FW89_ROOT}/sdk/include")
target_compile_definitions(icon_pack_dump PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_compile_options(icon_pack_dump PRIVATE -g -O1 ${UI_WARNINGS} -Wpedantic ${UI_SANITIZE})
target_link_options(icon_pack_dump PRIVATE ${UI_SANITIZE})
target_sources(icon_pack_dump PRIVATE "${FW89_ROOT}/sdk/src/inflate.c")
target_link_libraries(icon_pack_dump PRIVATE ui_host_png fw89_text fw89_miniz)
add_test(NAME ui.icon_pack COMMAND "${FW89_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/test_icon_pack.py"
	$<TARGET_FILE:icon_pack_dump> "${CMAKE_CURRENT_BINARY_DIR}/icon-rom-el71"
	"${CMAKE_CURRENT_BINARY_DIR}/icon-rom-s75")

add_executable(test_clock test_clock.c "${FW89_ROOT}/ui/sdk/sntp.c")
target_include_directories(test_clock PRIVATE "${FW89_ROOT}/ui/sdk" "${FW89_ROOT}/ui/include"
	"${FW89_ROOT}/sdk/include" "${FW89_ROOT}/sdk/src" "${FW89_ROOT}/lib/bus/include"
	"${FW89_ROOT}/services/telephony/include")
target_compile_definitions(test_clock PRIVATE _GNU_SOURCE)
target_compile_options(test_clock PRIVATE ${UI_WARNINGS} ${UI_SANITIZE})
target_link_options(test_clock PRIVATE ${UI_SANITIZE})
target_link_libraries(test_clock PRIVATE fw89_zones Threads::Threads)
add_test(NAME ui.test_clock COMMAND test_clock)
add_executable(test_profile_clock test_profile_clock.c "${CMAKE_CURRENT_BINARY_DIR}/gen-el71/ui_tokens.h")
get_target_property(dirs ui_host_el71 INCLUDE_DIRECTORIES)
target_include_directories(test_profile_clock PRIVATE "${FW89_ROOT}/lib/zones/include" "${CMAKE_CURRENT_BINARY_DIR}/test-clock" "${FW89_ROOT}/ui/sdk"
	"${FW89_ROOT}/lib/bus/include" ${dirs})
target_compile_definitions(test_profile_clock PRIVATE _GNU_SOURCE)
target_compile_options(test_profile_clock PRIVATE ${UI_WARNINGS} -ffunction-sections -fdata-sections)
# Ringing itself is not there.
target_link_options(test_profile_clock PRIVATE -Wl,--gc-sections -Wl,--unresolved-symbols=ignore-all)
target_link_libraries(test_profile_clock PRIVATE ui_host_assets_el71 ui_host_lvgl Threads::Threads)
add_test(NAME ui.test_profile_clock COMMAND test_profile_clock)
get_target_property(incs ui_host_el71 INCLUDE_DIRECTORIES)
get_target_property(libs ui_host_el71 LINK_LIBRARIES)
add_executable(test_stock_clock test_stock_clock.c "${FW89_ROOT}/ui/sdk/stock_clock.c")
target_include_directories(test_stock_clock PRIVATE "${FW89_ROOT}/ui/sdk" "${FW89_ROOT}/ui/include"
	"${FW89_ROOT}/sdk/include")
target_compile_definitions(test_stock_clock PRIVATE _GNU_SOURCE)
target_compile_options(test_stock_clock PRIVATE ${UI_WARNINGS} ${UI_SANITIZE})
target_link_options(test_stock_clock PRIVATE ${UI_SANITIZE})
target_link_libraries(test_stock_clock PRIVATE fw89_zones)
add_test(NAME ui.test_stock_clock COMMAND test_stock_clock)
foreach(t test_alarm_restart test_time_set test_idle test_cpu_trial)
	add_executable(${t} ${t}.c "${CMAKE_CURRENT_BINARY_DIR}/gen-el71/ui_tokens.h")
	target_include_directories(${t} PRIVATE "${FW89_ROOT}/ui/sdk" ${incs})
	add_dependencies(${t} fw89_build_info_el71)
	target_compile_definitions(${t} PRIVATE _GNU_SOURCE)
	target_compile_options(${t} PRIVATE ${UI_WARNINGS} ${UI_SANITIZE} -ffunction-sections -fdata-sections)
	target_link_options(${t} PRIVATE ${UI_SANITIZE} -Wl,--gc-sections -Wl,--unresolved-symbols=ignore-all)
	target_link_libraries(${t} PRIVATE ${libs} Threads::Threads)
	add_test(NAME ui.${t} COMMAND ${t})
endforeach()
target_sources(test_time_set PRIVATE "${FW89_ROOT}/platform/rtc/rtc_time.c"
	"${FW89_ROOT}/ui/sdk/file_zone.c")
target_include_directories(test_time_set PRIVATE "${FW89_ROOT}/hal/include")
target_include_directories(test_idle PRIVATE "${FW89_ROOT}/hal/include")
target_compile_definitions(test_cpu_trial PRIVATE FW89_SGOLD_FULL)
target_include_directories(test_cpu_trial PRIVATE "${FW89_ROOT}/hal/include")
