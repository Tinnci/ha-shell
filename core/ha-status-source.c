#include "ha-status-source.h"

#include "ha-agent-client.h"
#include "ha-log.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  HaStatusSource *owner;
  char *dir_path;
  char *basename;
  GFileMonitor *monitor;
} HaWatchedFile;

typedef enum {
  SSE_MSG_STATUS = 1,
  SSE_MSG_VOICE_DELTA = 2,
  SSE_MSG_DASHBOARD = 3,
  SSE_MSG_UI_CARD = 4,
} SseMsgKind;

typedef struct {
  GMutex lock;
  gboolean alive;
  HaStatusSource *source;
} HaSseToken;

typedef struct {
  HaSseToken *token;
  SseMsgKind kind;
  char *data_json;
} HaSseDispatch;

struct _HaStatusSource {
  char *status_path;
  char *model_path;
  HaWatchedFile model_watch;
  guint pending_refresh_id;
  guint pending_dashboard_id;
  HaStatusSourceRefreshFunc refresh_func;
  gpointer user_data;
  HaStatusSourceVoiceDeltaFunc voice_delta_func;
  gpointer voice_delta_user_data;
  HaStatusSourceDashboardFunc dashboard_func;
  gpointer dashboard_user_data;
  HaStatusSourceUiCardFunc ui_card_func;
  gpointer ui_card_user_data;

  HaSseToken *sse_token;
  GCancellable *sse_cancellable;
  GThread *sse_thread;
  GMutex sse_wait_lock;
  GCond sse_wait_cond;
  gboolean sse_stop;
  gint sse_connected;
};

static HaSseToken *
sse_token_new (HaStatusSource *source)
{
  HaSseToken *tok = g_atomic_rc_box_new0 (HaSseToken);
  g_mutex_init (&tok->lock);
  tok->alive = TRUE;
  tok->source = source;
  return tok;
}

static void
sse_token_clear (gpointer data)
{
  HaSseToken *tok = data;
  g_mutex_clear (&tok->lock);
}

static void
sse_token_unref (gpointer data)
{
  if (data != NULL)
    g_atomic_rc_box_release_full (data, sse_token_clear);
}

static void
sse_dispatch_free (gpointer data)
{
  HaSseDispatch *msg = data;
  if (msg == NULL)
    return;
  sse_token_unref (msg->token);
  g_free (msg->data_json);
  g_free (msg);
}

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
on_coalesced_dashboard (gpointer user_data)
{
  HaStatusSource *source = user_data;
  source->pending_dashboard_id = 0;
  if (source->dashboard_func != NULL)
    source->dashboard_func (source->dashboard_user_data);
  return G_SOURCE_REMOVE;
}

static gboolean
on_sse_dispatch_idle (gpointer user_data)
{
  HaSseDispatch *msg = user_data;
  HaSseToken *tok = msg->token;
  HaStatusSource *source = NULL;
  HaStatusSourceVoiceDeltaFunc delta_cb = NULL;
  gpointer delta_ud = NULL;
  HaStatusSourceUiCardFunc ui_card_cb = NULL;
  gpointer ui_card_ud = NULL;

  g_mutex_lock (&tok->lock);
  if (tok->alive && tok->source != NULL) {
    source = tok->source;
    delta_cb = source->voice_delta_func;
    delta_ud = source->voice_delta_user_data;
    ui_card_cb = source->ui_card_func;
    ui_card_ud = source->ui_card_user_data;
  }
  if (source != NULL) {
    if (msg->kind == SSE_MSG_DASHBOARD) {
      if (source->dashboard_func != NULL && source->pending_dashboard_id == 0)
        source->pending_dashboard_id = g_timeout_add (16, on_coalesced_dashboard, source);
    } else if (msg->kind == SSE_MSG_VOICE_DELTA && delta_cb != NULL && msg->data_json != NULL) {
      /* Deliver live partial/delta ASR frame immediately without reading status.json */
      g_mutex_unlock (&tok->lock);
      delta_cb (msg->data_json, delta_ud);
      return G_SOURCE_REMOVE;
    } else if (msg->kind == SSE_MSG_UI_CARD && ui_card_cb != NULL && msg->data_json != NULL) {
      g_mutex_unlock (&tok->lock);
      ui_card_cb (msg->data_json, ui_card_ud);
      return G_SOURCE_REMOVE;
    } else if (source->refresh_func != NULL && source->pending_refresh_id == 0) {
      source->pending_refresh_id = g_timeout_add (16, on_coalesced_refresh, source);
    }
  }
  g_mutex_unlock (&tok->lock);
  return G_SOURCE_REMOVE;
}

static void
schedule_sse_dispatch (HaSseToken *tok, SseMsgKind kind, const char *data_json)
{
  HaSseDispatch *msg = g_new0 (HaSseDispatch, 1);
  msg->token = g_atomic_rc_box_acquire (tok);
  msg->kind = kind;
  msg->data_json = (data_json != NULL && *data_json != '\0') ? g_strdup (data_json) : NULL;
  g_main_context_invoke_full (NULL,
                              G_PRIORITY_DEFAULT,
                              on_sse_dispatch_idle,
                              msg,
                              sse_dispatch_free);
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

  if (source->pending_refresh_id == 0) {
    source->pending_refresh_id = g_timeout_add (16, on_coalesced_refresh, source);
    ha_log_event (G_LOG_LEVEL_DEBUG, "ha-status-source", "status_file_event", NULL,
                  "dir=%s basename=%s event_type=%d", wf->dir_path, wf->basename, (int) event_type);
  }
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
  ha_log_event (G_LOG_LEVEL_INFO, "ha-status-source", "status_watch_attached", NULL,
                "label=%s path=%s dir=%s basename=%s", label, path, wf->dir_path, wf->basename);
}

static gboolean
sse_wait_backoff (HaStatusSource *source, gint64 wait_us)
{
  gboolean stopping;
  gint64 deadline = g_get_monotonic_time () + wait_us;

  g_mutex_lock (&source->sse_wait_lock);
  while (!source->sse_stop) {
    if (!g_cond_wait_until (&source->sse_wait_cond, &source->sse_wait_lock, deadline))
      break;
  }
  stopping = source->sse_stop;
  g_mutex_unlock (&source->sse_wait_lock);
  return !stopping;
}

static gpointer
sse_thread_main (gpointer user_data)
{
  HaStatusSource *source = user_data;
  gint64 backoff_s = 1;

  while (!g_cancellable_is_cancelled (source->sse_cancellable)) {
    g_autofree char *host_hdr = NULL;
    g_autoptr (GSocketConnection) conn = NULL;
    g_autoptr (GError) err = NULL;

    conn = ha_agent_client_connect_sync (35, source->sse_cancellable, &host_hdr, &err);
    if (conn != NULL) {
      g_autofree char *req = g_strdup_printf (
        "GET /api/v1/events/stream HTTP/1.1\r\n"
        "Host: %s\r\n"
        "Accept: text/event-stream\r\n"
        "X-Kukui-Client: ha-shell\r\n"
        "Connection: close\r\n\r\n",
        host_hdr != NULL ? host_hdr : "localhost");
      GOutputStream *out = g_io_stream_get_output_stream (G_IO_STREAM (conn));
      if (g_output_stream_write_all (out, req, strlen (req), NULL, source->sse_cancellable, NULL)) {
        g_autoptr (GDataInputStream) in =
          g_data_input_stream_new (g_io_stream_get_input_stream (G_IO_STREAM (conn)));
        g_data_input_stream_set_newline_type (in, G_DATA_STREAM_NEWLINE_TYPE_ANY);
        g_autofree char *status_line =
          g_data_input_stream_read_line (in, NULL, source->sse_cancellable, NULL);
        if (ha_agent_client_response_succeeded (status_line)) {
          gboolean in_headers = TRUE;
          g_autofree char *ev_name = NULL;
          g_autoptr (GString) data_buf = g_string_new ("");
          const char *transport = (g_strcmp0 (host_hdr, "localhost") == 0) ? "unix" : "tcp";

          g_atomic_int_set (&source->sse_connected, 1);
          ha_log_event (G_LOG_LEVEL_INFO, "ha-status-source", "sse_connected", NULL,
                        "transport=%s target=%s", transport, host_hdr != NULL ? host_hdr : "");
          backoff_s = 1;

          while (!g_cancellable_is_cancelled (source->sse_cancellable)) {
            g_autofree char *line =
              g_data_input_stream_read_line (in, NULL, source->sse_cancellable, NULL);
            if (line == NULL)
              break;
            if (in_headers) {
              if (*line == '\0')
                in_headers = FALSE;
              continue;
            }
            if (*line == '\0') {
              if (ev_name != NULL) {
                if (g_strcmp0 (ev_name, "voice_delta") == 0)
                  schedule_sse_dispatch (source->sse_token, SSE_MSG_VOICE_DELTA, data_buf->str);
                else if (g_strcmp0 (ev_name, "dashboard") == 0)
                  schedule_sse_dispatch (source->sse_token, SSE_MSG_DASHBOARD, data_buf->str);
                else if (g_strcmp0 (ev_name, "ui_card") == 0)
                  schedule_sse_dispatch (source->sse_token, SSE_MSG_UI_CARD, data_buf->str);
                else if (g_strcmp0 (ev_name, "status") == 0)
                  schedule_sse_dispatch (source->sse_token, SSE_MSG_STATUS, data_buf->str);
              }
              g_clear_pointer (&ev_name, g_free);
              g_string_truncate (data_buf, 0);
            } else if (g_str_has_prefix (line, "event:")) {
              g_free (ev_name);
              ev_name = g_strdup (g_strstrip ((char *) line + 6));
            } else if (g_str_has_prefix (line, "data:")) {
              const char *d = line + 5;
              if (*d == ' ')
                d++;
              if (data_buf->len > 0)
                g_string_append_c (data_buf, '\n');
              g_string_append (data_buf, d);
            }
          }
        }
      }
    }

    g_atomic_int_set (&source->sse_connected, 0);
    if (g_cancellable_is_cancelled (source->sse_cancellable))
      break;
    if (!sse_wait_backoff (source, backoff_s * G_USEC_PER_SEC))
      break;
    backoff_s = MIN (backoff_s * 2, 10);
  }
  return NULL;
}

static gboolean
should_start_sse (HaStatusSource *source)
{
  const char *disable = g_getenv ("HA_SHELL_DISABLE_SSE");
  if (g_strcmp0 (disable, "1") == 0)
    return FALSE;
  if (g_getenv ("KUKUI_STATUS_MODEL_FILE") != NULL &&
      g_getenv ("KUKUI_AGENT_URL") == NULL &&
      g_getenv ("KUKUI_AGENT_SOCKET") == NULL)
    return FALSE;
  (void) source;
  return TRUE;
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
  /* status.ini is retired; watch canonical status.json with SSE push as primary trigger. */
  monitor_file_path (&source->model_watch, source->model_path, "status model", source);

  g_mutex_init (&source->sse_wait_lock);
  g_cond_init (&source->sse_wait_cond);
  source->sse_cancellable = g_cancellable_new ();
  source->sse_token = sse_token_new (source);
  if (should_start_sse (source))
    source->sse_thread = g_thread_new ("ha-status-sse", sse_thread_main, source);

  return source;
}

void
ha_status_source_set_voice_delta_callback (HaStatusSource               *source,
                                           HaStatusSourceVoiceDeltaFunc  delta_func,
                                           gpointer                      user_data)
{
  g_return_if_fail (source != NULL);
  if (source->sse_token != NULL)
    g_mutex_lock (&source->sse_token->lock);
  source->voice_delta_func = delta_func;
  source->voice_delta_user_data = user_data;
  if (source->sse_token != NULL)
    g_mutex_unlock (&source->sse_token->lock);
}

void
ha_status_source_set_dashboard_callback (HaStatusSource              *source,
                                         HaStatusSourceDashboardFunc  dashboard_func,
                                         gpointer                     user_data)
{
  g_return_if_fail (source != NULL);
  if (source->sse_token != NULL)
    g_mutex_lock (&source->sse_token->lock);
  source->dashboard_func = dashboard_func;
  source->dashboard_user_data = user_data;
  if (source->sse_token != NULL)
    g_mutex_unlock (&source->sse_token->lock);
}

void
ha_status_source_set_ui_card_callback (HaStatusSource            *source,
                                       HaStatusSourceUiCardFunc   ui_card_func,
                                       gpointer                   user_data)
{
  g_return_if_fail (source != NULL);
  if (source->sse_token != NULL)
    g_mutex_lock (&source->sse_token->lock);
  source->ui_card_func = ui_card_func;
  source->ui_card_user_data = user_data;
  if (source->sse_token != NULL)
    g_mutex_unlock (&source->sse_token->lock);
}

gboolean
ha_status_source_is_sse_connected (HaStatusSource *source)
{
  g_return_val_if_fail (source != NULL, FALSE);
  return g_atomic_int_get (&source->sse_connected) != 0;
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

  if (source->sse_token != NULL) {
    g_mutex_lock (&source->sse_token->lock);
    source->sse_token->alive = FALSE;
    source->sse_token->source = NULL;
    g_mutex_unlock (&source->sse_token->lock);
  }
  g_mutex_lock (&source->sse_wait_lock);
  source->sse_stop = TRUE;
  g_cond_broadcast (&source->sse_wait_cond);
  g_mutex_unlock (&source->sse_wait_lock);
  if (source->sse_cancellable != NULL)
    g_cancellable_cancel (source->sse_cancellable);
  if (source->sse_thread != NULL)
    g_thread_join (source->sse_thread);

  g_clear_pointer (&source->sse_token, sse_token_unref);
  g_clear_object (&source->sse_cancellable);
  g_cond_clear (&source->sse_wait_cond);
  g_mutex_clear (&source->sse_wait_lock);

  g_clear_handle_id (&source->pending_refresh_id, g_source_remove);
  g_clear_handle_id (&source->pending_dashboard_id, g_source_remove);
  watched_file_clear (&source->model_watch);
  g_clear_pointer (&source->status_path, g_free);
  g_clear_pointer (&source->model_path, g_free);
  g_free (source);
}
