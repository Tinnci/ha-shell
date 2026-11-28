#include "glass-card.h"
#include "layer-dashboard.h"
#include "layer-overlay.h"
#include "wallpaper.h"

#include <glib/gstdio.h>
#include <gtk/gtk.h>

static const char *VALID_DASH_JSON =
  "{"
  "  \"schema\": \"kukui.dashboard/1\","
  "  \"ha_available\": true,"
  "  \"weather\": {\"icon\": \"kukui-weather-sunny-symbolic\", \"condition\": \"Sunny\", \"temperature\": \"22°\", \"detail\": \"湿度 55% · AQI 20\", \"hint\": \"Clear\"},"
  "  \"room\": {\"title\": \"Bedroom\", \"temperature\": \"21.5°\", \"detail\": \"湿度 60%\"},"
  "  \"system\": {\"summary\": \"Online\"},"
  "  \"pages\": [{"
  "    \"id\": \"home\","
  "    \"title\": \"Home\","
  "    \"cards\": ["
  "      {\"id\": \"light_desk\", \"type\": \"light\", \"title\": \"Desk Lamp\", \"icon\": \"kukui-light-symbolic\", \"available\": true, \"active\": true, \"value\": \"80%\", \"actions\": [{\"id\": \"toggle\"}]},"
  "      {\"id\": \"fan_room\", \"type\": \"fan\", \"title\": \"Fan\", \"icon\": \"kukui-fan-symbolic\", \"available\": true, \"active\": false, \"value\": \"Off\", \"actions\": [{\"id\": \"toggle\"}]},"
  "      {\"id\": \"climate_ac\", \"type\": \"climate\", \"title\": \"Thermostat\", \"icon\": \"kukui-climate-symbolic\", \"available\": true, \"active\": true, \"value\": \"25°\", \"actions\": [{\"id\": \"temp_down\"}, {\"id\": \"temp_up\"}, {\"id\": \"power\"}]},"
  "      {\"id\": \"media_hp\", \"type\": \"media\", \"title\": \"HomePod\", \"icon\": \"kukui-media-symbolic\", \"available\": true, \"active\": false, \"value\": \"Idle\", \"detail\": \"Vol 35%\", \"actions\": [{\"id\": \"toggle\"}]}"
  "    ]"
  "  }]"
  "}";

static void
pump_events_ms (int duration_ms)
{
  gint64 deadline = g_get_monotonic_time () + (gint64) duration_ms * 1000;
  while (g_get_monotonic_time () < deadline) {
    while (g_main_context_pending (NULL))
      g_main_context_iteration (NULL, FALSE);
    g_usleep (4000);
  }
}

static void
dummy_action (gpointer user_data)
{
  (void) user_data;
}

static void
dummy_summary (gboolean ha_live, const char *w, const char *s, const char *r, gpointer ud)
{
  (void) ha_live;
  (void) w;
  (void) s;
  (void) r;
  (void) ud;
}

static char *g_test_dir = NULL;
static char *g_dash_path = NULL;

static void
on_activate_test (GApplication *gapp, gpointer user_data)
{
  GtkApplication *app = GTK_APPLICATION (gapp);
  int *result_out = user_data;

  g_autoptr (HaWallpaper) wp = ha_wallpaper_new (1280, 800);
  ha_wallpaper_set_preset (wp, HA_WALLPAPER_PRESET_MIDNIGHT);

  HaLayerDashboard *dash = ha_layer_dashboard_new (app, TRUE, wp,
                                                   dummy_action, dummy_action,
                                                   dummy_action, dummy_action,
                                                   dummy_action, dummy_action,
                                                   dummy_summary, NULL);
  g_assert_nonnull (dash);

  GtkWindow *host = GTK_WINDOW (gtk_application_window_new (app));
  gtk_window_set_default_size (host, 1280, 800);
  gtk_window_set_child (host, ha_layer_dashboard_get_root_widget (dash));
  gtk_window_present (host);
  pump_events_ms (450);
  g_test_message ("boot bakes=%" G_GUINT64_FORMAT, ha_glass_surface_get_total_bakes ());

  /* Cycle through all 6 faces once to populate caches (allow cold software bake + full spring settle) */
  for (int i = 0; i < 6; i++) {
    ha_layer_dashboard_step_face (dash, 1);
    pump_events_ms (1400);
    g_test_message ("warmup step %d bakes=%" G_GUINT64_FORMAT, i, ha_glass_surface_get_total_bakes ());
  }

  /* Warm cycle must incur 0 new optical glass texture bakes */
  guint64 bakes_before = ha_glass_surface_get_total_bakes ();
  for (int i = 0; i < 6; i++) {
    ha_layer_dashboard_step_face (dash, 1);
    pump_events_ms (950);
    g_test_message ("warm +1 step %d bakes=%" G_GUINT64_FORMAT, i, ha_glass_surface_get_total_bakes ());
  }
  for (int i = 0; i < 6; i++) {
    ha_layer_dashboard_step_face (dash, -1);
    pump_events_ms (950);
    g_test_message ("warm -1 step %d bakes=%" G_GUINT64_FORMAT, i, ha_glass_surface_get_total_bakes ());
  }
  guint64 bakes_after = ha_glass_surface_get_total_bakes ();
  g_assert_cmpuint (bakes_after, ==, bakes_before);

  /* Rapid back-and-forth interruptions while animating */
  for (int i = 0; i < 12; i++) {
    ha_layer_dashboard_step_face (dash, (i & 1) ? -1 : 1);
    pump_events_ms (80);
  }
  pump_events_ms (600);

  /* Corrupt dashboard.json reload must retain previous valid model */
  g_assert_true (g_file_set_contents (g_dash_path, "{broken", -1, NULL));
  ha_layer_dashboard_refresh (dash);
  g_assert_nonnull (ha_layer_dashboard_get_model_root (dash));

  /* Visual mutator toggles during live UI */
  ha_wallpaper_set_night_glass (wp, TRUE);
  pump_events_ms (150);
  ha_wallpaper_set_preset (wp, HA_WALLPAPER_PRESET_ALPINE);
  pump_events_ms (150);

  /* HomeView zoomed-out Edit Mode lifecycle */
  ha_layer_dashboard_set_edit_mode (dash, TRUE);
  pump_events_ms (450);
  g_assert_true (ha_layer_dashboard_get_edit_mode (dash));
  ha_layer_dashboard_step_face (dash, 1);
  pump_events_ms (950);
  ha_wallpaper_set_preset (wp, HA_WALLPAPER_PRESET_MIDNIGHT);
  ha_wallpaper_set_night_glass (wp, FALSE);
  pump_events_ms (200);
  ha_layer_dashboard_set_edit_mode (dash, FALSE);
  pump_events_ms (450);
  g_assert_false (ha_layer_dashboard_get_edit_mode (dash));

  /* Unified Liquid Glass Overlay lifecycle: Voice, Control Center, Drawer & Device Detail */
  {
    g_autoptr (HaDbusCompat) dbus = ha_dbus_compat_new ();
    HaLayerOverlay *ov = ha_layer_overlay_new (app, TRUE, dbus, wp);
    GtkWidget *root_ov = gtk_overlay_new ();
    GtkWidget *dash_root = ha_layer_dashboard_get_root_widget (dash);
    JsonObject *model_root = ha_layer_dashboard_get_model_root (dash);
    JsonObject *card = ha_layer_dashboard_find_card (dash, "climate_ac");

    g_assert_nonnull (ov);
    g_object_ref (dash_root);
    gtk_window_set_child (host, root_ov);
    gtk_overlay_set_child (GTK_OVERLAY (root_ov), dash_root);
    g_object_unref (dash_root);
    gtk_overlay_add_overlay (GTK_OVERLAY (root_ov), ha_layer_overlay_get_sheet_widget (ov));
    if (model_root != NULL)
      ha_layer_overlay_update_dashboard (ov, model_root);

    /* User-opened Voice must stay visible across !active ticks */
    ha_layer_overlay_show_mode (ov, HA_OVERLAY_MODE_VOICE);
    g_assert_cmpint (ha_layer_overlay_get_mode (ov), ==, HA_OVERLAY_MODE_VOICE);
    ha_layer_overlay_update_voice (ov, HA_VOICE_MOTION_IDLE, "Ready", "", FALSE);
    g_assert_cmpint (ha_layer_overlay_get_mode (ov), ==, HA_OVERLAY_MODE_VOICE);
    ha_layer_overlay_update_voice (ov, HA_VOICE_MOTION_LISTENING, "Turn on lamp", "Mic active", TRUE);
    pump_events_ms (140);
    ha_layer_overlay_update_voice (ov, HA_VOICE_MOTION_SPEAKING, "Desk lamp is on", "", TRUE);
    pump_events_ms (140);
    ha_layer_overlay_hide (ov);
    g_assert_cmpint (ha_layer_overlay_get_mode (ov), ==, HA_OVERLAY_MODE_NONE);

    /* Wake-word auto-opened Voice must auto-dismiss once !active */
    ha_layer_overlay_update_voice (ov, HA_VOICE_MOTION_LISTENING, "Hey", "", TRUE);
    g_assert_cmpint (ha_layer_overlay_get_mode (ov), ==, HA_OVERLAY_MODE_VOICE);
    ha_layer_overlay_update_voice (ov, HA_VOICE_MOTION_IDLE, "Done", "", FALSE);
    g_assert_cmpint (ha_layer_overlay_get_mode (ov), ==, HA_OVERLAY_MODE_NONE);

    ha_layer_overlay_show_mode (ov, HA_OVERLAY_MODE_CONTROLS);
    ha_layer_overlay_sync_brightness (ov, 64);
    pump_events_ms (320);

    ha_layer_overlay_show_drawer (ov, "devices");
    pump_events_ms (250);
    ha_layer_overlay_show_drawer (ov, "media");
    pump_events_ms (120);
    ha_layer_overlay_show_drawer (ov, "settings");
    pump_events_ms (120);

    if (card != NULL) {
      ha_layer_overlay_show_device_card (ov, card);
      pump_events_ms (120);
    }

    ha_layer_overlay_hide (ov);
    pump_events_ms (80);

    /* Animated StandBy choreography + FAR presence lift + Reduced Motion */
    ha_layer_overlay_show_standby_animated (ov);
    pump_events_ms (80);
    g_assert_cmpint (ha_layer_overlay_get_mode (ov), ==, HA_OVERLAY_MODE_STANDBY);
    ha_layer_overlay_set_presence_zone (ov, HA_PRESENCE_ZONE_FAR);
    pump_events_ms (80);
    ha_layer_overlay_dismiss_standby_animated (ov);
    pump_events_ms (480);
    g_assert_cmpint (ha_layer_overlay_get_mode (ov), ==, HA_OVERLAY_MODE_NONE);

    ha_layer_overlay_set_reduced_motion (ov, TRUE);
    ha_layer_overlay_show_standby_animated (ov);
    pump_events_ms (220);
    ha_layer_overlay_dismiss_standby_animated (ov);
    pump_events_ms (220);

    gtk_window_destroy (host);
    ha_layer_overlay_free (ov);
  }
  ha_layer_dashboard_free (dash);

  *result_out = 0;
  g_application_quit (gapp);
}

int
main (int argc, char **argv)
{
  g_test_dir = g_dir_make_tmp ("ha-ui-test-XXXXXX", NULL);
  g_dash_path = g_build_filename (g_test_dir, "dashboard.json", NULL);
  g_assert_true (g_file_set_contents (g_dash_path, VALID_DASH_JSON, -1, NULL));
  g_setenv ("KUKUI_DASHBOARD_FILE", g_dash_path, TRUE);

  g_test_init (&argc, &argv, NULL);
  if (!gtk_init_check ()) {
    g_unlink (g_dash_path);
    g_rmdir (g_test_dir);
    g_free (g_dash_path);
    g_free (g_test_dir);
    g_test_message ("Skipping UI lifecycle test: no display server available");
    return 77;
  }

  int test_status = 1;
  g_autoptr (GtkApplication) app = gtk_application_new ("io.github.tinnci.HaShellTest",
                                                        G_APPLICATION_DEFAULT_FLAGS);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate_test), &test_status);
  g_application_run (G_APPLICATION (app), argc, argv);

  g_unlink (g_dash_path);
  g_rmdir (g_test_dir);
  g_free (g_dash_path);
  g_free (g_test_dir);
  return test_status;
}
