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

void ha_cairo_paint_surface_masked (cairo_t         *cr,
                                    cairo_surface_t *surf,
                                    double           offset_x,
                                    double           offset_y,
                                    double           target_w,
                                    double           target_h,
                                    cairo_pattern_t *mask_pat);

void ha_cairo_paint_progressive_blur (cairo_t     *cr,
                                      HaWallpaper *wp,
                                      double       offset_x,
                                      double       offset_y,
                                      double       target_w,
                                      double       target_h,
                                      double       y_sharp,
                                      double       y_deep,
                                      double       max_alpha);

GtkWidget *ha_glass_wrap (HaWallpaper *wp,
                         GtkWidget   *root_ref,
                         double       radius,
                         GtkWidget   *child);
