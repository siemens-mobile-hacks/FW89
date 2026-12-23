<!-- SPDX-License-Identifier: MIT -->
# FW89 SDK v0.70

The SDK is everything an app in `apps/` may use: the headers in `sdk/include/fw89` and POSIX.
The build rejects any other include from an app (`tools/check_includes.py`, layer `apps`), so an
app can't depend on LVGL, NuttX, `lib/`, `services/` or the UI's internals.

Apps in `apps/` are linked into the image. The same SDK builds programs, apps and libraries the
phone loads by itself, alone or in packages: see [guide.md](guide.md) (D111).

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

An app may also have a console command of its own for debug builds, `command` in
`struct fw89_app_def`: "fw89 <id> ARGS..." reaches it on the UI thread with the running app
(started first if need be) and ARGS after the id; it prints `<id>: ...` lines and ends with
`<id>: OK` or `<id>: FAIL ...`, which the console tests wait for. The browser's loads a page
(`fw89 browser fetch https://example.com/`), which is how its walks start a download
(doc/browser.md).

## Rules

- **Every `fw89_*` call runs on the UI thread**: in the app's callbacks, its screens' callbacks,
  timers and event handlers. Nothing here is thread-safe; an app that needs a thread hands
  results back through a timer. The TLS calls (`tls.h`) are the exception, made for an app's
  thread of its own: a session belongs to the thread that opened it, and the calls may block
  that thread for as long as the socket does. So are the microphone's capture calls
  (`fw89_audio_capture_*`, sdk/guide.md "Recording sound"): one thread reads a capture.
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

## Headers

`<fw89/fw89.h>` includes all of them.

| Header | What it covers |
|---|---|
| `version.h` | `FW89_API_VERSION` (major << 8 \| minor), `fw89_api_version()` of the firmware |
| `app.h` | The app definition (`create`, `destroy`, `open`, name, menu icon, status line), app data, keep running in the background, close; starting another app with an argument (`fw89_app_start`), opening a file in the app for its type (`fw89_open_file`), the app list; screens (push, pop, rebuild, context); strings: `fw89_tr`, plurals `fw89_trn`, `fw89_lang`, sizes `fw89_format_size`; names in the library's order `fw89_collate`, `fw89_same_name` |
| `input.h` | Key events (press, release, repeat, long; roles and digits), `fw89_key_digit`, game actions `fw89_key_game` (Up/Down/Left/Right/Fire, A–D on 1/3/7/9) |
| `ui.h` | Screen chrome (title, data title, pill, softkeys, wallpaper, no clock); bodies: lists (single and double rows, digits, focus, a path line), text view, empty state, and the **panel** (boxes, text, icons, images, bars with in-place setters); editor (plain, prose, for a password), folder and file picker, sheets, dialogs, progress, toasts, errors, the volume HUD; theme colours, gaps and sizes (`fw89_ui_size`); the idle wallpaper (`fw89_wallpaper_set`: a JPEG or PNG, fitted and kept in `/data`) |
| `emoji.h` | The library with the pictures of emoji that an app may bring for the UI's text |
| `icons.h` | The icon set (Phosphor), `FW89_ICON_FILL` for the filled weight |
| `canvas.h` | RGB565 surfaces (`fw89_surface_new`, fill, blit, line), `fw89_rgb`, theme colours as RGB565; a surface is shown with `fw89_el_image` and `fw89_el_refresh` |
| `timer.h` | UI-thread timers (one-shot or repeating, stopped with their app), a millisecond clock, the date and time and setting them (`fw89_time_set`), the clock and date in the user's format |
| `sms.h` | Read, send, mark read and delete single text messages. Count GSM 7-bit units or UCS-2 characters with `fw89_sms_length`. |
| `sim_menu.h` | Read the SIM Toolkit menu, select an item and acknowledge its text. |
| `ussd.h` | Send a service code, read the network response, answer a prompt or cancel the session. |
| `bus.h` | Subscriptions to battery, card, playback, setting, SMS and media events (`fw89_subscribe` with a mask), the current status (`fw89_status_get`, with the battery's voltage) |
| `settings.h` | An app's own settings (a table of int, bool and string keys, stored in `/data/fw89var/settings/app-<name>`, shared between opens), and the phone's settings `fw89_sys_get/_set` (language, 24-hour clock, time zone, volume, key tones and clicks, EQ, pause on unplug, brightness, backlight, keypad lock, slider lock, legacy tag encoding) and `fw89_sys_reset` |
| `device.h` | `fw89_device_info`: the phone's model, baseband, hardware ID and slider, FW89's version, git commit and build date (`tools/buildinfo.py`) |
| `fs.h` | `/data` and `/card`; an app's files (`fw89_fs_app_path`: `/data/fw89var/apps/<id>.<name>`), safe replacement (whole or in steps, never half-written after a power cut), opening with recovery; a volume's free space (`fw89_fs_space`); path helpers (join, name, parent, extension, within); what a file is by its name (`fw89_file_kind`) |
| `audio.h` | Playback control on audiod (open, play, pause, stop, seek, state; the state as the UI's last event left it, `fw89_audio_state_cached`, which never waits), volume (15 steps on audiod's 0-20), equaliser presets, beeps |
| `picture.h` | Picture files (JPEG, PNG, GIF, WebP, BMP, WBMP, TGA, PNM, ICO): what a file is (`fw89_picture_probe`, `fw89_picture_name` by extension), and an RGB565 copy that fits a box (`fw89_picture_open`, an animation's next frame `fw89_picture_next`), with progress and cancel; on the app's own thread, not the UI's |
| `video.h` | Video files (3GP, MP4/M4V/MOV, AVI, FLV, MKV/WebM; H.264, MPEG-4, H.263, MJPEG, VP8 and others, with AAC, MP3, AMR, PCM or ADPCM sound): what a file is (`fw89_video_name`, `fw89_video_probe`), playback with the sound as the clock (`fw89_video_open`, `_play`, `_pause`, `_seek`), the picture as RGB565 fitted to a view, optionally turned (`fw89_video_view`, `fw89_video_frame`), its info and dropped frames |
| `media.h` | The music library (mediad): views (songs, artists, albums, genres, folders, playlists and their songs, the queue), songs and groups with their tags, covers at the theme's sizes, paths; the queue: play a view from a song, play a file, play/pause, next, previous, jump, enqueue (next or last), remove, clear, shuffle, repeat; what is playing (`fw89_media_now`, or as the UI's last event left it without waiting for mediad, `fw89_media_now_cached`) |
| `java.h` | Java: a jar's main class on the phone's CLDC 1.1 VM (`fw89_java_run`, `fw89_java_stop`, `fw89_java_status`), what it printed (`fw89_java_output`); `FW89_EV_JAVA` in `bus.h` (every image, doc/java.md) |
| `tls.h` | A TLS 1.2/1.3 client for a socket of the app's (`fw89_tls_new`, `fw89_tls_open` in steps until the handshake is done, `fw89_tls_read`, `fw89_tls_write`, `fw89_tls_close`), the certificate verified against the phone's root bundle, the host name and the clock, with the reason when it refused (`fw89_tls_error`, `fw89_tls_error_text`); the bytes it has received so far, for a timeout (`fw89_tls_received`); a root to trust until the next start (`fw89_tls_trust`); random bytes (`fw89_tls_random`). On Mbed TLS, with no thread of its own (doc/browser.md) |

### Where the phone's settings live

Every `fw89_sys_*` setting is kept by the part of the system that uses it, so it holds across
restarts without the UI: language, 24-hour clock, time zone, key tones, key clicks, slider lock,
the CPU widget and the CPU's top speed in the UI's namespace "system"; volume, EQ and pause on unplug by audiod; brightness, backlight
timeout and keypad lock by powerd (namespace "power"); the legacy tag encoding by mediad (namespace
"media", [../doc/mediad.md](../doc/mediad.md)). `fw89_sys_reset` sets each back to its default;
files, the library, apps' own settings and the time stay. `fw89 sys` prints them all and
`fw89 sys reset` resets them (doc/development.md). Without a service (on the host) its settings
return `-ENOSYS` from `fw89_sys_get` and keep nothing.

The card state is real: it comes from storaged's events and its status at start. Playback
(`FW89_EV_PLAYBACK`, `fw89_audio_*`) comes from audiod and the library (`FW89_EV_MEDIA`,
`fw89_media_*`) from mediad; without them (on the host) the calls return `-ENOSYS` and the
library is empty. The battery and the charger (`FW89_EV_BATTERY`) come from powerd's events and
its status at start, and brightness, backlight timeout and keypad lock (`fw89_sys_*`) are kept by
powerd in its settings namespace "power" ([../doc/powerd.md](../doc/powerd.md)).

## Versions

`FW89_API_VERSION_MAJOR` and `_MINOR`. While the major is 0, an app runs only on the minor it
was built for. From 1.0 on, an app built for minor m runs on any firmware with minor n >= m of
the same major: minors only add calls (at the end of the function table) and fields (at the end
of structs that the SDK allocates). Every header change bumps the minor or, if it breaks
something, the major; `sdk/README.md` lists what each version added.

- **0.1** (T4.4): the headers above.
- **0.2** (T5.4): `media.h` and `FW89_EV_MEDIA`; `fw89_audio_*` work (audiod); the pop, jazz and
  classical equaliser presets.
- **0.3** (T6.1): `fw89_wallpaper_set` in `ui.h`; `FW89_SYS_TIMEZONE_MIN` is applied to the clock.
- **0.4** (T6.3): `device.h`; `fw89_time_set`, `fw89_sys_reset`; `FW89_SYS_KEY_CLICKS` and
  `FW89_SYS_SLIDER_LOCK`; key tones, EQ, pause on unplug and the legacy encoding work
  (`fw89_audio_beep` plays at the key tones' level, silent at 0); `battery_mv` in
  `struct fw89_status`.
- **0.5** (T6.2): `fw89_format_size`, `fw89_collate` and `fw89_same_name` in `app.h`;
  `fw89_list_path` in `ui.h` (the destination picker's path line); `menu_hidden` at the end of
  `struct fw89_app_def` (an app the main menu doesn't list, About).
- **0.6** (browser): `command` at the end of `struct fw89_app_def`: an app's own debug console
  command, "fw89 <id> ARGS..." (the browser's `fw89 browser fetch URL`), run on the UI thread.
- **0.7** (HTTPS): `tls.h`: `fw89_tls_trust`, `fw89_tls_new`, `fw89_tls_open`, `fw89_tls_read`,
  `fw89_tls_write`, `fw89_tls_close`, `fw89_tls_error`, `fw89_tls_error_text`,
  `fw89_tls_random`: the TLS client the browser's `https://` runs on.
- **0.8** (GPRS and J2ME, one version: both branches were open at the same time):
  `msisdn` in `struct fw89_status` and in `FW89_EV_TELEPHONY`: the SIM's own number (EF-MSISDN,
  as the stack reads it: "+" or "0" and the digits; "" when the SIM has none or it is not read
  yet); About shows it as its "Phone number" row. And `java.h` (doc/java.md): `fw89_java_run`
  runs a CLDC program (a jar under `/data/java` whose `.jad` names `Main-Class`) and
  `fw89_java_run_midlet` a MIDlet suite (FW89's own MIDP 2.0, `services/java/midp`);
  `fw89_java_stop` ends the run, `fw89_java_status` tells whether it runs, exited or failed
  and its code; `fw89_java_output` drains what the program printed; `fw89_java_key` gives a
  MIDlet a key; `fw89_java_frame_size` and `fw89_java_frame` copy the MIDlet's screen (RGB565)
  into a surface, for `fw89_screen_style(FW89_SCREEN_FULLSCREEN)` and `fw89_el_image`; each
  new frame, output or state change is `FW89_EV_JAVA`. Every image has the VM; without it (a
  host build) the calls fail with -ENOENT.
- **0.9** (Java from Files): `fw89_java_run`'s jar may be an absolute path anywhere
  (`FW89_JAVA_PATH_MAX` in `java.h`): Files runs a jar on the card that way.
  `fw89_app_set_label` (`FW89_APP_LABEL_MAX`) in `app.h`: the name the switcher shows for a
  running app instead of its own (Java: the running MIDlet's name).
- **0.10** (/data on the phones' own file system, D68): `FW89_NAME_MAX_DATA` is 126 (was 32);
  names on /data fold case; folders cost no flash block of their own.
- **0.11** (HTTPS over GPRS): `fw89_tls_received` in `tls.h`: the bytes the client has taken
  from its socket, whole records or not, so that a caller's timeout can count a record still
  arriving over a slow link as an answer (the browser's 60 s without a byte).
- **0.12** (RAM boot's RAM for changes, D68): a write to /data in a RAM-boot image fails with
  `ENOMEM` when the RAM that holds its changes is full (`ENOSPC` stays "the volume is full");
  Files says so.
- **0.13** (a smaller payload): `fw89_inflate` in `app.h`: unpacks raw deflate data into a
  buffer (miniz's inflate); About keeps its licence texts packed and unpacks the one shown.
- **0.14** (a killed MIDlet ends): `FW89_JAVA_STUCK` in `java.h`: a run whose VM did not end
  after its stop; nothing starts until it does. `fw89_java_stop` stops a MIDlet's VM after
  1 s (was 2 s), a thread that never waits included, and answers -ETIMEDOUT for a stuck run.
- **0.15** (games centred, D74): `fw89_java_options_get` and `fw89_java_options_set` in
  `java.h` (`struct fw89_java_options`, `enum fw89_java_centre`): a MIDlet suite's "Centre on
  screen" option, kept per suite and read when it starts; Java's per-MIDlet options set it.
- **0.16** (a minimized MIDlet idles low, D70): `fw89_java_shown` in `java.h`: the app showing
  a run says whether its screen is in front; while it is not, javad's floor for the idle waits
  is 6.5 MHz instead of 52. Java calls it from its pause and resume.
- **0.17** (MIDI, D75): `FW89_FMT_MIDI` in `media.h`: the library lists MIDI files (`.mid`,
  `.midi`, `.kar`) and `fw89_audio_open` plays them; `fw89_media_format_name` says "MIDI".
- **0.18** (pictures, D76): `picture.h`:
  `fw89_picture_probe`, `fw89_picture_format_name`, `fw89_picture_name`, `fw89_picture_open`,
  `fw89_picture_next`, `fw89_picture_close` (the Pictures viewer, `apps/pictures`).
  `FW89_SCREEN_NO_PAD` in `ui.h`: the bars stay and the body has no padding, so an image of the
  screen's width and the height between the bars fills it. `fw89_wallpaper_set` takes every
  format of `picture.h`.
- **0.19** (the CPU widget, the CPU's top speed): `FW89_SYS_CPU_WIDGET` in `settings.h`: the
  status bar shows the CPU's average clock and load over the last second (doc/ui/README.md,
  "Status bar"); off by default. `FW89_SYS_CPU_MAX_MHZ`: the running clock's cap, 208 (default)
  or 104 MHz (D65), applied at once and at every start.
- **0.20** (GSM off, the END menu): `fw89_telephony_radio` in `bus.h`: GSM on or off as the
  user chooses it, kept over restarts; `FW89_REG_RADIO_OFF`, the registration while it is off.
  `FW89_ICON_AIRPLANE` in `icons.h` (Phosphor's `airplane`), the status bar's sign for it.
- **0.21** (the CPU's top speed at 52 MHz): `FW89_SYS_CPU_MAX_MHZ` also takes 52 (D65).
- **0.22** (video, D77): `video.h`: video files played on a thread of the SDK's, the picture
  copied into the app's RGB565 view and the sound through the phone's audio, in sync.
  `fw89_app_keep_screen_on` in `app.h`: no backlight or keypad-lock timeouts while an app shows
  something to watch.
- **0.23** (Java's icons): `fw89_picture_open_mem` in `picture.h`: decodes a picture held in
  memory (one inside a jar). `image`, `image_w` and `image_h` in `struct fw89_row` (`ui.h`): a
  leading RGB565 picture instead of the icon, at most `FW89_SIZE_COVER_THUMB` a side, on a
  raised square; `FW89_ROW_IMAGE` keeps an icon in that square so rows line up;
  `fw89_list_refresh` makes the rows on screen again without building the screen (a picture
  decoded in the background).
- **0.24** (END as XTask, D20 amended 2026-12-11): a short END no longer reaches an app: it
  takes the user to the idle screen with the app kept on its screen (an open dialog's `done`
  sees it as the right softkey first). A held END is "back" and reaches the app's key functions
  as an END press, as the short one did. No function changed.
- **0.25** (JPEG on libjpeg-turbo, D76's amendment): `FW89_PICTURE_PREVIEW` in `picture.h`: the
  copy is a JPEG's Exif thumbnail, standing in for a picture too large to decode; `mem_peak` at
  the end of `struct fw89_picture`: the heap a JPEG's decode took at its peak. JPEG now also
  decodes arithmetic coding, CMYK and every Huffman table layout; a JPEG damaged inside its
  picture shows what decoded.
- **0.26** (opening a song from Files without waiting): `fw89_media_now_cached` in `media.h` and
  `fw89_audio_state_cached` in `audio.h`: the state as of the last event the UI received, without
  waiting for mediad or audiod. **Behaviour change:** `fw89_media_play_file` returns 1, not 0,
  when the file plays alone (outside the library's queue); 0 still means the queue plays it, and
  a negative value an error. A caller that tested `== 0` for success must test `>= 0`.
- **0.27** (video, round 2, D77's amendment): `decoded` at the end of `struct fw89_video_stats`
  (`video.h`); `fw89_video_name` and `fw89_video_probe` also take MPEG transport and program
  streams and Ogg Theora. `video.h` plays H.265 (8-bit), MPEG-1/2 and Theora, and sound in Opus,
  Vorbis, FLAC, multichannel AAC and AC-3 (mixed to stereo); a sound it can't decode plays
  silent (`info.sound` false).
- **0.28** (the IMEI): `imei` at the end of `struct fw89_device` (`device.h`), the phone's IMEI
  from its flash's OTP (doc/hw/imei.md), or "" when the boot could not read a valid one.
- **0.29** (the text and hex viewer, D79): `FW89_TEXT_MONO` in `enum fw89_text_style` (the
  caption's font in cells of one width), `fw89_text_width` and `fw89_text_line` (what a text
  element's line takes), `fw89_panel_area` (the space inside a panel's padding) in `ui.h`;
  `fw89_title_pill` outside build changes the pill on screen in place.
- **0.30** adds the terminal body, scrollback and command line functions in `ui.h`.
- **0.31** adds serial command submission and completion to the terminal in debug builds.
- **0.32** (the picture viewer's zoom and speed, D76 amended 2026-12-11): `crop` and `flags` at
  the end of `struct fw89_picture_opts` (`picture.h`): a part of the picture decoded on its own,
  `FW89_PICTURE_OPEN_PREVIEW` (only a JPEG's Exif thumbnail) and `FW89_PICTURE_OPEN_NATIVE` (a
  JPEG at its decoder's own scale, without a second scaling); `FW89_ICON_MAGNIFYING_GLASS_PLUS`
  and `FW89_ICON_MAGNIFYING_GLASS_MINUS` in `icons.h`.
- **0.33** (the video player's technical overlay): `profile`, `level`, `pix_fmt` and
  `audio_profile` at the end of `struct fw89_video_info` (`video.h`): the picture's profile and
  level, the decoded pictures' format and the AAC profile, "" when unknown; the picture's may
  come only with its first decoded frame, so `fw89_video_info` is worth calling again.
- **0.34** (display-path spike, doc/spikes/S-display-path.md): `fw89_el_refresh_area`
  (`ui.h`), an image's changed rectangle, and `fw89_java_frame_area` (`java.h`), the MIDlet
  frame's changed rectangle; with the debug prototype switches off they behave as
  `fw89_el_refresh` and `fw89_java_frame` (the whole image).
- **0.35** (YUV on the DIF, doc/spikes/S-display-path.md): `fw89_video_frame_direct`
  (`video.h`): the newest picture straight to the panel, its colours converted by the display;
  use `fw89_video_frame` if the direct path is unavailable.
- **0.36** (Archives) adds worker-thread listing, extraction and ZIP creation with `fw89_archive_read` and `fw89_archive_zip` (`archive.h`).
- **0.37** (the MIDlet frame in ARGB8888, D88): `fw89_java_frame_el` and `fw89_java_frame_show`
  (`java.h`) replace `fw89_java_frame` and `fw89_java_frame_area`. The app no longer copies the
  frame into an RGB565 surface: the element shows javad's buffer where it is (its pixel format
  is not part of the API), and each show sends what changed straight to the panel when nothing
  covers it, or lets the UI draw it under what covers it.
- **0.38** adds `FW89_SYS_RAM_WIDGET` (`settings.h`). Set it to 1 to show free RAM in the
  status bar or 0 to hide it (the default).
- **0.39** adds `fw89_has_card_slot()` for distinguishing an empty slot from a phone without one.
- **0.53** adds the microphone: `fw89_audio_capture_start`, `_read`, `_dropped` and `_stop`
  (`fw89/audio.h`, doc/audiod.md "Capture").
- **0.54** (friendly names, D111 amended 2026-12-19): `FW89_TITLE` in `fw89/package.h`, the
  manifest's `title=` record (also `fw89pkg.py elf` and `pkg --title`), an English name shown in
  every UI language in the phone's lists of apps and packages. Modules without one show their
  names.
- **0.55** adds the folder picker, `fw89_folder_pick` and `fw89_folder_display` (`ui.h`,
  doc/ui/README.md "Folder picker"), and the screenshot location, `fw89_screenshot_folder`,
  `_chosen` and `_set` (`fs.h`), which Settings → Storage chooses with it.
- **0.56** adds the Bluetooth calls `fw89_bluetooth_share`, `fw89_bluetooth_ssh_control`,
  `fw89_bluetooth_bond`, `fw89_bluetooth_gamepad` and `fw89_bluetooth_bonds` (`bluetooth.h`, D142).
- **0.70** adds timed vibration with `fw89_app_vibrate` in `app.h`.
- **0.69** adds `fw89_error` (`ui.h`): an error in a dialog over every screen until OK
  (doc/ui/README.md "Errors"); `fw89_toast` is for what the user may miss, and shows up to three
  lines. The centre key presses a `fw89_dialog`'s only softkey.
- **0.68** is what a messenger needed (D144). `ui.h`: `fw89_file_pick`, the folder picker choosing a
  file; `fw89_secret_push`, an editor for passwords; and for panels that lay out texts of any length
  `fw89_text_lines`, `fw89_ui_gap`, `fw89_el_set_width` and `fw89_el_set_lines`. `app.h`:
  `fw89_open_file` opens a file in the app for its type, as Files does. `fs.h`: `fw89_file_kind`.
  `emoji.h`: a library of colour emoji that all text of the UI is drawn with. A send on a
  non-blocking socket no longer waits, and picking an installed app that runs in the background
  brings it to the front.
- **0.67** adds `fw89_textview_wrap`: a text view without line wrapping scrolls sideways. 3 and 9 page
  every text view.
- **0.66** moves where the IMEI came from out of `struct fw89_device` into
  `fw89_device_imei_source` (`device.h`): 0.49 had appended the field without a new structure
  version, so `fw89_device_info` wrote past the buffer of a package built with 0.47 or 0.48. The
  structure is version 2 and packages with version 1 still link. `FW89_EV_PIN` (`bus.h`) has two
  more results, `FW89_PIN_ERROR` (the card did not answer) and `FW89_PIN_ASKED` (the SIM asks, with
  the tries left): a package that knows neither should ignore a result it doesn't know.
  `struct fw89_bluetooth_details` is version 2 for the `get_percent` it got at version 1. It adds
  `fw89_sim_name` (`device.h`) for the core apps.
- **0.65** adds `fw89_textview_log`, a text view in a smaller font that opens at its end, and
  `FW89_SYS_LOGGING`. `fw89_telephony_transmit_set` answers -ENOTSUP: nothing in the UI turns GSM
  transmit off any more (D38).
- **0.64** adds fw89_bluetooth_search for continuous device and name discovery.
- **0.63** adds fw89_bluetooth_speed for checking and testing the controller UART rate.
- **0.62** adds fw89_bluetooth_mode for selecting a saved device’s service independently of Connect.
- **0.61** adds fw89_bluetooth_local and fw89_bluetooth_options for the
  local name, visibility, device type and per-device codec preferences.
- **0.60** adds `fw89_bluetooth_details` and `fw89_bluetooth_start` for service
  selection, PIN prompts on demand, session-specific switch confirmation,
  peer name, listener countdown, negotiated audio format and PAN addresses.
  Pass zero to start only when idle. To replace a link after confirmation,
  pass the session observed before asking. Object Push returns a transfer ID.
- **0.59** adds `fw89_bluetooth_preferences` and `fw89_bluetooth_find_profiles`
  for saved devices, plus `fw89_bluetooth_send` and `fw89_bluetooth_transfer` for
  outgoing Object Push and progress or cancellation by transfer ID.
- **0.58** adds `fw89_bluetooth_devices` (up to 32 entries, capacity in devices)
  and `fw89_bluetooth_profile` (active service), plus `fw89_bluetooth_stop_search`. The original status still returns
  the first eight entries.
- **0.57** adds `fw89_video_open_ex` and `fw89_video_can_smooth` in `fw89/video.h`:
  `FW89_VIDEO_SMOOTH` allows a smaller decode size and `FW89_VIDEO_DIRECT` enables
  experimental direct display on S75 for this handle; the original open call uses zero flags.
  It also adds `fw89_video_frame_rgb_direct`: an unobscured frame in the panel's normal RGB565
  format without enabling YUV; the caller falls back to `fw89_video_frame` when it returns −1.
- **0.52** adds `fw89_copy_text` for the volatile prose clipboard and the panel flags
  `FW89_EL_COMPACT` and `FW89_EL_ACTIVE` for small selectable cells.
- **0.51** adds `fw89_prose_push` for non-sensitive text, T9 settings and the personal
  dictionary calls in `fw89/t9.h`. Existing editors keep multi-tap.
- **0.50** (the /app layout, D111 as amended 2026-12-19): `/app/bin` holds only programs, every
  console program and UI app as `<name>.elf` (also a package's head, before shown as
  `<name>.pkg89`), still run by bare name from the terminal's PATH and by
  `fw89_program_start`/`fw89_app_start_file`. The new `/app/packages` holds one
  `<package>.pkg89` per installed package (single modules, libraries and the image's default
  packages too), the file to copy and install elsewhere. `/app/lib` and `/app/share/<package>/`
  are unchanged. The terminal runs a UI app's `.elf` too (it opens as an app), `x.elf` and
  `./x.elf` from its working directory, and an installed program by its bare name with or
  without `.elf`.
- **0.49** (the IMEI from the EEPROM, doc/hw/imei.md): `imei_from` at the end of
  `struct fw89_device` (`device.h`): "otp", or "eeprom 76" / "eeprom 5009" when the flash's OTP
  gave none and the stock's encrypted copy in the EEPROM did; "" when `imei` is unknown. About
  shows the EEPROM's in brackets after the IMEI.
- **0.48** (GSM transmit, D38): `fw89_telephony_transmit_get` and `fw89_telephony_transmit_set`
  in `bus.h` (`struct fw89_transmit`, `enum fw89_transmit_refusal`): the owner's transmit switch
  kept for the next start, whether this session transmits and why on was refused (the IMEI not
  read, the transmit calibration missing or invalid). The switch went in 0.65.
  `fw89_restart` in `app.h`: the END menu's Restart, for an app that offers one.
- **0.47** (packages, D111): `fw89/package.h` (the manifest macros of loadable modules,
  [guide.md](guide.md)) and `fw89/abi.h`; every public structure carries a version,
  `FW89_STRUCT_V_<NAME>`, which the phone checks when it links a module. `fw89/program.h` runs
  modules from files: `fw89_program_start`/`_poll`/`_stop` (a console program with its stdin and
  stdout on pipes), `fw89_app_start_file` (a UI app) and `fw89_module_kind`.
  `fw89_video_open` may answer -ENOPKG: the phone plays videos with the "ffmpeg" library package
  installed only (the S66).
- **0.46** (interrupted formats, test free space): `fw89_interrupted_drives` in `device.h`, the
  internal drives mounted read-only because their last format was cut (D125); Settings > Storage
  offers to format them. `fw89_fs_space` in `fs.h`, a volume's free and total bytes, which the
  test setting `free=fixed` holds at half the total (Files' and the switcher's goldens).
- **0.45** (system log): `fw89_system_log` in `device.h`, the system log's newest lines from its
  RAM ring, also while `/data` is not mounted (the Developer app's System log page).
- **0.44** (Java scaling): `scale` at the end of `struct fw89_java_options` (`java.h`), an
  `enum fw89_java_scale`: how a MIDlet's canvas smaller than the screen is scaled up
  ([doc/java.md](../doc/java.md) "Scaling"); kept in the suite's options file as `scale=`.
  After it `platform`, an `enum fw89_java_platform`: the `microedition.platform` the suite
  reads, FW89's own or the phone's `SIE-<model>/<version>` ("System properties"; `platform=`).
  Java's folders: `FW89_JAVA_FOLDER` ("Java", on the phone and the card, a folder per game)
  and `FW89_JAVA_DIR`, now `/data/Java`, the phone's; FW89's own Java files moved to
  `/data/fw89var/java`.
- **0.43** adds `fw89/cell.h`: the cell monitor's data (`fw89_cell_get`) and lines
  (`fw89_cell_rows`, `fw89_cell_line`), from the GSM stack; `-ENOSYS` without a telephony build
  ([doc/gsm-cell-monitor.md](../doc/gsm-cell-monitor.md)).
- **0.42** adds the SIM Toolkit menu interface in `fw89/sim_menu.h`.
- **0.41** adds `fw89/ussd.h` for one USSD session at a time. Read its latest response with `fw89_ussd_get`.
- **0.40** adds `fw89/sms.h` for single text SMS, `FW89_EV_SMS` with the changed id, and
  `digits` and `count` in `fw89_editor_def` for phone numbers and encoded text length.

## The function table and the exports

Modules import by name (D111): the firmware's export table, generated by
`tools/sdk/gen_api_table.py --exports-c` at build time, holds every public function and the C
library names of `sdk/exports-libc.txt`, each with the versioned structures it passes.

`sdk/fw89_api_table.h` is `struct fw89_api`: the version, the count and one pointer per public
function, generated by `tools/sdk/gen_api_table.py` from the headers (D16; modules don't use it).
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
