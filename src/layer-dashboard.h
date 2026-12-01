#pragma once

#include "ha-status-model.h"
#include "wallpaper.h"

#include <adwaita.h>
#include <json-glib/json-glib.h>

typedef struct _HaLayerDashboard HaLayerDashboard;

typedef void (*HaDashboardSummaryCallback) (gboolean    ha_live,
                                            const char *weather_summary,
                                            const char *ha_summary,
                                            const char *room_summary,
                                            gpointer    user_data);

typedef void (*HaDashboardOverlayAction) (gpointer user_data);
typedef void (*HaDashboardDeviceCallback) (JsonObject *card, gpointer user_data);
typedef void (*HaDashboardDrawerCallback) (const char *tab_name, gpointer user_data);
typedef void (*HaDashboardModelCallback) (JsonObject *root, gpointer user_data);
typedef void (*HaDashboardMotionCallback) (gboolean active, gpointer user_data);

HaLayerDashboard *ha_layer_dashboard_new (GtkApplication             *app,
                                          gboolean                    windowed,
                                          HaWallpaper                *wallpaper,
                                          HaDashboardOverlayAction    on_open_controls,
                                          HaDashboardOverlayAction    on_open_apps,
                                          HaDashboardOverlayAction    on_open_voice,
                                          HaDashboardOverlayAction    on_open_settings,
                                          HaDashboardOverlayAction    on_open_standby,
                                          HaDashboardOverlayAction    on_open_wallpaper,
                                          HaDashboardSummaryCallback  on_summary,
                                          gpointer                    user_data);

void ha_layer_dashboard_free (HaLayerDashboard *dashboard);

GtkWindow *ha_layer_dashboard_get_window (HaLayerDashboard *dashboard);
GtkWidget *ha_layer_dashboard_get_root_widget (HaLayerDashboard *dashboard);

void ha_layer_dashboard_refresh (HaLayerDashboard *dashboard);
void ha_layer_dashboard_update_diagnostics (HaLayerDashboard  *dashboard,
                                            const HaStatusModel *model);
void ha_layer_dashboard_scroll_home (HaLayerDashboard *dashboard);
void ha_layer_dashboard_scroll_to_page (HaLayerDashboard *dashboard, guint page_index);
JsonObject *ha_layer_dashboard_find_card (HaLayerDashboard *dashboard,
                                          const char       *card_id);
void ha_layer_dashboard_set_device_callback (HaLayerDashboard          *dashboard,
                                             HaDashboardDeviceCallback  callback,
                                             gpointer                   user_data);
void ha_layer_dashboard_set_activity_callback (HaLayerDashboard         *dashboard,
                                               HaDashboardOverlayAction  callback,
                                               gpointer                  user_data);
void ha_layer_dashboard_set_layout_picker_callback (HaLayerDashboard         *dashboard,
                                                    HaDashboardOverlayAction  callback,
                                                    gpointer                  user_data);
void ha_layer_dashboard_set_surface_tone_callback (HaLayerDashboard         *dashboard,
                                                   HaDashboardOverlayAction  callback,
                                                   gpointer                  user_data);
void ha_layer_dashboard_set_drawer_callback (HaLayerDashboard          *dashboard,
                                             HaDashboardDrawerCallback  callback,
                                             gpointer                   user_data);
void ha_layer_dashboard_set_model_callback (HaLayerDashboard         *dashboard,
                                            HaDashboardModelCallback  callback,
                                            gpointer                  user_data);
void ha_layer_dashboard_set_motion_callback (HaLayerDashboard          *dashboard,
                                             HaDashboardMotionCallback  callback,
                                             gpointer                   user_data);
void ha_layer_dashboard_set_animation_speed (HaLayerDashboard *dashboard, double speed);
JsonObject *ha_layer_dashboard_get_model_root (HaLayerDashboard *dashboard);
void ha_layer_dashboard_tick_clock (HaLayerDashboard *dashboard);
void ha_layer_dashboard_step_face (HaLayerDashboard *dashboard, int dir);

void ha_layer_dashboard_set_edit_mode (HaLayerDashboard *dashboard, gboolean edit_mode);
gboolean ha_layer_dashboard_get_edit_mode (const HaLayerDashboard *dashboard);
gboolean ha_layer_dashboard_is_light_surface (HaLayerDashboard *dashboard);
