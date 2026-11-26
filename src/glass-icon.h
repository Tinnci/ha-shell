#pragma once

#include "wallpaper.h"

#include <gio/gio.h>
#include <gtk/gtk.h>

typedef enum {
  HA_GLASS_TINT_AMBER = 0,
  HA_GLASS_TINT_ROSE,
  HA_GLASS_TINT_INDIGO,
  HA_GLASS_TINT_TEAL,
  HA_GLASS_TINT_BLUE,
  HA_GLASS_TINT_SLATE,
  HA_GLASS_TINT_CLEAR,
} HaGlassTint;

/** Map legacy CSS badge classes (e.g. "badge-amber") to Liquid Glass tints. */
HaGlassTint ha_glass_tint_from_class (const char *badge_class);

/** Build a Liquid Glass squircle icon wrapping a named icon. */
GtkWidget *ha_glass_icon_new (HaWallpaper *wp,
                              GtkWidget   *root_ref,
                              const char  *icon_name,
                              HaGlassTint  tint,
                              int          size_px,
                              int          glyph_px,
                              double       radius);

/** Build a Liquid Glass squircle icon wrapping an arbitrary GIcon. */
GtkWidget *ha_glass_icon_new_from_gicon (HaWallpaper *wp,
                                         GtkWidget   *root_ref,
                                         GIcon       *gicon,
                                         HaGlassTint  tint,
                                         int          size_px,
                                         int          glyph_px,
                                         double       radius);
