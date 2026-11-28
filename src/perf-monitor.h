#pragma once

#include <gtk/gtk.h>

typedef struct _HaPerfMonitor HaPerfMonitor;

HaPerfMonitor *ha_perf_monitor_new (GtkWidget *target_widget);
void ha_perf_monitor_free (HaPerfMonitor *mon);

GtkWidget *ha_perf_monitor_get_hud_widget (HaPerfMonitor *mon);
void ha_perf_monitor_set_hud_visible (HaPerfMonitor *mon, gboolean visible);
gboolean ha_perf_monitor_get_hud_visible (const HaPerfMonitor *mon);

void ha_perf_monitor_mark_interaction (HaPerfMonitor *mon);
void ha_perf_monitor_set_motion_active (HaPerfMonitor *mon, gboolean active);
