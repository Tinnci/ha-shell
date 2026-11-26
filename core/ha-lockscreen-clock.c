#include "ha-lockscreen-clock.h"

#include "ha-i18n.h"

void
ha_lockscreen_clock_format (GDateTime *now,
                            char     **time_text,
                            char     **date_text)
{
  g_return_if_fail (now != NULL);

  if (time_text != NULL)
    *time_text = g_date_time_format (now, "%H:%M");
  if (date_text != NULL)
    *date_text = ha_i18n_format_date_text (now);
}
