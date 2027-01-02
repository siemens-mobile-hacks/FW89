/* SPDX-License-Identifier: MIT */
/*
 * Packages and programs (D111, sdk/guide.md). A module is a relocatable ELF file made by
 * tools/sdk/fw89pkg.py, .elf for a program or an app and .so for a library; these macros write what the phone needs to know about it into its
 * .fw89.manifest section (NUL-separated "key=value" records) and name a library's exports in
 * .fw89.exports. One FW89_CONSOLE_PROGRAM, FW89_APP or FW89_LIBRARY per module; the rest are optional.
 *
 *   FW89_CONSOLE_PROGRAM("hello", "1.0");               a console program: int main(int argc, char **argv)
 *   FW89_APP("notes", "1.2", fw89_app_notes); a UI app: its struct fw89_app_definition
 *   FW89_LIBRARY("readers", "2.0");             a library: FW89_EXPORT each function it offers
 *   FW89_STACK_SIZE(32768);                          a console program's stack, in bytes (16384 if not)
 *   FW89_REQUIRES("readers", "2.0");            a provider and its minimum version ("core" too)
 *   FW89_OPTIONAL_LIBRARY("ffmpeg");                        a library it opens by itself while it runs
 *   FW89_EXPORT(readers_open);                  a library's export
 *   FW89_TITLE("Readers");                      the friendly name the phone's lists show
 *   FW89_OPENS_FILES_WITH_EXTENSION("md");                 open .md files in this UI app (repeatable)
 *   FW89_HIDDEN_IN_MENU;                                a UI app only other apps open: not in the Apps menu
 *
 * The title is English and shown in every UI language; without one the lists show the name.
 *
 * FW89_HOT puts a function into the module's hot code (sdk/guide.md, "Hot code"), FW89_COLD keeps
 * it out of the hot code whatever the benchmarks say.
 */
#pragma once

#include <fw89/abi.h>
#include <fw89/version.h>

#define FW89_CAT_(a, b) a##b
#define FW89_CAT(a, b)  FW89_CAT_(a, b)

#define FW89_MANIFEST_RECORD(text)                                                               \
	__attribute__((section(".fw89.manifest"), used)) static const char FW89_CAT(fw89_manifest_, \
	        __LINE__)[] = text

#define FW89_PACKAGE(name, version, kind, entry)                                                \
	FW89_MANIFEST_RECORD("name=" name "\0version=" version "\0kind=" kind "\0entry=" entry       \
	                     "\0sdk=" FW89_STR(FW89_SDK_VERSION_MAJOR) "." FW89_STR(                 \
	                             FW89_SDK_VERSION_MINOR) "\0abi=" FW89_ABI_STRUCTS "\0")

#define FW89_CONSOLE_PROGRAM(name, version)       FW89_PACKAGE(name, version, "console", "main")
#define FW89_APP(name, version, def)   FW89_PACKAGE(name, version, "ui", #def)
#define FW89_LIBRARY(name, version)       FW89_PACKAGE(name, version, "library", "")
#define FW89_STACK_SIZE(bytes)                 FW89_MANIFEST_RECORD("stack=" #bytes "\0")
#define FW89_REQUIRES(provider, version)  FW89_MANIFEST_RECORD("requires=" provider ">=" version "\0")
#define FW89_OPTIONAL_LIBRARY(library)                FW89_MANIFEST_RECORD("uses=" library "\0")
#define FW89_TITLE(text)                  FW89_MANIFEST_RECORD("title=" text "\0")
#define FW89_OPENS_FILES_WITH_EXTENSION(ext)          FW89_MANIFEST_RECORD("extension=" ext "\0")
/* Eligible for explicit selection as home. Installation alone never activates it. */
#define FW89_LAUNCHER FW89_MANIFEST_RECORD("launcher=1\0")
#define FW89_HIDDEN_IN_MENU                       FW89_MANIFEST_RECORD("hidden=1\0")
/* Declare once per widget, independently of app startup. Size is "small", "large"
 * or "both". The local id (1-15 lower-case letters, digits, _ or -) is persistent. */
#define FW89_WIDGET_RECORD(id, size, title) "widget=" id ":" size ":" title "\0"
#define FW89_WIDGET(id, size, title) FW89_MANIFEST_RECORD(FW89_WIDGET_RECORD(id, size, title))
#define FW89_EXPORT(symbol)                                                                       \
	__attribute__((section(".fw89.exports"), used)) static const char FW89_CAT(fw89_export_,    \
	        symbol)[] = #symbol

#define FW89_HOT  __attribute__((section(".fw89.hot"), noinline))
#define FW89_COLD __attribute__((cold))
