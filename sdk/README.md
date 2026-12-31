<!-- SPDX-License-Identifier: MIT -->
# FW89 SDK v0.106

For a standalone app, start with [the project manifest](guide.md#project-manifest).
`tools/sdk/fw89pkg.py new myapp` creates a project and `tools/sdk/fw89pkg.py build myapp`
compiles, packages and verifies it.

The SDK is everything an app in `apps/` may use: the headers in `sdk/include/fw89` and POSIX.
The build rejects any other include from an app (`tools/check_includes.py`, layer `apps`), so an
app can't depend on LVGL, NuttX, `lib/`, `services/` or the UI's internals.

Apps in `apps/` are linked into the image. The same SDK builds programs, apps and libraries the
phone loads by itself, alone or in packages: see [guide.md](guide.md). How the phone stores and
links them is in [../doc/apps-store.md](../doc/apps-store.md).

## A minimal app

```c
/* SPDX-License-Identifier: MIT */
#include <stdio.h>

#include <fw89/fw89.h>

static unsigned count;
static fw89_el label;

static void main_build(fw89_screen *s) {
	char buf[32];
	fw89_title(s, "Counter");
	fw89_el root = fw89_panel(s, FW89_GAP_M);
	snprintf(buf, sizeof(buf), "%u", count);
	label = fw89_el_text(s, root, FW89_EL_CENTER, FW89_TEXT_HEADLINE, FW89_C_ACCENT, buf);
	fw89_softkeys(s, NULL, FW89_ICON_HASH, fw89_tr("ui.back"));
}

static bool main_key(fw89_screen *s, const struct fw89_key *k) {
	char buf[32];
	if (k->type != FW89_KEY_PRESS || k->role != FW89_ROLE_CENTER)
		return false;
	snprintf(buf, sizeof(buf), "%u", ++count);
	fw89_el_set_text(s, label, buf); /* no rebuild */
	return true;
}

static const struct fw89_screen_def main_def = {.id = "main", .build = main_build, .key = main_key};

static int counter_create(fw89_app *app) {
	return fw89_screen_push(app, &main_def, NULL) ? 0 : -1;
}

const struct fw89_app_def fw89_app_counter = {
        .id = "counter", .name = "Counter", .icon = FW89_ICON_HASH, .create = counter_create};
```

`apps/counter/CMakeLists.txt` is one line, `fw89_app(counter counter.c)`; the build finds the
app and adds it to the menu (the top-level `FW89_APP_ORDER` puts named apps first). The symbol
must be `fw89_app_<id>`. Strings normally come from `assets/strings/<lang>.toml` through
`fw89_tr("app.key")`; the example uses literals to stay short.

A counter like it, built outside the firmware as a package, is the SDK's `ui-app` template
(`sdk/templates/ui-app/counter.c`, sdk/guide.md). The firmware's own apps are fuller examples;
`apps/notes` is a small one.

An app may also have a console command of its own for builds, `command` in
`struct fw89_app_def`: "fw89 <id> ARGS..." reaches it on the UI thread with the running app
(started first if need be) and ARGS after the id; it prints `<id>: ...` lines and ends with
`<id>: OK` or `<id>: FAIL ...`, which the console tests wait for.

## Rules

- **Every `fw89_*` call runs on the UI thread**: in the app's callbacks, its screens' callbacks,
  timers and event handlers. Nothing here is thread-safe; an app that needs a thread hands
  results back through a timer. The TLS calls (`tls.h`) are the exception, made for an app's
  thread of its own: a session belongs to the thread that opened it, and the calls may block
  that thread for as long as the socket does. So are the microphone's capture calls
  (`fw89_audio_capture_*`, sdk/guide.md "Recording sound"): one thread reads a capture.
  SIM menu selections and acknowledgements can wait on a worker (see `sim_menu.h`).
  `fw89_ima_encode` runs on any thread.
- **Screens are rebuilt, not kept.** Only the front screen exists. `build()` runs again whenever
  the screen comes back to the front, the language or theme changes, or the app calls
  `fw89_screen_rebuild`. Keep state in the app's data (`fw89_app_set_data`) or the screen's
  context, never in the elements. Element handles (`fw89_el`) and list rows are valid until the
  next build.
- **Changing a value doesn't need a rebuild**: `fw89_el_set_text/_color/_icon/_value/_hidden`,
  `fw89_list_set_focus` and `fw89_list_refresh` change the built screen in place.
- **Errors are negative errno values** (`-ENOMEM`, `-ERANGE`, ...); calls that return a pointer
  return NULL and set errno.
- **Closing an app** stops its timers and subscriptions, frees its screens, then calls `destroy`.
  That also happens after a `create` that failed: the app's data may be missing then.

## Headers

`<fw89/fw89.h>` includes all of them except `package.h` and `abi.h`. The headers in
`fw89/system/` (battery, camera, speed dial, store, USB) are for FW89's own apps and not part of the
SDK: `<fw89/fw89.h>` doesn't include them, and only the packages built with the image can import the
few functions `sdk/exports-firmware.txt` lists.

| Header | What it covers |
|---|---|
| `version.h` | `FW89_API_VERSION` (major << 8 \| minor), `fw89_api_version()` of the firmware |
| `app.h` | The app definition (`create`, `destroy`, `open`, name, menu icon, status line), app data, keep running in the background, close; starting another app with an argument (`fw89_app_start`), opening a file in the app for its type (`fw89_open_file`), the app list; screens (push, pop, rebuild, context); strings: `fw89_tr`, plurals `fw89_trn`, `fw89_lang`, sizes `fw89_format_size`; names in the library's order `fw89_collate`, `fw89_same_name` |
| `input.h` | Key events (press, release, repeat, long; roles and digits), `fw89_key_digit`, game actions `fw89_key_game` (Up/Down/Left/Right/Fire, A–D on 1/3/7/9) |
| `ui.h` | Screen chrome (title, data title, pill, softkeys, wallpaper, no clock); bodies: lists (single and double rows, digits, focus, a path line), text view, empty state, and the **panel** (boxes, text, icons, images, bars with in-place setters); editor (plain, prose, for a password), folder and file picker, sheets, dialogs, progress, toasts, errors, the volume HUD; theme colours, gaps and sizes (`fw89_ui_size`); the idle wallpaper (`fw89_wallpaper_set`: a JPEG or PNG, fitted and kept in `/data`) |
| `archive.h` | On a worker thread: list and extract an archive (`fw89_archive_read`), pack a file or folder into a ZIP (`fw89_archive_zip`) |
| `bluetooth.h` | Bluetooth: state, search, saved devices, profiles, sending files and their progress, preferences, the device's own name and visibility; the player of a phone that uses this one as its speaker |
| `cell.h` | The cell monitor's data and lines, from the GSM stack ([../doc/gsm-cell-monitor.md](../doc/gsm-cell-monitor.md)); `-ENOSYS` without telephony |
| `emoji.h` | The library with the pictures of emoji that an app may bring for the UI's text |
| `package.h`, `abi.h` | The manifest macros of a loadable module, including `FW89_FILE_EXTENSION` ([guide.md](guide.md)), and the structure versions they record (generated) |
| `runtime.h` | Publishing native code generated by a runtime |
| `program.h` | Running `.elf` files: a console program with its stdin and stdout on pipes, a UI app, what kind a file is |
| `t9.h` | The personal T9 dictionary: read, add and delete words |
| `icons.h` | The icon set (Phosphor), `FW89_ICON_FILL` for the filled weight. At `FW89_ICONSIZE_HERO` and in `fw89_empty` most come from the default package `icons`; without it the menu's size is drawn in the same space |
| `canvas.h` | RGB565 surfaces (`fw89_surface_new`, fill, blit, line), `fw89_rgb`, theme colours as RGB565; a surface is shown with `fw89_el_image` and `fw89_el_refresh` |
| `theme.h` | The colour schemes: list, the one in use, apply, a colour by its token ([../doc/ui/themes.md](../doc/ui/themes.md)) |
| `contacts.h` | The phone's contacts: list, search, read, save, delete, birthdays, whose number, .vcf import and export, and a list to choose a number from. |
| `reminder.h` | Reminders of appointments, which the UI shows by itself; a phone that is off starts for them |
| `timer.h` | UI-thread timers (one-shot or repeating, stopped with their app), a millisecond clock, the date and time and setting them (`fw89_time_set`, or once from a time server with `fw89_time_sync_start`), the clock and date in the user's format, any time in the phone's zone (`fw89_local_time`), the regions for the time zone setting (`fw89_region_at`) |
| `sms.h` | Read, send, mark read and delete single text messages. Count GSM 7-bit units or UCS-2 characters with `fw89_sms_length`. |
| `sim_menu.h` | Read the SIM Toolkit menu, select an item and acknowledge its text. |
| `ussd.h` | Send a service code, read the network response, answer a prompt or cancel the session. |
| `bus.h` | Subscriptions to battery, card, playback, setting, SMS and media events (`fw89_subscribe` with a mask), the current status (`fw89_status_get`, with the battery's voltage) |
| `settings.h` | An app's own settings (a table of int, bool and string keys, stored in `/data/fw89var/settings/app-<name>`, shared between opens), and the phone's settings `fw89_sys_get/_set` (language, 24-hour clock, time zone and region, automatic time, volume, key tones and clicks, EQ, pause on unplug, brightness, backlight, keypad lock, slider lock and sounds, legacy tag encoding, CPU and RAM widgets, the CPU's top speed, T9, logging) and `fw89_sys_reset` |
| `device.h` | The phone's model, baseband, hardware ID, IMEI and whether it has a slider (`fw89_device_*`); FW89's version, git commit and build date (`fw89_build_*`, `tools/buildinfo.py`) |
| `fs.h` | `/data` and `/card`; an app's files (`fw89_fs_app_path`: `/data/fw89var/apps/<id>.<name>`), safe replacement (whole or in steps, never half-written after a power cut), opening with recovery; a volume's free space (`fw89_fs_space`); path helpers (join, name, parent, extension, within); what a file is by its name (`fw89_file_kind`) |
| `audio.h` | Playback control on audiod (open, play, pause, stop, seek, state; the state as the UI's last event left it, `fw89_audio_state_cached`, which never waits), volume (15 steps on audiod's 0-20), equaliser presets, beeps |
| `picture.h` | Picture files (JPEG, PNG, GIF, WebP, BMP, WBMP, TGA, PNM, ICO): what a file is (`fw89_picture_probe`, `fw89_picture_name` by extension), and an RGB565 copy that fits a box (`fw89_picture_open`, an animation's next frame `fw89_picture_next`), with progress and cancel; on the app's own thread, not the UI's |
| `video.h` | Video files (3GP, MP4/M4V/MOV, AVI, FLV, MKV/WebM; H.264, MPEG-4, H.263, MJPEG, VP8 and others, with AAC, MP3, AMR, PCM or ADPCM sound): what a file is (`fw89_video_name`, `fw89_video_probe`), playback with the sound as the clock (`fw89_video_open`, `_play`, `_pause`, `_seek`), the picture as RGB565 fitted to a view, optionally turned (`fw89_video_view`, `fw89_video_frame`), its info and dropped frames |
| `media.h` | The music library (mediad): views (songs, artists, albums, genres, folders, playlists and their songs, the queue), songs and groups with their tags, covers at the theme's sizes, paths; the queue: play a view from a song, play a file, play/pause, next, previous, jump, enqueue (next or last), remove, clear, shuffle, repeat; what is playing (`fw89_media_now`, or as the UI's last event left it without waiting for mediad, `fw89_media_now_cached`) |
| `java.h` | Java: a jar's main class on the phone's CLDC 1.1 VM (`fw89_java_run`, `fw89_java_stop`, `fw89_java_status`), what it printed (`fw89_java_output`); `FW89_EV_JAVA` in `bus.h` (every image, doc/java.md) |
| `tls.h` | A TLS 1.2/1.3 client for a socket of the app's (`fw89_tls_new`, `fw89_tls_open` in steps until the handshake is done, `fw89_tls_read`, `fw89_tls_write`, `fw89_tls_close`), the certificate verified against the phone's root bundle, the host name and the clock, with the reason when it refused (`fw89_tls_error`, `fw89_tls_error_text`); the bytes it has received so far, for a timeout (`fw89_tls_received`); a root to trust until the next start (`fw89_tls_trust`); random bytes (`fw89_tls_random`). On Mbed TLS, with no thread of its own (doc/browser.md) |

### Where the phone's settings live

Every `fw89_sys_*` setting is kept by the part of the system that uses it, so it holds across
restarts without the UI: language, 24-hour clock, time zone and region, automatic time, key tones, key clicks, slider lock, the
CPU and RAM widgets, the CPU's top speed and the T9 options in the UI's namespace "system"; volume,
EQ and pause on unplug by audiod; brightness, backlight timeout and keypad lock by powerd (namespace
"power"); the legacy tag encoding by mediad (namespace "media",
[../doc/mediad.md](../doc/mediad.md)). `fw89_sys_reset` sets each back to its default; files, the
library, apps' own settings and the time stay. `fw89 sys` prints them all and `fw89 sys reset`
resets them (doc/development.md). Without a service (on the host) its settings return `-ENOSYS` from
`fw89_sys_get` and keep nothing.

The card state comes from storaged's events and its status at start. Playback
(`FW89_EV_PLAYBACK`, `fw89_audio_*`) comes from audiod and the library (`FW89_EV_MEDIA`,
`fw89_media_*`) from mediad; without them (on the host) the calls return `-ENOSYS` and the
library is empty. The battery and the charger (`FW89_EV_BATTERY`) come from powerd's events and
its status at start, and brightness, backlight timeout and keypad lock (`fw89_sys_*`) are kept by
powerd in its settings namespace "power" ([../doc/powerd.md](../doc/powerd.md)).

## Versions

The SDK's version is `FW89_API_VERSION_MAJOR` and `_MINOR` in `version.h`; every header change bumps
the minor or, if it breaks something, the major. What decides whether a loaded module runs on a
firmware is not that number:

- it runs as long as the firmware exports every name it imports;
- each public structure those functions pass has a version of its own, which the phone checks when
  it links the module ([guide.md](guide.md#versions));
- a module may name an oldest SDK version with `FW89_REQUIRES("core", "0.47")`, compared as numbers
  (0.9 is older than 0.47). The App store offers a version only to phones with that SDK or a
  newer one ([guide.md](guide.md#sdk-versions-in-the-app-store)).

Apps in `apps/` are built with the firmware, so they always match it. The table lists what each
version added, for choosing that oldest version.

| Version | Added or changed |
|---|---|
| 0.1 | `app.h`, `input.h`, `ui.h`, `icons.h`, `canvas.h`, `timer.h`, `bus.h`, `settings.h`, `fs.h`, `audio.h`, `version.h` |
| 0.2 | `media.h`, `FW89_EV_MEDIA`; the pop, jazz and classical equaliser presets |
| 0.3 | `fw89_wallpaper_set` |
| 0.4 | `device.h`; `fw89_time_set`, `fw89_sys_reset`, `FW89_SYS_KEY_CLICKS`, `FW89_SYS_SLIDER_LOCK`; `battery_mv` in `struct fw89_status` |
| 0.5 | `fw89_format_size`, `fw89_collate`, `fw89_same_name`, `fw89_list_path`; `menu_hidden` in `struct fw89_app_def` |
| 0.6 | `command` in `struct fw89_app_def`: an app's debug console command |
| 0.7 | `tls.h` |
| 0.8 | `java.h`; `msisdn`, the SIM's own number, in `struct fw89_status` and `FW89_EV_TELEPHONY` ("" when unknown) |
| 0.9 | `fw89_java_run` takes an absolute path; `fw89_app_set_label`, the name the switcher shows |
| 0.10 | `FW89_NAME_MAX_DATA` is 126; names on `/data` fold case |
| 0.11 | `fw89_tls_received`, for a timeout that counts partial records |
| 0.12 | Nothing that still applies: a RAM boot writes the phone's own volumes, and a full one answers `ENOSPC` |
| 0.13 | `fw89_inflate`: raw deflate data into a buffer |
| 0.14 | `FW89_JAVA_STUCK`: a run whose VM did not end after its stop; nothing starts until it does |
| 0.15 | `fw89_java_options_get`, `_set`: a MIDlet suite's options |
| 0.16 | `fw89_java_shown`: whether the run's screen is in front |
| 0.17 | `FW89_FMT_MIDI`: MIDI files in the library and `fw89_audio_open` |
| 0.18 | `picture.h`; `FW89_SCREEN_NO_PAD`; `fw89_wallpaper_set` takes every format of `picture.h` |
| 0.19 | `FW89_SYS_CPU_WIDGET`; `FW89_SYS_CPU_MAX_MHZ` (208 or 104) |
| 0.20 | `fw89_telephony_radio`, `FW89_REG_RADIO_OFF`, `FW89_ICON_AIRPLANE` |
| 0.21 | `FW89_SYS_CPU_MAX_MHZ` also takes 52 |
| 0.22 | `video.h`; `fw89_app_keep_screen_on` |
| 0.23 | `fw89_picture_open_mem`; pictures in list rows (`image` in `struct fw89_row`, `FW89_ROW_IMAGE`); `fw89_list_refresh` |
| 0.24 | A short END goes to the idle screen and no longer reaches the app. A held END is "back" and arrives as an END press |
| 0.25 | `FW89_PICTURE_PREVIEW` (a JPEG's Exif thumbnail), `mem_peak` in `struct fw89_picture` |
| 0.26 | `fw89_media_now_cached`, `fw89_audio_state_cached`. `fw89_media_play_file` returns 1 when the file plays alone, 0 when the queue plays it (until 0.101): test `>= 0` for success |
| 0.27 | `decoded` in `struct fw89_video_stats`; more video and sound formats; a sound it can't decode plays silent (`info.sound` false) |
| 0.28 | The IMEI; use 0.106's `fw89_device_imei` |
| 0.29 | `FW89_TEXT_MONO`, `fw89_text_width`, `fw89_text_line`, `fw89_panel_area`; `fw89_title_pill` works outside build |
| 0.30 | The terminal body, scrollback and command line in `ui.h` |
| 0.31 | Terminal commands from the serial console in builds |
| 0.32 | `crop` and `flags` in `struct fw89_picture_opts` (`FW89_PICTURE_OPEN_PREVIEW`, `FW89_PICTURE_OPEN_NATIVE`); the magnifying glass icons |
| 0.33 | `profile`, `level`, `pix_fmt`, `audio_profile` in `struct fw89_video_info`; the picture's may come only with its first frame, so call `fw89_video_info` again |
| 0.34 | `fw89_el_refresh_area`: an image's changed rectangle |
| 0.35 | `fw89_video_frame_direct`: the picture straight to the panel; use `fw89_video_frame` when it isn't available |
| 0.36 | `archive.h` |
| 0.37 | `fw89_java_frame_el`, `fw89_java_frame_show` replace `fw89_java_frame` and `fw89_java_frame_area` |
| 0.38 | `FW89_SYS_RAM_WIDGET` |
| 0.39 | `fw89_has_card_slot`: a phone without a slot, as against an empty one |
| 0.40 | `sms.h`, `FW89_EV_SMS`; `digits` and `count` in `fw89_editor_def` |
| 0.41 | `ussd.h`, one session at a time |
| 0.42 | `sim_menu.h` |
| 0.43 | `cell.h` |
| 0.44 | `scale` and `platform` in `struct fw89_java_options` ([../doc/java.md](../doc/java.md)); `FW89_JAVA_FOLDER`; `FW89_JAVA_DIR` is `/data/Java` |
| 0.45 | `fw89_system_log`: the newest log lines, also while `/data` isn't mounted |
| 0.46 | `fw89_interrupted_drives`: drives read-only because their format was cut ([../doc/storage.md](../doc/storage.md)); `fw89_fs_space` |
| 0.47 | Packages: `package.h`, `abi.h`, `program.h`, structure versions; `fw89_video_open` may answer `-ENOPKG` when the video packages aren't installed |
| 0.48 | `fw89_telephony_transmit_get`, `_set`; `fw89_restart` |
| 0.49 | Where the IMEI came from; use 0.66's `fw89_device_imei_source` |
| 0.50 | The `/app` layout: `bin` for programs and apps as `<name>.elf`, `lib`, `share/<package>`, `packages` |
| 0.51 | `fw89_prose_push` (text entry with T9, for text that isn't sensitive), `t9.h` |
| 0.52 | `fw89_copy_text`; `FW89_EL_COMPACT`, `FW89_EL_ACTIVE` |
| 0.53 | The microphone: `fw89_audio_capture_start`, `_read`, `_dropped`, `_stop` |
| 0.54 | `FW89_TITLE`: a friendly name in the phone's lists |
| 0.55 | `fw89_folder_pick`, `fw89_folder_display`; `fw89_screenshot_folder`, `_chosen`, `_set` |
| 0.56 | `fw89_bluetooth_share`, `_ssh_control`, `_bond`, `_gamepad`, `_bonds` |
| 0.57 | `fw89_video_open_ex` (`FW89_VIDEO_SMOOTH`: a smaller decode size; `FW89_VIDEO_DIRECT`: experimental direct display on the S75), `fw89_video_can_smooth`; `fw89_video_frame_rgb_direct`, which returns -1 when the caller must use `fw89_video_frame` |
| 0.58 | `fw89_bluetooth_devices` (up to 32), `fw89_bluetooth_profile`, `fw89_bluetooth_stop_search`; the older status still returns the first eight |
| 0.59 | `fw89_bluetooth_preferences`, `_find_profiles`; `fw89_bluetooth_send` and `_transfer`: Object Push with progress and cancel by transfer ID |
| 0.60 | `fw89_bluetooth_details`, `fw89_bluetooth_start`: pass zero to start only when idle, or the session seen before asking to replace a link |
| 0.61 | `fw89_bluetooth_local`, `fw89_bluetooth_options` |
| 0.62 | `fw89_bluetooth_mode`: a saved device's service, apart from Connect |
| 0.63 | `fw89_bluetooth_speed`: the controller's UART rate |
| 0.64 | `fw89_bluetooth_search`: continuous search |
| 0.65 | `fw89_textview_log`, `FW89_SYS_LOGGING`; `fw89_telephony_transmit_set` answers `-ENOTSUP` |
| 0.66 | `fw89_device_imei_source`, `fw89_sim_name`. `FW89_EV_PIN` has two more results, `FW89_PIN_ERROR` and `FW89_PIN_ASKED`: ignore a result you don't know. `fw89_sim_name` always answers -1 since 0.79: use `fw89_status_get()`. `struct fw89_bluetooth_details` is version 2 |
| 0.67 | `fw89_textview_wrap`: a text view that scrolls sideways |
| 0.68 | For messengers: `fw89_file_pick`, `fw89_secret_push`, `fw89_text_lines`, `fw89_ui_gap`, `fw89_el_set_width`, `fw89_el_set_lines`, `fw89_open_file`, `fw89_file_kind`, `emoji.h`. A send on a non-blocking socket doesn't wait |
| 0.69 | `fw89_error`: an error in a dialog until OK; use `fw89_toast` for what the user may miss |
| 0.70 | `fw89_app_vibrate` |
| 0.71 | `FW89_HIDDEN`; libraries are `<name>.so`; icons for the calculator, camera, book, pictures, film, hourglass and others |
| 0.72 | `theme.h` |
| 0.73 | `fw89_row.app` (`struct fw89_row` is version 2; packages with version 1 still link); `FW89_SIZE_ROW_IMAGE`, the picture size in a `FW89_ROW_SINGLE` row; `sound.h`: the sound profiles and ringtones; `alarm.h`, with `fw89_alarm_ring` for a timer's end; `contacts.h`, `FW89_ICON_USER`; `fw89_ima_encode`: IMA ADPCM blocks for WAV files; `fw89_telephony_unblock`, `FW89_EV_PUK`; `FW89_SYS_TIME_AUTO`, `fw89_time_sync_start`, `fw89_time_sync_result`. `fw89_time_set` turns nothing off: an app that sets the clock for the user sets `FW89_SYS_TIME_AUTO` to 0 too; `fw89_number_push`, `fw89_editor_text`; `fw89_format_when`; `fw89_sms_held`; `pthread_condattr_init`, `_setclock` and `_destroy` |
| 0.74 | `kbps` in `struct fw89_bluetooth_details` (version 3; packages with versions 1 and 2 still link): the bitrate of the connected headset's sound |
| 0.75 | `fw89_exit_log`, `fw89_exit_log_read`: the phone's turn-offs and crashes |
| 0.76 | `fw89_text_glyph` returns the built-in caption and body glyphs and metrics for drawing on worker-owned surfaces. |
| 0.77 | `FW89_CAPTURE_RATE_WIDE`: the microphone at 16 kHz |
| 0.78 | `FW89_SYS_SLIDER_SOUNDS`: a tone when the slider opens or closes |
| 0.79 | `fw89_telephony_sim_code`, `FW89_EV_SIM_CODE`, `fw89_telephony_sim_lock`: change the PIN and PIN2, unblock PIN2, ask for the PIN at the start or not; `fw89_fdn_count`, `fw89_fdn_get`, `fw89_fdn_switch`, `fw89_fdn_write`: fixed dialling and its list; `fw89_network_name`: the network's whole name and the SIM's provider; `fw89_sms_waiting`, `fw89_sms_flash`; `FW89_ICON_VOICEMAIL`; `fw89_ussd_reply` takes letters. `struct fw89_event` is version 2; packages with version 1 still link |
| 0.80 | `fw89_video_over`: text over the pictures of `fw89_video_frame_direct` |
| 0.81 | `FW89_ROW_DENSE`: list rows of one caption line; `fw89_textview_dense`: a text page in the log's font; `fw89_list_follow`: the focus stays on its row, and the row on its place, when a list changed |
| 0.82 | `fw89_alarm_auto_snooze`, `fw89_alarm_auto_snooze_set`: an unanswered alarm returns twice; `FW89_SYS_TIME_REGION`, `fw89_region_at`, `fw89_region_name`, `fw89_region_offset`: a time zone with summer time; `fw89_local_time` |
| 0.83 | the stock's SRT tones: `.srt` files in `fw89_file_kind`, `stock:N` ringtones in `sound.h` |
| 0.84 | A row with both `num` and `icon` shows the number before the icon; the number alone before |
| 0.85 | `fw89_name_push`: an editor for a person's name; `fw89_t9_learn_name`: its words for T9; `fw89_contact_birthday`, `fw89_contact_save_birthday`, `fw89_contact_born`: birthdays; `reminder.h`: an appointment's reminder |
| 0.86 | `FW89_CALL_LOST`: a call whose radio link failed, until it goes on or ends |
| 0.87 | `FW89_SYS_AUTO_ANSWER`: a wired headset answers a call by itself; `FW89_CALL_DIALING_HELD`, `FW89_CALL_ALERTING_HELD`: a second number while a call is held |
| 0.88 | A number may go on with tones after a pause (`5550100p12`): `fw89_dial` sends them once the call is answered, the contacts, the call lists and the speed dial keep them, `fw89_number_push` takes them in a field of `FW89_NUMBER_MAX` characters; `fw89_number_dialled`: the length without them |
| 0.89 | `fw89_bluetooth_options` with -3: the codec choices a saved headset takes. SBC high is 3, and SBC economy is gone |
| 0.90 | `FW89_SYS_MENU_3X3` selects three visible menu rows. Screen sizes follow the active panel. Square panels reserve no status bar in apps. |
| 0.91 | `fw89_ui_square`. The default canvas of `fw89_java_options_get` is 128 x 128 on a screen smaller than 132 x 176 |
| 0.92 | `FW89_FILE_EXTENSION`: the types of files a UI app opens |
| 0.93 | `fw89_el_place` puts a panel element at a place of its own in its box, over what was added before it; `FW89_EL_GLASS`: a see-through box for that; `FW89_SIZE_ICON_SMALL` |
| 0.94 | `fw89_app_vibrate` returns the motor's drive; `FW89_VIBRATE_JAVA`: as the stock vibrates for a MIDlet |
| 0.95 | `<fw89/system/sim.h>`: `fw89_sim_info`, `fw89_sim_read`; `FW89_TEXT_HEADING`: headings in dense text |
| 0.96 | `FW89_SYS_BATTERY_PERCENT`, `enum fw89_battery_percent`: the battery's percentage beside its icon in the status bar, in it, or not at all |
| 0.97 | `fw89_vibration_name`, `fw89_vibration_pick`: the vibration pattern of calls, messages and alarms; `enum fw89_slider_lock`: `FW89_SYS_SLIDER_LOCK` has three values; `fw89_device.slider` is false on the SK65, whose keyboard turns |
| 0.98 | `fw89_countdown` in `alarm.h` controls a shared countdown that survives closing its app. A phone restart clears it. |
| 0.99 | `FW89_ROW_KEY`, `FW89_ROW_NOTE`, `FW89_ROW_DIM2`, `FW89_ROW_DIM3`; `FW89_ICON_KEY_PRESS`, `FW89_ICON_KEY_HOLD`; `FW89_SYS_SWITCHER_LIST`; `<fw89/system/keys.h>`: what the phone's keys do |
| 0.100 | `fw89_video_open` returns -ELIBACC or -ELIBBAD for a picture that needs the "ffmpeg-extra" package (HEVC, Theora, VP6); `fw89_video_sound_error`: the same for AC-3 sound, without which the picture plays |
| 0.101 | **Behaviour change:** `fw89_media_play_file` returns 0 or an error; the file's folder is always the queue, whether the library has its files or not, and `fw89_now.pos` is `FW89_MEDIA_NONE` until it is read. `fw89_media_song`, `fw89_media_path` and `fw89_media_cover` take such a queue's ids. `FW89_FMT_SRT` |
| 0.102 | `fw89_sender_get`, `fw89_sender_key`, `FW89_EV_SENDER`: the song and the player of the phone that uses this one as its Bluetooth speaker; `fw89_screen_first`: one screen in place of all of an app's |
| 0.104 | Firmware support for packed T9 dictionaries, shared Vorbis and phoneME Java image decoding |
| 0.103 | Streaming playback through `fw89_pcm_*`, `fw89_audio_tone`, and `fw89_code_sync` for runtime-generated code |
| 0.105 | `fw89_screen_above`: a screen in place of all above another one; `fw89_title_progress`: the line under the title as a progress bar; `fw89_media_enqueue_view` queues a whole view, and `FW89_MV_ARTIST_SONGS` is all of an artist's songs; `*` and `#` choose the item of a sheet that has them in its legend |
| 0.106 | `fw89_device_model`, `_chip`, `_hardware_id`, `_slider`, `_imei`, `fw89_build_version`, `_commit`, `_date`. **Removed:** `fw89_device_info` and `struct fw89_device`: a package that uses them has to be built again |

## The function table and the exports

Modules import by name: the firmware's export table, generated by
`tools/sdk/gen_api_table.py --exports-c` at build time, holds every public function and the C
library names of `sdk/exports-libc.txt`, each with the versioned structures it passes. Each has a fixed
address, recorded in `sdk/slots.txt`: after adding one, see
[Fixed slots](../doc/apps-store.md#fixed-slots).

`sdk/fw89_api_table.h` is `struct fw89_api`: the version, the count and one pointer per public
function, generated by `tools/sdk/gen_api_table.py` from the headers. Modules don't use it.
The build runs `gen_api_table.py --check` and fails when a public function is missing from
the table (or the table has one that is gone), or when a header declares a function the table
can't hold (not named `fw89_*`, a function-pointer return type, attributes after the parameters);
after a header change, run
`tools/sdk/gen_api_table.py` and commit the table. `sdk/src/api_table.c` fills it, so every
public function must be implemented to link.

## Where the code is

- `sdk/include/fw89/`: the headers (the API).
- `sdk/src/`: the calls that don't need the UI (settings, files, surfaces, sound, version, TLS),
  on `lib/settings`, `lib/safefile`, `lib/path` and `lib/bus`; `tls.c` on Mbed TLS
  (`third_party/tls`) and the root bundle the build generates from `assets/tls/cacert.pem`, and
  on `platform/rtc.h` for the clock's state. Layer `sdk`: POSIX, `lib/`, service headers,
  `platform/include/`, Mbed TLS's headers, no UI.
- `ui/`: the UI calls (`ui/appmgr`, `ui/widgets/panel.c`, `ui/sdk/sdk_ui.c`: timers, events,
  status, the phone's settings).
- Tests: `test/host/sdk` (sdk/src on the host), `test/host/ui` and `test/emu/uidemo.py` (the
  walks), `test/host/tools/test_check_includes.py` (the include rule on `apps/notes`).
