#include "ha-agent-client.h"
#include "ha-dashboard-model.h"
#include "ha-i18n.h"
#include "ha-lockscreen-clock.h"
#include "ha-status-model.h"
#include "ha-status-source.h"
#include "ha-voice-motion.h"

#include <cairo.h>
#include <gio/gunixsocketaddress.h>
#include <glib/gstdio.h>
#include <string.h>

static void
test_dashboard_parse (void)
{
  static const char *valid_json =
    "{"
    "  \"schema\": \"kukui.dashboard/1\","
    "  \"ha_available\": true,"
    "  \"weather\": {\"condition\": \"Sunny\", \"temperature\": \"22°\"},"
    "  \"room\": {\"title\": \"Living\", \"temperature\": \"21°\"},"
    "  \"pages\": [{"
    "    \"id\": \"home\","
    "    \"title\": \"Home\","
    "    \"cards\": [{"
    "      \"id\": \"desk\","
    "      \"title\": \"Desk\","
    "      \"actions\": [{\"id\": \"toggle\", \"primary\": true}]"
    "    }]"
    "  }]"
    "}";
  g_autoptr (GError) error = NULL;
  g_autoptr (HaDashboardModel) model = ha_dashboard_model_parse (valid_json, &error);
  JsonObject *root;

  g_assert_no_error (error);
  g_assert_nonnull (model);
  root = json_node_get_object (model->root);
  g_assert_true (ha_dashboard_bool (root, "ha_available"));
  g_assert_cmpstr (ha_dashboard_string (ha_dashboard_object (root, "weather"), "condition"), ==, "Sunny");

  g_autoptr (HaDashboardModel) bad = ha_dashboard_model_parse ("{\"schema\":\"wrong\"}", &error);
  g_assert_null (bad);
  g_assert_nonnull (error);
}

static void
test_status_model_parse (void)
{
  static const char *status_json =
    "{"
    "  \"schema_version\": 1,"
    "  \"system\": {\"status\": \"ok\", \"summary\": \"Healthy\", \"updated\": \"10:00\"},"
    "  \"blocks\": [{"
    "    \"id\": \"homeassistant\","
    "    \"status\": \"ok\","
    "    \"summary\": \"Online\","
    "    \"detail\": \"2026.11.3\","
    "    \"priority\": 100"
    "  }],"
    "  \"rows\": {"
    "    \"docker\": {\"status\": \"ok\", \"summary\": \"5 containers\", \"detail\": \"running\"},"
    "    \"homeassistant\": {\"status\": \"ok\", \"summary\": \"Online\", \"detail\": \"2026.11.3\"},"
    "    \"voice\": {\"status\": \"ok\", \"summary\": \"Ready\", \"detail\": \"idle\"},"
    "    \"environment\": {\"status\": \"ok\", \"summary\": \"Comfort\", \"detail\": \"22C\"}"
    "  },"
    "  \"voice_activity\": {"
    "    \"phase\": \"stt\","
    "    \"status\": \"ok\","
    "    \"summary\": \"已为您打开客厅灯。\","
    "    \"detail\": \"正在识别\","
    "    \"source\": \"doubao_asr\","
    "    \"transcript\": \"打开客厅灯\","
    "    \"response\": \"已为您打开客厅灯。\","
    "    \"is_final\": true,"
    "    \"corr_id\": \"abcd1234\","
    "    \"expires_ms\": 9999999999999"
    "  }"
    "}";
  g_autofree char *tmp_path = g_build_filename (g_get_tmp_dir (), "ha-shell-test-status.json", NULL);
  g_autoptr (GError) error = NULL;
  HaStatusFallbacks fallbacks = {
    .status_service = "Kukui",
    .service_disconnected = "Disconnected",
    .agent_missing = "Missing",
    .wait_docker = "Wait Docker",
    .ha_wait = "Wait HA",
    .rest_not_connected = "No REST",
    .wait_voice = "Wait Voice",
    .voice_detail = "",
    .wait_environment = "Wait Env",
    .environment_detail = "",
    .not_updated = "",
    .unavailable = "Unavailable",
    .unknown = "Unknown",
  };
  g_autoptr (HaStatusModel) model = NULL;

  g_assert_true (g_file_set_contents (tmp_path, status_json, -1, &error));
  model = ha_status_model_new_from_paths_at_time (tmp_path, NULL, &fallbacks, 0);
  g_assert_nonnull (model);
  g_assert_true (model->loaded);
  g_assert_cmpstr (model->system.summary, ==, "Healthy");
  g_assert_cmpstr (model->homeassistant.summary, ==, "Online");
  g_assert_true (model->voice_event_active);
  g_assert_cmpstr (model->voice_event_source, ==, "doubao_asr");
  g_assert_cmpstr (model->voice_event_transcript, ==, "打开客厅灯");
  g_assert_cmpstr (model->voice_event_response, ==, "已为您打开客厅灯。");
  g_assert_cmpstr (model->voice_event_corr_id, ==, "abcd1234");
  g_assert_cmpint (model->voice_event_expires_ms, ==, G_GINT64_CONSTANT (9999999999999));
  g_assert_true (model->voice_event_is_final);
  g_remove (tmp_path);
}

static void
test_clock_and_agent (void)
{
  g_autoptr (GDateTime) dt = g_date_time_new_utc (2026, 11, 26, 9, 5, 0);
  g_autofree char *t = NULL;
  g_autofree char *d = NULL;
  g_autofree char *req = NULL;

  ha_lockscreen_clock_format (dt, &t, &d);
  g_assert_cmpstr (t, ==, "09:05");
  g_assert_nonnull (d);
  g_assert_true (*d != '\0');

  req = ha_agent_client_build_json_request ("/dashboard/action", "{\"card\":\"desk\"}");
  g_assert_true (g_str_has_prefix (req, "POST /dashboard/action HTTP/1.1\r\n"));
  g_assert_nonnull (strstr (req, "X-Kukui-Client: ha-shell\r\n"));
  g_assert_nonnull (strstr (req, "Accept: application/json\r\n"));
  g_assert_true (ha_agent_client_response_succeeded ("HTTP/1.1 200 OK"));
  g_assert_true (ha_agent_client_response_succeeded ("HTTP/1.1 204 No Content"));
  g_assert_false (ha_agent_client_response_succeeded ("HTTP/1.1 500 Error"));
  g_assert_false (ha_agent_client_response_succeeded ("HTTP/1.1 403 Forbidden"));
  g_assert_nonnull (ha_i18n_tr ("unknown"));
  g_assert_true (ha_status_source_monitor_event_should_refresh (G_FILE_MONITOR_EVENT_CHANGED));
  g_assert_true (ha_status_source_monitor_event_should_refresh (G_FILE_MONITOR_EVENT_MOVED_IN));
  g_assert_false (ha_status_source_monitor_event_should_refresh (G_FILE_MONITOR_EVENT_DELETED));
}

static void
test_voice_motion_cairo (void)
{
  static const HaVoiceMotionProfile PROFILES[] = {
    HA_VOICE_MOTION_IDLE,
    HA_VOICE_MOTION_LISTENING,
    HA_VOICE_MOTION_STT,
    HA_VOICE_MOTION_THINKING,
    HA_VOICE_MOTION_SPEAKING,
    HA_VOICE_MOTION_PAUSED,
    HA_VOICE_MOTION_RESUME,
    HA_VOICE_MOTION_ERROR,
  };

  g_assert_cmpint (ha_voice_motion_profile_for_state ("listening", "ok", TRUE), ==, HA_VOICE_MOTION_LISTENING);
  g_assert_cmpint (ha_voice_motion_profile_for_state ("searching", "ok", TRUE), ==, HA_VOICE_MOTION_THINKING);
  g_assert_cmpint (ha_voice_motion_profile_for_state ("executing", "ok", TRUE), ==, HA_VOICE_MOTION_THINKING);
  g_assert_cmpint (ha_voice_motion_profile_for_state ("clarifying", "ok", TRUE), ==, HA_VOICE_MOTION_THINKING);
  g_assert_cmpint (ha_voice_motion_profile_for_state ("confirming", "ok", TRUE), ==, HA_VOICE_MOTION_THINKING);
  g_assert_true (ha_voice_motion_profile_animates (HA_VOICE_MOTION_SPEAKING));
  g_assert_false (ha_voice_motion_profile_animates (HA_VOICE_MOTION_IDLE));

  for (guint i = 0; i < G_N_ELEMENTS (PROFILES); i++) {
    cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 320, HA_VOICE_MOTION_SURFACE_HEIGHT);
    cairo_t *cr = cairo_create (surface);
    const unsigned char *data;
    int non_zero = 0;

    ha_voice_motion_render (cr, 320, HA_VOICE_MOTION_SURFACE_HEIGHT, PROFILES[i], 123456 + (gint64) i * 250000);
    g_assert_cmpint (cairo_status (cr), ==, CAIRO_STATUS_SUCCESS);
    cairo_surface_flush (surface);
    data = cairo_image_surface_get_data (surface);
    for (int p = 0; p < 320 * HA_VOICE_MOTION_SURFACE_HEIGHT * 4; p += 4) {
      if (data[p + 3] > 0) {
        non_zero++;
        break;
      }
    }
    g_assert_cmpint (non_zero, >, 0);

    cairo_destroy (cr);
    cairo_surface_destroy (surface);
  }

  for (guint i = 0; i < G_N_ELEMENTS (PROFILES); i++) {
    cairo_surface_t *dots_surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 640, 6);
    cairo_t *dots_cr = cairo_create (dots_surface);
    const unsigned char *dots_data;
    int dots_non_zero = 0;

    ha_voice_motion_render_metro_dots (dots_cr, 640, 6, PROFILES[i], 1000000 + (gint64) i * 250000);
    g_assert_cmpint (cairo_status (dots_cr), ==, CAIRO_STATUS_SUCCESS);
    cairo_surface_flush (dots_surface);
    dots_data = cairo_image_surface_get_data (dots_surface);
    for (int p = 0; p < 640 * 6 * 4; p += 4) {
      if (dots_data[p + 3] > 0) {
        dots_non_zero++;
        break;
      }
    }
    g_assert_cmpint (dots_non_zero, >, 0);

    cairo_destroy (dots_cr);
    cairo_surface_destroy (dots_surface);
  }

  {
    cairo_surface_t *s1 = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 320, HA_VOICE_MOTION_SURFACE_HEIGHT);
    cairo_surface_t *s2 = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 320, HA_VOICE_MOTION_SURFACE_HEIGHT);
    cairo_t *cr1 = cairo_create (s1);
    cairo_t *cr2 = cairo_create (s2);
    cairo_surface_t *d1 = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 640, 6);
    cairo_surface_t *d2 = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 640, 6);
    cairo_t *dc1 = cairo_create (d1);
    cairo_t *dc2 = cairo_create (d2);
    const unsigned char *p1;
    const unsigned char *p2;
    const unsigned char *dp1;
    const unsigned char *dp2;
    gboolean tile_diff = FALSE;
    gboolean dots_diff = FALSE;

    ha_voice_motion_render_scaled (cr1, 320, HA_VOICE_MOTION_SURFACE_HEIGHT, HA_VOICE_MOTION_THINKING, 5000000, 0.25);
    ha_voice_motion_render_scaled (cr2, 320, HA_VOICE_MOTION_SURFACE_HEIGHT, HA_VOICE_MOTION_THINKING, 5000000, 1.35);
    cairo_surface_flush (s1);
    cairo_surface_flush (s2);
    p1 = cairo_image_surface_get_data (s1);
    p2 = cairo_image_surface_get_data (s2);
    for (int i = 0; i < 320 * HA_VOICE_MOTION_SURFACE_HEIGHT * 4; i++) {
      if (p1[i] != p2[i]) {
        tile_diff = TRUE;
        break;
      }
    }
    g_assert_true (tile_diff);

    ha_voice_motion_render_metro_dots_scaled (dc1, 640, 6, HA_VOICE_MOTION_THINKING, 5000000, 0.30);
    ha_voice_motion_render_metro_dots_scaled (dc2, 640, 6, HA_VOICE_MOTION_THINKING, 5000000, 1.90);
    cairo_surface_flush (d1);
    cairo_surface_flush (d2);
    dp1 = cairo_image_surface_get_data (d1);
    dp2 = cairo_image_surface_get_data (d2);
    for (int i = 0; i < 640 * 6 * 4; i++) {
      if (dp1[i] != dp2[i]) {
        dots_diff = TRUE;
        break;
      }
    }
    g_assert_true (dots_diff);

    cairo_destroy (cr1);
    cairo_destroy (cr2);
    cairo_destroy (dc1);
    cairo_destroy (dc2);
    cairo_surface_destroy (s1);
    cairo_surface_destroy (s2);
    cairo_surface_destroy (d1);
    cairo_surface_destroy (d2);
  }
}

static void
test_dashboard_and_status_edge_cases (void)
{
  static const char *const BAD_JSONS[] = {
    "",
    "{",
    "[]",
    "{\"schema\":\"kukui.dashboard/1\"}",
    "{\"schema\":\"kukui.dashboard/1\",\"pages\":[]}",
    "{\"schema\":\"kukui.dashboard/1\",\"pages\":[{\"id\":\"p\",\"cards\":[{\"id\":\"dup\",\"actions\":[]},{\"id\":\"dup\",\"actions\":[]}]}]}",
    "{\"schema\":\"kukui.dashboard/1\",\"pages\":[{\"id\":\"p\",\"cards\":[{\"id\":\"system\",\"actions\":[]}]}]}",
    "{\"schema\":\"kukui.dashboard/1\",\"pages\":[{\"id\":\"p\",\"cards\":[{\"id\":\"bad id!\",\"actions\":[]}]}]}",
  };
  for (guint i = 0; i < G_N_ELEMENTS (BAD_JSONS); i++) {
    g_autoptr (GError) error = NULL;
    g_autoptr (HaDashboardModel) m = ha_dashboard_model_parse (BAD_JSONS[i], &error);
    g_assert_null (m);
    g_assert_nonnull (error);
  }

  /* Null-typed fields + Pango special chars + CJK/emoji must parse & return safe defaults */
  static const char *tricky_json =
    "{"
    "  \"schema\": \"kukui.dashboard/1\","
    "  \"ha_available\": null,"
    "  \"weather\": {\"condition\": null, \"temperature\": \"<24°>&\\\"\"},"
    "  \"pages\": [{"
    "    \"id\": \"home_1\","
    "    \"cards\": [{"
    "      \"id\": \"light-1\","
    "      \"title\": \"客厅灯💡 <Main>\","
    "      \"actions\": [{\"id\": \"toggle\"}]"
    "    }]"
    "  }]"
    "}";
  g_autoptr (GError) err = NULL;
  g_autoptr (HaDashboardModel) ok = ha_dashboard_model_parse (tricky_json, &err);
  g_assert_no_error (err);
  g_assert_nonnull (ok);
  JsonObject *root = json_node_get_object (ok->root);
  g_assert_false (ha_dashboard_bool (root, "ha_available"));
  g_assert_cmpstr (ha_dashboard_string (ha_dashboard_object (root, "weather"), "condition"), ==, "");
  g_assert_cmpstr (ha_dashboard_string (ha_dashboard_object (root, "weather"), "temperature"), ==, "<24°>&\"");

  /* Missing/corrupt status JSON files must return fallbacks safely */
  HaStatusFallbacks fb = {
    .status_service = "Svc",
    .service_disconnected = "Down",
    .agent_missing = "NoAgent",
    .wait_docker = "Wait",
    .ha_wait = "WaitHA",
    .rest_not_connected = "NoREST",
    .wait_voice = "Voice",
    .voice_detail = "",
    .wait_environment = "Env",
    .environment_detail = "",
    .not_updated = "",
    .unavailable = "N/A",
    .unknown = "Unknown",
  };
  g_autoptr (HaStatusModel) miss = ha_status_model_new_from_paths_at_time ("/nonexistent-status.json", NULL, &fb, 0);
  g_assert_nonnull (miss);
  g_assert_false (miss->loaded);
}

static void
on_symlink_source_refresh (gpointer user_data)
{
  int *hits = user_data;
  (*hits)++;
}

static void
test_symlink_watch_and_runtime_resolution (void)
{
  g_autoptr (GError) err = NULL;
  g_autofree char *tmp_root = g_dir_make_tmp ("ha-symlink-test-XXXXXX", &err);
  g_autofree char *dir_a = g_build_filename (tmp_root, "state", NULL);
  g_autofree char *dir_b = g_build_filename (tmp_root, "runtime", NULL);
  g_autofree char *link_json = g_build_filename (dir_a, "status.json", NULL);
  g_autofree char *link_rel = g_build_filename (dir_a, "status-rel.json", NULL);
  g_autofree char *link_ini = g_build_filename (dir_a, "status.ini", NULL);
  g_autofree char *real_json = g_build_filename (dir_b, "status.json", NULL);
  g_autofree char *tmp_json = g_build_filename (dir_b, "status.json.tmp", NULL);
  g_autofree char *real_ini = g_build_filename (dir_b, "status.ini", NULL);
  g_autoptr (GFile) f_link = NULL;
  g_autoptr (GFile) f_rel = NULL;
  g_autofree char *expected_resolved = NULL;
  g_autofree char *resolved_before = NULL;
  g_autofree char *resolved_after = NULL;
  g_autofree char *resolved_rel = NULL;
  int hits = 0;

  g_assert_no_error (err);
  g_assert_cmpint (g_mkdir_with_parents (dir_a, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (dir_b, 0755), ==, 0);

  f_link = g_file_new_for_path (link_json);
  g_assert_true (g_file_make_symbolic_link (f_link, real_json, NULL, &err));
  g_assert_no_error (err);

  /* Resolve symlink target directory even before target leaf exists */
  expected_resolved = ha_status_source_resolve_watch_path (real_json);
  resolved_before = ha_status_source_resolve_watch_path (link_json);
  g_assert_cmpstr (resolved_before, ==, expected_resolved);

  /* Relative symlink must also resolve cleanly */
  f_rel = g_file_new_for_path (link_rel);
  g_assert_true (g_file_make_symbolic_link (f_rel, "../runtime/status.json", NULL, &err));
  g_assert_no_error (err);
  resolved_rel = ha_status_source_resolve_watch_path (link_rel);
  g_assert_cmpstr (resolved_rel, ==, expected_resolved);

  g_assert_true (g_file_set_contents (real_json, "{\"schema_version\":1}", -1, NULL));
  g_assert_true (g_file_set_contents (real_ini, "[system]\nstatus=ok\n", -1, NULL));
  resolved_after = ha_status_source_resolve_watch_path (link_json);
  g_assert_cmpstr (resolved_after, ==, expected_resolved);

  g_setenv ("KUKUI_STATUS_MODEL_FILE", link_json, TRUE);
  g_setenv ("KUKUI_STATUS_FILE", link_ini, TRUE);

  HaStatusSource *src = ha_status_source_new (on_symlink_source_refresh, &hits);
  g_assert_nonnull (src);

  /* Flush any initial monitor setup events before testing atomic replace */
  gint64 settle_end = g_get_monotonic_time () + 80 * 1000;
  while (g_get_monotonic_time () < settle_end) {
    while (g_main_context_pending (NULL))
      g_main_context_iteration (NULL, FALSE);
    g_usleep (5000);
  }
  hits = 0;

  /* Simulate kukui-display-agent tempfile + os.replace() in dir_b via symlink in dir_a */
  g_assert_true (g_file_set_contents (tmp_json, "{\"schema_version\":1,\"system\":{\"status\":\"ok\"}}", -1, NULL));
  g_assert_cmpint (g_rename (tmp_json, real_json), ==, 0);

  gint64 deadline = g_get_monotonic_time () + 600 * 1000;
  while (hits == 0 && g_get_monotonic_time () < deadline) {
    while (g_main_context_pending (NULL))
      g_main_context_iteration (NULL, FALSE);
    g_usleep (5000);
  }
  g_assert_cmpint (hits, >=, 1);

  ha_status_source_free (src);
  g_unsetenv ("KUKUI_STATUS_MODEL_FILE");
  g_unsetenv ("KUKUI_STATUS_FILE");

  g_unlink (link_rel);
  g_unlink (link_json);
  g_unlink (real_json);
  g_unlink (real_ini);
  g_rmdir (dir_a);
  g_rmdir (dir_b);
  g_rmdir (tmp_root);
}

typedef struct {
  int status_hits;
  int delta_hits;
  int dashboard_hits;
  int ui_card_hits;
  char *last_delta_json;
  char *last_ui_card_json;
} SseTestState;

static void
on_test_sse_status (gpointer user_data)
{
  SseTestState *st = user_data;
  st->status_hits++;
}

static void
on_test_sse_delta (const char *delta_json, gpointer user_data)
{
  SseTestState *st = user_data;
  st->delta_hits++;
  g_free (st->last_delta_json);
  st->last_delta_json = g_strdup (delta_json);
}

static void
on_test_sse_dashboard (gpointer user_data)
{
  SseTestState *st = user_data;
  st->dashboard_hits++;
}

static void
on_test_sse_ui_card (const char *card_json, gpointer user_data)
{
  SseTestState *st = user_data;
  st->ui_card_hits++;
  g_free (st->last_ui_card_json);
  st->last_ui_card_json = g_strdup (card_json);
}

static gboolean
on_test_uds_incoming (GSocketService    *service,
                      GSocketConnection *conn,
                      GObject           *source_object,
                      gpointer           user_data)
{
  GOutputStream *out = g_io_stream_get_output_stream (G_IO_STREAM (conn));
  static const char *sse_payload =
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: text/event-stream\r\n"
    "Connection: close\r\n\r\n"
    "event: status\n"
    "data: {\"seq\":1,\"phase\":\"listening\"}\n\n"
    "event: voice_delta\n"
    "data: {\"seq\":2,\"voice_activity\":{\"phase\":\"stt\",\"status\":\"ok\",\"summary\":\"打开灯\",\"transcript\":\"打开灯\",\"expires_ms\":9999999999999}}\n\n"
    "event: dashboard\n"
    "data: {\"seq\":3,\"source\":\"dashboard\"}\n\n"
    "event: ui_card\n"
    "data: {\"seq\":4,\"title\":\"购物清单\",\"blocks\":[{\"type\":\"callout\",\"text\":\"测试卡片\"}]}\n\n";
  (void) service;
  (void) source_object;
  (void) user_data;
  g_output_stream_write_all (out, sse_payload, strlen (sse_payload), NULL, NULL, NULL);
  g_output_stream_flush (out, NULL, NULL);
  /* Hold stream open slightly so client reads cleanly before EOF */
  g_usleep (40 * 1000);
  return TRUE;
}

static void
test_voice_delta_and_uds_sse (void)
{
  g_autofree char *tmp_root = g_dir_make_tmp ("ha-sse-test-XXXXXX", NULL);
  g_autofree char *sock_path = g_build_filename (tmp_root, "agent.sock", NULL);
  g_autofree char *json_path = g_build_filename (tmp_root, "status.json", NULL);
  g_autoptr (HaStatusModel) model = NULL;
  HaStatusFallbacks fb = {
    .status_service = "Svc",
    .service_disconnected = "Down",
    .agent_missing = "NoAgent",
    .wait_docker = "Wait",
    .ha_wait = "WaitHA",
    .rest_not_connected = "NoREST",
    .wait_voice = "Voice",
    .voice_detail = "",
    .wait_environment = "Env",
    .environment_detail = "",
    .not_updated = "",
    .unavailable = "N/A",
    .unknown = "Unknown",
  };

  /* 1. Resolve UDS override vs disabled */
  g_setenv ("KUKUI_AGENT_SOCKET", sock_path, TRUE);
  {
    g_autofree char *resolved = ha_agent_client_resolve_unix_socket ();
    g_assert_cmpstr (resolved, ==, sock_path);
  }
  g_setenv ("KUKUI_AGENT_SOCKET", "none", TRUE);
  g_assert_null (ha_agent_client_resolve_unix_socket ());

  /* 2. Apply inline voice delta directly to HaStatusModel */
  g_assert_true (g_file_set_contents (json_path,
    "{\"schema_version\":1,\"system\":{\"status\":\"ok\",\"summary\":\"OK\",\"updated\":\"12:00\"},"
    "\"rows\":{\"docker\":{\"status\":\"ok\",\"summary\":\"D\",\"detail\":\"\"},"
    "\"homeassistant\":{\"status\":\"ok\",\"summary\":\"H\",\"detail\":\"\"},"
    "\"voice\":{\"status\":\"ok\",\"summary\":\"V\",\"detail\":\"\"},"
    "\"environment\":{\"status\":\"ok\",\"summary\":\"E\",\"detail\":\"\"}}}",
    -1, NULL));
  model = ha_status_model_new_from_paths_at_time (json_path, NULL, &fb, 1000);
  g_assert_nonnull (model);
  g_assert_false (model->voice_event_active);
  g_assert_false (ha_status_model_apply_voice_activity_json (model, "{bad", 1000));
  g_assert_true (ha_status_model_apply_voice_activity_json (
    model,
    "{\"seq\":5,\"voice_activity\":{\"phase\":\"stt\",\"status\":\"ok\",\"summary\":\"你好\","
    "\"transcript\":\"你好\",\"is_final\":false,\"expires_ms\":5000,\"corr_id\":\"c1\"}}",
    1000));
  g_assert_true (model->voice_event_active);
  g_assert_cmpstr (model->voice_event_phase, ==, "stt");
  g_assert_cmpstr (model->voice_event_transcript, ==, "你好");
  g_assert_cmpstr (model->focused_block_id, ==, "voice_activity");

  /* 3. Live UDS SSE stream dispatching status + voice_delta + dashboard */
  g_autoptr (GSocketService) svc = g_socket_service_new ();
  g_autoptr (GSocketAddress) addr = g_unix_socket_address_new (sock_path);
  g_autoptr (GError) err = NULL;
  SseTestState st = { 0 };
  HaStatusSource *src;

  g_assert_true (g_socket_listener_add_address (G_SOCKET_LISTENER (svc),
                                                addr,
                                                G_SOCKET_TYPE_STREAM,
                                                G_SOCKET_PROTOCOL_DEFAULT,
                                                NULL,
                                                NULL,
                                                &err));
  g_assert_no_error (err);
  g_signal_connect (svc, "incoming", G_CALLBACK (on_test_uds_incoming), NULL);
  g_socket_service_start (svc);

  g_setenv ("KUKUI_AGENT_SOCKET", sock_path, TRUE);
  g_setenv ("KUKUI_STATUS_MODEL_FILE", json_path, TRUE);
  src = ha_status_source_new (on_test_sse_status, &st);
  ha_status_source_set_voice_delta_callback (src, on_test_sse_delta, &st);
  ha_status_source_set_dashboard_callback (src, on_test_sse_dashboard, &st);
  ha_status_source_set_ui_card_callback (src, on_test_sse_ui_card, &st);

  gint64 deadline = g_get_monotonic_time () + 1500 * 1000;
  while ((st.status_hits == 0 || st.delta_hits == 0 || st.dashboard_hits == 0 || st.ui_card_hits == 0) &&
         g_get_monotonic_time () < deadline) {
    while (g_main_context_pending (NULL))
      g_main_context_iteration (NULL, FALSE);
    g_usleep (5000);
  }
  g_assert_cmpint (st.status_hits, >=, 1);
  g_assert_cmpint (st.delta_hits, >=, 1);
  g_assert_cmpint (st.dashboard_hits, >=, 1);
  g_assert_cmpint (st.ui_card_hits, >=, 1);
  g_assert_nonnull (st.last_delta_json);
  g_assert_nonnull (strstr (st.last_delta_json, "\"打开灯\""));
  g_assert_nonnull (st.last_ui_card_json);
  g_assert_nonnull (strstr (st.last_ui_card_json, "\"购物清单\""));

  ha_status_source_free (src);
  g_socket_service_stop (svc);
  g_unsetenv ("KUKUI_AGENT_SOCKET");
  g_unsetenv ("KUKUI_STATUS_MODEL_FILE");
  g_free (st.last_delta_json);
  g_free (st.last_ui_card_json);
  g_unlink (sock_path);
  g_unlink (json_path);
  g_rmdir (tmp_root);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/ha-core/dashboard-parse", test_dashboard_parse);
  g_test_add_func ("/ha-core/status-model", test_status_model_parse);
  g_test_add_func ("/ha-core/clock-and-agent", test_clock_and_agent);
  g_test_add_func ("/ha-core/voice-motion-cairo", test_voice_motion_cairo);
  g_test_add_func ("/ha-core/edge-cases", test_dashboard_and_status_edge_cases);
  g_test_add_func ("/ha-core/symlink-watch", test_symlink_watch_and_runtime_resolution);
  g_test_add_func ("/ha-core/voice-delta-uds-sse", test_voice_delta_and_uds_sse);
  return g_test_run ();
}
