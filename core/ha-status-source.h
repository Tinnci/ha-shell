#pragma once

#include <gio/gio.h>

typedef struct _HaStatusSource HaStatusSource;

typedef void (*HaStatusSourceRefreshFunc) (gpointer user_data);

char *ha_status_source_default_path (void);

char *ha_status_source_default_model_path (void);

char *ha_status_source_resolve_runtime_path (const char *env_var, const char *filename);

char *ha_status_source_resolve_watch_path (const char *path);

gboolean ha_status_source_monitor_event_should_refresh (GFileMonitorEvent event_type);

HaStatusSource *ha_status_source_new (HaStatusSourceRefreshFunc refresh_func,
                                      gpointer                  user_data);

const char *ha_status_source_status_path (HaStatusSource *source);

const char *ha_status_source_model_path (HaStatusSource *source);

void ha_status_source_free (HaStatusSource *source);
