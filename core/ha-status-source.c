#include "ha-status-source.h"

#include <limits.h>
#include <stdlib.h>

typedef struct {
  HaStatusSource *owner;
  char *dir_path;
  char *basename;
  GFileMonitor *monitor;
} HaWatchedFile;

struct _HaStatusSource {
  char *status_path;
  char *model_path;
  HaWatchedFile status_watch;
  HaWatchedFile model_watch;
  guint pending_refresh_id;
  HaStatusSourceRefreshFunc refresh_func;
  gpointer user_data;
};

static gboolean
on_coalesced_refresh (gpointer user_data)
{
  HaStatusSource *source = user_data;
  source->pending_refresh_id = 0;
  if (source->refresh_func != NULL)
    source->refresh_func (source->user_data);
  return G_SOURCE_REMOVE;
}

static gboolean
file_matches_basename (GFile *file, const char *expected)
{
  g_autofree char *name = NULL;
  if (file == NULL || expected == NULL || *expected == '\0')
    return FALSE;
  name = g_file_get_basename (file);
  return g_strcmp0 (name, expected) == 0;
}

static void
on_source_dir_changed (GFileMonitor      *monitor,
                       GFile             *file,
                       GFile             *other_file,
                       GFileMonitorEvent  event_type,
                       HaWatchedFile     *wf)
{
  HaStatusSource *source;
  (void) monitor;

  if (wf == NULL || wf->owner == NULL)
    return;
  source = wf->owner;
  if (source->refresh_func == NULL ||
      !ha_status_source_monitor_event_should_refresh (event_type))
    return;
  if (!file_matches_basename (file, wf->basename) &&
      !file_matches_basename (other_file, wf->basename))
    return;

  if (source->pending_refresh_id == 0)
    source->pending_refresh_id = g_timeout_add (16, on_coalesced_refresh, source);
}

static void
watched_file_clear (HaWatchedFile *wf)
{
  if (wf == NULL)
    return;
  if (wf->monitor != NULL) {
    g_signal_handlers_disconnect_by_data (wf->monitor, wf);
    g_file_monitor_cancel (wf->monitor);
    g_clear_object (&wf->monitor);
  }
  g_clear_pointer (&wf->dir_path, g_free);
  g_clear_pointer (&wf->basename, g_free);
}

static void
monitor_file_path (HaWatchedFile  *wf,
                   const char     *path,
                   const char     *label,
                   HaStatusSource *source)
{
  g_autofree char *resolved = NULL;
  g_autoptr (GFile) dir = NULL;
  g_autoptr (GError) error = NULL;

  watched_file_clear (wf);
  wf->owner = source;
  if (path == NULL || *path == '\0')
    return;

  resolved = ha_status_source_resolve_watch_path (path);
  wf->dir_path = g_path_get_dirname (resolved);
  wf->basename = g_path_get_basename (resolved);
  dir = g_file_new_for_path (wf->dir_path);
  wf->monitor = g_file_monitor_directory (dir, G_FILE_MONITOR_WATCH_MOVES, NULL, &error);
  if (wf->monitor == NULL) {
    if (error != NULL)
      g_warning ("Failed to monitor Kukui %s dir '%s': %s", label, wf->dir_path, error->message);
    return;
  }

  g_signal_connect (wf->monitor, "changed", G_CALLBACK (on_source_dir_changed), wf);
}

char *
ha_status_source_resolve_runtime_path (const char *env_var, const char *filename)
{
  const char *override = (env_var != NULL && *env_var != '\0') ? g_getenv (env_var) : NULL;
  const char *runtime_root;
  g_autofree char *runtime_dir = NULL;
  g_autofree char *runtime_path = NULL;

  g_return_val_if_fail (filename != NULL && *filename != '\0', NULL);

  if (override != NULL && *override != '\0')
    return g_strdup (override);

  runtime_root = g_get_user_runtime_dir ();
  if (runtime_root != NULL && *runtime_root != '\0') {
    runtime_dir = g_build_filename (runtime_root, "kukui-display", NULL);
    runtime_path = g_build_filename (runtime_dir, filename, NULL);
    if (g_file_test (runtime_path, G_FILE_TEST_EXISTS) ||
        g_file_test (runtime_dir, G_FILE_TEST_IS_DIR))
      return g_steal_pointer (&runtime_path);
  }

  return g_build_filename (g_get_user_state_dir (), "kukui-display", filename, NULL);
}

char *
ha_status_source_resolve_watch_path (const char *path)
{
  g_autofree char *cur = NULL;

  if (path == NULL || *path == '\0')
    return g_strdup ("");

  cur = g_canonicalize_filename (path, NULL);
  for (int hop = 0; hop < 8; hop++) {
    if (!g_file_test (cur, G_FILE_TEST_IS_SYMLINK))
      break;
    g_autofree char *target = g_file_read_link (cur, NULL);
    if (target == NULL || *target == '\0')
      break;
    g_autofree char *parent = g_path_get_dirname (cur);
    g_autofree char *next = g_path_is_absolute (target)
      ? g_canonicalize_filename (target, NULL)
      : g_canonicalize_filename (target, parent);
    if (g_strcmp0 (next, cur) == 0)
      break;
    g_free (cur);
    cur = g_steal_pointer (&next);
  }

  {
    g_autofree char *dir = g_path_get_dirname (cur);
    g_autofree char *base = g_path_get_basename (cur);
    char resolved_dir[PATH_MAX];
    if (realpath (dir, resolved_dir) != NULL)
      return g_build_filename (resolved_dir, base, NULL);
  }

  return g_steal_pointer (&cur);
}

char *
ha_status_source_default_path (void)
{
  return ha_status_source_resolve_runtime_path ("KUKUI_STATUS_FILE", "status.ini");
}

char *
ha_status_source_default_model_path (void)
{
  return ha_status_source_resolve_runtime_path ("KUKUI_STATUS_MODEL_FILE", "status.json");
}

gboolean
ha_status_source_monitor_event_should_refresh (GFileMonitorEvent event_type)
{
  return event_type == G_FILE_MONITOR_EVENT_CHANGED ||
         event_type == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT ||
         event_type == G_FILE_MONITOR_EVENT_CREATED ||
         event_type == G_FILE_MONITOR_EVENT_MOVED_IN ||
         event_type == G_FILE_MONITOR_EVENT_RENAMED;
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
  monitor_file_path (&source->status_watch, source->status_path, "status", source);
  if (g_strcmp0 (source->model_path, source->status_path) != 0)
    monitor_file_path (&source->model_watch, source->model_path, "status model", source);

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

  g_clear_handle_id (&source->pending_refresh_id, g_source_remove);
  watched_file_clear (&source->status_watch);
  watched_file_clear (&source->model_watch);
  g_clear_pointer (&source->status_path, g_free);
  g_clear_pointer (&source->model_path, g_free);
  g_free (source);
}
