#pragma once

#include <gtk/gtk.h>

typedef enum {
  HA_ANALOG_CLOCK_LIQUID_GLASS = 0,
  HA_ANALOG_CLOCK_LIGHT_NUMERALS,
  HA_ANALOG_CLOCK_BORDERLESS,
} HaAnalogClockStyle;

GtkWidget *ha_analog_clock_new (HaAnalogClockStyle style, gboolean dark_ink);
void       ha_analog_clock_set_dark_ink (GtkWidget *clock_widget, gboolean dark_ink);
void       ha_analog_clock_tick (GtkWidget *clock_widget);
