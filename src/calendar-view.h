#pragma once

#include <gtk/gtk.h>

GtkWidget *ha_calendar_view_new (void);
void       ha_calendar_view_set_palette (GtkWidget *cal,
                                         gboolean   dark_mode,
                                         gboolean   red_mode,
                                         double     accent_r,
                                         double     accent_g,
                                         double     accent_b);
void       ha_calendar_view_refresh (GtkWidget *cal);
