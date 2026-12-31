/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/work.h>

bool ui_work_accepts(const fw89_app *app);
bool ui_work_pending(const fw89_app *app);
bool ui_work_tick(void);
void ui_work_cancel_app(fw89_app *app);
