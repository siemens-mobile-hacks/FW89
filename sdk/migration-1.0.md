<!-- SPDX-License-Identifier: MIT -->
# Moving to FW89 SDK 1.0

Build your app and its libraries with the same 1.x SDK. Start with a clean output
directory. Use `fw89pkg.py check` on each rebuilt package and `fw89pkg.py info` to
inspect the imports. A pre-1.0 binary cannot be made compatible by editing its manifest.

## Changes to review by hand

- **Files**. Pass inputs before outputs. In particular, call
  `fw89_archive_inflate(input, input_size, output, capacity)`. Read records through
  the recovery-aware file API. Keep a version and explicit lengths in persistent data.
- **Settings**. Read values through output pointers and check the status before use.
  A stored zero is a value. Handle missing keys separately.
- **Alarms and messages**. Save an alarm with ID zero to create it. Keep the returned
  ID for edits and deletion. A list index can change between calls. Use the SMS ID
  for actions on a selected message. Refresh the list when a lookup reports deletion.
- **Screens and work**. Treat a rebuilt screen as a new set of elements. Do not
  use a stale timer or screen pointer as an app ID. Move blocking work into a job
  with a release callback that remains safe after the app closes.
- **Time**. Next alarm and reminder reads return Unix seconds. Check for
  `-ENOENT` before formatting. Subscribe to clock and schedule changes to refresh.
- **Packages**. Use the public SDK archive for third-party builds. Firmware-only
  calls are excluded from this interface. Check package flags and rebuild the
  dependency chain before testing installation or rollback.

## 0.106 function index

The table covers the old exports and inline helpers. “Internal” indicates a firmware
operation. A blank replacement means there is no direct public equivalent.
Check the 1.0 headers for types, ownership and return values even where a name stays.

| 0.106 | Change | 1.0 public entry points |
| --- | --- | --- |
| `fw89_alarm_auto_snooze` | Merge | `fw89_alarm_get_options` |
| `fw89_alarm_auto_snooze_set` | Merge | `fw89_alarm_set_options` |
| `fw89_alarm_next` | Change | `fw89_alarm_get_next` |
| `fw89_alarm_options_get` | Change | `fw89_alarm_get_options` |
| `fw89_alarm_options_set` | Change | `fw89_alarm_set_options` |
| `fw89_alarm_ring` | Rename | `fw89_alarm_ring_now` |
| `fw89_alarms_get` | Change | `fw89_alarm_list` |
| `fw89_alarms_set` | Change | `fw89_alarm_save`, `fw89_alarm_delete` |
| `fw89_api_version` | Change | `fw89_sdk_version` |
| `fw89_app_at` | Remove |  |
| `fw89_app_close` | Keep | `fw89_app_close` |
| `fw89_app_count` | Remove |  |
| `fw89_app_data` | Keep | `fw89_app_data` |
| `fw89_app_def` | Internal |  |
| `fw89_app_keep_running` | Rename | `fw89_app_set_keep_running` |
| `fw89_app_keep_screen_on` | Change | `fw89_app_set_keep_screen_on` |
| `fw89_app_running` | Rename | `fw89_app_is_running` |
| `fw89_app_set_data` | Keep | `fw89_app_set_data` |
| `fw89_app_set_label` | Rename | `fw89_app_set_switcher_name` |
| `fw89_app_start` | Keep | `fw89_app_start` |
| `fw89_app_start_file` | Internal |  |
| `fw89_app_vibrate` | Change | `fw89_app_vibrate`, `fw89_app_vibrate_like_midlet`, `fw89_app_stop_vibrating` |
| `fw89_archive_read` | Change | `fw89_archive_list`, `fw89_archive_extract` |
| `fw89_archive_zip` | Change | `fw89_archive_create_zip` |
| `fw89_audio_beep` | Change | `fw89_audio_play_system_sound` |
| `fw89_audio_capture_dropped` | Rename | `fw89_microphone_lost_blocks` |
| `fw89_audio_capture_read` | Change | `fw89_microphone_read` |
| `fw89_audio_capture_start` | Rename | `fw89_microphone_start` |
| `fw89_audio_capture_stop` | Rename | `fw89_microphone_stop` |
| `fw89_audio_open` | Change | `fw89_audio_play_file` |
| `fw89_audio_pause` | Keep | `fw89_audio_pause` |
| `fw89_audio_play` | Rename | `fw89_audio_resume` |
| `fw89_audio_seek` | Keep | `fw89_audio_seek` |
| `fw89_audio_set_eq` | Rename | `fw89_audio_set_equalizer` |
| `fw89_audio_set_volume` | Keep | `fw89_audio_set_volume` |
| `fw89_audio_state` | Rename | `fw89_audio_query_playback` |
| `fw89_audio_state_cached` | Rename | `fw89_audio_get_playback` |
| `fw89_audio_stop` | Keep | `fw89_audio_stop` |
| `fw89_audio_tone` | Rename | `fw89_audio_play_tone` |
| `fw89_audio_volume` | Keep | `fw89_audio_volume` |
| `fw89_bluetooth_bond` | Internal |  |
| `fw89_bluetooth_bonds` | Change | `fw89_bluetooth_get_paired_devices` |
| `fw89_bluetooth_connect` | Remove |  |
| `fw89_bluetooth_details` | Change | `fw89_bluetooth_get_connection` |
| `fw89_bluetooth_devices` | Change | `fw89_bluetooth_get_found_devices` |
| `fw89_bluetooth_disconnect` | Keep | `fw89_bluetooth_disconnect` |
| `fw89_bluetooth_discover` | Merge | `fw89_bluetooth_start_search` |
| `fw89_bluetooth_enable` | Internal |  |
| `fw89_bluetooth_find_profiles` | Remove |  |
| `fw89_bluetooth_gamepad` | Rename | `fw89_bluetooth_send_gamepad_state` |
| `fw89_bluetooth_local` | Change | `fw89_bluetooth_get_name`, `fw89_bluetooth_is_visible` |
| `fw89_bluetooth_mode` | Change | `fw89_bluetooth_find_paired_device` |
| `fw89_bluetooth_options` | Change | `fw89_bluetooth_find_paired_device` |
| `fw89_bluetooth_preferences` | Change | `fw89_bluetooth_find_paired_device` |
| `fw89_bluetooth_profile` | Remove |  |
| `fw89_bluetooth_search` | Rename | `fw89_bluetooth_start_search` |
| `fw89_bluetooth_send` | Merge | `fw89_bluetooth_send_file` |
| `fw89_bluetooth_share` | Remove |  |
| `fw89_bluetooth_speed` | Internal |  |
| `fw89_bluetooth_ssh` | Remove |  |
| `fw89_bluetooth_ssh_control` | Internal |  |
| `fw89_bluetooth_start` | Change | `fw89_bluetooth_start_service`, `fw89_bluetooth_send_file` |
| `fw89_bluetooth_status` | Change | `fw89_bluetooth_get_status` |
| `fw89_bluetooth_stop_search` | Keep | `fw89_bluetooth_stop_search` |
| `fw89_bluetooth_supported` | Rename | `fw89_bluetooth_is_supported` |
| `fw89_bluetooth_transfer` | Change | `fw89_bluetooth_transfer_percent`, `fw89_bluetooth_cancel_transfer` |
| `fw89_broadcast_read` | Internal |  |
| `fw89_broadcast_subscribe` | Internal |  |
| `fw89_broadcast_topics` | Internal |  |
| `fw89_build_commit` | Keep | `fw89_build_commit` |
| `fw89_build_date` | Keep | `fw89_build_date` |
| `fw89_build_version` | Keep | `fw89_build_version` |
| `fw89_call_get` | Change | `fw89_call_get_status` |
| `fw89_cell_get` | Change | `fw89_cell_get` |
| `fw89_cell_line` | Remove |  |
| `fw89_cell_rows` | Remove |  |
| `fw89_code_sync` | Rename | `fw89_instruction_cache_sync` |
| `fw89_collate` | Rename | `fw89_name_compare` |
| `fw89_console_at` | Internal |  |
| `fw89_contact_birthday` | Merge | `fw89_contact_get` |
| `fw89_contact_born` | Rename | `fw89_contact_search_by_birthday` |
| `fw89_contact_count` | Keep | `fw89_contact_count` |
| `fw89_contact_delete` | Keep | `fw89_contact_delete` |
| `fw89_contact_export` | Internal |  |
| `fw89_contact_find` | Change | `fw89_contact_find_by_number` |
| `fw89_contact_generation` | Keep | `fw89_contact_generation` |
| `fw89_contact_get` | Change | `fw89_contact_get` |
| `fw89_contact_import_cancel` | Internal |  |
| `fw89_contact_import_start` | Internal |  |
| `fw89_contact_import_step` | Internal |  |
| `fw89_contact_pick` | Rename | `fw89_contact_picker_push` |
| `fw89_contact_save` | Change | `fw89_contact_save` |
| `fw89_contact_save_birthday` | Merge | `fw89_contact_save` |
| `fw89_contact_search` | Keep | `fw89_contact_search` |
| `fw89_contact_set_aside` | Internal |  |
| `fw89_copy_text` | Rename | `fw89_clipboard_set_text` |
| `fw89_countdown` | Internal |  |
| `fw89_device_chip` | Keep | `fw89_device_chip` |
| `fw89_device_hardware_id` | Keep | `fw89_device_hardware_id` |
| `fw89_device_imei` | Internal |  |
| `fw89_device_imei_source` | Internal |  |
| `fw89_device_model` | Keep | `fw89_device_model` |
| `fw89_device_slider` | Rename | `fw89_device_has_slider` |
| `fw89_dial` | Change | `fw89_call_dial` |
| `fw89_dialog_show` | Keep | `fw89_dialog_show` |
| `fw89_editor_push` | Change | `fw89_editor_push` |
| `fw89_editor_text` | Rename | `fw89_editor_get_text` |
| `fw89_el_bar` | Rename | `fw89_panel_add_progress_bar` |
| `fw89_el_box` | Rename | `fw89_panel_add_box` |
| `fw89_el_icon` | Rename | `fw89_panel_add_icon` |
| `fw89_el_image` | Rename | `fw89_panel_add_image` |
| `fw89_el_place` | Rename | `fw89_element_place_at` |
| `fw89_el_refresh` | Rename | `fw89_element_redraw_image` |
| `fw89_el_refresh_area` | Rename | `fw89_element_redraw_image_part` |
| `fw89_el_set_color` | Rename | `fw89_element_set_color` |
| `fw89_el_set_hidden` | Rename | `fw89_element_set_hidden` |
| `fw89_el_set_icon` | Rename | `fw89_element_set_icon` |
| `fw89_el_set_lines` | Rename | `fw89_element_set_max_lines` |
| `fw89_el_set_text` | Rename | `fw89_element_set_text` |
| `fw89_el_set_value` | Rename | `fw89_element_set_progress` |
| `fw89_el_set_width` | Rename | `fw89_element_set_width` |
| `fw89_el_text` | Rename | `fw89_panel_add_text` |
| `fw89_empty` | Rename | `fw89_screen_set_empty_message` |
| `fw89_error` | Rename | `fw89_error_show` |
| `fw89_exit_log` | Internal |  |
| `fw89_exit_log_read` | Internal |  |
| `fw89_fdn_count` | Internal |  |
| `fw89_fdn_get` | Internal |  |
| `fw89_fdn_switch` | Internal |  |
| `fw89_fdn_write` | Internal |  |
| `fw89_file_kind` | Rename | `fw89_file_get_kind` |
| `fw89_file_pick` | Change | `fw89_file_picker_push` |
| `fw89_folder_display` | Change | `fw89_format_path` |
| `fw89_folder_pick` | Rename | `fw89_folder_picker_push` |
| `fw89_format_clock` | Change | `fw89_format_current_time` |
| `fw89_format_date` | Change | `fw89_format_current_date` |
| `fw89_format_size` | Change | `fw89_format_file_size` |
| `fw89_format_when` | Change | `fw89_format_date_time`, `fw89_format_date_time_short` |
| `fw89_fs_abort` | Rename | `fw89_file_update_cancel` |
| `fw89_fs_app_path` | Change | `fw89_app_get_path` (SDK 1.1), without the app ID |
| `fw89_fs_begin` | Change | `fw89_file_update_begin` |
| `fw89_fs_commit` | Rename | `fw89_file_update_commit` |
| `fw89_fs_open` | Change | `fw89_file_open_read` |
| `fw89_fs_replace` | Rename | `fw89_file_replace` |
| `fw89_fs_space` | Change | `fw89_drive_get_space` |
| `fw89_fs_write` | Rename | `fw89_file_update_write` |
| `fw89_has_card_slot` | Rename | `fw89_device_has_card_slot` |
| `fw89_hud` | Internal |  |
| `fw89_ima_encode` | Remove |  |
| `fw89_inflate` | Change | `fw89_archive_inflate` |
| `fw89_interrupted_drives` | Internal |  |
| `fw89_java_frame_el` | Internal |  |
| `fw89_java_frame_show` | Internal |  |
| `fw89_java_frame_size` | Internal |  |
| `fw89_java_key` | Internal |  |
| `fw89_java_options_get` | Internal |  |
| `fw89_java_options_set` | Internal |  |
| `fw89_java_output` | Internal |  |
| `fw89_java_run` | Internal |  |
| `fw89_java_run_midlet` | Internal |  |
| `fw89_java_shown` | Internal |  |
| `fw89_java_status` | Internal |  |
| `fw89_java_stop` | Internal |  |
| `fw89_key_digit` | Keep | `fw89_key_digit` |
| `fw89_key_game` | Rename | `fw89_key_game_action` |
| `fw89_lang` | Rename | `fw89_language_current_code` |
| `fw89_list` | Change | `fw89_screen_set_list` |
| `fw89_list_digits` | Change | `fw89_list_enable_digit_shortcuts` |
| `fw89_list_focus` | Rename | `fw89_list_focused_row` |
| `fw89_list_follow` | Rename | `fw89_list_keep_focus_on_row` |
| `fw89_list_path` | Rename | `fw89_list_set_path_line` |
| `fw89_list_refresh` | Rename | `fw89_list_refresh_visible_rows` |
| `fw89_list_set_focus` | Rename | `fw89_list_set_focused_row` |
| `fw89_local_time` | Rename | `fw89_local_time_from_unix` |
| `fw89_media_clear` | Rename | `fw89_media_queue_clear` |
| `fw89_media_count` | Rename | `fw89_media_view_count` |
| `fw89_media_cover` | Change | `fw89_media_get_cover` |
| `fw89_media_dequeue` | Rename | `fw89_media_queue_remove` |
| `fw89_media_enqueue` | Change | `fw89_media_queue_add_song` |
| `fw89_media_enqueue_view` | Change | `fw89_media_queue_add_view` |
| `fw89_media_find` | Remove |  |
| `fw89_media_format_name` | Keep | `fw89_media_format_name` |
| `fw89_media_group` | Rename | `fw89_media_get_group` |
| `fw89_media_ids` | Rename | `fw89_media_view_get_ids` |
| `fw89_media_jump` | Rename | `fw89_media_queue_play` |
| `fw89_media_next` | Rename | `fw89_media_skip_to_next_song` |
| `fw89_media_now` | Rename | `fw89_media_query_now_playing` |
| `fw89_media_now_cached` | Rename | `fw89_media_get_now_playing` |
| `fw89_media_path` | Change | `fw89_media_get_song_path` |
| `fw89_media_play` | Rename | `fw89_media_play_view` |
| `fw89_media_play_file` | Keep | `fw89_media_play_file` |
| `fw89_media_play_pause` | Rename | `fw89_media_toggle_playback` |
| `fw89_media_prev` | Rename | `fw89_media_skip_to_previous_song` |
| `fw89_media_rescan` | Keep | `fw89_media_rescan` |
| `fw89_media_set_repeat` | Keep | `fw89_media_set_repeat` |
| `fw89_media_set_shuffle` | Keep | `fw89_media_set_shuffle` |
| `fw89_media_song` | Rename | `fw89_media_get_song` |
| `fw89_media_song_at` | Rename | `fw89_media_find_song_by_path` |
| `fw89_media_status` | Rename | `fw89_media_get_library_status` |
| `fw89_module_kind` | Internal |  |
| `fw89_ms` | Rename | `fw89_uptime_ms` |
| `fw89_name_push` | Merge | `fw89_editor_push` |
| `fw89_name_units` | Rename | `fw89_file_name_utf16_units` |
| `fw89_network_name` | Change | `fw89_network_get_name`, `fw89_network_get_provider_name` |
| `fw89_now` | Rename | `fw89_clock_get` |
| `fw89_number_dialled` | Rename | `fw89_phone_number_dialed_length` |
| `fw89_number_push` | Merge | `fw89_editor_push` |
| `fw89_open_file` | Rename | `fw89_file_open_in_app` |
| `fw89_panel` | Rename | `fw89_screen_set_panel` |
| `fw89_panel_area` | Rename | `fw89_panel_get_inner_size` |
| `fw89_path_ext` | Rename | `fw89_path_extension` |
| `fw89_path_join` | Change | `fw89_path_join` |
| `fw89_path_name` | Rename | `fw89_path_file_name` |
| `fw89_path_parent_len` | Rename | `fw89_path_parent_length` |
| `fw89_path_within` | Rename | `fw89_path_is_within` |
| `fw89_pcm_close` | Change | `fw89_audio_stream_finish`, `fw89_audio_stream_close` |
| `fw89_pcm_open` | Rename | `fw89_audio_stream_open` |
| `fw89_pcm_queued` | Rename | `fw89_audio_stream_queued_frames` |
| `fw89_pcm_room` | Rename | `fw89_audio_stream_writable_frames` |
| `fw89_pcm_write` | Change | `fw89_audio_stream_write`, `fw89_audio_stream_error` |
| `fw89_picture_close` | Keep | `fw89_picture_close` |
| `fw89_picture_format_name` | Keep | `fw89_picture_format_name` |
| `fw89_picture_name` | Merge | `fw89_file_get_kind` |
| `fw89_picture_next` | Rename | `fw89_picture_load_next_frame` |
| `fw89_picture_open` | Keep | `fw89_picture_open` |
| `fw89_picture_open_mem` | Rename | `fw89_picture_open_from_memory` |
| `fw89_picture_probe` | Rename | `fw89_picture_get_info` |
| `fw89_profile_current` | Rename | `fw89_sound_profile_current` |
| `fw89_profile_get` | Rename | `fw89_sound_profile_get` |
| `fw89_profile_left` | Rename | `fw89_sound_profile_minutes_left` |
| `fw89_profile_name` | Rename | `fw89_sound_profile_name` |
| `fw89_profile_set` | Internal |  |
| `fw89_profile_use` | Rename | `fw89_sound_profile_activate` |
| `fw89_program_poll` | Internal |  |
| `fw89_program_start` | Internal |  |
| `fw89_program_stop` | Internal |  |
| `fw89_progress_close` | Rename | `fw89_progress_dialog_close` |
| `fw89_progress_show` | Rename | `fw89_progress_dialog_show` |
| `fw89_progress_update` | Change | `fw89_progress_dialog_update` |
| `fw89_prose_push` | Merge | `fw89_editor_push` |
| `fw89_region_at` | Internal |  |
| `fw89_region_name` | Internal |  |
| `fw89_region_offset` | Internal |  |
| `fw89_reminders_set` | Internal |  |
| `fw89_restart` | Internal |  |
| `fw89_rgb` | Rename | `fw89_color_rgb565` |
| `fw89_rgb565` | Rename | `fw89_theme_color` |
| `fw89_ringtone_get` | Change | `fw89_ringtone_get` |
| `fw89_ringtone_name` | Change | `fw89_ringtone_get_name` |
| `fw89_ringtone_pick` | Internal |  |
| `fw89_ringtone_set` | Keep | `fw89_ringtone_set` |
| `fw89_ringtone_stop` | Rename | `fw89_ringtone_stop_preview` |
| `fw89_ringtone_try` | Rename | `fw89_ringtone_start_preview` |
| `fw89_same_name` | Rename | `fw89_name_equals` |
| `fw89_screen_above` | Change | `fw89_screen_replace_above`, `fw89_screen_pop_to` |
| `fw89_screen_app` | Keep | `fw89_screen_app` |
| `fw89_screen_ctx` | Rename | `fw89_screen_data` |
| `fw89_screen_first` | Change | `fw89_screen_replace_root` |
| `fw89_screen_pop` | Keep | `fw89_screen_pop` |
| `fw89_screen_push` | Keep | `fw89_screen_push` |
| `fw89_screen_rebuild` | Keep | `fw89_screen_rebuild` |
| `fw89_screen_style` | Change | `fw89_screen_set_layout`, `fw89_screen_set_wallpaper_visible`, `fw89_screen_set_status_bar_clock_visible` |
| `fw89_screenshot_folder` | Internal |  |
| `fw89_screenshot_folder_chosen` | Internal |  |
| `fw89_screenshot_folder_set` | Internal |  |
| `fw89_secret_push` | Merge | `fw89_editor_push` |
| `fw89_sender_get` | Rename | `fw89_bluetooth_source_get` |
| `fw89_sender_key` | Change | `fw89_bluetooth_source_control` |
| `fw89_settings_close` | Keep | `fw89_settings_close` |
| `fw89_settings_get_bool` | Change | `fw89_settings_get_bool` |
| `fw89_settings_get_int` | Change | `fw89_settings_get_int` |
| `fw89_settings_get_str` | Change | `fw89_settings_get_string` |
| `fw89_settings_open` | Change | `fw89_settings_open` |
| `fw89_settings_reset` | Keep | `fw89_settings_reset` |
| `fw89_settings_set_bool` | Keep | `fw89_settings_set_bool` |
| `fw89_settings_set_int` | Keep | `fw89_settings_set_int` |
| `fw89_settings_set_str` | Rename | `fw89_settings_set_string` |
| `fw89_sheet` | Change | `fw89_options_menu_show` |
| `fw89_sim_menu_close` | Internal |  |
| `fw89_sim_menu_done` | Internal |  |
| `fw89_sim_menu_label` | Internal |  |
| `fw89_sim_menu_open` | Internal |  |
| `fw89_sim_menu_select` | Internal |  |
| `fw89_sim_name` | Remove |  |
| `fw89_sms_delete` | Keep | `fw89_sms_delete` |
| `fw89_sms_flash` | Internal |  |
| `fw89_sms_get` | Change | `fw89_sms_get_by_id`, `fw89_sms_get_by_index` |
| `fw89_sms_held` | Internal |  |
| `fw89_sms_length` | Change | `fw89_sms_get_length` |
| `fw89_sms_named` | Merge | `fw89_sms_get_by_id` |
| `fw89_sms_parts` | Merge | `fw89_sms_get_length` |
| `fw89_sms_read` | Rename | `fw89_sms_mark_read` |
| `fw89_sms_send` | Merge | `fw89_sms_submit_parts` |
| `fw89_sms_sim_close` | Internal |  |
| `fw89_sms_sim_copy` | Internal |  |
| `fw89_sms_sim_next` | Internal |  |
| `fw89_sms_sim_poll` | Remove |  |
| `fw89_sms_sim_result` | Internal |  |
| `fw89_sms_sim_start` | Remove |  |
| `fw89_sms_submit` | Merge | `fw89_sms_submit_parts` |
| `fw89_sms_submit_report` | Change | `fw89_sms_submit_parts` |
| `fw89_sms_waiting` | Internal |  |
| `fw89_softkeys` | Rename | `fw89_screen_set_softkeys` |
| `fw89_status_get` | Change | `fw89_battery_percent`, `fw89_battery_is_charging`, `fw89_battery_millivolts`, `fw89_card_get_state`, `fw89_keypad_is_locked`, `fw89_network_get_registration`, `fw89_network_signal_bars`, `fw89_network_get_name`, `fw89_media_get_now_playing` |
| `fw89_subscribe` | Change | `fw89_event_subscribe` |
| `fw89_surface_blit` | Rename | `fw89_surface_draw_pixels` |
| `fw89_surface_fill` | Rename | `fw89_surface_fill_rectangle` |
| `fw89_surface_free` | Rename | `fw89_surface_destroy` |
| `fw89_surface_line` | Rename | `fw89_surface_draw_line` |
| `fw89_surface_new` | Rename | `fw89_surface_create` |
| `fw89_sys_get` | Rename | `fw89_system_setting_get` |
| `fw89_sys_reset` | Internal |  |
| `fw89_sys_set` | Internal |  |
| `fw89_system_log` | Internal |  |
| `fw89_t9_add` | Internal |  |
| `fw89_t9_delete` | Internal |  |
| `fw89_t9_learn_name` | Internal |  |
| `fw89_t9_word` | Internal |  |
| `fw89_telephony_answer` | Internal |  |
| `fw89_telephony_call_clear` | Internal |  |
| `fw89_telephony_dial` | Internal |  |
| `fw89_telephony_dtmf` | Internal |  |
| `fw89_telephony_hangup` | Internal |  |
| `fw89_telephony_hold` | Internal |  |
| `fw89_telephony_join` | Internal |  |
| `fw89_telephony_pin` | Internal |  |
| `fw89_telephony_radio` | Internal |  |
| `fw89_telephony_reject` | Internal |  |
| `fw89_telephony_retrieve` | Internal |  |
| `fw89_telephony_sim_code` | Internal |  |
| `fw89_telephony_sim_lock` | Internal |  |
| `fw89_telephony_transmit_get` | Remove |  |
| `fw89_telephony_transmit_set` | Remove |  |
| `fw89_telephony_unblock` | Internal |  |
| `fw89_term_clear` | Rename | `fw89_terminal_clear` |
| `fw89_term_command` | Internal |  |
| `fw89_term_line` | Change | `fw89_terminal_get_input` |
| `fw89_term_print` | Rename | `fw89_terminal_print` |
| `fw89_term_set_line` | Rename | `fw89_terminal_set_input` |
| `fw89_terminal` | Rename | `fw89_screen_set_terminal` |
| `fw89_text_glyph` | Rename | `fw89_text_get_glyph` |
| `fw89_text_line` | Rename | `fw89_text_line_height` |
| `fw89_text_lines` | Rename | `fw89_text_count_wrapped_lines` |
| `fw89_text_width` | Change | `fw89_text_width`, `fw89_text_part_width` |
| `fw89_textview` | Change | `fw89_screen_set_text_view` |
| `fw89_textview_dense` | Merge | `fw89_screen_set_text_view` |
| `fw89_textview_log` | Merge | `fw89_screen_set_text_view` |
| `fw89_textview_wrap` | Rename | `fw89_text_view_set_line_wrap` |
| `fw89_theme_apply` | Internal |  |
| `fw89_theme_lookup` | Remove |  |
| `fw89_theme_scheme_count` | Internal |  |
| `fw89_theme_scheme_id` | Internal |  |
| `fw89_theme_scheme_name` | Internal |  |
| `fw89_theme_selected` | Internal |  |
| `fw89_time_set` | Internal |  |
| `fw89_time_sync_result` | Internal |  |
| `fw89_time_sync_start` | Internal |  |
| `fw89_timer_start` | Change | `fw89_timer_start_once`, `fw89_timer_start_repeating` |
| `fw89_timer_stop` | Change | `fw89_timer_stop` |
| `fw89_title` | Rename | `fw89_screen_set_title` |
| `fw89_title_data` | Merge | `fw89_screen_set_title` |
| `fw89_title_pill` | Rename | `fw89_screen_set_title_badge` |
| `fw89_title_progress` | Rename | `fw89_screen_set_title_progress` |
| `fw89_tls_close` | Rename | `fw89_tls_destroy` |
| `fw89_tls_error` | Rename | `fw89_tls_get_error` |
| `fw89_tls_error_text` | Rename | `fw89_tls_get_error_text` |
| `fw89_tls_new` | Change | `fw89_tls_create` |
| `fw89_tls_open` | Rename | `fw89_tls_handshake` |
| `fw89_tls_random` | Rename | `fw89_random_fill` |
| `fw89_tls_read` | Keep | `fw89_tls_read` |
| `fw89_tls_received` | Rename | `fw89_tls_received_bytes` |
| `fw89_tls_trust` | Internal |  |
| `fw89_tls_write` | Keep | `fw89_tls_write` |
| `fw89_toast` | Rename | `fw89_toast_show` |
| `fw89_tr` | Change | `fw89_app_translate` |
| `fw89_trn` | Change | `fw89_app_translate_plural` |
| `fw89_ui_gap` | Rename | `fw89_theme_gap` |
| `fw89_ui_size` | Change | `fw89_display_width`, `fw89_display_height`, `fw89_theme_size` |
| `fw89_ui_square` | Rename | `fw89_display_is_square` |
| `fw89_unsubscribe` | Rename | `fw89_event_unsubscribe` |
| `fw89_ussd_cancel` | Internal |  |
| `fw89_ussd_get` | Internal |  |
| `fw89_ussd_reply` | Internal |  |
| `fw89_ussd_send` | Internal |  |
| `fw89_vibration_name` | Internal |  |
| `fw89_vibration_pick` | Internal |  |
| `fw89_video_can_smooth` | Rename | `fw89_video_can_reduce_size` |
| `fw89_video_close` | Keep | `fw89_video_close` |
| `fw89_video_decode_all` | Remove |  |
| `fw89_video_frame` | Change | `fw89_video_copy_frame` |
| `fw89_video_frame_direct` | Change | `fw89_video_show_frame` |
| `fw89_video_frame_rgb_direct` | Merge | `fw89_video_show_frame` |
| `fw89_video_info` | Rename | `fw89_video_get_info` |
| `fw89_video_name` | Merge | `fw89_file_get_kind` |
| `fw89_video_open` | Merge | `fw89_video_open` |
| `fw89_video_open_ex` | Rename | `fw89_video_open` |
| `fw89_video_over` | Rename | `fw89_video_set_text_overlay` |
| `fw89_video_pause` | Keep | `fw89_video_pause` |
| `fw89_video_play` | Keep | `fw89_video_play` |
| `fw89_video_position` | Rename | `fw89_video_position_ms` |
| `fw89_video_probe` | Change | `fw89_video_probe` |
| `fw89_video_seek` | Keep | `fw89_video_seek` |
| `fw89_video_sound_error` | Keep | `fw89_video_sound_error` |
| `fw89_video_state` | Rename | `fw89_video_get_state` |
| `fw89_video_stats` | Rename | `fw89_video_get_statistics` |
| `fw89_video_use_ffmpeg` | Remove |  |
| `fw89_video_view` | Change | `fw89_video_set_view` |
| `fw89_wallpaper_set` | Keep | `fw89_wallpaper_set` |
