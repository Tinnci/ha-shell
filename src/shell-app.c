#include "shell-app.h"

#include "dbus-compat.h"
#include "ha-agent-client.h"
#include "ha-i18n.h"
#include "ha-lockscreen-clock.h"
#include "ha-log.h"
#include "ha-presence-motion.h"
#include "ha-status-model.h"
#include "ha-status-source.h"
#include "ha-voice-activity.h"
#include "layer-dashboard.h"

#include <math.h>
#include "layer-overlay.h"
#include "layer-topbar.h"
#include "perf-monitor.h"
#include "power-key.h"
#include "sys-status.h"
#include "toplevel-manager.h"
#include "wallpaper.h"

#include <glib-unix.h>
#include <signal.h>

#ifndef HA_SHELL_DATADIR
#define HA_SHELL_DATADIR "/usr/share/ha-shell"
#endif

struct _HaShellApp {
  AdwApplication *app;
  GtkWindow *windowed_host;
  HaWallpaper *wallpaper;
  HaDbusCompat *dbus_compat;
  HaStatusSource *status_source;
  HaStatusModel *status_model;
  HaPresenceSource *presence_source;
  HaLayerTopbar *topbar;
  HaLayerDashboard *dashboard;
  HaLayerOverlay *overlay;
  HaPerfMonitor *perf;
  HaPowerKey *power_key;
  HaToplevelManager *toplevels;
  GCancellable *cancellable;
  guint clock_source_id;
  guint sys_source_id;
  guint rotate_source_id;
  guint idle_check_id;
  guint dusk_check_id;
  guint wp_listener_id;
  guint usr1_source_id;
  guint usr2_source_id;
  int rotate_interval_s;
  gint64 last_activity_us;
  gint64 empty_since_us;
  HaPresenceZone last_presence_zone;
  int pre_bedside_brightness;
  gboolean bedside_dimmed;
  gboolean windowed;
  gboolean ha_live;
  char *last_voice_phase;
  gboolean last_voice_active;
  char *weather_summary;
  char *ha_summary;
  char *room_summary;
};

static void
load_theme_and_icons (void)
{
  GdkDisplay *display = gdk_display_get_default ();
  g_autoptr (GtkCssProvider) provider = gtk_css_provider_new ();
  const char *env_css = g_getenv ("HA_SHELL_CSS_FILE");
  const char *candidates[] = {
    env_css,
    "data/ha-shell.css",
    HA_SHELL_DATADIR "/ha-shell.css",
    NULL,
  };
  const char *icon_candidates[] = {
    "data/icons",
    HA_SHELL_DATADIR "/icons",
    NULL,
  };

  adw_style_manager_set_color_scheme (adw_style_manager_get_default (),
                                      ADW_COLOR_SCHEME_FORCE_DARK);

  if (display == NULL)
    return;

  for (int i = 0; icon_candidates[i] != NULL; i++) {
    if (g_file_test (icon_candidates[i], G_FILE_TEST_IS_DIR))
      gtk_icon_theme_add_search_path (gtk_icon_theme_get_for_display (display), icon_candidates[i]);
  }

  for (int i = 0; candidates[i] != NULL || i == 0; i++) {
    if (candidates[i] == NULL || *candidates[i] == '\0')
      continue;
    if (g_file_test (candidates[i], G_FILE_TEST_IS_REGULAR)) {
      gtk_css_provider_load_from_path (provider, candidates[i]);
      gtk_style_context_add_provider_for_display (display,
                                                  GTK_STYLE_PROVIDER (provider),
                                                  GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
      return;
    }
  }
}

static void
clear_dusk_cue (HaShellApp *shell)
{
  g_clear_handle_id (&shell->dusk_check_id, g_source_remove);
  if (shell->topbar != NULL)
    ha_layer_topbar_set_dusk_cue (shell->topbar, FALSE);
}

static gboolean
on_dusk_check_tick (gpointer user_data)
{
  HaShellApp *shell = user_data;
  gint64 now_us = g_get_monotonic_time ();

  if (shell->last_presence_zone != HA_PRESENCE_ZONE_EMPTY ||
      (shell->dbus_compat != NULL && ha_dbus_compat_get_screensaver_active (shell->dbus_compat))) {
    clear_dusk_cue (shell);
    return G_SOURCE_REMOVE;
  }

  if (shell->empty_since_us > 0 &&
      (now_us - shell->empty_since_us) >= 15LL * G_USEC_PER_SEC &&
      (now_us - shell->last_activity_us) >= 15LL * G_USEC_PER_SEC) {
    if (shell->topbar != NULL)
      ha_layer_topbar_set_dusk_cue (shell->topbar, TRUE);
    shell->dusk_check_id = 0;
    return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}

static void
on_presence_changed (const HaPresenceSnapshot *snap, gpointer user_data)
{
  HaShellApp *shell = user_data;
  gboolean awake;

  if (snap == NULL || !snap->valid)
    return;

  shell->last_presence_zone = snap->zone;
  if (shell->overlay != NULL)
    ha_layer_overlay_set_presence_zone (shell->overlay, snap->zone);

  awake = shell->dbus_compat == NULL || !ha_dbus_compat_get_screensaver_active (shell->dbus_compat);
  if (snap->zone == HA_PRESENCE_ZONE_EMPTY && awake) {
    if (shell->empty_since_us == 0)
      shell->empty_since_us = g_get_monotonic_time ();
    if (shell->dusk_check_id == 0)
      shell->dusk_check_id = g_timeout_add_seconds (1, on_dusk_check_tick, shell);
  } else {
    shell->empty_since_us = 0;
    clear_dusk_cue (shell);
  }
}

static void
note_user_activity (gpointer user_data)
{
  HaShellApp *shell = user_data;
  shell->last_activity_us = g_get_monotonic_time ();
  shell->empty_since_us = 0;
  clear_dusk_cue (shell);
  if (shell->perf != NULL)
    ha_perf_monitor_mark_interaction (shell->perf);
}

static void
on_dashboard_motion_active (gboolean active, gpointer user_data)
{
  HaShellApp *shell = user_data;
  if (shell->perf != NULL)
    ha_perf_monitor_set_motion_active (shell->perf, active);
}

static void
on_toplevels_changed (HaToplevelManager *mgr, gpointer user_data)
{
  HaShellApp *shell = user_data;
  guint count = ha_toplevel_manager_get_count (mgr);
  if (shell->topbar != NULL)
    ha_layer_topbar_update_running_apps (shell->topbar, count);
  if (shell->overlay != NULL)
    ha_layer_overlay_refresh_recents (shell->overlay);
}

static void
on_home_clicked (gpointer user_data)
{
  HaShellApp *shell = user_data;
  note_user_activity (shell);
  if (shell->toplevels != NULL)
    ha_toplevel_manager_minimize_all (shell->toplevels);
  if (shell->overlay != NULL)
    ha_layer_overlay_hide (shell->overlay);
  if (shell->dashboard != NULL)
    ha_layer_dashboard_scroll_home (shell->dashboard);
}

static void
on_shell_agent_done (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (GError) error = NULL;
  (void) user_data;
  if (!ha_agent_client_post_path_finish (source, result, &error) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
    g_warning ("ha-shell agent request failed: %s", error->message);
  }
}

static gboolean
update_sys_tick (gpointer user_data)
{
  HaShellApp *shell = user_data;
  HaSysStatus st = { 0 };
  ha_sys_status_read (&st);
  if (shell->topbar != NULL)
    ha_layer_topbar_update_sys (shell->topbar, &st);
  if (shell->overlay != NULL)
    ha_layer_overlay_update_sys (shell->overlay, &st);
  ha_sys_status_clear (&st);
  return G_SOURCE_CONTINUE;
}

static gboolean
on_photo_rotate_tick (gpointer user_data)
{
  HaShellApp *shell = user_data;
  if (shell->wallpaper != NULL &&
      ha_wallpaper_get_preset (shell->wallpaper) == HA_WALLPAPER_PRESET_PHOTO &&
      ha_wallpaper_get_photo_rotate_s (shell->wallpaper) > 0) {
    ha_wallpaper_next_photo (shell->wallpaper);
  }
  return G_SOURCE_CONTINUE;
}

static void
sync_photo_rotate_timer (HaShellApp *shell)
{
  int sec = shell->wallpaper != NULL ? ha_wallpaper_get_photo_rotate_s (shell->wallpaper) : 0;
  if (sec == shell->rotate_interval_s && (sec == 0 || shell->rotate_source_id != 0))
    return;
  shell->rotate_interval_s = sec;
  g_clear_handle_id (&shell->rotate_source_id, g_source_remove);
  if (sec > 0)
    shell->rotate_source_id = g_timeout_add_seconds ((guint) sec, on_photo_rotate_tick, shell);
}

static void
sync_surface_tone (gpointer user_data)
{
  HaShellApp *shell = user_data;
  if (shell->topbar != NULL && shell->dashboard != NULL) {
    ha_layer_topbar_set_light_surface (shell->topbar,
                                       ha_layer_dashboard_is_light_surface (shell->dashboard));
  }
}

static void
on_wallpaper_prefs_changed (HaWallpaper *wp, gpointer user_data)
{
  HaShellApp *shell = user_data;
  double speed = ha_wallpaper_get_animation_speed (wp);
  sync_photo_rotate_timer (shell);
  sync_surface_tone (shell);
  if (shell->overlay != NULL && wp != NULL) {
    ha_layer_overlay_set_reduced_motion (shell->overlay, ha_wallpaper_get_reduced_motion (wp));
    ha_layer_overlay_set_animation_speed (shell->overlay, speed);
  }
  if (shell->dashboard != NULL && wp != NULL)
    ha_layer_dashboard_set_animation_speed (shell->dashboard, speed);
}

static gboolean
on_idle_check_tick (gpointer user_data)
{
  HaShellApp *shell = user_data;
  int timeout_s;
  gint64 elapsed_us;

  if (shell->wallpaper == NULL || shell->overlay == NULL || shell->dbus_compat == NULL)
    return G_SOURCE_CONTINUE;

  timeout_s = ha_wallpaper_get_standby_timeout_s (shell->wallpaper);
  if (timeout_s <= 0)
    return G_SOURCE_CONTINUE;

  if (ha_layer_overlay_get_mode (shell->overlay) != HA_OVERLAY_MODE_NONE)
    return G_SOURCE_CONTINUE;

  elapsed_us = g_get_monotonic_time () - shell->last_activity_us;
  if (elapsed_us >= (gint64) timeout_s * G_USEC_PER_SEC)
    ha_dbus_compat_set_screensaver_active (shell->dbus_compat, TRUE);

  return G_SOURCE_CONTINUE;
}

static void
on_power_key_event (HaPowerKeyEvent event, gpointer user_data)
{
  HaShellApp *shell = user_data;
  HaOverlayMode mode = ha_layer_overlay_get_mode (shell->overlay);

  shell->last_activity_us = g_get_monotonic_time ();

  if (event == HA_POWER_KEY_EVENT_DOUBLE) {
    if (shell->dbus_compat != NULL)
      ha_dbus_compat_lock (shell->dbus_compat);
    ha_agent_client_post_json_async (G_OBJECT (shell->app),
                                     "/api/v1/display/power-key",
                                     "{\"action\":\"double\"}",
                                     shell->cancellable,
                                     on_shell_agent_done,
                                     NULL);
    ha_layer_overlay_show_mode (shell->overlay, HA_OVERLAY_MODE_STANDBY);
    return;
  }

  if (mode != HA_OVERLAY_MODE_NONE && mode != HA_OVERLAY_MODE_STANDBY) {
    ha_layer_overlay_hide (shell->overlay);
    return;
  }

  ha_agent_client_post_json_async (G_OBJECT (shell->app),
                                   "/api/v1/display/power-key",
                                   "{\"action\":\"single\"}",
                                   shell->cancellable,
                                   on_shell_agent_done,
                                   NULL);
}

static gboolean
on_sigusr1_step_face (gpointer user_data)
{
  HaShellApp *shell = user_data;
  if (shell->dashboard != NULL &&
      (shell->overlay == NULL || ha_layer_overlay_get_mode (shell->overlay) == HA_OVERLAY_MODE_NONE)) {
    note_user_activity (shell);
    ha_layer_dashboard_step_face (shell->dashboard, 1);
  }
  return G_SOURCE_CONTINUE;
}

static gboolean
on_sigusr2_toggle_edit_mode (gpointer user_data)
{
  HaShellApp *shell = user_data;
  if (shell->dashboard != NULL &&
      (shell->overlay == NULL || ha_layer_overlay_get_mode (shell->overlay) == HA_OVERLAY_MODE_NONE)) {
    note_user_activity (shell);
    ha_layer_dashboard_set_edit_mode (shell->dashboard,
                                      !ha_layer_dashboard_get_edit_mode (shell->dashboard));
  }
  return G_SOURCE_CONTINUE;
}

static gboolean
on_gdk_key_pressed (GtkEventControllerKey *ctrl,
                    guint                  keyval,
                    guint                  keycode,
                    GdkModifierType        state,
                    gpointer               user_data)
{
  HaShellApp *shell = user_data;
  (void) ctrl;
  (void) keycode;
  (void) state;
  if (keyval == GDK_KEY_PowerOff && shell->power_key != NULL) {
    ha_power_key_feed_press (shell->power_key);
    return GDK_EVENT_STOP;
  }
  if ((keyval == GDK_KEY_Left || keyval == GDK_KEY_Right) &&
      shell->dashboard != NULL &&
      (shell->overlay == NULL || ha_layer_overlay_get_mode (shell->overlay) == HA_OVERLAY_MODE_NONE)) {
    note_user_activity (shell);
    ha_layer_dashboard_step_face (shell->dashboard, keyval == GDK_KEY_Right ? 1 : -1);
    return GDK_EVENT_STOP;
  }
  return GDK_EVENT_PROPAGATE;
}

static void
attach_power_key_controller (GtkWidget *widget, HaShellApp *shell)
{
  GtkEventController *key;
  if (widget == NULL)
    return;
  key = gtk_event_controller_key_new ();
  gtk_event_controller_set_propagation_phase (key, GTK_PHASE_CAPTURE);
  g_signal_connect (key, "key-pressed", G_CALLBACK (on_gdk_key_pressed), shell);
  gtk_widget_add_controller (widget, key);
}

static void
on_open_device_detail (JsonObject *card, gpointer user_data)
{
  HaShellApp *shell = user_data;
  note_user_activity (shell);
  if (shell->overlay != NULL && card != NULL)
    ha_layer_overlay_show_device_card (shell->overlay, card);
}

static void
on_overlay_refresh_dashboard (gpointer user_data)
{
  HaShellApp *shell = user_data;
  if (shell->dashboard != NULL)
    ha_layer_dashboard_refresh (shell->dashboard);
}

static gboolean
is_bedside_night_now (HaShellApp *shell)
{
  g_autoptr (GDateTime) now = NULL;
  if (shell->wallpaper == NULL || !ha_wallpaper_get_bedside_night_dim (shell->wallpaper))
    return FALSE;
  now = g_date_time_new_now_local ();
  if (now == NULL)
    return FALSE;
  return ha_wallpaper_is_bedside_hours (g_date_time_get_hour (now));
}

static void
sync_bedside_dimming (HaShellApp *shell, gboolean standby_active)
{
  gboolean want_bedside = standby_active && is_bedside_night_now (shell);
  gboolean reduced = shell->wallpaper != NULL && ha_wallpaper_get_reduced_motion (shell->wallpaper);

  if (shell->overlay != NULL)
    ha_layer_overlay_set_standby_bedside (shell->overlay, want_bedside);

  if (want_bedside && !shell->bedside_dimmed && shell->dbus_compat != NULL) {
    int cur = ha_dbus_compat_get_brightness (shell->dbus_compat);
    shell->pre_bedside_brightness = cur;
    if (cur > 6)
      ha_dbus_compat_ramp_brightness (shell->dbus_compat, 3, reduced ? 200 : 1200);
    shell->bedside_dimmed = TRUE;
  } else if (!want_bedside && shell->bedside_dimmed && shell->dbus_compat != NULL) {
    ha_dbus_compat_ramp_brightness (shell->dbus_compat,
                                    MAX (12, shell->pre_bedside_brightness),
                                    reduced ? 180 : 600);
    shell->bedside_dimmed = FALSE;
  }
}

static gboolean
update_clock_tick (gpointer user_data)
{
  HaShellApp *shell = user_data;
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  g_autofree char *time_text = NULL;
  g_autofree char *date_text = NULL;

  if (now != NULL) {
    ha_lockscreen_clock_format (now, &time_text, &date_text);
    if (shell->topbar != NULL)
      ha_layer_topbar_update_clock (shell->topbar, time_text, date_text);
    if (shell->dashboard != NULL)
      ha_layer_dashboard_tick_clock (shell->dashboard);
    if (shell->overlay != NULL) {
      ha_layer_overlay_update_clock (shell->overlay, time_text, date_text);
      if (ha_layer_overlay_get_mode (shell->overlay) == HA_OVERLAY_MODE_STANDBY)
        sync_bedside_dimming (shell, TRUE);
    }
  }
  return G_SOURCE_CONTINUE;
}

static void
on_open_controls (gpointer user_data)
{
  HaShellApp *shell = user_data;
  note_user_activity (shell);
  if (ha_layer_overlay_get_mode (shell->overlay) == HA_OVERLAY_MODE_CONTROLS)
    ha_layer_overlay_hide (shell->overlay);
  else
    ha_layer_overlay_show_mode (shell->overlay, HA_OVERLAY_MODE_CONTROLS);
}

static void
on_open_drawer (const char *tab_name, gpointer user_data)
{
  HaShellApp *shell = user_data;
  const char *target = (tab_name != NULL && *tab_name != '\0') ? tab_name : "devices";
  note_user_activity (shell);
  if (shell->overlay == NULL)
    return;
  if (ha_layer_overlay_get_mode (shell->overlay) == HA_OVERLAY_MODE_DRAWER &&
      g_strcmp0 (ha_layer_overlay_get_drawer_tab (shell->overlay), target) == 0)
    ha_layer_overlay_hide (shell->overlay);
  else
    ha_layer_overlay_show_drawer (shell->overlay, target);
}

static void
on_dashboard_model_changed (JsonObject *root, gpointer user_data)
{
  HaShellApp *shell = user_data;
  if (shell->overlay != NULL && root != NULL)
    ha_layer_overlay_update_dashboard (shell->overlay, root);
}

static void
on_perf_hud_toggled (gboolean enabled, gpointer user_data)
{
  HaShellApp *shell = user_data;
  if (shell->perf != NULL)
    ha_perf_monitor_set_hud_visible (shell->perf, enabled);
}

static void
on_open_apps (gpointer user_data)
{
  on_open_drawer ("apps", user_data);
}

static void
on_open_voice (gpointer user_data)
{
  HaShellApp *shell = user_data;
  note_user_activity (shell);
  if (ha_layer_overlay_get_mode (shell->overlay) == HA_OVERLAY_MODE_VOICE)
    ha_layer_overlay_dismiss_voice_animated (shell->overlay);
  else
    ha_layer_overlay_show_mode (shell->overlay, HA_OVERLAY_MODE_VOICE);
}

static void
on_open_settings (gpointer user_data)
{
  on_open_drawer ("settings", user_data);
}

static void
on_open_wallpaper (gpointer user_data)
{
  HaShellApp *shell = user_data;
  note_user_activity (shell);
  ha_layer_overlay_show_settings_page (shell->overlay, "wallpaper");
}

static void
on_open_standby (gpointer user_data)
{
  HaShellApp *shell = user_data;
  note_user_activity (shell);
  ha_dbus_compat_set_screensaver_active (shell->dbus_compat, TRUE);
}

static void
on_open_layout_picker (gpointer user_data)
{
  HaShellApp *shell = user_data;
  note_user_activity (shell);
  if (shell->overlay != NULL && ha_layer_overlay_get_mode (shell->overlay) != HA_OVERLAY_MODE_NONE)
    ha_layer_overlay_hide (shell->overlay);
  if (shell->dashboard != NULL) {
    ha_layer_dashboard_set_edit_mode (shell->dashboard,
                                      !ha_layer_dashboard_get_edit_mode (shell->dashboard));
  }
}

static void
on_screensaver_changed (gboolean active, gpointer user_data)
{
  HaShellApp *shell = user_data;
  if (shell->overlay == NULL)
    return;
  clear_dusk_cue (shell);
  sync_bedside_dimming (shell, active);
  if (active) {
    shell->empty_since_us = 0;
    ha_layer_overlay_show_standby_animated (shell->overlay);
  } else {
    shell->last_activity_us = g_get_monotonic_time ();
    shell->empty_since_us = 0;
    ha_layer_overlay_dismiss_standby_animated (shell->overlay);
  }
}

static void
on_dashboard_summary (gboolean    ha_live,
                      const char *weather_summary,
                      const char *ha_summary,
                      const char *room_summary,
                      gpointer    user_data)
{
  HaShellApp *shell = user_data;
  shell->ha_live = ha_live;
  g_free (shell->weather_summary);
  shell->weather_summary = g_strdup (weather_summary);
  g_free (shell->ha_summary);
  shell->ha_summary = g_strdup (ha_summary);
  g_free (shell->room_summary);
  shell->room_summary = g_strdup (room_summary);

  if (shell->topbar != NULL)
    ha_layer_topbar_update_status (shell->topbar, ha_live, weather_summary, ha_summary, NULL, FALSE);
  if (shell->overlay != NULL) {
    ha_layer_overlay_update_standby_info (shell->overlay, weather_summary, room_summary, ha_live);
    if (ha_layer_overlay_get_mode (shell->overlay) == HA_OVERLAY_MODE_DEVICE &&
        shell->dashboard != NULL) {
      const char *active_id = ha_layer_overlay_get_active_device_id (shell->overlay);
      JsonObject *card = ha_layer_dashboard_find_card (shell->dashboard, active_id);
      if (card != NULL)
        ha_layer_overlay_refresh_device_card (shell->overlay, card);
    }
  }
}

static void
apply_status_model_to_shell (HaShellApp    *shell,
                             HaStatusModel *model,
                             gboolean       voice_only)
{
  HaVoiceMotionProfile profile;

  if (shell == NULL || model == NULL)
    return;

  profile = ha_voice_activity_motion_profile_for_model (model);

  if (shell->topbar != NULL) {
    const char *topbar_voice = model->voice_event_active
      ? ((model->voice_event_response != NULL && *model->voice_event_response != '\0')
         ? model->voice_event_response
         : ((model->voice_event_transcript != NULL && *model->voice_event_transcript != '\0')
            ? model->voice_event_transcript
            : (model->voice_event.summary != NULL ? model->voice_event.summary : model->voice.summary)))
      : model->voice.summary;
    ha_layer_topbar_update_status (shell->topbar,
                                   shell->ha_live,
                                   shell->weather_summary,
                                   shell->ha_summary,
                                   topbar_voice,
                                   model->voice_event_active);
  }

  if (!voice_only && shell->dashboard != NULL)
    ha_layer_dashboard_update_diagnostics (shell->dashboard, model);

  if (shell->overlay != NULL) {
    gboolean has_transcript =
      (model->voice_event_transcript != NULL && *model->voice_event_transcript != '\0');
    gboolean has_response =
      (model->voice_event_response != NULL && *model->voice_event_response != '\0');
    const char *voice_phase = model->voice_event_phase != NULL ? model->voice_event_phase : "idle";
    gboolean phase_changed =
      (g_strcmp0 (shell->last_voice_phase, voice_phase) != 0 ||
       shell->last_voice_active != model->voice_event_active);
    const char *voice_headline =
      has_response
      ? model->voice_event_response
      : (has_transcript
         ? model->voice_event_transcript
         : (model->voice_event.summary != NULL ? model->voice_event.summary : model->voice.summary));

    ha_log_event (phase_changed ? G_LOG_LEVEL_INFO : G_LOG_LEVEL_DEBUG,
                  "ha-shell",
                  phase_changed ? "voice_state_changed" : "voice_state_update",
                  model->voice_event_corr_id,
                  "phase=%s source=%s active=%d has_transcript=%d has_response=%d is_final=%d expires_ms=%" G_GINT64_FORMAT " sse_delta=%d",
                  voice_phase,
                  model->voice_event_source != NULL ? model->voice_event_source : "",
                  model->voice_event_active,
                  has_transcript,
                  has_response,
                  model->voice_event_is_final,
                  model->voice_event_expires_ms,
                  voice_only ? 1 : 0);
    if (phase_changed) {
      g_free (shell->last_voice_phase);
      shell->last_voice_phase = g_strdup (voice_phase);
      shell->last_voice_active = model->voice_event_active;
    }

    if (!voice_only)
      ha_layer_overlay_update_status (shell->overlay, model);
    ha_layer_overlay_update_voice (shell->overlay,
                                   profile,
                                   voice_headline,
                                   model->voice_event.detail != NULL ? model->voice_event.detail : model->voice.detail,
                                   model->voice_event_active);
    ha_layer_overlay_set_voice_turn_content (shell->overlay,
                                             model->voice_event_transcript,
                                             model->voice_event_response,
                                             model->voice_event_phase,
                                             has_transcript,
                                             model->voice_event_is_final,
                                             model->voice_event_active,
                                             model->voice_event_expires_ms);
  }
}

static void
on_status_changed (gpointer user_data)
{
  HaShellApp *shell = user_data;
  gboolean zh = ha_i18n_language_is_zh ();
  HaStatusFallbacks fallbacks = {
    .status_service = zh ? "Kukui 状态服务" : "Kukui status service",
    .service_disconnected = zh ? "服务未连接" : "Service disconnected",
    .agent_missing = zh ? "显示代理未连接" : "Display agent missing",
    .wait_docker = zh ? "等待 Docker" : "Waiting for Docker",
    .ha_wait = zh ? "等待 Home Assistant" : "Waiting for Home Assistant",
    .rest_not_connected = zh ? "REST 未连接" : "REST disconnected",
    .wait_voice = zh ? "语音待命" : "Voice ready",
    .voice_detail = "",
    .wait_environment = zh ? "环境等待同步" : "Waiting for climate",
    .environment_detail = "",
    .not_updated = "",
    .unavailable = zh ? "不可用" : "Unavailable",
    .unknown = zh ? "未知" : "Unknown",
  };
  HaStatusModel *model = NULL;

  if (shell->status_source == NULL)
    return;

  model = ha_status_model_new_from_paths (ha_status_source_model_path (shell->status_source),
                                          ha_status_source_status_path (shell->status_source),
                                          &fallbacks);
  if (model == NULL)
    return;

  g_clear_pointer (&shell->status_model, ha_status_model_free);
  shell->status_model = model;
  apply_status_model_to_shell (shell, shell->status_model, FALSE);
}

static void
on_voice_delta_received (const char *delta_json, gpointer user_data)
{
  HaShellApp *shell = user_data;

  if (shell == NULL)
    return;

  if (shell->status_model != NULL &&
      ha_status_model_apply_voice_activity_json (shell->status_model,
                                                 delta_json,
                                                 g_get_real_time () / 1000)) {
    apply_status_model_to_shell (shell, shell->status_model, TRUE);
    return;
  }

  on_status_changed (shell);
}

static void
on_sse_dashboard_changed (gpointer user_data)
{
  HaShellApp *shell = user_data;
  if (shell != NULL && shell->dashboard != NULL)
    ha_layer_dashboard_refresh (shell->dashboard);
}

static void
on_ui_card_received (const char *card_json, gpointer user_data)
{
  HaShellApp *shell = user_data;
  if (shell != NULL && shell->overlay != NULL && card_json != NULL)
    ha_layer_overlay_show_ui_card (shell->overlay, card_json);
}

static void
on_set_log_level_action (GSimpleAction *action,
                         GVariant      *parameter,
                         gpointer       user_data)
{
  const char *name;
  (void) action;
  (void) user_data;
  if (parameter == NULL)
    return;
  name = g_variant_get_string (parameter, NULL);
  if (ha_log_set_level_from_name (name)) {
    ha_log_event (G_LOG_LEVEL_INFO, "ha-shell", "log_level_changed", NULL,
                  "level=%s reason=gapplication_action", ha_log_get_level_name ());
  } else {
    ha_log_event (G_LOG_LEVEL_WARNING, "ha-shell", "log_level_invalid", NULL,
                  "requested=%s", name != NULL ? name : "");
  }
}

static gboolean
parse_animation_speed_arg (const char *raw, double *out_speed)
{
  char *end = NULL;
  double v;

  if (raw == NULL || *raw == '\0' || out_speed == NULL)
    return FALSE;
  if (g_strcmp0 (raw, "very-slow") == 0) {
    *out_speed = 0.40;
    return TRUE;
  }
  if (g_strcmp0 (raw, "slow") == 0) {
    *out_speed = 0.60;
    return TRUE;
  }
  if (g_strcmp0 (raw, "normal") == 0 || g_strcmp0 (raw, "default") == 0) {
    *out_speed = 1.00;
    return TRUE;
  }
  if (g_strcmp0 (raw, "fast") == 0) {
    *out_speed = 1.50;
    return TRUE;
  }
  if (g_strcmp0 (raw, "very-fast") == 0) {
    *out_speed = 2.00;
    return TRUE;
  }
  v = g_ascii_strtod (raw, &end);
  if (end == raw || !isfinite (v) || v <= 0.0)
    return FALSE;
  while (*end == ' ' || *end == '\t')
    end++;
  if (*end == '\0' || g_strcmp0 (end, "x") == 0 || g_strcmp0 (end, "X") == 0 ||
      g_strcmp0 (end, "×") == 0) {
    *out_speed = v;
    return TRUE;
  }
  return FALSE;
}

static void
on_set_animation_speed_action (GSimpleAction *action,
                               GVariant      *parameter,
                               gpointer       user_data)
{
  HaShellApp *shell = user_data;
  const char *raw;
  double parsed = 1.0;
  double actual;

  (void) action;
  if (shell == NULL || shell->wallpaper == NULL || parameter == NULL)
    return;
  raw = g_variant_get_string (parameter, NULL);
  if (!parse_animation_speed_arg (raw, &parsed)) {
    ha_log_event (G_LOG_LEVEL_WARNING, "ha-shell", "animation_speed_invalid", NULL,
                  "requested=%s", raw != NULL ? raw : "");
    return;
  }
  ha_wallpaper_set_animation_speed (shell->wallpaper, parsed);
  actual = ha_wallpaper_get_animation_speed (shell->wallpaper);
  ha_wallpaper_save_prefs (shell->wallpaper);
  ha_log_event (G_LOG_LEVEL_INFO, "ha-shell", "animation_speed_changed", NULL,
                "speed=%.2f raw=%s", actual, raw != NULL ? raw : "");
}

static void
on_show_overlay_action (GSimpleAction *action,
                        GVariant      *parameter,
                        gpointer       user_data)
{
  HaShellApp *shell = user_data;
  const char *name;
  (void) action;
  if (shell == NULL || shell->overlay == NULL || parameter == NULL)
    return;
  name = g_variant_get_string (parameter, NULL);
  if (name == NULL || *name == '\0' || g_strcmp0 (name, "none") == 0 || g_strcmp0 (name, "hide") == 0) {
    ha_layer_overlay_hide (shell->overlay);
    return;
  }
  note_user_activity (shell);
  if (g_strcmp0 (name, "voice") == 0) {
    ha_layer_overlay_show_mode (shell->overlay, HA_OVERLAY_MODE_VOICE);
  } else if (g_strcmp0 (name, "voice-close") == 0) {
    ha_layer_overlay_dismiss_voice_animated (shell->overlay);
  } else if (g_strcmp0 (name, "voice-listening") == 0) {
    if (ha_layer_overlay_get_mode (shell->overlay) != HA_OVERLAY_MODE_VOICE)
      ha_layer_overlay_show_mode (shell->overlay, HA_OVERLAY_MODE_VOICE);
    ha_layer_overlay_update_voice (shell->overlay,
                                   HA_VOICE_MOTION_LISTENING,
                                   "正在聆听，请说指令",
                                   "麦克风已开启，正在采集声音",
                                   TRUE);
  } else if (g_strcmp0 (name, "voice-thinking") == 0) {
    if (ha_layer_overlay_get_mode (shell->overlay) != HA_OVERLAY_MODE_VOICE)
      ha_layer_overlay_show_mode (shell->overlay, HA_OVERLAY_MODE_VOICE);
    ha_layer_overlay_update_voice (shell->overlay,
                                   HA_VOICE_MOTION_THINKING,
                                   "正在处理您的请求…",
                                   "Metro Live Tiles & 5-Dot 进度动画",
                                   TRUE);
  } else if (g_strcmp0 (name, "voice-speaking") == 0) {
    if (ha_layer_overlay_get_mode (shell->overlay) != HA_OVERLAY_MODE_VOICE)
      ha_layer_overlay_show_mode (shell->overlay, HA_OVERLAY_MODE_VOICE);
    ha_layer_overlay_update_voice (shell->overlay,
                                   HA_VOICE_MOTION_SPEAKING,
                                   "已为您打开客厅灯光并调整至舒适亮度",
                                   "语音播报中",
                                   TRUE);
  } else if (g_strcmp0 (name, "controls") == 0) {
    ha_layer_overlay_show_mode (shell->overlay, HA_OVERLAY_MODE_CONTROLS);
  } else if (g_strcmp0 (name, "layout-picker") == 0) {
    ha_layer_overlay_show_mode (shell->overlay, HA_OVERLAY_MODE_LAYOUT_PICKER);
  } else if (g_strcmp0 (name, "drawer-media") == 0) {
    ha_layer_overlay_show_drawer (shell->overlay, "media");
  } else if (g_strcmp0 (name, "drawer-apps") == 0) {
    ha_layer_overlay_show_drawer (shell->overlay, "apps");
  } else if (g_strcmp0 (name, "drawer-settings") == 0) {
    ha_layer_overlay_show_drawer (shell->overlay, "settings");
  } else if (g_strcmp0 (name, "drawer") == 0) {
    ha_layer_overlay_show_drawer (shell->overlay, "devices");
  }
}

static void
on_brightness_changed (int brightness, gpointer user_data)
{
  HaShellApp *shell = user_data;
  if (shell->overlay != NULL)
    ha_layer_overlay_sync_brightness (shell->overlay, brightness);
}

static void
on_app_activate (GApplication *gapp, gpointer user_data)
{
  HaShellApp *shell = user_data;
  GtkApplication *app = GTK_APPLICATION (gapp);

  if (shell->topbar != NULL) {
    if (shell->windowed_host != NULL)
      gtk_window_present (shell->windowed_host);
    else if (shell->dashboard != NULL)
      gtk_window_present (ha_layer_dashboard_get_window (shell->dashboard));
    return;
  }

  load_theme_and_icons ();

  {
    g_autoptr (GSimpleAction) ov_act = g_simple_action_new ("show-overlay", G_VARIANT_TYPE_STRING);
    g_signal_connect (ov_act, "activate", G_CALLBACK (on_show_overlay_action), shell);
    g_action_map_add_action (G_ACTION_MAP (app), G_ACTION (ov_act));
  }
  {
    g_autoptr (GSimpleAction) log_act = g_simple_action_new ("set-log-level", G_VARIANT_TYPE_STRING);
    g_signal_connect (log_act, "activate", G_CALLBACK (on_set_log_level_action), shell);
    g_action_map_add_action (G_ACTION_MAP (app), G_ACTION (log_act));
  }
  {
    g_autoptr (GSimpleAction) spd_act = g_simple_action_new ("set-animation-speed", G_VARIANT_TYPE_STRING);
    g_signal_connect (spd_act, "activate", G_CALLBACK (on_set_animation_speed_action), shell);
    g_action_map_add_action (G_ACTION_MAP (app), G_ACTION (spd_act));
  }

  shell->cancellable = g_cancellable_new ();
  shell->last_activity_us = g_get_monotonic_time ();

  shell->wallpaper = ha_wallpaper_new (1280, 800);
  ha_wallpaper_load_prefs (shell->wallpaper);
  shell->wp_listener_id = ha_wallpaper_add_listener (shell->wallpaper, on_wallpaper_prefs_changed, shell);

  shell->dbus_compat = ha_dbus_compat_new ();
  ha_dbus_compat_set_brightness_callback (shell->dbus_compat, on_brightness_changed, shell);
  ha_dbus_compat_set_screensaver_callback (shell->dbus_compat, on_screensaver_changed, shell);
  ha_dbus_compat_start (shell->dbus_compat);

  shell->topbar = ha_layer_topbar_new (app, shell->windowed, on_open_controls, on_open_voice, on_open_settings, shell);
  shell->dashboard = ha_layer_dashboard_new (app,
                                             shell->windowed,
                                             shell->wallpaper,
                                             on_open_controls,
                                             on_open_apps,
                                             on_open_voice,
                                             on_open_settings,
                                             on_open_standby,
                                             on_open_wallpaper,
                                             on_dashboard_summary,
                                             shell);
  shell->overlay = ha_layer_overlay_new (app, shell->windowed, shell->dbus_compat, shell->wallpaper);
  shell->toplevels = ha_toplevel_manager_new (on_toplevels_changed, shell);
  ha_toplevel_manager_start_gdk (shell->toplevels, gdk_display_get_default ());
  ha_layer_topbar_set_home_callback (shell->topbar, on_home_clicked, shell);
  ha_layer_topbar_set_layout_callback (shell->topbar, on_open_layout_picker, shell);
  ha_layer_topbar_update_running_apps (shell->topbar, ha_toplevel_manager_get_count (shell->toplevels));
  ha_layer_overlay_set_toplevel_manager (shell->overlay, shell->toplevels);
  ha_layer_overlay_set_refresh_callback (shell->overlay, on_overlay_refresh_dashboard, shell);
  ha_layer_dashboard_set_device_callback (shell->dashboard, on_open_device_detail, shell);
  ha_layer_dashboard_set_activity_callback (shell->dashboard, note_user_activity, shell);
  ha_layer_dashboard_set_layout_picker_callback (shell->dashboard, on_open_layout_picker, shell);
  ha_layer_dashboard_set_surface_tone_callback (shell->dashboard, sync_surface_tone, shell);
  ha_layer_dashboard_set_drawer_callback (shell->dashboard, on_open_drawer, shell);
  ha_layer_dashboard_set_model_callback (shell->dashboard, on_dashboard_model_changed, shell);
  ha_layer_dashboard_set_motion_callback (shell->dashboard, on_dashboard_motion_active, shell);
  ha_layer_overlay_set_perf_callback (shell->overlay, on_perf_hud_toggled, shell);
  ha_layer_overlay_set_reduced_motion (shell->overlay,
                                       ha_wallpaper_get_reduced_motion (shell->wallpaper));
  ha_layer_overlay_set_animation_speed (shell->overlay,
                                        ha_wallpaper_get_animation_speed (shell->wallpaper));
  ha_layer_dashboard_set_animation_speed (shell->dashboard,
                                          ha_wallpaper_get_animation_speed (shell->wallpaper));
  ha_layer_overlay_set_motion_callback (shell->overlay, on_dashboard_motion_active, shell);
  on_dashboard_model_changed (ha_layer_dashboard_get_model_root (shell->dashboard), shell);
  sync_surface_tone (shell);
  ha_layer_overlay_update_standby_info (shell->overlay,
                                        shell->weather_summary,
                                        shell->room_summary,
                                        shell->ha_live);

  if (shell->windowed) {
    GtkWidget *root_overlay = gtk_overlay_new ();
    GtkWidget *bar = gtk_window_get_child (ha_layer_topbar_get_window (shell->topbar));
    GtkWidget *dash_root = ha_layer_dashboard_get_root_widget (shell->dashboard);

    g_object_ref (bar);
    gtk_window_set_child (ha_layer_topbar_get_window (shell->topbar), NULL);
    gtk_widget_set_valign (bar, GTK_ALIGN_START);

    gtk_overlay_set_child (GTK_OVERLAY (root_overlay), dash_root);
    gtk_overlay_add_overlay (GTK_OVERLAY (root_overlay), bar);
    g_object_unref (bar);
    gtk_overlay_add_overlay (GTK_OVERLAY (root_overlay), ha_layer_overlay_get_sheet_widget (shell->overlay));

    shell->windowed_host = GTK_WINDOW (gtk_application_window_new (app));
    gtk_window_set_title (shell->windowed_host, "HA Shell 0.4");
    gtk_window_set_default_size (shell->windowed_host, 1280, 800);
    gtk_widget_add_css_class (GTK_WIDGET (shell->windowed_host), "ha-shell-root");
    gtk_window_set_child (shell->windowed_host, root_overlay);
    attach_power_key_controller (GTK_WIDGET (shell->windowed_host), shell);
    gtk_window_present (shell->windowed_host);
  } else {
    attach_power_key_controller (GTK_WIDGET (ha_layer_dashboard_get_window (shell->dashboard)), shell);
    attach_power_key_controller (ha_layer_overlay_get_sheet_widget (shell->overlay), shell);
  }

  shell->perf = ha_perf_monitor_new (
    shell->windowed && shell->windowed_host != NULL
      ? GTK_WIDGET (shell->windowed_host)
      : GTK_WIDGET (ha_layer_dashboard_get_window (shell->dashboard)));
  gtk_overlay_add_overlay (GTK_OVERLAY (ha_layer_dashboard_get_root_widget (shell->dashboard)),
                           ha_perf_monitor_get_hud_widget (shell->perf));
  ha_layer_overlay_sync_perf_hud (shell->overlay, ha_perf_monitor_get_hud_visible (shell->perf));

  shell->power_key = ha_power_key_new (450, on_power_key_event, shell);
  if (g_strcmp0 (g_getenv ("HA_SHELL_OWN_POWER_EVDEV"), "1") == 0)
    ha_power_key_start_evdev (shell->power_key);

  shell->status_source = ha_status_source_new (on_status_changed, shell);
  ha_status_source_set_voice_delta_callback (shell->status_source, on_voice_delta_received, shell);
  ha_status_source_set_dashboard_callback (shell->status_source, on_sse_dashboard_changed, shell);
  ha_status_source_set_ui_card_callback (shell->status_source, on_ui_card_received, shell);
  on_status_changed (shell);

  shell->last_presence_zone = HA_PRESENCE_ZONE_UNKNOWN;
  shell->presence_source = ha_presence_source_new (on_presence_changed, shell);
  {
    const HaPresenceSnapshot *snap = ha_presence_source_get_snapshot (shell->presence_source);
    if (snap != NULL && snap->valid)
      on_presence_changed (snap, shell);
  }

  update_clock_tick (shell);
  update_sys_tick (shell);
  sync_photo_rotate_timer (shell);
  shell->clock_source_id = g_timeout_add_seconds (1, update_clock_tick, shell);
  shell->sys_source_id = g_timeout_add_seconds (20, update_sys_tick, shell);
  shell->idle_check_id = g_timeout_add_seconds (10, on_idle_check_tick, shell);
  shell->usr1_source_id = g_unix_signal_add (SIGUSR1, on_sigusr1_step_face, shell);
  shell->usr2_source_id = g_unix_signal_add (SIGUSR2, on_sigusr2_toggle_edit_mode, shell);
}

HaShellApp *
ha_shell_app_new (gboolean windowed)
{
  HaShellApp *shell = g_new0 (HaShellApp, 1);
  shell->windowed = windowed;
  shell->app = adw_application_new ("io.github.tinnci.HaShell", G_APPLICATION_DEFAULT_FLAGS);
  g_signal_connect (shell->app, "activate", G_CALLBACK (on_app_activate), shell);
  return shell;
}

int
ha_shell_app_run (HaShellApp *shell, int argc, char **argv)
{
  g_return_val_if_fail (shell != NULL, 1);
  return g_application_run (G_APPLICATION (shell->app), argc, argv);
}

void
ha_shell_app_free (HaShellApp *shell)
{
  if (shell == NULL)
    return;

  g_clear_handle_id (&shell->clock_source_id, g_source_remove);
  g_clear_handle_id (&shell->sys_source_id, g_source_remove);
  g_clear_handle_id (&shell->rotate_source_id, g_source_remove);
  g_clear_handle_id (&shell->idle_check_id, g_source_remove);
  g_clear_handle_id (&shell->dusk_check_id, g_source_remove);
  g_clear_handle_id (&shell->usr1_source_id, g_source_remove);
  g_clear_handle_id (&shell->usr2_source_id, g_source_remove);
  if (shell->wallpaper != NULL && shell->wp_listener_id != 0)
    ha_wallpaper_remove_listener (shell->wallpaper, shell->wp_listener_id);
  g_clear_pointer (&shell->power_key, ha_power_key_free);
  g_clear_pointer (&shell->toplevels, ha_toplevel_manager_free);
  if (shell->cancellable != NULL)
    g_cancellable_cancel (shell->cancellable);
  g_clear_object (&shell->cancellable);
  g_clear_pointer (&shell->presence_source, ha_presence_source_free);
  g_clear_pointer (&shell->status_source, ha_status_source_free);
  g_clear_pointer (&shell->status_model, ha_status_model_free);
  g_clear_pointer (&shell->perf, ha_perf_monitor_free);
  g_clear_pointer (&shell->overlay, ha_layer_overlay_free);
  g_clear_pointer (&shell->dashboard, ha_layer_dashboard_free);
  g_clear_pointer (&shell->topbar, ha_layer_topbar_free);
  g_clear_pointer (&shell->dbus_compat, ha_dbus_compat_free);
  g_clear_pointer (&shell->wallpaper, ha_wallpaper_free);
  if (shell->windowed_host != NULL)
    gtk_window_destroy (shell->windowed_host);
  g_clear_object (&shell->app);
  g_free (shell->last_voice_phase);
  g_free (shell->weather_summary);
  g_free (shell->ha_summary);
  g_free (shell->room_summary);
  g_free (shell);
}
