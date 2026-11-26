#include "ha-status-source.h"

struct _HaStatusSource {
  char *status_path;
  char *model_path;
  GFileMonitor *status_monitor;
  GFileMonitor *model_monitor;
  HaStatusSourceRefreshFunc refresh_func;
  gpointer user_data;
};

static void
on_source_file_changed (GFileMonitor      *monitor,
                        GFile             *file,
                        GFile             *other_file,
                        GFileMonitorEvent  event_type,
                        HaStatusSource    *source)
{
  (void) monitor;
  (void) file;
  (void) other_file;

  if (source->refresh_func != NULL &&
      ha_status_source_monitor_event_should_refresh (event_type))
    source->refresh_func (source->user_data);
}

static GFileMonitor *
monitor_file_path (const char     *path,
                   const char     *label,
                   HaStatusSource *source)
{
  g_autoptr (GFile) file = NULL;
  g_autoptr (GError) error = NULL;
  GFileMonitor *monitor;

  file = g_file_new_for_path (path);
  monitor = g_file_monitor_file (file, G_FILE_MONITOR_NONE, NULL, &error);
  if (monitor == NULL) {
    if (error != NULL)
      g_warning ("Failed to monitor Kukui %s file '%s': %s", label, path, error->message);
    return NULL;
  }

  g_signal_connect (monitor, "changed", G_CALLBACK (on_source_file_changed), source);
  return monitor;
}

char *
ha_status_source_default_path (void)
{
  const char *override = g_getenv ("KUKUI_STATUS_FILE");

  if (override != NULL && *override != '\0')
    return g_strdup (override);

  return g_build_filename (g_get_user_state_dir (), "kukui-display", "status.ini", NULL);
}

char *
ha_status_source_default_model_path (void)
{
  const char *override = g_getenv ("KUKUI_STATUS_MODEL_FILE");

  if (override != NULL && *override != '\0')
    return g_strdup (override);

  return g_build_filename (g_get_user_state_dir (), "kukui-display", "status.json", NULL);
}

gboolean
ha_status_source_monitor_event_should_refresh (GFileMonitorEvent event_type)
{
  return event_type == G_FILE_MONITOR_EVENT_CHANGED ||
         event_type == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT ||
         event_type == G_FILE_MONITOR_EVENT_CREATED ||
         event_type == G_FILE_MONITOR_EVENT_MOVED_IN;
}

HaStatusSource *
ha_status_source_new (HaStatusSourceRefreshFunc refresh_func,
                      gpointer                  user_data)
{
  HaStatusSource *source = g_new0 (HaStatusSource, 1);

  source->status_path = ha_status_source_default_path ();
  source->model_path = ha_status_source_default_model_path ();
  source->refresh_func = refresh_func;
  source->user_data = user_data;
  source->status_monitor = monitor_file_path (source->status_path, "status", source);
  if (g_strcmp0 (source->model_path, source->status_path) != 0)
    source->model_monitor = monitor_file_path (source->model_path, "status model", source);

  return source;
}

const char *
ha_status_source_status_path (HaStatusSource *source)
{
  g_return_val_if_fail (source != NULL, NULL);
  return source->status_path;
}

const char *
ha_status_source_model_path (HaStatusSource *source)
{
  g_return_val_if_fail (source != NULL, NULL);
  return source->model_path;
}

void
ha_status_source_free (HaStatusSource *source)
{
  if (source == NULL)
    return;

  if (source->status_monitor != NULL) {
    g_signal_handlers_disconnect_by_data (source->status_monitor, source);
    g_clear_object (&source->status_monitor);
  }
  if (source->model_monitor != NULL) {
    g_signal_handlers_disconnect_by_data (source->model_monitor, source);
    g_clear_object (&source->model_monitor);
  }
  g_clear_pointer (&source->status_path, g_free);
  g_clear_pointer (&source->model_path, g_free);
  g_free (source);
}
