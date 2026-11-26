#pragma once

#include <gtk/gtk.h>

typedef struct _HaLayerDashboard HaLayerDashboard;

typedef void (*HaDashboardSummaryCallback) (gboolean    ha_live,
                                            const char *weather_summary,
                                            const char *ha_summary,
                                            gpointer    user_data);

typedef void (*HaDashboardOverlayAction) (gpointer user_data);

HaLayerDashboard *ha_layer_dashboard_new (GtkApplication             *app,
                                          gboolean                    windowed,
                                          HaDashboardOverlayAction    on_open_controls,
                                          HaDashboardOverlayAction    on_open_apps,
                                          HaDashboardSummaryCallback  on_summary,
                                          gpointer                    user_data);

void ha_layer_dashboard_free (HaLayerDashboard *dashboard);

GtkWindow *ha_layer_dashboard_get_window (HaLayerDashboard *dashboard);
GtkWidget *ha_layer_dashboard_get_root_widget (HaLayerDashboard *dashboard);

void ha_layer_dashboard_refresh (HaLayerDashboard *dashboard);
void ha_layer_dashboard_set_night_mode (HaLayerDashboard *dashboard, gboolean night_mode);
