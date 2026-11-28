#pragma once

#include "wallpaper.h"

#include <gtk/gtk.h>

#define HA_RADIUS_HERO          26.0
#define HA_RADIUS_OUTER         34.0
#define HA_RADIUS_INNER         20.0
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

void ha_cairo_smooth_rounded_rect_corners (cairo_t *cr,
                                           double   x,
                                           double   y,
                                           double   w,
                                           double   h,
                                           double   r_tl,
                                           double   r_tr,
                                           double   r_br,
                                           double   r_bl);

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

GtkWidget *ha_glass_wrap_corners (HaWallpaper *wp,
                                  GtkWidget   *root_ref,
                                  double       r_tl,
                                  double       r_tr,
                                  double       r_br,
                                  double       r_bl,
                                  GtkWidget   *child);

guint64 ha_glass_surface_get_total_bakes (void);
guint64 ha_glass_surface_get_gl_bakes (void);
