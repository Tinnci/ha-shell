#include "layer-overlay.h"

#include "ha-agent-client.h"
#include "ha-dashboard-model.h"
#include "ha-i18n.h"
#include "settings-view.h"

#include <gtk4-layer-shell.h>

struct _HaLayerOverlay {
  GtkWindow *window;
  GtkWidget *backdrop;
  GtkWidget *sheet_box;
  GtkStack *mode_stack;
  GtkStack *sheet_stack;

  GtkScale *brightness_scale;
  GtkLabel *brightness_value;
  GtkDrawingArea *voice_canvas;
  GtkLabel *voice_summary;
  GtkLabel *voice_detail;
  GtkFlowBox *apps_grid;

  /* Device detail sheet */
  GtkImage *device_icon;
  GtkLabel *device_title;
  GtkLabel *device_kind;
  GtkLabel *device_value;
  GtkLabel *device_detail;
  GtkWidget *device_actions_box;
  HaOverlayActionCallback on_refresh;
  gpointer refresh_user_data;

  /* Standby Clock Face */
  GtkWidget *standby_bg;
  GtkWidget *standby_layout;
  GtkLabel *standby_clock;
  GtkLabel *standby_date;
  GtkLabel *standby_weather;
  GtkLabel *standby_room;
  GtkWidget *standby_dot;
  GtkLabel *standby_hint;

  HaSettingsView *settings_view;
  HaDbusCompat *dbus_compat;
  HaWallpaper *wallpaper;
  GCancellable *cancellable;
  HaOverlayMode mode;
  HaVoiceMotionProfile voice_profile;
  guint voice_redraw_id;
  guint wp_listener_id;
  gboolean updating_slider;
  gboolean windowed;
};

static void
on_voice_draw (GtkDrawingArea *area,
               cairo_t        *cr,
               int             width,
               int             height,
               gpointer        user_data)
{
  HaLayerOverlay *overlay = user_data;
  (void) area;
  ha_voice_motion_render (cr, width, height, overlay->voice_profile, g_get_monotonic_time ());
}

static gboolean
on_voice_tick (gpointer user_data)
{
  HaLayerOverlay *overlay = user_data;
  if (overlay->mode != HA_OVERLAY_MODE_VOICE ||
      !ha_voice_motion_profile_animates (overlay->voice_profile)) {
    overlay->voice_redraw_id = 0;
    return G_SOURCE_REMOVE;
  }
  gtk_widget_queue_draw (GTK_WIDGET (overlay->voice_canvas));
  return G_SOURCE_CONTINUE;
}

static void
sync_voice_timer (HaLayerOverlay *overlay)
{
  gboolean should_run = overlay->mode == HA_OVERLAY_MODE_VOICE &&
                        ha_voice_motion_profile_animates (overlay->voice_profile);
  if (should_run) {
    if (overlay->voice_redraw_id == 0)
      overlay->voice_redraw_id = g_timeout_add (HA_VOICE_MOTION_REDRAW_MS, on_voice_tick, overlay);
  } else {
    g_clear_handle_id (&overlay->voice_redraw_id, g_source_remove);
  }
}

static void
on_standby_bg_draw (GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer user_data)
{
  HaLayerOverlay *overlay = user_data;
  cairo_surface_t *surf;
  HaStandbyStyle style = HA_STANDBY_STYLE_MINIMAL;
  (void) area;

  if (w < 4 || h < 4)
    return;

  if (overlay->wallpaper != NULL) {
    style = ha_wallpaper_get_standby_style (overlay->wallpaper);
    surf = style == HA_STANDBY_STYLE_PHOTO_FRAME
      ? ha_wallpaper_get_base_surface (overlay->wallpaper)
      : ha_wallpaper_get_glass_surface (overlay->wallpaper);
    if (surf != NULL) {
      int sw = cairo_image_surface_get_width (surf);
      int sh = cairo_image_surface_get_height (surf);
      cairo_save (cr);
      cairo_scale (cr, (double) w / (double) sw, (double) h / (double) sh);
      cairo_set_source_surface (cr, surf, 0, 0);
      cairo_pattern_set_filter (cairo_get_source (cr), CAIRO_FILTER_BILINEAR);
      cairo_paint (cr);
      cairo_restore (cr);
    }
  }

  cairo_set_source_rgba (cr, 0.02, 0.04, 0.08, style == HA_STANDBY_STYLE_PHOTO_FRAME ? 0.34 : 0.68);
  cairo_paint (cr);
}

static void
apply_standby_style_classes (HaLayerOverlay *overlay)
{
  HaStandbyStyle st = overlay->wallpaper != NULL
    ? ha_wallpaper_get_standby_style (overlay->wallpaper)
    : HA_STANDBY_STYLE_MINIMAL;

  gtk_widget_remove_css_class (overlay->standby_layout, "standby-minimal");
  gtk_widget_remove_css_class (overlay->standby_layout, "standby-editorial");
  gtk_widget_remove_css_class (overlay->standby_layout, "standby-photo-frame");

  if (st == HA_STANDBY_STYLE_EDITORIAL) {
    gtk_widget_add_css_class (overlay->standby_layout, "standby-editorial");
    gtk_widget_set_halign (overlay->standby_layout, GTK_ALIGN_START);
    gtk_widget_set_valign (overlay->standby_layout, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start (overlay->standby_layout, 72);
  } else if (st == HA_STANDBY_STYLE_PHOTO_FRAME) {
    gtk_widget_add_css_class (overlay->standby_layout, "standby-photo-frame");
    gtk_widget_set_halign (overlay->standby_layout, GTK_ALIGN_START);
    gtk_widget_set_valign (overlay->standby_layout, GTK_ALIGN_END);
    gtk_widget_set_margin_start (overlay->standby_layout, 56);
    gtk_widget_set_margin_bottom (overlay->standby_layout, 48);
  } else {
    gtk_widget_add_css_class (overlay->standby_layout, "standby-minimal");
    gtk_widget_set_halign (overlay->standby_layout, GTK_ALIGN_CENTER);
    gtk_widget_set_valign (overlay->standby_layout, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start (overlay->standby_layout, 0);
    gtk_widget_set_margin_bottom (overlay->standby_layout, 0);
  }
}

static void
on_wp_changed (HaWallpaper *wp, gpointer user_data)
{
  HaLayerOverlay *overlay = user_data;
  (void) wp;
  apply_standby_style_classes (overlay);
  if (GTK_IS_WIDGET (overlay->standby_bg))
    gtk_widget_queue_draw (overlay->standby_bg);
}

static void
on_standby_tap_wake (GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
  HaLayerOverlay *overlay = user_data;
  (void) gesture;
  (void) n_press;
  (void) x;
  (void) y;
  if (overlay->dbus_compat != NULL)
    ha_dbus_compat_set_screensaver_active (overlay->dbus_compat, FALSE);
  ha_layer_overlay_hide (overlay);
}

static void
on_close_clicked (GtkButton *button, HaLayerOverlay *overlay)
{
  (void) button;
  ha_layer_overlay_hide (overlay);
}

static void
on_agent_done (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (GError) error = NULL;
  (void) user_data;
  if (!ha_agent_client_post_path_finish (source, result, &error) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
    g_warning ("ha-shell overlay agent request failed: %s", error->message);
  }
}

static void
on_endpoint_clicked (GtkButton *button, HaLayerOverlay *overlay)
{
  const char *endpoint = g_object_get_data (G_OBJECT (button), "ha-endpoint");
  if (endpoint == NULL)
    return;
  ha_agent_client_post_path_async (G_OBJECT (button), endpoint, overlay->cancellable, on_agent_done, NULL);
}

static void
on_sleep_clicked (GtkButton *button, HaLayerOverlay *overlay)
{
  (void) button;
  if (overlay->dbus_compat != NULL)
    ha_dbus_compat_lock (overlay->dbus_compat);
  ha_agent_client_post_path_async (G_OBJECT (overlay->window),
                                   "/display/off",
                                   overlay->cancellable,
                                   on_agent_done,
                                   NULL);
  ha_layer_overlay_show_mode (overlay, HA_OVERLAY_MODE_STANDBY);
}

static void
on_brightness_changed (GtkRange *range, HaLayerOverlay *overlay)
{
  int val;
  g_autofree char *label = NULL;

  if (overlay->updating_slider)
    return;

  val = (int) gtk_range_get_value (range);
  label = g_strdup_printf ("%d%%", val);
  gtk_label_set_text (overlay->brightness_value, label);
  if (overlay->dbus_compat != NULL)
    ha_dbus_compat_set_brightness (overlay->dbus_compat, val);
}

static void
on_app_launch_clicked (GtkButton *button, HaLayerOverlay *overlay)
{
  GAppInfo *info = g_object_get_data (G_OBJECT (button), "ha-app-info");
  g_autoptr (GError) error = NULL;
  if (info != NULL) {
    if (!g_app_info_launch (info, NULL, NULL, &error) && error != NULL)
      g_warning ("Failed to launch %s: %s", g_app_info_get_display_name (info), error->message);
  }
  ha_layer_overlay_hide (overlay);
}

static void
populate_apps_grid (HaLayerOverlay *overlay)
{
  GList *apps;
  int added = 0;

  gtk_flow_box_remove_all (overlay->apps_grid);
  apps = g_app_info_get_all ();
  for (GList *l = apps; l != NULL && added < 18; l = l->next) {
    GAppInfo *info = G_APP_INFO (l->data);
    GtkWidget *btn, *box, *img, *lbl;
    GIcon *icon;

    if (!g_app_info_should_show (info))
      continue;

    btn = gtk_button_new ();
    gtk_widget_add_css_class (btn, "ha-app-tile");
    box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_halign (box, GTK_ALIGN_CENTER);

    icon = g_app_info_get_icon (info);
    img = icon != NULL ? gtk_image_new_from_gicon (icon)
                       : gtk_image_new_from_icon_name ("application-x-executable-symbolic");
    gtk_image_set_pixel_size (GTK_IMAGE (img), 36);

    lbl = gtk_label_new (g_app_info_get_display_name (info));
    gtk_label_set_ellipsize (GTK_LABEL (lbl), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars (GTK_LABEL (lbl), 14);

    gtk_box_append (GTK_BOX (box), img);
    gtk_box_append (GTK_BOX (box), lbl);
    gtk_button_set_child (GTK_BUTTON (btn), box);
    g_object_set_data_full (G_OBJECT (btn), "ha-app-info", g_object_ref (info), g_object_unref);
    g_signal_connect (btn, "clicked", G_CALLBACK (on_app_launch_clicked), overlay);
    gtk_flow_box_append (overlay->apps_grid, btn);
    added++;
  }
  g_list_free_full (apps, g_object_unref);
}

static GtkWidget *
make_cc_action_btn (const char     *label,
                    const char     *endpoint,
                    HaLayerOverlay *overlay)
{
  GtkWidget *btn = gtk_button_new_with_label (label);
  gtk_widget_add_css_class (btn, "bento-action-btn");
  gtk_widget_set_hexpand (btn, TRUE);
  g_object_set_data_full (G_OBJECT (btn), "ha-endpoint", g_strdup (endpoint), g_free);
  g_signal_connect (btn, "clicked", G_CALLBACK (on_endpoint_clicked), overlay);
  return btn;
}

static void
on_cc_standby_clicked (GtkButton *btn, HaLayerOverlay *overlay)
{
  (void) btn;
  ha_layer_overlay_show_mode (overlay, HA_OVERLAY_MODE_STANDBY);
}

static void
on_cc_settings_clicked (GtkButton *btn, HaLayerOverlay *overlay)
{
  (void) btn;
  ha_layer_overlay_show_mode (overlay, HA_OVERLAY_MODE_SETTINGS);
}

static GtkWidget *
build_controls_page (HaLayerOverlay *overlay)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);
  GtkWidget *hdr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *title = gtk_label_new (zh ? "控制中心" : "Control Center");
  GtkWidget *close_btn = gtk_button_new_from_icon_name ("window-close-symbolic");
  GtkWidget *bright_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *row1 = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *row2 = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *row3 = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *standby_btn, *sleep_btn, *set_btn;

  gtk_widget_add_css_class (title, "ha-overlay-title");
  gtk_widget_set_hexpand (title, TRUE);
  gtk_label_set_xalign (GTK_LABEL (title), 0.0f);
  gtk_widget_add_css_class (close_btn, "ha-pill-button");
  g_signal_connect (close_btn, "clicked", G_CALLBACK (on_close_clicked), overlay);
  gtk_box_append (GTK_BOX (hdr), title);
  gtk_box_append (GTK_BOX (hdr), close_btn);

  overlay->brightness_scale = GTK_SCALE (gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, 5, 100, 1));
  gtk_widget_set_hexpand (GTK_WIDGET (overlay->brightness_scale), TRUE);
  overlay->brightness_value = GTK_LABEL (gtk_label_new ("75%"));
  gtk_range_set_value (GTK_RANGE (overlay->brightness_scale),
                       overlay->dbus_compat != NULL ? ha_dbus_compat_get_brightness (overlay->dbus_compat) : 75);
  g_signal_connect (overlay->brightness_scale, "value-changed", G_CALLBACK (on_brightness_changed), overlay);

  gtk_box_append (GTK_BOX (bright_row), gtk_label_new (zh ? "亮度" : "Brightness"));
  gtk_box_append (GTK_BOX (bright_row), GTK_WIDGET (overlay->brightness_scale));
  gtk_box_append (GTK_BOX (bright_row), GTK_WIDGET (overlay->brightness_value));

  gtk_box_set_homogeneous (GTK_BOX (row1), TRUE);
  gtk_box_append (GTK_BOX (row1), make_cc_action_btn (zh ? "静音 / 取消" : "Audio Mute", "/voice/audio/mute/toggle", overlay));
  gtk_box_append (GTK_BOX (row1), make_cc_action_btn (zh ? "夜间模式" : "Night Mode", "/voice/audio/night/toggle", overlay));

  gtk_box_set_homogeneous (GTK_BOX (row2), TRUE);
  gtk_box_append (GTK_BOX (row2), make_cc_action_btn (zh ? "减小音量" : "Volume -", "/voice/audio/volume/down", overlay));
  gtk_box_append (GTK_BOX (row2), make_cc_action_btn (zh ? "增大音量" : "Volume +", "/voice/audio/volume/up", overlay));

  gtk_box_set_homogeneous (GTK_BOX (row3), TRUE);
  standby_btn = gtk_button_new_with_label (zh ? "待机表盘" : "Standby Clock");
  sleep_btn = gtk_button_new_with_label (zh ? "息屏待机" : "Sleep Display");
  set_btn = gtk_button_new_with_label (zh ? "完整设置…" : "Settings…");
  gtk_widget_add_css_class (standby_btn, "ha-pill-button");
  gtk_widget_add_css_class (sleep_btn, "ha-pill-button");
  gtk_widget_add_css_class (set_btn, "ha-pill-button");
  g_signal_connect (standby_btn, "clicked", G_CALLBACK (on_cc_standby_clicked), overlay);
  g_signal_connect (sleep_btn, "clicked", G_CALLBACK (on_sleep_clicked), overlay);
  g_signal_connect (set_btn, "clicked", G_CALLBACK (on_cc_settings_clicked), overlay);
  gtk_box_append (GTK_BOX (row3), standby_btn);
  gtk_box_append (GTK_BOX (row3), sleep_btn);
  gtk_box_append (GTK_BOX (row3), set_btn);

  gtk_box_append (GTK_BOX (box), hdr);
  gtk_box_append (GTK_BOX (box), bright_row);
  gtk_box_append (GTK_BOX (box), row1);
  gtk_box_append (GTK_BOX (box), row2);
  gtk_box_append (GTK_BOX (box), row3);
  return box;
}

static GtkWidget *
build_voice_page (HaLayerOverlay *overlay)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  GtkWidget *hdr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *title = gtk_label_new (zh ? "语音助手" : "Voice Assistant");
  GtkWidget *close_btn = gtk_button_new_from_icon_name ("window-close-symbolic");

  gtk_widget_add_css_class (title, "ha-overlay-title");
  gtk_widget_set_hexpand (title, TRUE);
  gtk_label_set_xalign (GTK_LABEL (title), 0.0f);
  gtk_widget_add_css_class (close_btn, "ha-pill-button");
  g_signal_connect (close_btn, "clicked", G_CALLBACK (on_close_clicked), overlay);
  gtk_box_append (GTK_BOX (hdr), title);
  gtk_box_append (GTK_BOX (hdr), close_btn);

  overlay->voice_canvas = GTK_DRAWING_AREA (gtk_drawing_area_new ());
  gtk_drawing_area_set_content_height (overlay->voice_canvas, HA_VOICE_MOTION_SURFACE_HEIGHT);
  gtk_drawing_area_set_draw_func (overlay->voice_canvas, on_voice_draw, overlay, NULL);

  overlay->voice_summary = GTK_LABEL (gtk_label_new (zh ? "语音待命" : "Voice ready"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->voice_summary), "bento-card-head");
  overlay->voice_detail = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->voice_detail), "bento-card-meta");

  gtk_box_append (GTK_BOX (box), hdr);
  gtk_box_append (GTK_BOX (box), GTK_WIDGET (overlay->voice_canvas));
  gtk_box_append (GTK_BOX (box), GTK_WIDGET (overlay->voice_summary));
  gtk_box_append (GTK_BOX (box), GTK_WIDGET (overlay->voice_detail));
  return box;
}

static GtkWidget *
build_apps_page (HaLayerOverlay *overlay)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  GtkWidget *hdr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *title = gtk_label_new (zh ? "应用启动器" : "Applications");
  GtkWidget *close_btn = gtk_button_new_from_icon_name ("window-close-symbolic");
  GtkWidget *scroll = gtk_scrolled_window_new ();

  gtk_widget_add_css_class (title, "ha-overlay-title");
  gtk_widget_set_hexpand (title, TRUE);
  gtk_label_set_xalign (GTK_LABEL (title), 0.0f);
  gtk_widget_add_css_class (close_btn, "ha-pill-button");
  g_signal_connect (close_btn, "clicked", G_CALLBACK (on_close_clicked), overlay);
  gtk_box_append (GTK_BOX (hdr), title);
  gtk_box_append (GTK_BOX (hdr), close_btn);

  overlay->apps_grid = GTK_FLOW_BOX (gtk_flow_box_new ());
  gtk_flow_box_set_selection_mode (overlay->apps_grid, GTK_SELECTION_NONE);
  gtk_flow_box_set_min_children_per_line (overlay->apps_grid, 3);
  gtk_flow_box_set_max_children_per_line (overlay->apps_grid, 4);
  gtk_flow_box_set_column_spacing (overlay->apps_grid, 10);
  gtk_flow_box_set_row_spacing (overlay->apps_grid, 10);

  gtk_widget_set_size_request (scroll, 540, 340);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), GTK_WIDGET (overlay->apps_grid));

  gtk_box_append (GTK_BOX (box), hdr);
  gtk_box_append (GTK_BOX (box), scroll);
  return box;
}

static void
on_device_action_done (GObject *source, GAsyncResult *result, gpointer user_data)
{
  HaLayerOverlay *overlay = user_data;
  g_autoptr (GError) error = NULL;
  if (!ha_agent_client_post_path_finish (source, result, &error) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
    g_warning ("ha-shell device sheet action failed: %s", error->message);
    return;
  }
  if (overlay != NULL && overlay->on_refresh != NULL)
    overlay->on_refresh (overlay->refresh_user_data);
}

static void
on_device_action_clicked (GtkButton *button, HaLayerOverlay *overlay)
{
  const char *payload = g_object_get_data (G_OBJECT (button), "ha-action-payload");
  if (payload == NULL)
    return;
  ha_agent_client_post_json_async (G_OBJECT (button),
                                   "/dashboard/action",
                                   payload,
                                   overlay->cancellable,
                                   on_device_action_done,
                                   overlay);
}

static GtkWidget *
build_device_page (HaLayerOverlay *overlay)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 16);
  GtkWidget *hdr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *title_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *close_btn = gtk_button_new_from_icon_name ("window-close-symbolic");
  GtkWidget *hero = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);

  overlay->device_icon = GTK_IMAGE (gtk_image_new_from_icon_name ("kukui-sensor-symbolic"));
  gtk_image_set_pixel_size (overlay->device_icon, 28);
  gtk_widget_add_css_class (GTK_WIDGET (overlay->device_icon), "ha-device-sheet-icon");
  overlay->device_title = GTK_LABEL (gtk_label_new (zh ? "设备详情" : "Device"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->device_title), "ha-overlay-title");
  gtk_label_set_xalign (overlay->device_title, 0.0f);
  overlay->device_kind = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->device_kind), "bento-card-caption");
  gtk_label_set_xalign (overlay->device_kind, 0.0f);

  gtk_widget_set_hexpand (title_box, TRUE);
  gtk_box_append (GTK_BOX (title_box), GTK_WIDGET (overlay->device_icon));
  gtk_box_append (GTK_BOX (title_box), GTK_WIDGET (overlay->device_title));

  gtk_widget_add_css_class (close_btn, "ha-pill-button");
  g_signal_connect (close_btn, "clicked", G_CALLBACK (on_close_clicked), overlay);
  gtk_box_append (GTK_BOX (hdr), title_box);
  gtk_box_append (GTK_BOX (hdr), GTK_WIDGET (overlay->device_kind));
  gtk_box_append (GTK_BOX (hdr), close_btn);

  overlay->device_value = GTK_LABEL (gtk_label_new ("--"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->device_value), "ha-device-sheet-value");
  gtk_label_set_xalign (overlay->device_value, 0.0f);
  overlay->device_detail = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->device_detail), "bento-card-meta");
  gtk_label_set_xalign (overlay->device_detail, 0.0f);
  gtk_label_set_wrap (overlay->device_detail, TRUE);
  gtk_box_append (GTK_BOX (hero), GTK_WIDGET (overlay->device_value));
  gtk_box_append (GTK_BOX (hero), GTK_WIDGET (overlay->device_detail));

  overlay->device_actions_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);

  gtk_box_append (GTK_BOX (box), hdr);
  gtk_box_append (GTK_BOX (box), hero);
  gtk_box_append (GTK_BOX (box), overlay->device_actions_box);
  return box;
}

static GtkWidget *
build_standby_mode (HaLayerOverlay *overlay)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *root = gtk_overlay_new ();
  GtkWidget *info_pill = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkGesture *tap = gtk_gesture_click_new ();

  overlay->standby_bg = gtk_drawing_area_new ();
  gtk_widget_set_hexpand (overlay->standby_bg, TRUE);
  gtk_widget_set_vexpand (overlay->standby_bg, TRUE);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (overlay->standby_bg), on_standby_bg_draw, overlay, NULL);

  overlay->standby_layout = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);
  overlay->standby_clock = GTK_LABEL (gtk_label_new ("--:--"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->standby_clock), "hv-standby-clock");
  overlay->standby_date = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->standby_date), "hv-standby-date");

  gtk_widget_add_css_class (info_pill, "ha-status-pill");
  overlay->standby_dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_size_request (overlay->standby_dot, 8, 8);
  gtk_widget_set_valign (overlay->standby_dot, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (overlay->standby_dot, "ha-status-dot");
  overlay->standby_weather = GTK_LABEL (gtk_label_new (""));
  overlay->standby_room = GTK_LABEL (gtk_label_new (""));
  gtk_box_append (GTK_BOX (info_pill), overlay->standby_dot);
  gtk_box_append (GTK_BOX (info_pill), GTK_WIDGET (overlay->standby_weather));
  gtk_box_append (GTK_BOX (info_pill), GTK_WIDGET (overlay->standby_room));

  overlay->standby_hint = GTK_LABEL (gtk_label_new (zh ? "轻触屏幕唤醒桌面" : "Tap anywhere to wake"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->standby_hint), "bento-card-caption");

  gtk_box_append (GTK_BOX (overlay->standby_layout), GTK_WIDGET (overlay->standby_clock));
  gtk_box_append (GTK_BOX (overlay->standby_layout), GTK_WIDGET (overlay->standby_date));
  gtk_box_append (GTK_BOX (overlay->standby_layout), info_pill);
  gtk_box_append (GTK_BOX (overlay->standby_layout), GTK_WIDGET (overlay->standby_hint));
  apply_standby_style_classes (overlay);

  gtk_overlay_set_child (GTK_OVERLAY (root), overlay->standby_bg);
  gtk_overlay_add_overlay (GTK_OVERLAY (root), overlay->standby_layout);
  g_signal_connect (tap, "released", G_CALLBACK (on_standby_tap_wake), overlay);
  gtk_widget_add_controller (root, GTK_EVENT_CONTROLLER (tap));
  return root;
}

static void
on_settings_close (gpointer user_data)
{
  ha_layer_overlay_hide (user_data);
}

static void
on_settings_standby (gpointer user_data)
{
  ha_layer_overlay_show_mode (user_data, HA_OVERLAY_MODE_STANDBY);
}

static void
on_settings_voice (gpointer user_data)
{
  ha_layer_overlay_show_mode (user_data, HA_OVERLAY_MODE_VOICE);
}

static void
on_settings_apps (gpointer user_data)
{
  ha_layer_overlay_show_mode (user_data, HA_OVERLAY_MODE_APPS);
}

HaLayerOverlay *
ha_layer_overlay_new (GtkApplication *app,
                      gboolean        windowed,
                      HaDbusCompat   *dbus_compat,
                      HaWallpaper    *wallpaper)
{
  HaLayerOverlay *overlay = g_new0 (HaLayerOverlay, 1);
  GtkWidget *center_box;

  overlay->dbus_compat = dbus_compat;
  overlay->wallpaper = wallpaper;
  overlay->windowed = windowed;
  overlay->cancellable = g_cancellable_new ();
  overlay->voice_profile = HA_VOICE_MOTION_IDLE;

  overlay->window = GTK_WINDOW (gtk_application_window_new (app));
  gtk_window_set_title (overlay->window, "ha-shell-overlay");
  gtk_window_set_decorated (overlay->window, FALSE);
  gtk_widget_add_css_class (GTK_WIDGET (overlay->window), "ha-overlay-window");

  if (!windowed && gtk_layer_is_supported ()) {
    gtk_layer_init_for_window (overlay->window);
    gtk_layer_set_namespace (overlay->window, "ha-shell-overlay");
    gtk_layer_set_layer (overlay->window, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_anchor (overlay->window, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor (overlay->window, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor (overlay->window, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor (overlay->window, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_keyboard_mode (overlay->window,
                                 gtk_layer_get_protocol_version () >= 4
                                   ? GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND
                                   : GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
  }

  overlay->backdrop = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (overlay->backdrop, "ha-overlay-backdrop");
  gtk_widget_set_visible (overlay->backdrop, FALSE);

  overlay->mode_stack = GTK_STACK (gtk_stack_new ());
  gtk_widget_set_hexpand (GTK_WIDGET (overlay->mode_stack), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (overlay->mode_stack), TRUE);

  center_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_halign (center_box, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (center_box, GTK_ALIGN_CENTER);
  gtk_widget_set_vexpand (center_box, TRUE);

  overlay->sheet_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (overlay->sheet_box, "ha-overlay-sheet");
  gtk_widget_set_size_request (overlay->sheet_box, 520, -1);

  overlay->sheet_stack = GTK_STACK (gtk_stack_new ());
  gtk_stack_add_named (overlay->sheet_stack, build_controls_page (overlay), "controls");
  gtk_stack_add_named (overlay->sheet_stack, build_voice_page (overlay), "voice");
  gtk_stack_add_named (overlay->sheet_stack, build_apps_page (overlay), "apps");
  gtk_stack_add_named (overlay->sheet_stack, build_device_page (overlay), "device");

  overlay->settings_view = ha_settings_view_new (wallpaper, dbus_compat,
                                                 on_settings_close,
                                                 on_settings_standby,
                                                 on_settings_voice,
                                                 on_settings_apps,
                                                 overlay);
  gtk_stack_add_named (overlay->sheet_stack, ha_settings_view_get_widget (overlay->settings_view), "settings");

  gtk_box_append (GTK_BOX (overlay->sheet_box), GTK_WIDGET (overlay->sheet_stack));
  gtk_box_append (GTK_BOX (center_box), overlay->sheet_box);

  gtk_stack_add_named (overlay->mode_stack, center_box, "sheet");
  gtk_stack_add_named (overlay->mode_stack, build_standby_mode (overlay), "standby");
  gtk_box_append (GTK_BOX (overlay->backdrop), GTK_WIDGET (overlay->mode_stack));

  if (overlay->wallpaper != NULL)
    overlay->wp_listener_id = ha_wallpaper_add_listener (overlay->wallpaper, on_wp_changed, overlay);

  if (!windowed) {
    gtk_window_set_child (overlay->window, overlay->backdrop);
    gtk_widget_set_visible (overlay->backdrop, TRUE);
    gtk_widget_set_visible (GTK_WIDGET (overlay->window), FALSE);
  }

  return overlay;
}

void
ha_layer_overlay_free (HaLayerOverlay *overlay)
{
  if (overlay == NULL)
    return;

  if (overlay->wallpaper != NULL && overlay->wp_listener_id != 0)
    ha_wallpaper_remove_listener (overlay->wallpaper, overlay->wp_listener_id);
  g_clear_handle_id (&overlay->voice_redraw_id, g_source_remove);
  if (overlay->cancellable != NULL)
    g_cancellable_cancel (overlay->cancellable);
  g_clear_object (&overlay->cancellable);
  g_clear_pointer (&overlay->settings_view, ha_settings_view_free);
  if (overlay->window != NULL)
    gtk_window_destroy (overlay->window);
  g_free (overlay);
}

void
ha_layer_overlay_show_mode (HaLayerOverlay *overlay, HaOverlayMode mode)
{
  g_return_if_fail (overlay != NULL);

  if (mode == HA_OVERLAY_MODE_NONE) {
    ha_layer_overlay_hide (overlay);
    return;
  }

  overlay->mode = mode;
  if (mode == HA_OVERLAY_MODE_STANDBY) {
    apply_standby_style_classes (overlay);
    gtk_stack_set_visible_child_name (overlay->mode_stack, "standby");
    gtk_widget_queue_draw (overlay->standby_bg);
  } else {
    gtk_stack_set_visible_child_name (overlay->mode_stack, "sheet");
    if (mode == HA_OVERLAY_MODE_SETTINGS) {
      gtk_widget_set_size_request (overlay->sheet_box, 920, 580);
      gtk_stack_set_visible_child_name (overlay->sheet_stack, "settings");
    } else {
      gtk_widget_set_size_request (overlay->sheet_box, 540, -1);
      if (mode == HA_OVERLAY_MODE_CONTROLS) {
        ha_layer_overlay_sync_brightness (overlay,
                                          overlay->dbus_compat != NULL ? ha_dbus_compat_get_brightness (overlay->dbus_compat) : 75);
        gtk_stack_set_visible_child_name (overlay->sheet_stack, "controls");
      } else if (mode == HA_OVERLAY_MODE_VOICE) {
        gtk_stack_set_visible_child_name (overlay->sheet_stack, "voice");
      } else if (mode == HA_OVERLAY_MODE_APPS) {
        populate_apps_grid (overlay);
        gtk_stack_set_visible_child_name (overlay->sheet_stack, "apps");
      } else if (mode == HA_OVERLAY_MODE_DEVICE) {
        gtk_stack_set_visible_child_name (overlay->sheet_stack, "device");
      }
    }
  }

  if (overlay->windowed)
    gtk_widget_set_visible (overlay->backdrop, TRUE);
  else
    gtk_window_present (overlay->window);

  sync_voice_timer (overlay);
}

void
ha_layer_overlay_set_refresh_callback (HaLayerOverlay         *overlay,
                                       HaOverlayActionCallback callback,
                                       gpointer                user_data)
{
  g_return_if_fail (overlay != NULL);
  overlay->on_refresh = callback;
  overlay->refresh_user_data = user_data;
}

void
ha_layer_overlay_show_settings_page (HaLayerOverlay *overlay, const char *page_name)
{
  g_return_if_fail (overlay != NULL);
  ha_settings_view_select_page (overlay->settings_view, page_name);
  ha_layer_overlay_show_mode (overlay, HA_OVERLAY_MODE_SETTINGS);
}

void
ha_layer_overlay_show_device_card (HaLayerOverlay *overlay, JsonObject *card)
{
  const char *card_id;
  const char *title;
  const char *icon;
  const char *kind;
  const char *value;
  const char *detail;
  JsonArray *actions;
  GtkWidget *child;

  g_return_if_fail (overlay != NULL && card != NULL);

  card_id = ha_dashboard_string (card, "id");
  title = ha_dashboard_string (card, "title");
  icon = ha_dashboard_string (card, "icon");
  kind = ha_dashboard_string (card, "kind");
  value = ha_dashboard_string (card, "value");
  detail = ha_dashboard_string (card, "detail");
  actions = ha_dashboard_array (card, "actions");

  gtk_image_set_from_icon_name (overlay->device_icon, icon && *icon ? icon : "kukui-sensor-symbolic");
  gtk_label_set_text (overlay->device_title, title && *title ? title : "Device");
  gtk_label_set_text (overlay->device_kind, kind && *kind ? kind : "");
  gtk_label_set_text (overlay->device_value, value && *value ? value : "--");
  gtk_label_set_text (overlay->device_detail, detail && *detail ? detail : "");

  while ((child = gtk_widget_get_first_child (overlay->device_actions_box)) != NULL)
    gtk_box_remove (GTK_BOX (overlay->device_actions_box), child);

  if (actions != NULL && card_id != NULL) {
    guint n = json_array_get_length (actions);
    GtkWidget *row = NULL;
    for (guint i = 0; i < n && i < 8; i++) {
      JsonNode *node = json_array_get_element (actions, i);
      JsonObject *act;
      const char *act_id;
      const char *act_label;
      GtkWidget *btn;
      g_autoptr (JsonBuilder) b = NULL;
      g_autoptr (JsonNode) root = NULL;
      char *payload;

      if (!JSON_NODE_HOLDS_OBJECT (node))
        continue;
      act = json_node_get_object (node);
      act_id = ha_dashboard_string (act, "id");
      act_label = ha_dashboard_string (act, "label");
      if (act_id == NULL)
        continue;
      if (act_label == NULL || *act_label == '\0')
        act_label = act_id;

      if (row == NULL || (i % 2) == 0) {
        row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_box_set_homogeneous (GTK_BOX (row), TRUE);
        gtk_box_append (GTK_BOX (overlay->device_actions_box), row);
      }

      b = json_builder_new ();
      json_builder_begin_object (b);
      json_builder_set_member_name (b, "card");
      json_builder_add_string_value (b, card_id);
      json_builder_set_member_name (b, "action");
      json_builder_add_string_value (b, act_id);
      json_builder_end_object (b);
      root = json_builder_get_root (b);
      payload = json_to_string (root, FALSE);

      btn = gtk_button_new_with_label (act_label);
      gtk_widget_add_css_class (btn, "bento-action-btn");
      gtk_widget_add_css_class (btn, "ha-device-sheet-btn");
      if (ha_dashboard_bool (act, "active"))
        gtk_widget_add_css_class (btn, "active");
      gtk_widget_set_hexpand (btn, TRUE);
      g_object_set_data_full (G_OBJECT (btn), "ha-action-payload", payload, g_free);
      g_signal_connect (btn, "clicked", G_CALLBACK (on_device_action_clicked), overlay);
      gtk_box_append (GTK_BOX (row), btn);
    }
  }

  ha_layer_overlay_show_mode (overlay, HA_OVERLAY_MODE_DEVICE);
}

void
ha_layer_overlay_hide (HaLayerOverlay *overlay)
{
  g_return_if_fail (overlay != NULL);

  overlay->mode = HA_OVERLAY_MODE_NONE;
  sync_voice_timer (overlay);
  if (overlay->windowed)
    gtk_widget_set_visible (overlay->backdrop, FALSE);
  else
    gtk_widget_set_visible (GTK_WIDGET (overlay->window), FALSE);
}

HaOverlayMode ha_layer_overlay_get_mode (const HaLayerOverlay *overlay) { return overlay != NULL ? overlay->mode : HA_OVERLAY_MODE_NONE; }

void
ha_layer_overlay_update_clock (HaLayerOverlay *overlay,
                               const char     *time_text,
                               const char     *date_text)
{
  if (overlay == NULL)
    return;
  if (time_text != NULL && overlay->standby_clock != NULL)
    gtk_label_set_text (overlay->standby_clock, time_text);
  if (date_text != NULL && overlay->standby_date != NULL)
    gtk_label_set_text (overlay->standby_date, date_text);
}

void
ha_layer_overlay_update_standby_info (HaLayerOverlay *overlay,
                                      const char     *weather_summary,
                                      const char     *room_summary,
                                      gboolean        ha_live)
{
  if (overlay == NULL)
    return;
  if (weather_summary != NULL && overlay->standby_weather != NULL)
    gtk_label_set_text (overlay->standby_weather, weather_summary);
  if (room_summary != NULL && overlay->standby_room != NULL)
    gtk_label_set_text (overlay->standby_room, room_summary);
  if (overlay->standby_dot != NULL) {
    if (ha_live)
      gtk_widget_add_css_class (overlay->standby_dot, "connected");
    else
      gtk_widget_remove_css_class (overlay->standby_dot, "connected");
  }
}

void
ha_layer_overlay_update_voice (HaLayerOverlay       *overlay,
                               HaVoiceMotionProfile  profile,
                               const char           *summary,
                               const char           *detail,
                               gboolean              active)
{
  g_return_if_fail (overlay != NULL);

  overlay->voice_profile = profile;
  if (summary != NULL)
    gtk_label_set_text (overlay->voice_summary, summary);
  if (detail != NULL)
    gtk_label_set_text (overlay->voice_detail, detail);

  if (active && (overlay->mode == HA_OVERLAY_MODE_NONE || overlay->mode == HA_OVERLAY_MODE_STANDBY))
    ha_layer_overlay_show_mode (overlay, HA_OVERLAY_MODE_VOICE);
  else if (!active && overlay->mode == HA_OVERLAY_MODE_VOICE)
    ha_layer_overlay_hide (overlay);
  else {
    sync_voice_timer (overlay);
    gtk_widget_queue_draw (GTK_WIDGET (overlay->voice_canvas));
  }
}

void
ha_layer_overlay_update_status (HaLayerOverlay *overlay, const HaStatusModel *model)
{
  if (overlay != NULL && overlay->settings_view != NULL)
    ha_settings_view_update_status (overlay->settings_view, model);
}

void
ha_layer_overlay_sync_brightness (HaLayerOverlay *overlay, int brightness)
{
  g_autofree char *label = NULL;
  g_return_if_fail (overlay != NULL);

  overlay->updating_slider = TRUE;
  gtk_range_set_value (GTK_RANGE (overlay->brightness_scale), CLAMP (brightness, 0, 100));
  label = g_strdup_printf ("%d%%", CLAMP (brightness, 0, 100));
  gtk_label_set_text (overlay->brightness_value, label);
  overlay->updating_slider = FALSE;
  ha_settings_view_sync_brightness (overlay->settings_view, brightness);
}

GtkWidget *ha_layer_overlay_get_sheet_widget (HaLayerOverlay *overlay) { return overlay->backdrop; }
