/* SPDX-License-Identifier: MIT */
/*
 * Where FW89 keeps its own files (doc/decisions.md D113): everything under FW89_VAR on /data,
 * nothing else on /data and nothing on /cache or /config. The user's folders (music, Sounds,
 * Java, pictures...) are not here. Apps see the same root as FW89_FOLDER_SYSTEM (sdk/include/fw89/fs.h);
 * test_sdk checks that the two agree.
 */
#ifndef FW89_PLATFORM_PATHS_H
#define FW89_PLATFORM_PATHS_H

#define FW89_VAR           "/data/fw89var"
#define FW89_VAR_LOGS      FW89_VAR "/logs"      /* dmesg, crash reports, powerd's charging log */
#define FW89_VAR_SETTINGS  FW89_VAR "/settings"  /* lib/settings' files, the wallpaper, PAN bonds */
#define FW89_VAR_APPS      FW89_VAR "/apps"      /* a folder for each app (FW89_FOLDER_APPS) */
#define FW89_VAR_JAVA      FW89_VAR "/java"      /* record stores, suite options, VM switches */
#define FW89_VAR_CACHE     FW89_VAR "/cache"     /* mediad's files, the Java list and its icons */
#define FW89_VAR_TELEPHONY FW89_VAR "/telephony" /* the GSM stack's configuration */
#define FW89_VAR_SMS       FW89_VAR "/sms"       /* the SMS store's own state */
#define FW89_VAR_TEST      FW89_VAR "/test"      /* the debug commands' file-system tests */

/* The system log while /data is not a mounted sieffs but the card is (D113): dmesg.log goes to the
   card, and back to FW89_VAR_LOGS when /data mounts. */
#define FW89_CARD_VAR      "/card/fw89var"
#define FW89_CARD_APPS     FW89_CARD_VAR "/apps"
#define FW89_CARD_LOGS     FW89_CARD_VAR "/logs"

/* The drives in the order in which every list has them: the USB disks and the OBEX folders here, the
   apps' lists by enum fw89_drive (sdk/include/fw89/fs.h; test_sdk checks that the two agree). A
   further drive goes before PLATFORM_DRIVE_APPS. */
enum platform_drive {
	PLATFORM_DRIVE_DATA,
	PLATFORM_DRIVE_CACHE,
	PLATFORM_DRIVE_CONFIG,
	PLATFORM_DRIVE_APPS, /* /app, the installed packages */
	PLATFORM_DRIVE_CARD,
	PLATFORM_DRIVES
};

#endif
