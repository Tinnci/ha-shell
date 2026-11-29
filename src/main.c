#include "dbus-compat.h"
#include "ha-agent-client.h"
#include "ha-dashboard-model.h"
#include "ha-lockscreen-clock.h"
#include "ha-log.h"
#include "ha-voice-motion.h"
#include "shell-app.h"
#include "wallpaper.h"

#include <string.h>

#ifndef HA_SHELL_VERSION
#define HA_SHELL_VERSION "0.4.0"
#endif

static int
run_self_test (void)
{
  static const char *sample_dashboard =
    "{"
    "  \"schema\": \"kukui.dashboard/1\","
    "  \"ha_available\": true,"
    "  \"pages\": [{"
    "    \"id\": \"home\","
    "    \"title\": \"Home\","
    "    \"cards\": [{"
    "      \"id\": \"desk\","
    "      \"title\": \"Desk Lamp\","
    "      \"actions\": [{\"id\": \"toggle\", \"primary\": true}]"
    "    }]"
    "  }]"
    "}";
  g_autoptr (GError) error = NULL;
  g_autoptr (HaDashboardModel) model = NULL;
  g_autoptr (HaDbusCompat) compat = NULL;
  g_autoptr (HaWallpaper) wp = NULL;
  g_autoptr (GDBusNodeInfo) ss_info = NULL;
  g_autoptr (GDBusNodeInfo) power_info = NULL;
  g_autoptr (GDateTime) now = g_date_time_new_utc (2026, 11, 26, 10, 30, 0);
  g_autofree char *time_text = NULL;
  g_autofree char *date_text = NULL;
  g_autofree char *req = NULL;

  model = ha_dashboard_model_parse (sample_dashboard, &error);
  if (model == NULL) {
    g_printerr ("self-test failed: dashboard parse: %s\n", error != NULL ? error->message : "unknown");
    return 1;
  }

  compat = ha_dbus_compat_new ();
  ss_info = g_dbus_node_info_new_for_xml (ha_dbus_compat_screensaver_xml (), &error);
  if (ss_info == NULL) {
    g_printerr ("self-test failed: screensaver xml: %s\n", error->message);
    return 1;
  }
  power_info = g_dbus_node_info_new_for_xml (ha_dbus_compat_power_xml (), &error);
  if (power_info == NULL) {
    g_printerr ("self-test failed: power xml: %s\n", error->message);
    return 1;
  }

  ha_dbus_compat_set_screensaver_active (compat, TRUE);
  if (!ha_dbus_compat_get_screensaver_active (compat)) {
    g_printerr ("self-test failed: screensaver state mismatch\n");
    return 1;
  }

  ha_dbus_compat_set_brightness (compat, 150);
  if (ha_dbus_compat_get_brightness (compat) != 100) {
    g_printerr ("self-test failed: brightness clamp mismatch\n");
    return 1;
  }

  ha_lockscreen_clock_format (now, &time_text, &date_text);
  req = ha_agent_client_build_json_request ("/dashboard/action", "{\"card\":\"desk\"}");
  if (time_text == NULL || strcmp (time_text, "10:30") != 0 || req == NULL) {
    g_printerr ("self-test failed: clock or request formatting failed\n");
    return 1;
  }

  wp = ha_wallpaper_new (320, 200);
  if (ha_wallpaper_get_base_surface (wp) == NULL || ha_wallpaper_get_glass_surface (wp) == NULL) {
    g_printerr ("self-test failed: wallpaper/glass surface generation failed\n");
    return 1;
  }

  cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 320, HA_VOICE_MOTION_SURFACE_HEIGHT);
  cairo_t *cr = cairo_create (surface);
  ha_voice_motion_render (cr, 320, HA_VOICE_MOTION_SURFACE_HEIGHT, HA_VOICE_MOTION_LISTENING, g_get_monotonic_time ());
  cairo_status_t status = cairo_status (cr);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
  if (status != CAIRO_STATUS_SUCCESS) {
    g_printerr ("self-test failed: cairo voice render error\n");
    return 1;
  }

  g_print ("ha-shell %s self-test ok\n", HA_SHELL_VERSION);
  return 0;
}

int
main (int argc, char **argv)
{
  gboolean windowed = FALSE;
  const char *cli_log_level = NULL;
  int forward_argc = 1;

  for (int i = 1; i < argc; i++) {
    if (strcmp (argv[i], "--version") == 0) {
      g_print ("ha-shell %s\n", HA_SHELL_VERSION);
      return 0;
    }
    if (strcmp (argv[i], "--self-test") == 0) {
      return run_self_test ();
    }
    if (strcmp (argv[i], "--windowed") == 0) {
      windowed = TRUE;
      continue;
    }
    if (strcmp (argv[i], "--debug") == 0) {
      cli_log_level = "debug";
      continue;
    }
    if (strncmp (argv[i], "--log-level=", 12) == 0) {
      cli_log_level = argv[i] + 12;
      continue;
    }
    if (strcmp (argv[i], "--log-level") == 0 && i + 1 < argc) {
      cli_log_level = argv[++i];
      continue;
    }
    argv[forward_argc++] = argv[i];
  }
  argv[forward_argc] = NULL;

  ha_log_init ("ha-shell");
  if (cli_log_level != NULL && !ha_log_set_level_from_name (cli_log_level)) {
    g_printerr ("ha-shell: invalid --log-level '%s' (expected debug|info|warning|error)\n",
                cli_log_level);
    return 2;
  }
  ha_log_event (G_LOG_LEVEL_INFO, "ha-shell", "startup", NULL,
                "starting ha-shell %s (windowed=%d log_level=%s)",
                HA_SHELL_VERSION, windowed, ha_log_get_level_name ());

  HaShellApp *shell = ha_shell_app_new (windowed);
  int status = ha_shell_app_run (shell, forward_argc, argv);
  ha_shell_app_free (shell);
  return status;
}
