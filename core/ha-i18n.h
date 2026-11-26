#pragma once

#include <glib.h>

gboolean ha_i18n_language_is_zh (void);

const char *ha_i18n_tr (const char *key);

char *ha_i18n_format_date_text (GDateTime *now);
