/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/contacts.h>

#ifdef __cplusplus
extern "C" {
#endif

fw89_contact_job *fw89_contact_import_start(const char *path);

/* Goes on for about ms milliseconds (the last step, which puts the new file in place, takes as
   long as saving a contact). More than 0: how far it is, per mille. 0: done, and *out filled. Else
   nothing was added: -EBADMSG (no contact in the file), -E2BIG (over FW89_CONTACT_MAX_COUNT with those
   there), or another negative errno. With 0 or less job is gone. */
int fw89_contact_import_step(fw89_contact_job *job, unsigned ms, struct fw89_contact_import *out);

/* Gives up; job may be NULL. An app that closes must do so. */
void fw89_contact_import_cancel(fw89_contact_job *job);

/* Writes all contacts to a vCard 3.0 file. Returns their number or a negative errno. */
int fw89_contact_export_all(const char *path);

/* Renames a damaged file, so that contacts can be kept again. Its new path goes to path; it can
   still be imported, as far as it is readable. 0, or a negative errno. */
int fw89_contact_set_aside_damaged_file(char *path, size_t len);

int fw89_contact_birthday(uint32_t id, struct fw89_birthday *out);

/* The list of fw89_contact_picker_push() stands on this contact when it shows again, if it has it. */
void fw89_contact_picker_focus(fw89_screen *s, uint32_t id);

/* fw89_contact_save() with the birthday; -EINVAL too when it is no date. */
int fw89_contact_save_birthday(struct fw89_contact *c, const struct fw89_birthday *b);

#ifdef __cplusplus
}
#endif
