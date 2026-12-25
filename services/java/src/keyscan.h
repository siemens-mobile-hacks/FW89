/* SPDX-License-Identifier: MIT */
/* Which phones a MIDlet suite was written for (keyscan.c, fw89.midp.Keys, fw89.midp.Centre). */
#ifndef FW89_SERVICES_JAVA_KEYSCAN_H
#define FW89_SERVICES_JAVA_KEYSCAN_H

#include <stdbool.h>
#include <stddef.h>

/* The key codes its code compares with. */
#define JAVA_KEYSCAN_SIEMENS_KEYS 0x01 /* -59..-62, the Siemens arrows, or its soft keys */
#define JAVA_KEYSCAN_NOKIA_KEYS 0x02 /* -6 and -7, the Nokia soft keys */
#define JAVA_KEYSCAN_MOTOROLA_KEYS 0x04 /* -20, -21, -22, Motorola's select and soft keys */
/* The vendor packages it names. */
#define JAVA_KEYSCAN_SIEMENS_API 0x10
#define JAVA_KEYSCAN_NOKIA_API 0x20 /* com.nokia.mid, Sony Ericsson's and MascotCapsule's */
#define JAVA_KEYSCAN_MOTOROLA_API 0x40
#define JAVA_KEYSCAN_SAMSUNG_API 0x80
/* It asks a canvas for its size: getWidth() or getHeight() of Displayable, Canvas, GameCanvas
   (MIDP's or Siemens'), Nokia's FullCanvas, or a class of the jar that extends one (D74). */
#define JAVA_KEYSCAN_SCREEN_SIZE 0x100

/* The bits of the jar at path, or -errno. platform_jar has FW89's classes (JAVA_MIDP_JAR). */
int java_keyscan(const char *path, const char *platform_jar);
/* Whether the jar scanned last needs its own copy of the vendor's class ("com/nokia/mid/ui/X")
   and not FW89's: the copy extends a class only the jar has. */
bool java_suite_class(const char *name, size_t len);
void java_suite_classes_clear(void);

#endif
