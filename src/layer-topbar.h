#pragma once

#include "sys-status.h"

#include <gtk/gtk.h>

typedef struct _HaLayerTopbar HaLayerTopbar;

typedef void (*HaTopbarActionFunc) (gpointer user_data);

HaLayerTopbar *ha_layer_topbar_new (GtkApplication     *app,
                                    gboolean            windowed,
                                    HaTopbarActionFunc  on_control_center,
                                    HaTopbarActionFunc  on_voice_clicked,
                                    HaTopbarActionFunc  on_settings_clicked,
                                    gpointer            user_data);

void ha_layer_topbar_free (HaLayerTopbar *topbar);

GtkWindow *ha_layer_topbar_get_window (HaLayerTopbar *topbar);

void ha_layer_topbar_update_clock (HaLayerTopbar *topbar,
                                   const char    *time_text,
                                   const char    *date_text);

void ha_layer_topbar_update_status (HaLayerTopbar *topbar,
                                    gboolean       ha_live,
                                    const char    *weather_text,
                                    const char    *ha_text,
                                    const char    *voice_text,
                                    gboolean       voice_active);

void ha_layer_topbar_update_sys (HaLayerTopbar     *topbar,
                                 const HaSysStatus *sys);

void ha_layer_topbar_set_home_callback (HaLayerTopbar      *topbar,
                                        HaTopbarActionFunc  on_home_clicked,
                                        gpointer            user_data);

void ha_layer_topbar_set_layout_callback (HaLayerTopbar      *topbar,
                                          HaTopbarActionFunc  on_layout_clicked,
                                          gpointer            user_data);

void ha_layer_topbar_update_running_apps (HaLayerTopbar *topbar,
                                          guint          running_count);

void ha_layer_topbar_set_light_surface (HaLayerTopbar *topbar,
                                        gboolean       light);

void ha_layer_topbar_set_dusk_cue (HaLayerTopbar *topbar,
                                   gboolean       active);
