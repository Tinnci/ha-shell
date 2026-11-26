#pragma once

#include "wallpaper.h"

#include <gtk/gtk.h>

#define HA_RADIUS_HERO          26.0
#define HA_RADIUS_CARD          24.0
#define HA_RADIUS_DOCK          22.0
#define HA_RADIUS_MINI_TILE     14.0
#define HA_RADIUS_PREVIEW       14.0
#define HA_RADIUS_ICON_SHORTCUT 14.0
#define HA_RADIUS_ICON_DOCK     12.0
#define HA_RADIUS_ICON_SM        7.0
#define HA_RADIUS_ICON_XS        6.0

void ha_cairo_smooth_rounded_rect (cairo_t *cr,
                                   double   x,
                                   double   y,
                                   double   w,
                                   double   h,
                                   double   r);

GtkWidget *ha_glass_wrap (HaWallpaper *wp,
                         GtkWidget   *root_ref,
                         double       radius,
                         GtkWidget   *child);
