#pragma once

#include "ha-glass-optics.h"
#include "wallpaper.h"

#include <gtk/gtk.h>

GdkTexture *ha_glass_gl_render_tile (GtkWidget                 *widget,
                                     HaWallpaper               *wp,
                                     const HaGlassOpticsParams *p,
                                     gboolean                   use_base_as_sharp,
                                     gboolean                   use_soft_as_primary);
