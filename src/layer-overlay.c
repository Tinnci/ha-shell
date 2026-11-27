#include "layer-overlay.h"

#include "glass-card.h"
#include "glass-icon.h"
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
  GtkWidget *recents_section;
  GtkWidget *recents_box;
  GtkSearchEntry *apps_search;
  GtkFlowBox *apps_grid;
  HaToplevelManager *toplevels;

  /* Device detail sheet */
  GtkImage *device_icon;
  GtkLabel *device_title;
  GtkLabel *device_kind;
  GtkLabel *device_value;
  GtkLabel *device_detail;
  GtkWidget *device_actions_box;
  char *active_device_id;
  HaOverlayActionCallback on_refresh;
  gpointer refresh_user_data;

  /* Standby Clock Face */
  GtkWidget *standby_root;
  GtkWidget *standby_bg;
  GtkWidget *standby_layout;
  GtkLabel *standby_bedside_badge;
  GtkLabel *standby_clock;
  GtkLabel *standby_date;
  GtkWidget *standby_info_pill;
  GtkLabel *standby_weather;
  GtkLabel *standby_room;
  GtkWidget *standby_dot;
  GtkLabel *standby_hint;
  gboolean standby_bedside;

  /* Style menu (Bento grid layout picker) */
  GtkWidget *layout_cards[4];
  GtkWidget *layout_badges[4];
  GtkWidget *layout_previews[4];
  GtkWidget *theme_chips[4];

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
      : ha_wallpaper_get_deep_glass_surface (overlay->wallpaper);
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
    if (overlay->standby_bedside) {
      cairo_set_source_rgba (cr, 0.01, 0.008, 0.008, 0.94);
      cairo_paint (cr);
      return;
    }
    if (style == HA_STANDBY_STYLE_PHOTO_FRAME) {
      cairo_pattern_t *scrim;
      ha_cairo_paint_progressive_blur (cr, overlay->wallpaper, 0.0, 0.0, (double) w, (double) h,
                                       h * 0.42, (double) h, 1.0);
      scrim = cairo_pattern_create_linear (0.0, h * 0.35, 0.0, (double) h);
      cairo_pattern_add_color_stop_rgba (scrim, 0.0, 0.02, 0.04, 0.08, 0.0);
      cairo_pattern_add_color_stop_rgba (scrim, 1.0, 0.02, 0.04, 0.08, 0.42);
      cairo_set_source (cr, scrim);
      cairo_paint (cr);
      cairo_pattern_destroy (scrim);
      return;
    }
  }

  cairo_set_source_rgba (cr, 0.02, 0.04, 0.08, 0.68);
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

  if (overlay->standby_bedside) {
    gtk_widget_add_css_class (overlay->standby_layout, "standby-bedside");
    if (overlay->standby_root != NULL)
      gtk_widget_add_css_class (overlay->standby_root, "standby-bedside");
  } else {
    gtk_widget_remove_css_class (overlay->standby_layout, "standby-bedside");
    if (overlay->standby_root != NULL)
      gtk_widget_remove_css_class (overlay->standby_root, "standby-bedside");
  }
  if (overlay->standby_bedside_badge != NULL)
    gtk_widget_set_visible (GTK_WIDGET (overlay->standby_bedside_badge), overlay->standby_bedside);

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

static void sync_layout_picker_active (HaLayerOverlay *overlay);

static void
on_wp_changed (HaWallpaper *wp, gpointer user_data)
{
  HaLayerOverlay *overlay = user_data;
  (void) wp;
  apply_standby_style_classes (overlay);
  sync_layout_picker_active (overlay);
  for (int i = 0; i < 4; i++) {
    if (GTK_IS_WIDGET (overlay->layout_previews[i]))
      gtk_widget_queue_draw (overlay->layout_previews[i]);
  }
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
on_recent_activate_clicked (GtkButton *button, HaLayerOverlay *overlay)
{
  guint id = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (button), "ha-toplevel-id"));
  if (overlay->toplevels != NULL && id != 0)
    ha_toplevel_manager_activate (overlay->toplevels, id);
  ha_layer_overlay_hide (overlay);
}

static void
on_recent_close_clicked (GtkButton *button, HaLayerOverlay *overlay)
{
  guint id = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (button), "ha-toplevel-id"));
  if (overlay->toplevels != NULL && id != 0)
    ha_toplevel_manager_close (overlay->toplevels, id);
}

static GIcon *
find_icon_for_app_id (const char *app_id)
{
  GList *apps;
  GIcon *found = NULL;
  if (app_id == NULL || *app_id == '\0')
    return NULL;

  apps = g_app_info_get_all ();
  for (GList *l = apps; l != NULL; l = l->next) {
    GAppInfo *info = G_APP_INFO (l->data);
    const char *id = g_app_info_get_id (info);
    if (id != NULL &&
        (g_ascii_strcasecmp (id, app_id) == 0 ||
         g_ascii_strncasecmp (id, app_id, strlen (app_id)) == 0)) {
      GIcon *ic = g_app_info_get_icon (info);
      if (ic != NULL)
        found = g_object_ref (ic);
      break;
    }
  }
  g_list_free_full (apps, g_object_unref);
  return found;
}

static void
populate_recents (HaLayerOverlay *overlay)
{
  GtkWidget *child;
  guint count;

  if (overlay->recents_section == NULL || overlay->recents_box == NULL)
    return;

  while ((child = gtk_widget_get_first_child (overlay->recents_box)) != NULL)
    gtk_box_remove (GTK_BOX (overlay->recents_box), child);

  count = ha_toplevel_manager_get_count (overlay->toplevels);
  gtk_widget_set_visible (overlay->recents_section, count > 0);
  if (count == 0)
    return;

  for (guint i = 0; i < count; i++) {
    const HaToplevelInfo *info = ha_toplevel_manager_get_nth (overlay->toplevels, i);
    GtkWidget *chip, *sw_btn, *sw_box, *img, *lbl, *cls_btn;
    g_autoptr (GIcon) gicon = NULL;
    const char *title;

    if (info == NULL)
      continue;

    chip = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_add_css_class (chip, "ha-recents-chip");
    if (info->activated)
      gtk_widget_add_css_class (chip, "active");

    sw_btn = gtk_button_new ();
    gtk_widget_add_css_class (sw_btn, "ha-recents-switch");
    sw_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
    gicon = find_icon_for_app_id (info->app_id);
    img = gicon != NULL ? gtk_image_new_from_gicon (gicon)
                        : gtk_image_new_from_icon_name ("application-x-executable-symbolic");
    gtk_image_set_pixel_size (GTK_IMAGE (img), 20);

    title = (info->title != NULL && *info->title != '\0') ? info->title : info->app_id;
    lbl = gtk_label_new (title != NULL && *title != '\0' ? title : "App");
    gtk_label_set_ellipsize (GTK_LABEL (lbl), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars (GTK_LABEL (lbl), 18);

    gtk_box_append (GTK_BOX (sw_box), img);
    gtk_box_append (GTK_BOX (sw_box), lbl);
    gtk_button_set_child (GTK_BUTTON (sw_btn), sw_box);
    g_object_set_data (G_OBJECT (sw_btn), "ha-toplevel-id", GUINT_TO_POINTER (info->id));
    g_signal_connect (sw_btn, "clicked", G_CALLBACK (on_recent_activate_clicked), overlay);

    cls_btn = gtk_button_new_from_icon_name ("window-close-symbolic");
    gtk_widget_add_css_class (cls_btn, "ha-recents-close");
    g_object_set_data (G_OBJECT (cls_btn), "ha-toplevel-id", GUINT_TO_POINTER (info->id));
    g_signal_connect (cls_btn, "clicked", G_CALLBACK (on_recent_close_clicked), overlay);

    gtk_box_append (GTK_BOX (chip), sw_btn);
    gtk_box_append (GTK_BOX (chip), cls_btn);
    gtk_box_append (GTK_BOX (overlay->recents_box), chip);
  }
}

static void populate_apps_grid (HaLayerOverlay *overlay);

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
on_app_pin_clicked (GtkButton *button, HaLayerOverlay *overlay)
{
  const char *app_id = g_object_get_data (G_OBJECT (button), "ha-app-id");
  if (overlay->wallpaper != NULL && app_id != NULL && *app_id != '\0') {
    ha_wallpaper_toggle_pinned_app (overlay->wallpaper, app_id);
    ha_wallpaper_save_prefs (overlay->wallpaper);
    populate_apps_grid (overlay);
  }
}

static int
compare_apps_pinned_first (gconstpointer a, gconstpointer b, gpointer user_data)
{
  GAppInfo *ia = G_APP_INFO (a);
  GAppInfo *ib = G_APP_INFO (b);
  HaWallpaper *wp = user_data;
  gboolean pa = ha_wallpaper_is_app_pinned (wp, g_app_info_get_id (ia));
  gboolean pb = ha_wallpaper_is_app_pinned (wp, g_app_info_get_id (ib));
  const char *na;
  const char *nb;

  if (pa != pb)
    return pa ? -1 : 1;
  na = g_app_info_get_display_name (ia);
  nb = g_app_info_get_display_name (ib);
  return g_ascii_strcasecmp (na != NULL ? na : "", nb != NULL ? nb : "");
}

static gboolean
app_matches_query (GAppInfo *info, const char *query)
{
  g_autofree char *qlow = NULL;
  const char *fields[3];
  if (query == NULL || *query == '\0')
    return TRUE;

  qlow = g_ascii_strdown (query, -1);
  fields[0] = g_app_info_get_display_name (info);
  fields[1] = g_app_info_get_executable (info);
  fields[2] = g_app_info_get_description (info);
  for (int i = 0; i < 3; i++) {
    if (fields[i] != NULL) {
      g_autofree char *flow = g_ascii_strdown (fields[i], -1);
      if (strstr (flow, qlow) != NULL)
        return TRUE;
    }
  }
  return FALSE;
}

static void
populate_apps_grid (HaLayerOverlay *overlay)
{
  GList *apps;
  const char *query = overlay->apps_search != NULL
    ? gtk_editable_get_text (GTK_EDITABLE (overlay->apps_search))
    : "";

  gtk_flow_box_remove_all (overlay->apps_grid);
  apps = g_list_sort_with_data (g_app_info_get_all (),
                                compare_apps_pinned_first,
                                overlay->wallpaper);
  for (GList *l = apps; l != NULL; l = l->next) {
    GAppInfo *info = G_APP_INFO (l->data);
    GtkWidget *card_overlay, *btn, *box, *img, *lbl, *pin_btn;
    GIcon *icon;
    const char *app_id;
    gboolean pinned;

    if (!g_app_info_should_show (info) || !app_matches_query (info, query))
      continue;

    app_id = g_app_info_get_id (info);
    pinned = ha_wallpaper_is_app_pinned (overlay->wallpaper, app_id);

    card_overlay = gtk_overlay_new ();
    gtk_widget_add_css_class (card_overlay, "ha-app-card");

    btn = gtk_button_new ();
    gtk_widget_add_css_class (btn, "ha-app-tile");
    box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_halign (box, GTK_ALIGN_CENTER);

    icon = g_app_info_get_icon (info);
    img = ha_glass_icon_new_from_gicon (overlay->wallpaper,
                                        NULL,
                                        icon,
                                        HA_GLASS_TINT_CLEAR,
                                        56,
                                        34,
                                        HA_RADIUS_ICON_DOCK);

    lbl = gtk_label_new (g_app_info_get_display_name (info));
    gtk_label_set_ellipsize (GTK_LABEL (lbl), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars (GTK_LABEL (lbl), 14);

    gtk_box_append (GTK_BOX (box), img);
    gtk_box_append (GTK_BOX (box), lbl);
    gtk_button_set_child (GTK_BUTTON (btn), box);
    g_object_set_data_full (G_OBJECT (btn), "ha-app-info", g_object_ref (info), g_object_unref);
    g_signal_connect (btn, "clicked", G_CALLBACK (on_app_launch_clicked), overlay);

    gtk_overlay_set_child (GTK_OVERLAY (card_overlay), btn);

    if (app_id != NULL && *app_id != '\0') {
      pin_btn = gtk_button_new_from_icon_name (pinned ? "starred-symbolic" : "non-starred-symbolic");
      gtk_widget_add_css_class (pin_btn, "ha-app-pin-btn");
      if (pinned)
        gtk_widget_add_css_class (pin_btn, "pinned");
      gtk_widget_set_halign (pin_btn, GTK_ALIGN_END);
      gtk_widget_set_valign (pin_btn, GTK_ALIGN_START);
      g_object_set_data_full (G_OBJECT (pin_btn), "ha-app-id", g_strdup (app_id), g_free);
      g_signal_connect (pin_btn, "clicked", G_CALLBACK (on_app_pin_clicked), overlay);
      gtk_overlay_add_overlay (GTK_OVERLAY (card_overlay), pin_btn);
    }

    gtk_flow_box_append (overlay->apps_grid, card_overlay);
  }
  g_list_free_full (apps, g_object_unref);
}

static void
on_apps_search_changed (GtkSearchEntry *entry, HaLayerOverlay *overlay)
{
  (void) entry;
  populate_apps_grid (overlay);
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
  if (overlay->dbus_compat != NULL)
    ha_dbus_compat_set_screensaver_active (overlay->dbus_compat, TRUE);
  else
    ha_layer_overlay_show_mode (overlay, HA_OVERLAY_MODE_STANDBY);
}

static void
on_cc_settings_clicked (GtkButton *btn, HaLayerOverlay *overlay)
{
  (void) btn;
  ha_layer_overlay_show_mode (overlay, HA_OVERLAY_MODE_SETTINGS);
}

static void
on_cc_layout_clicked (GtkButton *btn, HaLayerOverlay *overlay)
{
  (void) btn;
  ha_layer_overlay_show_mode (overlay, HA_OVERLAY_MODE_LAYOUT_PICKER);
}

static void
draw_preview_tile (cairo_t *cr, double x, double y, double w, double h,
                   double r, double g, double b, double a)
{
  ha_cairo_smooth_rounded_rect (cr, x, y, w, h, 8.0);
  cairo_set_source_rgba (cr, r, g, b, a);
  cairo_fill_preserve (cr);
  cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.44);
  cairo_set_line_width (cr, 1.0);
  cairo_stroke (cr);
}

static void
on_layout_preview_draw (GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer user_data)
{
  HaLayerOverlay *overlay = user_data;
  HaBentoLayout kind = (HaBentoLayout) GPOINTER_TO_INT (g_object_get_data (G_OBJECT (area), "ha-bento-kind"));
  cairo_surface_t *surf = overlay->wallpaper != NULL ? ha_wallpaper_get_base_surface (overlay->wallpaper) : NULL;
  double m = 10.0, g = 6.0;
  double dw = (double) w - m * 2.0;
  double dh = (double) h - m * 2.0;

  if (w < 12 || h < 12)
    return;

  cairo_save (cr);
  ha_cairo_smooth_rounded_rect (cr, 0.5, 0.5, w - 1.0, h - 1.0, 14.0);
  cairo_clip (cr);

  if (surf != NULL) {
    int sw = cairo_image_surface_get_width (surf);
    int sh = cairo_image_surface_get_height (surf);
    cairo_save (cr);
    cairo_scale (cr, (double) w / (double) sw, (double) h / (double) sh);
    cairo_set_source_surface (cr, surf, 0, 0);
    cairo_pattern_set_filter (cairo_get_source (cr), CAIRO_FILTER_BILINEAR);
    cairo_paint (cr);
    cairo_restore (cr);
  } else {
    cairo_set_source_rgb (cr, 0.20, 0.25, 0.34);
    cairo_paint (cr);
  }

  switch (kind) {
  case HA_BENTO_LAYOUT_HOME_FOCUS: {
    /* Apple Home Grid: crisp light pastel surface + circular clock + lavender active tiles */
    double cw = (dw - g * 3.0) / 4.0;
    double ch = (dh - g) * 0.5;
    cairo_set_source_rgb (cr, 0.94, 0.95, 0.97);
    cairo_paint (cr);
    cairo_arc (cr, m + cw * 0.5, m + ch * 0.5, MIN (cw, ch) * 0.46, 0.0, 2.0 * G_PI);
    cairo_set_source_rgb (cr, 1.0, 1.0, 1.0);
    cairo_fill_preserve (cr);
    cairo_set_source_rgba (cr, 0.10, 0.12, 0.16, 0.16);
    cairo_stroke (cr);
    draw_preview_tile (cr, m + cw + g, m, cw, ch, 0.90, 0.91, 0.94, 1.0);
    draw_preview_tile (cr, m + (cw + g) * 2.0, m, cw, ch, 0.72, 0.62, 0.48, 0.90);
    draw_preview_tile (cr, m + (cw + g) * 3.0, m, cw, ch, 0.86, 0.89, 0.98, 1.0);
    draw_preview_tile (cr, m, m + ch + g, cw, ch, 0.81, 0.78, 0.96, 1.0);
    draw_preview_tile (cr, m + cw + g, m + ch + g, cw, ch, 0.90, 0.91, 0.94, 1.0);
    draw_preview_tile (cr, m + (cw + g) * 2.0, m + ch + g, cw, ch, 0.81, 0.78, 0.96, 1.0);
    draw_preview_tile (cr, m + (cw + g) * 3.0, m + ch + g, cw, ch, 0.90, 0.91, 0.94, 1.0);
    break;
  }
  case HA_BENTO_LAYOUT_GALLERY: {
    /* Apple Photo Clock: full photo left + giant translucent numerals + compact right */
    double lw = dw * 0.60;
    double rw = dw - lw - g;
    double rh = (dh - g * 2.0) / 3.0;
    draw_preview_tile (cr, m, m, lw, dh, 0.98, 0.96, 0.90, 0.14);
    cairo_select_font_face (cr, "Adwaita Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size (cr, dh * 0.34);
    cairo_move_to (cr, m + lw * 0.16, m + dh * 0.48);
    cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.66);
    cairo_show_text (cr, "08:50");
    draw_preview_tile (cr, m + lw + g, m, rw, rh * 1.15, 0.84, 0.22, 0.48, 0.72);
    draw_preview_tile (cr, m + lw + g, m + rh * 1.15 + g, (rw - g) * 0.5, rh * 0.95, 1.0, 1.0, 1.0, 0.24);
    draw_preview_tile (cr, m + lw + g + (rw + g) * 0.5, m + rh * 1.15 + g, (rw - g) * 0.5, rh * 0.95, 1.0, 1.0, 1.0, 0.24);
    draw_preview_tile (cr, m + lw + g, m + rh * 2.10 + g * 2.0, rw, dh - (rh * 2.10 + g * 2.0), 0.42, 0.36, 0.92, 0.68);
    break;
  }
  case HA_BENTO_LAYOUT_CLASSIC: {
    /* Apple Modular Borderless: Sage Mist matte canvas + typographic grid */
    double cw = (dw - g * 2.0) / 3.0;
    double cy = m + dh * 0.26;
    cairo_set_source_rgb (cr, 0.77, 0.82, 0.79);
    cairo_paint (cr);
    cairo_select_font_face (cr, "Adwaita Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size (cr, dh * 0.36);
    cairo_set_source_rgba (cr, 0.08, 0.10, 0.11, 0.88);
    cairo_move_to (cr, m + 6.0, cy + 12.0);
    cairo_show_text (cr, "27");
    cairo_arc (cr, m + cw * 1.5 + g, m + dh * 0.24, MIN (cw, dh * 0.45) * 0.46, 0.0, 2.0 * G_PI);
    cairo_set_source_rgba (cr, 0.08, 0.10, 0.11, 0.78);
    cairo_set_line_width (cr, 1.5);
    cairo_stroke (cr);
    cairo_set_font_size (cr, dh * 0.28);
    cairo_move_to (cr, m + (cw + g) * 2.0 + 4.0, cy + 8.0);
    cairo_show_text (cr, "12°");
    draw_preview_tile (cr, m + (cw + g) * 2.0, m + dh * 0.56, cw, dh * 0.18, 0.10, 0.12, 0.14, 0.12);
    draw_preview_tile (cr, m + (cw + g) * 2.0, m + dh * 0.78, cw, dh * 0.18, 0.10, 0.12, 0.14, 0.12);
    break;
  }
  case HA_BENTO_LAYOUT_MODULAR:
  default: {
    /* Apple Home Modular: 4x3 Liquid Glass + 2x2 Thermostat Hero + Circular Clock */
    double cw = (dw - g * 3.0) / 4.0;
    double ch = (dh - g * 2.0) / 3.0;
    draw_preview_tile (cr, m, m, cw * 2.0 + g, ch * 2.0 + g, 1.0, 1.0, 1.0, 0.28);
    cairo_select_font_face (cr, "Adwaita Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size (cr, ch * 0.82);
    cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.92);
    cairo_move_to (cr, m + cw * 0.48, m + ch * 1.25);
    cairo_show_text (cr, "24°");
    cairo_arc (cr, m + (cw + g) * 2.0 + cw * 0.5, m + ch * 0.5, MIN (cw, ch) * 0.46, 0.0, 2.0 * G_PI);
    cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.22);
    cairo_fill_preserve (cr);
    cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.72);
    cairo_stroke (cr);
    draw_preview_tile (cr, m + (cw + g) * 3.0, m, cw, ch, 1.0, 1.0, 1.0, 0.24);
    draw_preview_tile (cr, m + (cw + g) * 2.0, m + ch + g, cw, ch, 0.88, 0.80, 0.68, 0.76);
    draw_preview_tile (cr, m + (cw + g) * 3.0, m + ch + g, cw, ch, 0.84, 0.22, 0.48, 0.68);
    for (int i = 0; i < 3; i++)
      draw_preview_tile (cr, m + (cw + g) * i, m + (ch + g) * 2.0, cw, ch, 1.0, 1.0, 1.0, 0.24);
    draw_preview_tile (cr, m + (cw + g) * 3.0, m + (ch + g) * 2.0, cw, ch, 0.42, 0.36, 0.92, 0.68);
    break;
  }
  }
  cairo_restore (cr);

  ha_cairo_smooth_rounded_rect (cr, 0.5, 0.5, w - 1.0, h - 1.0, 14.0);
  cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.26);
  cairo_set_line_width (cr, 1.0);
  cairo_stroke (cr);
}

static void
sync_layout_picker_active (HaLayerOverlay *overlay)
{
  HaBentoLayout cur = overlay->wallpaper != NULL
    ? ha_wallpaper_get_bento_layout (overlay->wallpaper)
    : HA_BENTO_LAYOUT_MODULAR;
  const char *cur_preset = overlay->wallpaper != NULL
    ? ha_wallpaper_get_preset_id (overlay->wallpaper)
    : "dunes";
  static const char *const THEME_IDS[4] = { "dunes", "forest", "alpine", "midnight" };

  for (int i = 0; i < 4; i++) {
    gboolean sel = ((HaBentoLayout) i == cur);
    if (overlay->layout_cards[i] != NULL) {
      if (sel)
        gtk_widget_add_css_class (overlay->layout_cards[i], "active");
      else
        gtk_widget_remove_css_class (overlay->layout_cards[i], "active");
    }
    if (overlay->layout_badges[i] != NULL)
      gtk_widget_set_visible (overlay->layout_badges[i], sel);
    if (overlay->theme_chips[i] != NULL) {
      if (g_strcmp0 (cur_preset, THEME_IDS[i]) == 0)
        gtk_widget_add_css_class (overlay->theme_chips[i], "active");
      else
        gtk_widget_remove_css_class (overlay->theme_chips[i], "active");
    }
  }
}

static void
on_layout_card_clicked (GtkButton *btn, HaLayerOverlay *overlay)
{
  HaBentoLayout layout = (HaBentoLayout) GPOINTER_TO_INT (g_object_get_data (G_OBJECT (btn), "ha-bento-kind"));
  if (overlay->wallpaper != NULL) {
    ha_wallpaper_set_bento_layout (overlay->wallpaper, layout);
    ha_wallpaper_save_prefs (overlay->wallpaper);
  }
  sync_layout_picker_active (overlay);
}

static void
on_theme_chip_clicked (GtkButton *btn, HaLayerOverlay *overlay)
{
  const char *pid = g_object_get_data (G_OBJECT (btn), "ha-theme-id");
  if (overlay->wallpaper != NULL && pid != NULL) {
    ha_wallpaper_set_preset_id (overlay->wallpaper, pid);
    ha_wallpaper_save_prefs (overlay->wallpaper);
  }
  sync_layout_picker_active (overlay);
}

static GtkWidget *
build_layout_picker_page (HaLayerOverlay *overlay)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  GtkWidget *hdr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *title_col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *title = gtk_label_new (zh ? "HomeView 表盘风格" : "HomeView Faces");
  GtkWidget *sub = gtk_label_new (zh ? "选择表盘布局与 Liquid Glass 背景配色，即时切换" : "Choose face layout and Liquid Glass backdrop tint");
  GtkWidget *close_btn = gtk_button_new_from_icon_name ("window-close-symbolic");
  GtkWidget *row1 = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
  GtkWidget *row2 = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
  GtkWidget *theme_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *theme_lbl = gtk_label_new (zh ? "光影配色：" : "Glass Tint:");
  const char *titles_zh[4] = { "居家模块 (默认)", "明亮九宫格", "光影时钟相册", "极简无边框" };
  const char *titles_en[4] = { "Home Modular", "Home Grid", "Photo Clock", "Borderless Modular" };
  const char *descs_zh[4] = {
    "2×2 空调恒温主控、圆形玻璃时钟与居中图标开关",
    "浅色清爽磁贴网格、白盘时钟与高亮开关色彩",
    "全屏光影相册搭配超大透明玻璃数字时钟",
    "无卡片边框的大字日期、时钟与天气极简表盘"
  };
  const char *descs_en[4] = {
    "2×2 Thermostat hero, circular glass clock & centered icon tiles",
    "Crisp light pastel grid with white dial & vivid active states",
    "Full-bleed photo canvas with condensed Liquid Glass clock",
    "Zero-border Sage Mist / Midnight typography face"
  };
  const char *theme_ids[4] = { "dunes", "forest", "alpine", "midnight" };
  const char *theme_zh[4] = { "香槟丝绸", "翡翠琉璃", "钴蓝光影", "琥珀暖金" };
  const char *theme_en[4] = { "Champagne", "Emerald", "Cobalt", "Amber" };

  gtk_widget_add_css_class (title, "ha-overlay-title");
  gtk_label_set_xalign (GTK_LABEL (title), 0.0f);
  gtk_widget_add_css_class (sub, "bento-card-meta");
  gtk_label_set_xalign (GTK_LABEL (sub), 0.0f);
  gtk_widget_set_hexpand (title_col, TRUE);
  gtk_box_append (GTK_BOX (title_col), title);
  gtk_box_append (GTK_BOX (title_col), sub);

  gtk_widget_add_css_class (close_btn, "ha-pill-button");
  gtk_widget_set_valign (close_btn, GTK_ALIGN_CENTER);
  g_signal_connect (close_btn, "clicked", G_CALLBACK (on_close_clicked), overlay);
  gtk_box_append (GTK_BOX (hdr), title_col);
  gtk_box_append (GTK_BOX (hdr), close_btn);

  gtk_box_set_homogeneous (GTK_BOX (row1), TRUE);
  gtk_box_set_homogeneous (GTK_BOX (row2), TRUE);

  for (int i = 0; i < 4; i++) {
    GtkWidget *btn = gtk_button_new ();
    GtkWidget *card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *preview = gtk_drawing_area_new ();
    GtkWidget *meta_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *t_lbl = gtk_label_new (zh ? titles_zh[i] : titles_en[i]);
    GtkWidget *badge = gtk_label_new (zh ? "当前" : "Active");
    GtkWidget *d_lbl = gtk_label_new (zh ? descs_zh[i] : descs_en[i]);

    gtk_widget_add_css_class (btn, "hv-layout-card");
    gtk_widget_set_hexpand (btn, TRUE);
    gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (preview), on_layout_preview_draw, overlay, NULL);
    gtk_widget_set_size_request (preview, 290, 118);
    g_object_set_data (G_OBJECT (preview), "ha-bento-kind", GINT_TO_POINTER (i));

    gtk_widget_add_css_class (t_lbl, "bento-card-head");
    gtk_label_set_xalign (GTK_LABEL (t_lbl), 0.0f);
    gtk_widget_set_hexpand (t_lbl, TRUE);
    gtk_widget_add_css_class (badge, "hv-layout-active-badge");
    gtk_widget_set_visible (badge, FALSE);

    gtk_widget_add_css_class (d_lbl, "bento-metric-cap");
    gtk_label_set_xalign (GTK_LABEL (d_lbl), 0.0f);
    gtk_label_set_wrap (GTK_LABEL (d_lbl), TRUE);

    gtk_box_append (GTK_BOX (meta_row), t_lbl);
    gtk_box_append (GTK_BOX (meta_row), badge);
    gtk_box_append (GTK_BOX (card), preview);
    gtk_box_append (GTK_BOX (card), meta_row);
    gtk_box_append (GTK_BOX (card), d_lbl);
    gtk_button_set_child (GTK_BUTTON (btn), card);

    g_object_set_data (G_OBJECT (btn), "ha-bento-kind", GINT_TO_POINTER (i));
    g_signal_connect (btn, "clicked", G_CALLBACK (on_layout_card_clicked), overlay);

    overlay->layout_cards[i] = btn;
    overlay->layout_badges[i] = badge;
    overlay->layout_previews[i] = preview;
    gtk_box_append (GTK_BOX (i < 2 ? row1 : row2), btn);
  }

  gtk_widget_add_css_class (theme_lbl, "bento-card-meta");
  gtk_box_append (GTK_BOX (theme_row), theme_lbl);
  for (int i = 0; i < 4; i++) {
    GtkWidget *tbtn = gtk_button_new_with_label (zh ? theme_zh[i] : theme_en[i]);
    gtk_widget_add_css_class (tbtn, "ha-pill-button");
    gtk_widget_set_hexpand (tbtn, TRUE);
    g_object_set_data (G_OBJECT (tbtn), "ha-theme-id", (gpointer) theme_ids[i]);
    g_signal_connect (tbtn, "clicked", G_CALLBACK (on_theme_chip_clicked), overlay);
    overlay->theme_chips[i] = tbtn;
    gtk_box_append (GTK_BOX (theme_row), tbtn);
  }

  sync_layout_picker_active (overlay);
  gtk_box_append (GTK_BOX (box), hdr);
  gtk_box_append (GTK_BOX (box), row1);
  gtk_box_append (GTK_BOX (box), row2);
  gtk_box_append (GTK_BOX (box), theme_row);
  return box;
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
  GtkWidget *standby_btn, *sleep_btn, *layout_btn, *set_btn;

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
  standby_btn = gtk_button_new_with_label (zh ? "待机表盘" : "Standby");
  sleep_btn = gtk_button_new_with_label (zh ? "息屏待机" : "Sleep");
  layout_btn = gtk_button_new_with_label (zh ? "桌面布局…" : "Layout…");
  set_btn = gtk_button_new_with_label (zh ? "完整设置…" : "Settings…");
  gtk_widget_add_css_class (standby_btn, "ha-pill-button");
  gtk_widget_add_css_class (sleep_btn, "ha-pill-button");
  gtk_widget_add_css_class (layout_btn, "ha-pill-button");
  gtk_widget_add_css_class (set_btn, "ha-pill-button");
  g_signal_connect (standby_btn, "clicked", G_CALLBACK (on_cc_standby_clicked), overlay);
  g_signal_connect (sleep_btn, "clicked", G_CALLBACK (on_sleep_clicked), overlay);
  g_signal_connect (layout_btn, "clicked", G_CALLBACK (on_cc_layout_clicked), overlay);
  g_signal_connect (set_btn, "clicked", G_CALLBACK (on_cc_settings_clicked), overlay);
  gtk_box_append (GTK_BOX (row3), standby_btn);
  gtk_box_append (GTK_BOX (row3), sleep_btn);
  gtk_box_append (GTK_BOX (row3), layout_btn);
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
  GtkWidget *title = gtk_label_new (zh ? "应用与多任务" : "Apps & Recents");
  GtkWidget *close_btn = gtk_button_new_from_icon_name ("window-close-symbolic");
  GtkWidget *rec_lbl = gtk_label_new (zh ? "正在运行" : "Running Apps");
  GtkWidget *rec_scroll = gtk_scrolled_window_new ();
  GtkWidget *scroll = gtk_scrolled_window_new ();

  gtk_widget_add_css_class (title, "ha-overlay-title");
  gtk_widget_set_hexpand (title, TRUE);
  gtk_label_set_xalign (GTK_LABEL (title), 0.0f);
  gtk_widget_add_css_class (close_btn, "ha-pill-button");
  g_signal_connect (close_btn, "clicked", G_CALLBACK (on_close_clicked), overlay);
  gtk_box_append (GTK_BOX (hdr), title);
  gtk_box_append (GTK_BOX (hdr), close_btn);

  overlay->recents_section = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_add_css_class (rec_lbl, "bento-card-caption");
  gtk_label_set_xalign (GTK_LABEL (rec_lbl), 0.0f);
  overlay->recents_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (rec_scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (rec_scroll), overlay->recents_box);
  gtk_box_append (GTK_BOX (overlay->recents_section), rec_lbl);
  gtk_box_append (GTK_BOX (overlay->recents_section), rec_scroll);
  gtk_widget_set_visible (overlay->recents_section, FALSE);

  overlay->apps_search = GTK_SEARCH_ENTRY (gtk_search_entry_new ());
  gtk_widget_set_hexpand (GTK_WIDGET (overlay->apps_search), TRUE);
  g_object_set (overlay->apps_search,
                "placeholder-text",
                zh ? "搜索已安装应用…" : "Search installed apps…",
                NULL);
  g_signal_connect (overlay->apps_search, "search-changed", G_CALLBACK (on_apps_search_changed), overlay);

  overlay->apps_grid = GTK_FLOW_BOX (gtk_flow_box_new ());
  gtk_flow_box_set_selection_mode (overlay->apps_grid, GTK_SELECTION_NONE);
  gtk_flow_box_set_min_children_per_line (overlay->apps_grid, 4);
  gtk_flow_box_set_max_children_per_line (overlay->apps_grid, 5);
  gtk_flow_box_set_column_spacing (overlay->apps_grid, 10);
  gtk_flow_box_set_row_spacing (overlay->apps_grid, 10);

  gtk_widget_set_size_request (scroll, 760, 340);
  gtk_widget_set_vexpand (scroll, TRUE);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), GTK_WIDGET (overlay->apps_grid));

  gtk_box_append (GTK_BOX (box), hdr);
  gtk_box_append (GTK_BOX (box), overlay->recents_section);
  gtk_box_append (GTK_BOX (box), GTK_WIDGET (overlay->apps_search));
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
  GtkWidget *info_pill = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
  GtkWidget *sep_lbl = gtk_label_new ("·");
  GtkGesture *tap = gtk_gesture_click_new ();

  overlay->standby_root = root;
  overlay->standby_bg = gtk_drawing_area_new ();
  gtk_widget_set_hexpand (overlay->standby_bg, TRUE);
  gtk_widget_set_vexpand (overlay->standby_bg, TRUE);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (overlay->standby_bg), on_standby_bg_draw, overlay, NULL);

  overlay->standby_layout = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  overlay->standby_bedside_badge = GTK_LABEL (gtk_label_new (zh ? "夜间床头护眼" : "Bedside Night Mode"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->standby_bedside_badge), "hv-standby-bedside-badge");
  gtk_widget_set_visible (GTK_WIDGET (overlay->standby_bedside_badge), FALSE);

  overlay->standby_clock = GTK_LABEL (gtk_label_new ("--:--"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->standby_clock), "hv-standby-clock");
  overlay->standby_date = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->standby_date), "hv-standby-date");

  overlay->standby_info_pill = info_pill;
  gtk_widget_add_css_class (info_pill, "hv-standby-info-pill");
  overlay->standby_dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_size_request (overlay->standby_dot, 10, 10);
  gtk_widget_set_valign (overlay->standby_dot, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (overlay->standby_dot, "ha-status-dot");
  overlay->standby_weather = GTK_LABEL (gtk_label_new (""));
  overlay->standby_room = GTK_LABEL (gtk_label_new (""));
  gtk_box_append (GTK_BOX (info_pill), overlay->standby_dot);
  gtk_box_append (GTK_BOX (info_pill), GTK_WIDGET (overlay->standby_weather));
  gtk_box_append (GTK_BOX (info_pill), sep_lbl);
  gtk_box_append (GTK_BOX (info_pill), GTK_WIDGET (overlay->standby_room));

  overlay->standby_hint = GTK_LABEL (gtk_label_new (zh ? "轻触屏幕唤醒桌面" : "Tap anywhere to wake"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->standby_hint), "bento-card-caption");

  gtk_box_append (GTK_BOX (overlay->standby_layout), GTK_WIDGET (overlay->standby_bedside_badge));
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
  HaLayerOverlay *overlay = user_data;
  if (overlay->dbus_compat != NULL)
    ha_dbus_compat_set_screensaver_active (overlay->dbus_compat, TRUE);
  else
    ha_layer_overlay_show_mode (overlay, HA_OVERLAY_MODE_STANDBY);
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
    gtk_layer_set_exclusive_zone (overlay->window, -1);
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
  gtk_stack_add_named (overlay->sheet_stack, build_layout_picker_page (overlay), "layout-picker");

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
  g_clear_pointer (&overlay->active_device_id, g_free);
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
    } else if (mode == HA_OVERLAY_MODE_APPS) {
      gtk_widget_set_size_request (overlay->sheet_box, 820, 560);
      populate_recents (overlay);
      populate_apps_grid (overlay);
      gtk_stack_set_visible_child_name (overlay->sheet_stack, "apps");
    } else if (mode == HA_OVERLAY_MODE_LAYOUT_PICKER) {
      gtk_widget_set_size_request (overlay->sheet_box, 780, 575);
      sync_layout_picker_active (overlay);
      gtk_stack_set_visible_child_name (overlay->sheet_stack, "layout-picker");
    } else {
      gtk_widget_set_size_request (overlay->sheet_box, 540, -1);
      if (mode == HA_OVERLAY_MODE_CONTROLS) {
        ha_layer_overlay_sync_brightness (overlay,
                                          overlay->dbus_compat != NULL ? ha_dbus_compat_get_brightness (overlay->dbus_compat) : 75);
        gtk_stack_set_visible_child_name (overlay->sheet_stack, "controls");
      } else if (mode == HA_OVERLAY_MODE_VOICE) {
        gtk_stack_set_visible_child_name (overlay->sheet_stack, "voice");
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
ha_layer_overlay_set_toplevel_manager (HaLayerOverlay    *overlay,
                                       HaToplevelManager *toplevels)
{
  g_return_if_fail (overlay != NULL);
  overlay->toplevels = toplevels;
}

void
ha_layer_overlay_refresh_recents (HaLayerOverlay *overlay)
{
  if (overlay != NULL && overlay->mode == HA_OVERLAY_MODE_APPS)
    populate_recents (overlay);
}

static const char *
localize_device_type (const char *type_str, gboolean zh)
{
  static const struct {
    const char *id;
    const char *zh;
    const char *en;
  } TYPES[] = {
    { "light",   "灯光",   "Light" },
    { "climate", "空调",   "Climate" },
    { "fan",     "风扇",   "Fan" },
    { "media",   "媒体",   "Media" },
    { "sensor",  "传感器", "Sensor" },
  };
  if (type_str == NULL || *type_str == '\0')
    return "";
  for (guint i = 0; i < G_N_ELEMENTS (TYPES); i++) {
    if (g_strcmp0 (TYPES[i].id, type_str) == 0)
      return zh ? TYPES[i].zh : TYPES[i].en;
  }
  return type_str;
}

static const char *
localize_action_label (const char *action_id, const char *fallback, gboolean zh)
{
  static const struct {
    const char *id;
    const char *zh;
    const char *en;
  } ACTIONS[] = {
    { "toggle",      "开关",        "Toggle" },
    { "power",       "电源",        "Power" },
    { "brighten",    "亮度循环",    "Brightness" },
    { "temp_down",   "降温 −",      "Temp −" },
    { "temp_up",     "升温 +",      "Temp +" },
    { "play_pause",  "播放 / 暂停", "Play / Pause" },
    { "volume_down", "音量 −",      "Volume −" },
    { "volume_up",   "音量 +",      "Volume +" },
  };
  for (guint i = 0; i < G_N_ELEMENTS (ACTIONS); i++) {
    if (g_strcmp0 (ACTIONS[i].id, action_id) == 0)
      return zh ? ACTIONS[i].zh : ACTIONS[i].en;
  }
  if (fallback != NULL && *fallback != '\0')
    return fallback;
  return action_id != NULL ? action_id : "";
}

static char *
build_device_action_payload (const char *card_id, const char *action_id)
{
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autoptr (JsonNode) root = NULL;
  json_builder_begin_object (b);
  json_builder_set_member_name (b, "card");
  json_builder_add_string_value (b, card_id);
  json_builder_set_member_name (b, "action");
  json_builder_add_string_value (b, action_id);
  json_builder_end_object (b);
  root = json_builder_get_root (b);
  return json_to_string (root, FALSE);
}

static GtkWidget *
make_device_action_btn (HaLayerOverlay *overlay,
                        const char     *card_id,
                        JsonObject     *act,
                        const char     *label_override,
                        gboolean        compact)
{
  gboolean zh = ha_i18n_language_is_zh ();
  const char *act_id = ha_dashboard_string (act, "id");
  const char *act_icon = ha_dashboard_string (act, "icon");
  const char *raw_lbl = ha_dashboard_string (act, "label");
  const char *lbl_text = label_override != NULL ? label_override
                                                : localize_action_label (act_id, raw_lbl, zh);
  GtkWidget *btn = gtk_button_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);

  gtk_widget_set_halign (box, GTK_ALIGN_CENTER);
  if (act_icon != NULL && *act_icon != '\0') {
    GtkWidget *ic = gtk_image_new_from_icon_name (act_icon);
    gtk_image_set_pixel_size (GTK_IMAGE (ic), 16);
    gtk_box_append (GTK_BOX (box), ic);
  }
  if (!compact && lbl_text != NULL && *lbl_text != '\0')
    gtk_box_append (GTK_BOX (box), gtk_label_new (lbl_text));
  gtk_button_set_child (GTK_BUTTON (btn), box);

  gtk_widget_add_css_class (btn, "bento-action-btn");
  gtk_widget_add_css_class (btn, compact ? "ha-device-stepper-btn" : "ha-device-sheet-btn");
  if (ha_dashboard_bool (act, "active"))
    gtk_widget_add_css_class (btn, "active");
  if (!compact)
    gtk_widget_set_hexpand (btn, TRUE);
  g_object_set_data_full (G_OBJECT (btn),
                          "ha-action-payload",
                          build_device_action_payload (card_id, act_id),
                          g_free);
  g_signal_connect (btn, "clicked", G_CALLBACK (on_device_action_clicked), overlay);
  return btn;
}

static void
render_device_card (HaLayerOverlay *overlay, JsonObject *card)
{
  gboolean zh = ha_i18n_language_is_zh ();
  const char *card_id = ha_dashboard_string (card, "id");
  const char *title = ha_dashboard_string (card, "title");
  const char *icon = ha_dashboard_string (card, "icon");
  const char *dtype = ha_dashboard_string (card, "type");
  const char *value = ha_dashboard_string (card, "value");
  const char *detail = ha_dashboard_string (card, "detail");
  JsonArray *actions = ha_dashboard_array (card, "actions");
  GtkWidget *child;

  g_free (overlay->active_device_id);
  overlay->active_device_id = g_strdup (card_id);

  gtk_image_set_from_icon_name (overlay->device_icon, icon && *icon ? icon : "kukui-sensor-symbolic");
  gtk_label_set_text (overlay->device_title, title && *title ? title : "Device");
  gtk_label_set_text (overlay->device_kind, localize_device_type (dtype, zh));
  gtk_label_set_text (overlay->device_value, value && *value ? value : "--");
  gtk_label_set_text (overlay->device_detail, detail && *detail ? detail : "");

  while ((child = gtk_widget_get_first_child (overlay->device_actions_box)) != NULL)
    gtk_box_remove (GTK_BOX (overlay->device_actions_box), child);

  if (actions != NULL && card_id != NULL) {
    guint n = json_array_get_length (actions);
    JsonObject *down_act = NULL;
    JsonObject *up_act = NULL;
    GtkWidget *row = NULL;
    guint regular_idx = 0;

    for (guint i = 0; i < n; i++) {
      JsonNode *node = json_array_get_element (actions, i);
      JsonObject *act = JSON_NODE_HOLDS_OBJECT (node) ? json_node_get_object (node) : NULL;
      const char *aid = act != NULL ? ha_dashboard_string (act, "id") : NULL;
      if (aid == NULL)
        continue;
      if (g_strcmp0 (aid, "temp_down") == 0 || g_strcmp0 (aid, "volume_down") == 0)
        down_act = act;
      else if (g_strcmp0 (aid, "temp_up") == 0 || g_strcmp0 (aid, "volume_up") == 0)
        up_act = act;
    }

    if (down_act != NULL && up_act != NULL) {
      GtkWidget *srow = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
      GtkWidget *slbl = gtk_label_new (value && *value ? value : "--");
      gtk_widget_add_css_class (srow, "ha-device-stepper-row");
      gtk_widget_add_css_class (slbl, "ha-overlay-title");
      gtk_widget_set_hexpand (slbl, TRUE);
      gtk_box_append (GTK_BOX (srow), make_device_action_btn (overlay, card_id, down_act, NULL, TRUE));
      gtk_box_append (GTK_BOX (srow), slbl);
      gtk_box_append (GTK_BOX (srow), make_device_action_btn (overlay, card_id, up_act, NULL, TRUE));
      gtk_box_append (GTK_BOX (overlay->device_actions_box), srow);
    }

    for (guint i = 0; i < n && i < 8; i++) {
      JsonNode *node = json_array_get_element (actions, i);
      JsonObject *act;
      const char *act_id;

      if (!JSON_NODE_HOLDS_OBJECT (node))
        continue;
      act = json_node_get_object (node);
      act_id = ha_dashboard_string (act, "id");
      if (act_id == NULL)
        continue;
      if (down_act != NULL && up_act != NULL && (act == down_act || act == up_act))
        continue;

      if (row == NULL || (regular_idx % 2) == 0) {
        row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_box_set_homogeneous (GTK_BOX (row), TRUE);
        gtk_box_append (GTK_BOX (overlay->device_actions_box), row);
      }
      gtk_box_append (GTK_BOX (row), make_device_action_btn (overlay, card_id, act, NULL, FALSE));
      regular_idx++;
    }
  }
}

void
ha_layer_overlay_show_device_card (HaLayerOverlay *overlay, JsonObject *card)
{
  g_return_if_fail (overlay != NULL && card != NULL);
  render_device_card (overlay, card);
  ha_layer_overlay_show_mode (overlay, HA_OVERLAY_MODE_DEVICE);
}

void
ha_layer_overlay_refresh_device_card (HaLayerOverlay *overlay, JsonObject *card)
{
  if (overlay == NULL || card == NULL || overlay->mode != HA_OVERLAY_MODE_DEVICE)
    return;
  if (g_strcmp0 (overlay->active_device_id, ha_dashboard_string (card, "id")) == 0)
    render_device_card (overlay, card);
}

const char *
ha_layer_overlay_get_active_device_id (const HaLayerOverlay *overlay)
{
  return overlay != NULL ? overlay->active_device_id : NULL;
}

void
ha_layer_overlay_hide (HaLayerOverlay *overlay)
{
  g_return_if_fail (overlay != NULL);

  overlay->mode = HA_OVERLAY_MODE_NONE;
  g_clear_pointer (&overlay->active_device_id, g_free);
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
ha_layer_overlay_set_standby_bedside (HaLayerOverlay *overlay, gboolean bedside)
{
  g_return_if_fail (overlay != NULL);
  bedside = !!bedside;
  if (overlay->standby_bedside == bedside)
    return;
  overlay->standby_bedside = bedside;
  if (overlay->standby_layout != NULL)
    apply_standby_style_classes (overlay);
  if (GTK_IS_WIDGET (overlay->standby_bg))
    gtk_widget_queue_draw (overlay->standby_bg);
}

gboolean
ha_layer_overlay_get_standby_bedside (const HaLayerOverlay *overlay)
{
  return overlay != NULL && overlay->standby_bedside;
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
