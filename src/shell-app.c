#include "shell-app.h"

#include "dbus-compat.h"
#include "ha-i18n.h"
#include "ha-lockscreen-clock.h"
#include "ha-status-model.h"
#include "ha-status-source.h"
#include "ha-voice-activity.h"
#include "layer-dashboard.h"
#include "layer-overlay.h"
#include "layer-topbar.h"
#include "wallpaper.h"

#ifndef HA_SHELL_DATADIR
#define HA_SHELL_DATADIR "/usr/share/ha-shell"
#endif

struct _HaShellApp {
  AdwApplication *app;
  GtkWindow *windowed_host;
  HaWallpaper *wallpaper;
  HaDbusCompat *dbus_compat;
  HaStatusSource *status_source;
  HaLayerTopbar *topbar;
  HaLayerDashboard *dashboard;
  HaLayerOverlay *overlay;
  guint clock_source_id;
  gboolean windowed;
  gboolean ha_live;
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
    if (shell->overlay != NULL)
      ha_layer_overlay_update_clock (shell->overlay, time_text, date_text);
  }
  return G_SOURCE_CONTINUE;
}

static void
on_open_controls (gpointer user_data)
{
  HaShellApp *shell = user_data;
  if (ha_layer_overlay_get_mode (shell->overlay) == HA_OVERLAY_MODE_CONTROLS)
    ha_layer_overlay_hide (shell->overlay);
  else
    ha_layer_overlay_show_mode (shell->overlay, HA_OVERLAY_MODE_CONTROLS);
}

static void
on_open_apps (gpointer user_data)
{
  HaShellApp *shell = user_data;
  if (ha_layer_overlay_get_mode (shell->overlay) == HA_OVERLAY_MODE_APPS)
    ha_layer_overlay_hide (shell->overlay);
  else
    ha_layer_overlay_show_mode (shell->overlay, HA_OVERLAY_MODE_APPS);
}

static void
on_open_voice (gpointer user_data)
{
  HaShellApp *shell = user_data;
  if (ha_layer_overlay_get_mode (shell->overlay) == HA_OVERLAY_MODE_VOICE)
    ha_layer_overlay_hide (shell->overlay);
  else
    ha_layer_overlay_show_mode (shell->overlay, HA_OVERLAY_MODE_VOICE);
}

static void
on_open_settings (gpointer user_data)
{
  HaShellApp *shell = user_data;
  if (ha_layer_overlay_get_mode (shell->overlay) == HA_OVERLAY_MODE_SETTINGS)
    ha_layer_overlay_hide (shell->overlay);
  else
    ha_layer_overlay_show_mode (shell->overlay, HA_OVERLAY_MODE_SETTINGS);
}

static void
on_open_wallpaper (gpointer user_data)
{
  HaShellApp *shell = user_data;
  ha_layer_overlay_show_settings_page (shell->overlay, "wallpaper");
}

static void
on_open_standby (gpointer user_data)
{
  HaShellApp *shell = user_data;
  ha_dbus_compat_set_screensaver_active (shell->dbus_compat, TRUE);
}

static void
on_screensaver_changed (gboolean active, gpointer user_data)
{
  HaShellApp *shell = user_data;
  if (shell->overlay == NULL)
    return;
  if (active) {
    ha_layer_overlay_show_mode (shell->overlay, HA_OVERLAY_MODE_STANDBY);
  } else if (ha_layer_overlay_get_mode (shell->overlay) == HA_OVERLAY_MODE_STANDBY) {
    ha_layer_overlay_hide (shell->overlay);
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
  if (shell->overlay != NULL)
    ha_layer_overlay_update_standby_info (shell->overlay, weather_summary, room_summary, ha_live);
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
  g_autoptr (HaStatusModel) model = NULL;
  HaVoiceMotionProfile profile;

  if (shell->status_source == NULL)
    return;

  model = ha_status_model_new_from_paths (ha_status_source_model_path (shell->status_source),
                                          ha_status_source_status_path (shell->status_source),
                                          &fallbacks);
  if (model == NULL)
    return;

  profile = ha_voice_activity_motion_profile_for_model (model);

  if (shell->topbar != NULL) {
    ha_layer_topbar_update_status (shell->topbar,
                                   shell->ha_live,
                                   shell->weather_summary,
                                   shell->ha_summary,
                                   model->voice.summary,
                                   model->voice_event_active);
  }

  if (shell->dashboard != NULL)
    ha_layer_dashboard_update_diagnostics (shell->dashboard, model);

  if (shell->overlay != NULL) {
    ha_layer_overlay_update_status (shell->overlay, model);
    ha_layer_overlay_update_voice (shell->overlay,
                                   profile,
                                   model->voice_event.summary != NULL ? model->voice_event.summary : model->voice.summary,
                                   model->voice_event.detail != NULL ? model->voice_event.detail : model->voice.detail,
                                   model->voice_event_active);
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
    else
      gtk_window_present (ha_layer_topbar_get_window (shell->topbar));
    return;
  }

  load_theme_and_icons ();

  shell->wallpaper = ha_wallpaper_new (1280, 800);
  ha_wallpaper_load_prefs (shell->wallpaper);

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
    gtk_window_set_title (shell->windowed_host, "HA Shell 0.2 Preview");
    gtk_window_set_default_size (shell->windowed_host, 1280, 800);
    gtk_widget_add_css_class (GTK_WIDGET (shell->windowed_host), "ha-shell-root");
    gtk_window_set_child (shell->windowed_host, root_overlay);
    gtk_window_present (shell->windowed_host);
  }

  shell->status_source = ha_status_source_new (on_status_changed, shell);
  on_status_changed (shell);

  update_clock_tick (shell);
  shell->clock_source_id = g_timeout_add_seconds (1, update_clock_tick, shell);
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
  g_clear_pointer (&shell->status_source, ha_status_source_free);
  g_clear_pointer (&shell->overlay, ha_layer_overlay_free);
  g_clear_pointer (&shell->dashboard, ha_layer_dashboard_free);
  g_clear_pointer (&shell->topbar, ha_layer_topbar_free);
  g_clear_pointer (&shell->dbus_compat, ha_dbus_compat_free);
  g_clear_pointer (&shell->wallpaper, ha_wallpaper_free);
  if (shell->windowed_host != NULL)
    gtk_window_destroy (shell->windowed_host);
  g_clear_object (&shell->app);
  g_free (shell->weather_summary);
  g_free (shell->ha_summary);
  g_free (shell->room_summary);
  g_free (shell);
}
