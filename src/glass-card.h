#pragma once

#include "wallpaper.h"

#include <gtk/gtk.h>

GtkWidget *ha_glass_wrap (HaWallpaper *wp,
                         GtkWidget   *root_ref,
                         double       radius,
                         GtkWidget   *child);
