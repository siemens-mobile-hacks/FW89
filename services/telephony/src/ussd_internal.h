/* SPDX-License-Identifier: MIT */
#pragma once

#include <bus/bus.h>

void telephony_ussd_start(void);
void telephony_ussd_publish(struct bus *bus);
