#include "layer-overlay.h"

#include "ha-agent-client.h"
#include "ha-i18n.h"

#include <gtk4-layer-shell.h>

struct _HaLayerOverlay {
  GtkWindow *window;
  GtkWidget *backdrop;
  GtkStack *stack;
  GtkScale *brightness_scale;
  GtkLabel *brightness_value;
  GtkDrawingArea *voice_canvas;
  GtkLabel *voice_summary;
  GtkLabel *voice_detail;
  GtkFlowBox *apps_grid;
  HaDbusCompat *dbus_compat;
  GCancellable *cancellable;
  HaOverlayMode mode;
  HaVoiceMotionProfile voice_profile;
  guint voice_redraw_id;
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
                                   "/display/sleep",
                                   overlay->cancellable,
                                   on_agent_done,
                                   NULL);
  ha_layer_overlay_hide (overlay);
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
  GtkWidget *sleep_btn;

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

  sleep_btn = gtk_button_new_with_label (zh ? "息屏待机" : "Sleep Display");
  gtk_widget_add_css_class (sleep_btn, "ha-pill-button");
  g_signal_connect (sleep_btn, "clicked", G_CALLBACK (on_sleep_clicked), overlay);

  gtk_box_append (GTK_BOX (box), hdr);
  gtk_box_append (GTK_BOX (box), bright_row);
  gtk_box_append (GTK_BOX (box), row1);
  gtk_box_append (GTK_BOX (box), row2);
  gtk_box_append (GTK_BOX (box), sleep_btn);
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

HaLayerOverlay *
ha_layer_overlay_new (GtkApplication *app,
                      gboolean        windowed,
                      HaDbusCompat   *dbus_compat)
{
  HaLayerOverlay *overlay = g_new0 (HaLayerOverlay, 1);
  GtkWidget *center_box, *sheet;

  overlay->dbus_compat = dbus_compat;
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

  center_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_halign (center_box, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (center_box, GTK_ALIGN_CENTER);
  gtk_widget_set_vexpand (center_box, TRUE);

  sheet = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (sheet, "ha-overlay-sheet");
  gtk_widget_set_size_request (sheet, 520, -1);

  overlay->stack = GTK_STACK (gtk_stack_new ());
  gtk_stack_add_named (overlay->stack, build_controls_page (overlay), "controls");
  gtk_stack_add_named (overlay->stack, build_voice_page (overlay), "voice");
  gtk_stack_add_named (overlay->stack, build_apps_page (overlay), "apps");

  gtk_box_append (GTK_BOX (sheet), GTK_WIDGET (overlay->stack));
  gtk_box_append (GTK_BOX (center_box), sheet);
  gtk_box_append (GTK_BOX (overlay->backdrop), center_box);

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

  g_clear_handle_id (&overlay->voice_redraw_id, g_source_remove);
  if (overlay->cancellable != NULL)
    g_cancellable_cancel (overlay->cancellable);
  g_clear_object (&overlay->cancellable);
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
  if (mode == HA_OVERLAY_MODE_CONTROLS) {
    ha_layer_overlay_sync_brightness (overlay,
                                      overlay->dbus_compat != NULL ? ha_dbus_compat_get_brightness (overlay->dbus_compat) : 75);
    gtk_stack_set_visible_child_name (overlay->stack, "controls");
  } else if (mode == HA_OVERLAY_MODE_VOICE) {
    gtk_stack_set_visible_child_name (overlay->stack, "voice");
  } else if (mode == HA_OVERLAY_MODE_APPS) {
    populate_apps_grid (overlay);
    gtk_stack_set_visible_child_name (overlay->stack, "apps");
  }

  if (overlay->windowed)
    gtk_widget_set_visible (overlay->backdrop, TRUE);
  else
    gtk_window_present (overlay->window);

  sync_voice_timer (overlay);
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

HaOverlayMode
ha_layer_overlay_get_mode (const HaLayerOverlay *overlay)
{
  g_return_val_if_fail (overlay != NULL, HA_OVERLAY_MODE_NONE);
  return overlay->mode;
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

  if (active && overlay->mode == HA_OVERLAY_MODE_NONE)
    ha_layer_overlay_show_mode (overlay, HA_OVERLAY_MODE_VOICE);
  else if (!active && overlay->mode == HA_OVERLAY_MODE_VOICE)
    ha_layer_overlay_hide (overlay);
  else {
    sync_voice_timer (overlay);
    gtk_widget_queue_draw (GTK_WIDGET (overlay->voice_canvas));
  }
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
}

GtkWidget *
ha_layer_overlay_get_sheet_widget (HaLayerOverlay *overlay)
{
  g_return_val_if_fail (overlay != NULL, NULL);
  return overlay->backdrop;
}
