#include "ha-agent-client.h"
#include "ha-dashboard-model.h"
#include "ha-i18n.h"
#include "ha-lockscreen-clock.h"
#include "ha-status-model.h"
#include "ha-voice-motion.h"

#include <cairo.h>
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
  g_assert_true (ha_agent_client_response_succeeded ("HTTP/1.1 200 OK"));
  g_assert_false (ha_agent_client_response_succeeded ("HTTP/1.1 500 Error"));
  g_assert_nonnull (ha_i18n_tr ("unknown"));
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

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/ha-core/dashboard-parse", test_dashboard_parse);
  g_test_add_func ("/ha-core/status-model", test_status_model_parse);
  g_test_add_func ("/ha-core/clock-and-agent", test_clock_and_agent);
  g_test_add_func ("/ha-core/voice-motion-cairo", test_voice_motion_cairo);
  g_test_add_func ("/ha-core/edge-cases", test_dashboard_and_status_edge_cases);
  return g_test_run ();
}
