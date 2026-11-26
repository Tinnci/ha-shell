#pragma once

#include <glib.h>

void ha_lockscreen_clock_format (GDateTime *now,
                                 char     **time_text,
                                 char     **date_text);
