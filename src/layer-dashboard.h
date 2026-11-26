#pragma once

#include "ha-status-model.h"
#include "wallpaper.h"

#include <adwaita.h>

typedef struct _HaLayerDashboard HaLayerDashboard;

typedef void (*HaDashboardSummaryCallback) (gboolean    ha_live,
                                            const char *weather_summary,
                                            const char *ha_summary,
                                            const char *room_summary,
                                            gpointer    user_data);

typedef void (*HaDashboardOverlayAction) (gpointer user_data);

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
