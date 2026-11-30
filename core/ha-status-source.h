#pragma once

#include <gio/gio.h>

typedef struct _HaStatusSource HaStatusSource;

typedef void (*HaStatusSourceRefreshFunc) (gpointer user_data);
typedef void (*HaStatusSourceVoiceDeltaFunc) (const char *delta_json, gpointer user_data);
typedef void (*HaStatusSourceDashboardFunc) (gpointer user_data);
typedef void (*HaStatusSourceUiCardFunc) (const char *card_json, gpointer user_data);

char *ha_status_source_default_path (void);

char *ha_status_source_default_model_path (void);

char *ha_status_source_resolve_runtime_path (const char *env_var, const char *filename);

char *ha_status_source_resolve_watch_path (const char *path);

gboolean ha_status_source_monitor_event_should_refresh (GFileMonitorEvent event_type);

HaStatusSource *ha_status_source_new (HaStatusSourceRefreshFunc refresh_func,
                                      gpointer                  user_data);

void ha_status_source_set_voice_delta_callback (HaStatusSource               *source,
                                                HaStatusSourceVoiceDeltaFunc  delta_func,
                                                gpointer                      user_data);

void ha_status_source_set_dashboard_callback (HaStatusSource              *source,
                                              HaStatusSourceDashboardFunc  dashboard_func,
                                              gpointer                     user_data);

void ha_status_source_set_ui_card_callback (HaStatusSource            *source,
                                            HaStatusSourceUiCardFunc   ui_card_func,
                                            gpointer                   user_data);

gboolean ha_status_source_is_sse_connected (HaStatusSource *source);

const char *ha_status_source_status_path (HaStatusSource *source);

const char *ha_status_source_model_path (HaStatusSource *source);

void ha_status_source_free (HaStatusSource *source);
