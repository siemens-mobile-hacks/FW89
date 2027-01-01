/* SPDX-License-Identifier: MIT */
/*
 * A PDF page read on a thread of its own: the file opened (or a PDF already open), the page's
 * layout and reflowed text. The app polls for the end; dropping a job doesn't
 * wait for it: the thread stops after the step it is in and frees what it made.
 */
#pragma once
#include <fw89/work.h>
#include <stdbool.h>
#include <fw89/picture.h>
#include "pdf.h"

struct pdf_job;

/* Opens path (pdf NULL), or reads page of pdf, which the job then owns until finished or
   dropped. NULL with *err (a negative errno) without memory or a thread; pdf stays the
   caller's. */
struct pdf_job *pdf_job_start(const char *path, struct pdf *pdf, unsigned page,
        const struct fw89_picture_options *box, int *err, fw89_app *app, int notify);
bool pdf_job_done(const struct pdf_job *j);
/* Once done: hands over the PDF, the page's text and its picture (any may be NULL) and frees the
   job; returns 0, or the open's negative errno. */
int pdf_job_finish(struct pdf_job *j, struct pdf **pdf, char **text, struct bitmap **scan);
/* Lets go of a job, done or not, at once. */
void pdf_job_drop(struct pdf_job *j);
