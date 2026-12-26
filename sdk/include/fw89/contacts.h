/* SPDX-License-Identifier: MIT */
/*
 * The phone's contacts (SDK 0.73). They are kept in one vCard file of the Contacts app, which is
 * replaced whole on every change. Every call here is for the UI thread only, and the ones that
 * change or read many contacts take a moment. The first call reads the file and keeps 24 bytes
 * per contact; the contacts themselves are read when asked for.
 *
 * A file that is damaged is never written over: every call returns -EBADMSG until
 * fw89_contact_set_aside() has renamed it.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <fw89/app.h>
#include <fw89/bus.h>

#define FW89_CONTACTS_MAX    1000
#define FW89_CONTACT_NUMBERS 3

enum fw89_number_kind {
	FW89_NUMBER_MOBILE,
	FW89_NUMBER_HOME,
	FW89_NUMBER_WORK,
	FW89_NUMBER_OTHER,
	FW89_NUMBER_KINDS,
};

#define FW89_STRUCT_V_CONTACT 1
struct fw89_contact {
	uint32_t id; /* until the phone restarts; 0 for a new contact */
	char name[97];
	char email[65];
	char note[193]; /* may have several lines */
	struct {
		char number[FW89_NUMBER_MAX + 1]; /* digits, *, # and a leading +; "" for none. With tones
		                                     after it: fw89_number_dialled() */
		uint8_t kind;                     /* enum fw89_number_kind */
	} numbers[FW89_CONTACT_NUMBERS];
};

/* The number of contacts, or a negative errno. */
int fw89_contact_count(void);
/* Goes up with every change. */
uint32_t fw89_contact_generation(void);
/*
 * The ids of the contacts a query finds, by name (fw89_collate()'s order), at most max. Returns
 * how many there are, which can be more than max, or a negative errno. A query is compared with
 * the start of each word of the name, where a digit also stands for the letters on its key, Latin
 * and Cyrillic; three digits or more are looked for in the numbers too. NULL or "" finds all.
 */
int fw89_contact_search(const char *query, uint32_t *ids, unsigned max);
/* 0, -ENOENT, or another negative errno. */
int fw89_contact_get(uint32_t id, struct fw89_contact *out);
/* Adds a contact (id 0, which then gets its id) or replaces the one with that id. A contact needs
   a name. 0, -EINVAL (no name, or a number with other characters), -EILSEQ (not UTF-8), -E2BIG
   (over FW89_CONTACTS_MAX), -ENOSPC (no room in the phone's memory), -ENOENT, -EBUSY (an import
   runs), or the error of the save. */
int fw89_contact_save(struct fw89_contact *c);
int fw89_contact_delete(uint32_t id);

/* A contact's birthday (SDK 0.85). fw89_contact_save() leaves it as it was. */
#define FW89_STRUCT_V_BIRTHDAY 1
struct fw89_birthday {
	uint16_t year;      /* 0: not known */
	uint8_t month, day; /* 1 .. 12, 1 .. 31; month 0: no birthday */
	int16_t remind;     /* the minute of that day at which the phone reminds of it, or -1 */
};
int fw89_contact_birthday(uint32_t id, struct fw89_birthday *out);
/* fw89_contact_save() with the birthday; -EINVAL too when it is no date. */
int fw89_contact_save_birthday(struct fw89_contact *c, const struct fw89_birthday *b);
/* The contacts with a birthday on that day of the year, as fw89_contact_search() gives them. */
int fw89_contact_born(unsigned month, unsigned day, uint32_t *ids, unsigned max);
/*
 * Whose number it is: 1 with the name in name and the id in *id (either may be NULL), 0 when no
 * contact has it, or a negative errno. "+7 916 123-45-67", "8 916 1234567" and "1234567" are the
 * same number, a number of fewer than seven digits only itself, and a sender with letters is
 * nobody's. 0 as well when a shortened form fits several contacts.
 */
int fw89_contact_find(const char *number, char *name, size_t len, uint32_t *id);

#define FW89_STRUCT_V_CONTACT_IMPORT 1
struct fw89_contact_import {
	unsigned added;
	unsigned known;  /* already there: the same name, numbers, e-mail and note */
	unsigned failed; /* not readable, or without a name and a number */
	unsigned cut;    /* added, but with more or other numbers than a contact holds */
};
/*
 * Adds every contact of a .vcf file (vCard 2.1, 3.0 and 4.0), or none. A big file takes minutes,
 * so it is read in steps, from a timer: start, then step until it returns 0 or less. Nothing
 * changes before the last step. NULL with errno, also EBUSY while another import runs, EFBIG for a
 * file over 8 MiB, or EBADMSG when the phone's own file is damaged.
 */
typedef struct fw89_contact_job fw89_contact_job;
fw89_contact_job *fw89_contact_import_start(const char *path);
/* Goes on for about ms milliseconds (the last step, which puts the new file in place, takes as
   long as saving a contact). More than 0: how far it is, per mille. 0: done, and *out filled. Else
   nothing was added: -EBADMSG (no contact in the file), -E2BIG (over FW89_CONTACTS_MAX with those
   there), or another negative errno. With 0 or less job is gone. */
int fw89_contact_import_step(fw89_contact_job *job, unsigned ms, struct fw89_contact_import *out);
/* Gives up; job may be NULL. An app that closes must do so. */
void fw89_contact_import_cancel(fw89_contact_job *job);
/* Writes all contacts to a vCard 3.0 file. Returns their number or a negative errno. */
int fw89_contact_export(const char *path);
/* Renames a damaged file, so that contacts can be kept again. Its new path goes to path; it can
   still be imported, as far as it is readable. 0, or a negative errno. */
int fw89_contact_set_aside(char *path, size_t len);

/*
 * A list of the contacts to choose from (doc/ui/README.md, "Contacts"): digits search, the right
 * softkey clears them and then goes back.
 */
#define FW89_STRUCT_V_CONTACT_PICK 1
struct fw89_contact_pick {
	const char *title; /* NULL for "Contacts" */
	bool whole;        /* choose a contact, not a number: number is NULL */
	/* The contact chosen and its number. Return true to close the list. A contact with several
	   numbers asks which; one without any can't be chosen. */
	bool (*done)(fw89_screen *s, const struct fw89_contact *c, const char *number, void *ctx);
	/* The left softkey ("Options") and the Send key, or NULL; id is the focused contact, 0 in an
	   empty list. */
	void (*options)(fw89_screen *s, uint32_t id, void *ctx);
	void (*send)(fw89_screen *s, uint32_t id, void *ctx);
};
/* Pushes the list onto app; ctx goes to the functions. NULL when out of memory. */
fw89_screen *fw89_contact_pick(fw89_app *app, const struct fw89_contact_pick *def, void *ctx);
