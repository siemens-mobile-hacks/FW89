# SPDX-License-Identifier: MIT
foreach(test test_screen test_audio test_audio_scripts test_continuity test_bt_air test_bt_peer test_video_audio test_playback_report
		test_fw_scan test_route_script test_route_select
		test_check_includes test_haltest test_ramboot test_sleep_code test_s75_usb test_licenses test_phone_view
		test_sgold_package test_sgold_update_trace test_sgold_start test_stock_sgold_camera test_sgold_camera_compare test_stock_resources test_dsp_bundle test_bt_script test_stock_hwid test_stock_flash
		test_emu_variants test_stock_light test_stock_poweroff test_stock_turnoff test_stock_bootsvc test_stock_volumes
		test_vibra test_vibra_patterns test_stock_card test_stock_keypad test_stock_battery test_stock_charging test_charge_compare
		test_stock_restart test_stock_sgold_sleep test_restart_compare test_stock_accessory
		test_stock_display test_stock_dsp_stream test_stock_measure test_stock_microphone test_stock_panel test_stock_panel_rest test_sgold_panel_lists test_stock_speaker test_stock_volume
		test_hardware_kit test_publish test_docker_kit test_incremental test_build_stamp test_sgold_mmc_trace test_elfload test_appstore test_sgold_routes test_sgold_l1_trace
		test_apps_image test_worktree_prune test_imei_cipher test_check_sh test_upd89
		test_image_files test_ff_find test_setup_gsmnet test_slots test_layout)
	add_test(NAME tools.${test}
		COMMAND "${FW89_PYTHON}" -B -m unittest -v ${test}
		WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
endforeach()
# A run that compared nothing must not count as passed.
set_tests_properties(tools.test_charge_compare tools.test_restart_compare tools.test_sgold_camera_compare PROPERTIES SKIP_REGULAR_EXPRESSION "nothing was compared")
set_tests_properties(tools.test_sgold_panel_lists PROPERTIES
	ENVIRONMENT "FW89_PANEL_LISTS=$<TARGET_FILE:test_sgold_panel_lists>")
foreach(test test_gsmnet test_hostnet)
	add_test(NAME tools.${test} COMMAND "${FW89_PYTHON}" -B -m unittest -v ${test}
		WORKING_DIRECTORY "${SIEGSM}/test/host/tools")
endforeach()
