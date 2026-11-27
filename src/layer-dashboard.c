#include "layer-dashboard.h"

#include "glass-card.h"
#include "glass-icon.h"
#include "ha-agent-client.h"
#include "ha-dashboard-model.h"
#include "ha-i18n.h"

#include <gtk4-layer-shell.h>
#include <math.h>
#include <string.h>
#include <sys/stat.h>

typedef struct {
  GtkWidget *wrapper;
  GtkLabel *title;
  GtkLabel *value;
  GtkImage *icon;
  GtkWidget *detail_btn;
  JsonNode *card_node;
  char *payload;
} MiniQuickTile;

struct _HaLayerDashboard {
  GtkWindow *window;
  GtkWidget *root_overlay;
  GtkWidget *wallpaper_area;
  HaWallpaper *wallpaper;
  guint wp_listener_id;

  AdwCarousel *carousel;
  GtkWidget *page_media;
  GtkWidget *page_bento;
  GtkWidget *page_rooms;
  GtkWidget *page_diag;

  /* Page 1: Bento Hero Weather */
  GtkImage *weather_icon;
  GtkLabel *weather_loc;
  GtkLabel *weather_temp;
  GtkLabel *weather_hint;
  GtkImage *weather_m_cond_icon;
  GtkLabel *weather_m_cond;
  GtkLabel *weather_m_hum;
  GtkLabel *weather_m_aqi;

  /* Page 1: Bento Hero My Home */
  GtkLabel *home_title;
  GtkWidget *home_dot;
  GtkLabel *home_temp;
  GtkLabel *home_hum;
  GtkLabel *home_target;
  MiniQuickTile home_minis[2];

  /* Page 1: Right Column */
  GtkWidget *photo_area;
  GtkLabel *media_mini_title;
  GtkLabel *media_mini_state;
  GtkWidget *media_mini_btn;
  char *media_mini_payload;
  GtkLabel *voice_mini_state;

  /* Page 0: Media Center */
  GtkLabel *media_hero_title;
  GtkLabel *media_hero_state;
  GtkLabel *media_hero_detail;
  GtkWidget *media_actions_box;

  /* Page 2: Rooms & Full Grid */
  GtkWidget *nav_box;
  GtkFlowBox *grid;
  GtkLabel *empty_label;

  /* Page 3: Diagnostics */
  GtkFlowBox *diag_grid;

  GFileMonitor *monitor;
  GCancellable *cancellable;
  HaDashboardModel *model;
  char *path;
  char *page_id;
  char *nav_sig;
  gint64 file_mtime_sec;
  gint64 file_mtime_nsec;
  gint64 file_size;
  gboolean file_seen;
  gboolean available;
  gboolean initial_scrolled;
  guint initial_scroll_id;
  guint initial_scroll_tries;

  HaDashboardOverlayAction on_open_controls;
  HaDashboardOverlayAction on_open_apps;
  HaDashboardOverlayAction on_open_voice;
  HaDashboardOverlayAction on_open_settings;
  HaDashboardOverlayAction on_open_standby;
  HaDashboardOverlayAction on_open_wallpaper;
  HaDashboardSummaryCallback on_summary;
  HaDashboardDeviceCallback on_open_device_detail;
  gpointer device_user_data;
  HaDashboardOverlayAction on_activity;
  gpointer activity_user_data;
  gpointer user_data;
};

static GtkLabel *
make_label (const char *text, const char *css_class, PangoEllipsizeMode ellipsize, gboolean wrap)
{
  GtkWidget *label = gtk_label_new (text);
  gtk_label_set_xalign (GTK_LABEL (label), 0.0f);
  gtk_label_set_wrap (GTK_LABEL (label), wrap);
  if (wrap)
    gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  if (ellipsize != PANGO_ELLIPSIZE_NONE)
    gtk_label_set_ellipsize (GTK_LABEL (label), ellipsize);
  gtk_widget_set_hexpand (label, TRUE);
  if (css_class != NULL)
    gtk_widget_add_css_class (label, css_class);
  return GTK_LABEL (label);
}

static char *
build_action_payload (const char *card_id, const char *action_id)
{
  g_autoptr (JsonBuilder) builder = json_builder_new ();
  g_autoptr (JsonNode) root = NULL;

  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "card");
  json_builder_add_string_value (builder, card_id);
  json_builder_set_member_name (builder, "action");
  json_builder_add_string_value (builder, action_id);
  json_builder_end_object (builder);
  root = json_builder_get_root (builder);
  return json_to_string (root, FALSE);
}

static void
on_agent_post_done (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (GError) error = NULL;
  GtkWidget *widget = GTK_WIDGET (source);
  (void) user_data;

  if (GTK_IS_WIDGET (widget))
    gtk_widget_remove_css_class (widget, "pending");

  if (!ha_agent_client_post_path_finish (source, result, &error) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
    g_warning ("ha-shell dashboard action failed: %s", error->message);
  }
}

static void
dispatch_card_action (HaLayerDashboard *dash, GtkWidget *widget, const char *payload)
{
  if (payload == NULL || !dash->available)
    return;
  if (widget != NULL)
    gtk_widget_add_css_class (widget, "pending");
  ha_agent_client_post_json_async (G_OBJECT (widget != NULL ? widget : dash->root_overlay),
                                   "/dashboard/action",
                                   payload,
                                   dash->cancellable,
                                   on_agent_post_done,
                                   NULL);
}

static void
on_card_action_clicked (GtkButton *button, HaLayerDashboard *dash)
{
  const char *payload = g_object_get_data (G_OBJECT (button), "ha-action-payload");
  dispatch_card_action (dash, GTK_WIDGET (button), payload);
}

static void
on_card_primary_released (GtkGestureClick *gesture,
                          int              n_press,
                          double           x,
                          double           y,
                          gpointer         user_data)
{
  GtkWidget *tile = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (gesture));
  HaLayerDashboard *dash = user_data;
  const char *payload = g_object_get_data (G_OBJECT (tile), "ha-primary-payload");
  (void) n_press;

  if (x >= 0 && y >= 0 &&
      x <= gtk_widget_get_width (tile) &&
      y <= gtk_widget_get_height (tile)) {
    dispatch_card_action (dash, tile, payload);
  }
}

static void
on_mini_tile_clicked (GtkGestureClick *gesture,
                      int              n_press,
                      double           x,
                      double           y,
                      gpointer         user_data)
{
  GtkWidget *w = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (gesture));
  HaLayerDashboard *dash = user_data;
  int idx = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (w), "ha-mini-index"));
  (void) n_press;
  (void) x;
  (void) y;

  if (idx >= 0 && idx < 2 && dash->home_minis[idx].payload != NULL)
    dispatch_card_action (dash, w, dash->home_minis[idx].payload);
}

static void
on_wallpaper_bg_draw (GtkDrawingArea *area,
                      cairo_t        *cr,
                      int             w,
                      int             h,
                      gpointer        user_data)
{
  HaLayerDashboard *dash = user_data;
  cairo_surface_t *surf;
  int sw, sh;
  (void) area;

  if (dash->wallpaper == NULL || w < 2 || h < 2)
    return;

  if (ha_wallpaper_get_width (dash->wallpaper) != w ||
      ha_wallpaper_get_height (dash->wallpaper) != h)
    ha_wallpaper_set_size (dash->wallpaper, w, h);

  surf = ha_wallpaper_get_base_surface (dash->wallpaper);
  if (surf == NULL)
    return;

  sw = cairo_image_surface_get_width (surf);
  sh = cairo_image_surface_get_height (surf);
  cairo_save (cr);
  cairo_scale (cr, (double) w / (double) sw, (double) h / (double) sh);
  cairo_set_source_surface (cr, surf, 0, 0);
  cairo_pattern_set_filter (cairo_get_source (cr), CAIRO_FILTER_BILINEAR);
  cairo_paint (cr);
  cairo_restore (cr);

  /* Atmospheric top & bottom edge progressive blur for topbar and dock separation */
  ha_cairo_paint_progressive_blur (cr, dash->wallpaper, 0.0, 0.0, (double) w, (double) h,
                                   108.0, 0.0, 0.92);
  ha_cairo_paint_progressive_blur (cr, dash->wallpaper, 0.0, 0.0, (double) w, (double) h,
                                   (double) h - 168.0, (double) h, 0.88);

  /* Subtle top edge darkening for floating topbar legibility */
  cairo_pattern_t *scrim = cairo_pattern_create_linear (0, 0, 0, 72);
  cairo_pattern_add_color_stop_rgba (scrim, 0.0, 0.03, 0.05, 0.09, 0.20);
  cairo_pattern_add_color_stop_rgba (scrim, 1.0, 0.03, 0.05, 0.09, 0.0);
  cairo_set_source (cr, scrim);
  cairo_rectangle (cr, 0, 0, w, 72);
  cairo_fill (cr);
  cairo_pattern_destroy (scrim);
}

static void
on_photo_thumb_draw (GtkDrawingArea *area,
                     cairo_t        *cr,
                     int             w,
                     int             h,
                     gpointer        user_data)
{
  HaLayerDashboard *dash = user_data;
  cairo_surface_t *surf;
  int sw, sh;
  (void) area;

  if (dash->wallpaper == NULL || w < 4 || h < 4)
    return;
  surf = ha_wallpaper_get_base_surface (dash->wallpaper);
  if (surf == NULL)
    return;

  sw = cairo_image_surface_get_width (surf);
  sh = cairo_image_surface_get_height (surf);
  cairo_save (cr);
  ha_cairo_smooth_rounded_rect (cr, 0.5, 0.5, w - 1.0, h - 1.0, HA_RADIUS_HERO);
  cairo_clip (cr);

  cairo_save (cr);
  cairo_scale (cr, (double) w / (double) sw, (double) h / (double) sh);
  cairo_set_source_surface (cr, surf, 0, 0);
  cairo_pattern_set_filter (cairo_get_source (cr), CAIRO_FILTER_BILINEAR);
  cairo_paint (cr);
  cairo_restore (cr);

  /* 3-tier bottom progressive blur so caption floats cleanly without harsh black bar */
  ha_cairo_paint_progressive_blur (cr, dash->wallpaper, 0.0, 0.0, (double) w, (double) h,
                                   h * 0.34, (double) h, 1.0);

  cairo_pattern_t *scrim = cairo_pattern_create_linear (0, h * 0.45, 0, h);
  cairo_pattern_add_color_stop_rgba (scrim, 0.0, 0.0, 0.0, 0.0, 0.0);
  cairo_pattern_add_color_stop_rgba (scrim, 1.0, 0.04, 0.07, 0.12, 0.38);
  cairo_set_source (cr, scrim);
  cairo_paint (cr);
  cairo_pattern_destroy (scrim);
  cairo_restore (cr);

  ha_cairo_smooth_rounded_rect (cr, 0.5, 0.5, w - 1.0, h - 1.0, HA_RADIUS_HERO);
  cairo_set_source_rgba (cr, 0.95, 0.97, 1.0, 0.22);
  cairo_set_line_width (cr, 1.0);
  cairo_stroke (cr);
}

static void
on_wallpaper_changed (HaWallpaper *wp, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) wp;
  if (GTK_IS_WIDGET (dash->wallpaper_area))
    gtk_widget_queue_draw (dash->wallpaper_area);
  if (GTK_IS_WIDGET (dash->photo_area))
    gtk_widget_queue_draw (dash->photo_area);
}

static void
on_carousel_page_changed (AdwCarousel *carousel, guint index, HaLayerDashboard *dash)
{
  (void) carousel;
  (void) index;
  if (dash->wallpaper != NULL)
    ha_wallpaper_touch (dash->wallpaper);
}

static gboolean
on_initial_scroll_tick (gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  if (dash->initial_scrolled || dash->page_bento == NULL) {
    dash->initial_scroll_id = 0;
    return G_SOURCE_REMOVE;
  }
  if (gtk_widget_get_width (GTK_WIDGET (dash->carousel)) <= 100 &&
      ++dash->initial_scroll_tries < 40) {
    return G_SOURCE_CONTINUE;
  }

  dash->initial_scrolled = TRUE;
  adw_carousel_scroll_to (dash->carousel, dash->page_bento, FALSE);
  if (dash->wallpaper != NULL)
    ha_wallpaper_touch (dash->wallpaper);
  dash->initial_scroll_id = 0;
  return G_SOURCE_REMOVE;
}

static void
on_dashboard_mapped (GtkWidget *widget, HaLayerDashboard *dash)
{
  (void) widget;
  if (!dash->initial_scrolled && dash->page_bento != NULL && dash->initial_scroll_id == 0)
    dash->initial_scroll_id = g_timeout_add (25, on_initial_scroll_tick, dash);
}

static void
on_dock_drag_end (GtkGestureDrag   *gesture,
                  double            offset_x,
                  double            offset_y,
                  HaLayerDashboard *dash)
{
  (void) gesture;
  if (offset_y <= -36.0 && fabs (offset_y) > fabs (offset_x) && dash->on_open_apps != NULL)
    dash->on_open_apps (dash->user_data);
}

static void
on_scroll_page_clicked (GtkWidget *btn, HaLayerDashboard *dash)
{
  int idx = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (btn), "ha-carousel-idx"));
  ha_layer_dashboard_scroll_to_page (dash, (guint) idx);
}

static void
on_view_home_released (GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) gesture;
  (void) n_press;
  (void) x;
  (void) y;
  ha_layer_dashboard_scroll_to_page (dash, 2);
}

static void
on_photo_card_released (GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) gesture;
  (void) n_press;
  (void) x;
  (void) y;
  if (dash->on_open_wallpaper != NULL)
    dash->on_open_wallpaper (dash->user_data);
}

static void
on_media_mini_card_released (GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) gesture;
  (void) n_press;
  (void) x;
  (void) y;
  ha_layer_dashboard_scroll_to_page (dash, 0);
}

static void
on_media_mini_btn_clicked (GtkButton *button, HaLayerDashboard *dash)
{
  (void) button;
  if (dash->media_mini_payload != NULL)
    dispatch_card_action (dash, GTK_WIDGET (button), dash->media_mini_payload);
}

static void
on_voice_card_released (GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) gesture;
  (void) n_press;
  (void) x;
  (void) y;
  if (dash->on_open_voice != NULL)
    dash->on_open_voice (dash->user_data);
}

static void
on_open_apps_cb (GtkButton *btn, HaLayerDashboard *dash)
{
  (void) btn;
  if (dash->on_open_apps != NULL)
    dash->on_open_apps (dash->user_data);
}

static void
on_open_settings_cb (GtkButton *btn, HaLayerDashboard *dash)
{
  (void) btn;
  if (dash->on_open_settings != NULL)
    dash->on_open_settings (dash->user_data);
}

static void
on_open_standby_cb (GtkButton *btn, HaLayerDashboard *dash)
{
  (void) btn;
  if (dash->on_open_standby != NULL)
    dash->on_open_standby (dash->user_data);
}

static void
on_open_voice_cb (GtkButton *btn, HaLayerDashboard *dash)
{
  (void) btn;
  if (dash->on_open_voice != NULL)
    dash->on_open_voice (dash->user_data);
}

static void
on_open_controls_cb (GtkButton *btn, HaLayerDashboard *dash)
{
  (void) btn;
  if (dash->on_open_controls != NULL)
    dash->on_open_controls (dash->user_data);
}

static void
on_open_wallpaper_cb (GtkButton *btn, HaLayerDashboard *dash)
{
  (void) btn;
  if (dash->on_open_wallpaper != NULL)
    dash->on_open_wallpaper (dash->user_data);
}

static void
on_mini_pwr_clicked (GtkButton *btn, HaLayerDashboard *dash)
{
  int idx = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (btn), "ha-mini-index"));
  if (idx >= 0 && idx < 2 && dash->home_minis[idx].payload != NULL)
    dispatch_card_action (dash, dash->home_minis[idx].wrapper, dash->home_minis[idx].payload);
}

static JsonNode *
box_card_node (JsonObject *card)
{
  JsonNode *node = json_node_new (JSON_NODE_OBJECT);
  json_node_set_object (node, card);
  return node;
}

static void
on_card_detail_clicked (GtkButton *btn, HaLayerDashboard *dash)
{
  JsonNode *node = g_object_get_data (G_OBJECT (btn), "ha-card-node");
  if (node == NULL || dash->on_open_device_detail == NULL)
    return;
  if (JSON_NODE_HOLDS_OBJECT (node))
    dash->on_open_device_detail (json_node_get_object (node), dash->device_user_data);
}

static void
on_mini_detail_clicked (GtkButton *btn, HaLayerDashboard *dash)
{
  int idx = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (btn), "ha-mini-index"));
  if (idx < 0 || idx >= 2 || dash->on_open_device_detail == NULL)
    return;
  if (dash->home_minis[idx].card_node != NULL &&
      JSON_NODE_HOLDS_OBJECT (dash->home_minis[idx].card_node)) {
    dash->on_open_device_detail (json_node_get_object (dash->home_minis[idx].card_node),
                                 dash->device_user_data);
  }
}

static gboolean
on_dash_capture_event (GtkEventControllerLegacy *ctrl,
                       GdkEvent                 *event,
                       HaLayerDashboard         *dash)
{
  GdkEventType et;
  (void) ctrl;
  if (dash->on_activity == NULL || event == NULL)
    return GDK_EVENT_PROPAGATE;
  et = gdk_event_get_event_type (event);
  if (et == GDK_BUTTON_PRESS || et == GDK_TOUCH_BEGIN ||
      et == GDK_SCROLL || et == GDK_KEY_PRESS || et == GDK_MOTION_NOTIFY) {
    dash->on_activity (dash->activity_user_data);
  }
  return GDK_EVENT_PROPAGATE;
}

static GtkWidget *
build_device_tile (HaLayerDashboard *dash, JsonObject *card)
{
  GtkWidget *inner = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *header = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *footer = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *actions_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *glass;
  GtkImage *icon;
  GtkLabel *title, *value, *detail;
  GtkWidget *more_btn;
  const char *card_id = ha_dashboard_string (card, "id");
  const char *icon_name = ha_dashboard_string (card, "icon");
  const char *val_str = ha_dashboard_string (card, "value");
  const char *det_str = ha_dashboard_string (card, "detail");
  gboolean available = ha_dashboard_bool (card, "available");
  gboolean active = ha_dashboard_bool (card, "active");
  gboolean pending = ha_dashboard_bool (card, "pending");
  gboolean locked = ha_dashboard_bool (card, "locked");
  gboolean can_act = available && !locked && !pending;
  JsonArray *actions = ha_dashboard_array (card, "actions");
  const char *primary_id = NULL;

  gtk_widget_add_css_class (inner, "bento-device-inner");

  icon = GTK_IMAGE (gtk_image_new_from_icon_name (*icon_name ? icon_name : "kukui-sensor-symbolic"));
  gtk_image_set_pixel_size (icon, 20);
  title = make_label (ha_dashboard_string (card, "title"), "bento-card-head", PANGO_ELLIPSIZE_END, FALSE);
  more_btn = gtk_button_new_from_icon_name ("open-menu-symbolic");
  gtk_widget_add_css_class (more_btn, "bento-detail-btn");
  g_object_set_data_full (G_OBJECT (more_btn), "ha-card-node",
                          box_card_node (card), (GDestroyNotify) json_node_free);
  g_signal_connect (more_btn, "clicked", G_CALLBACK (on_card_detail_clicked), dash);
  gtk_box_append (GTK_BOX (header), GTK_WIDGET (icon));
  gtk_box_append (GTK_BOX (header), GTK_WIDGET (title));
  gtk_box_append (GTK_BOX (header), more_btn);
  gtk_box_append (GTK_BOX (inner), header);

  value = make_label (*val_str ? val_str : "--", "bento-device-value", PANGO_ELLIPSIZE_END, FALSE);
  gtk_box_append (GTK_BOX (inner), GTK_WIDGET (value));

  detail = make_label (*det_str ? det_str : " ", "bento-card-meta", PANGO_ELLIPSIZE_END, FALSE);
  gtk_box_append (GTK_BOX (footer), GTK_WIDGET (detail));

  for (guint a = 0; actions != NULL && a < json_array_get_length (actions); a++) {
    JsonObject *act = json_array_get_object_element (actions, a);
    const char *act_id = ha_dashboard_string (act, "id");
    const char *act_icon = ha_dashboard_string (act, "icon");
    GtkWidget *btn = gtk_button_new_from_icon_name (*act_icon ? act_icon : "kukui-power-symbolic");

    if (ha_dashboard_bool (act, "primary") && primary_id == NULL)
      primary_id = act_id;

    gtk_widget_add_css_class (btn, "bento-action-btn");
    gtk_widget_set_sensitive (btn, can_act);
    g_object_set_data_full (G_OBJECT (btn), "ha-action-payload", build_action_payload (card_id, act_id), g_free);
    g_signal_connect (btn, "clicked", G_CALLBACK (on_card_action_clicked), dash);
    gtk_box_append (GTK_BOX (actions_box), btn);
  }

  gtk_box_append (GTK_BOX (footer), actions_box);
  gtk_box_append (GTK_BOX (inner), footer);

  glass = ha_glass_wrap (dash->wallpaper, dash->root_overlay, HA_RADIUS_CARD, inner);
  gtk_widget_set_size_request (glass, -1, 118);
  if (active)
    gtk_widget_add_css_class (glass, "active");
  if (!available)
    gtk_widget_add_css_class (glass, "unavailable");
  if (pending)
    gtk_widget_add_css_class (glass, "pending");

  if (can_act && primary_id != NULL) {
    GtkGesture *click = gtk_gesture_click_new ();
    g_object_set_data_full (G_OBJECT (glass), "ha-primary-payload", build_action_payload (card_id, primary_id), g_free);
    g_signal_connect (click, "released", G_CALLBACK (on_card_primary_released), dash);
    gtk_widget_add_controller (glass, GTK_EVENT_CONTROLLER (click));
  }

  return glass;
}

static void render_active_page (HaLayerDashboard *dash);

static void
on_page_tab_clicked (GtkButton *button, HaLayerDashboard *dash)
{
  const char *pid = g_object_get_data (G_OBJECT (button), "ha-page-id");
  if (pid == NULL)
    return;
  g_free (dash->page_id);
  dash->page_id = g_strdup (pid);
  render_active_page (dash);
}

static void
sync_nav_buttons (HaLayerDashboard *dash, JsonArray *pages, const char *active_id)
{
  g_autoptr (GString) sig = g_string_new ("");
  GtkWidget *child;

  for (guint p = 0; pages != NULL && p < json_array_get_length (pages); p++) {
    JsonObject *page = json_array_get_object_element (pages, p);
    g_string_append_printf (sig, "%s:%s|",
                            ha_dashboard_string (page, "id"),
                            ha_dashboard_string (page, "title"));
  }

  if (g_strcmp0 (sig->str, dash->nav_sig) != 0) {
    g_free (dash->nav_sig);
    dash->nav_sig = g_strdup (sig->str);

    while ((child = gtk_widget_get_first_child (dash->nav_box)) != NULL)
      gtk_box_remove (GTK_BOX (dash->nav_box), child);

    for (guint p = 0; pages != NULL && p < json_array_get_length (pages); p++) {
      JsonObject *page = json_array_get_object_element (pages, p);
      const char *pid = ha_dashboard_string (page, "id");
      const char *ptitle = ha_dashboard_string (page, "title");
      GtkWidget *btn = gtk_button_new_with_label (*ptitle ? ptitle : pid);
      gtk_widget_add_css_class (btn, "ha-pill-button");
      g_object_set_data_full (G_OBJECT (btn), "ha-page-id", g_strdup (pid), g_free);
      g_signal_connect (btn, "clicked", G_CALLBACK (on_page_tab_clicked), dash);
      gtk_box_append (GTK_BOX (dash->nav_box), btn);
    }
  }

  for (child = gtk_widget_get_first_child (dash->nav_box);
       child != NULL;
       child = gtk_widget_get_next_sibling (child)) {
    const char *pid = g_object_get_data (G_OBJECT (child), "ha-page-id");
    if (g_strcmp0 (pid, active_id) == 0)
      gtk_widget_add_css_class (child, "active");
    else
      gtk_widget_remove_css_class (child, "active");
  }
}

static void
render_active_page (HaLayerDashboard *dash)
{
  JsonObject *root, *page;
  JsonArray *pages, *cards;

  if (dash->model == NULL || dash->model->root == NULL)
    return;

  root = json_node_get_object (dash->model->root);
  pages = ha_dashboard_array (root, "pages");
  if (pages == NULL || json_array_get_length (pages) == 0)
    return;

  page = json_array_get_object_element (pages, 0);
  for (guint p = 0; p < json_array_get_length (pages); p++) {
    JsonObject *cand = json_array_get_object_element (pages, p);
    if (g_strcmp0 (dash->page_id, ha_dashboard_string (cand, "id")) == 0) {
      page = cand;
      break;
    }
  }

  sync_nav_buttons (dash, pages, ha_dashboard_string (page, "id"));
  gtk_flow_box_remove_all (dash->grid);

  cards = ha_dashboard_array (page, "cards");
  for (guint c = 0; cards != NULL && c < json_array_get_length (cards); c++) {
    JsonObject *card = json_array_get_object_element (cards, c);
    gtk_flow_box_append (dash->grid, build_device_tile (dash, card));
  }
}

static void
on_dashboard_dir_changed (GFileMonitor      *monitor,
                          GFile             *file,
                          GFile             *other_file,
                          GFileMonitorEvent  event_type,
                          HaLayerDashboard  *dash)
{
  g_autofree char *name = NULL;
  (void) monitor;
  (void) other_file;
  (void) event_type;

  name = file != NULL ? g_file_get_basename (file) : NULL;
  if (name == NULL || g_strcmp0 (name, "dashboard.json") == 0)
    ha_layer_dashboard_refresh (dash);
}

static GtkWidget *
make_metric_col (const char *icon_name, GtkImage **out_icon, GtkLabel **out_value, const char *cap_text)
{
  GtkWidget *col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 3);
  GtkWidget *ic = gtk_image_new_from_icon_name (icon_name);
  GtkLabel *val = GTK_LABEL (gtk_label_new ("--"));
  GtkLabel *cap = GTK_LABEL (gtk_label_new (cap_text));

  gtk_widget_set_hexpand (col, TRUE);
  gtk_widget_set_halign (col, GTK_ALIGN_CENTER);
  gtk_image_set_pixel_size (GTK_IMAGE (ic), 18);
  gtk_widget_add_css_class (GTK_WIDGET (val), "bento-metric-val");
  gtk_widget_add_css_class (GTK_WIDGET (cap), "bento-metric-cap");
  gtk_box_append (GTK_BOX (col), ic);
  gtk_box_append (GTK_BOX (col), GTK_WIDGET (val));
  gtk_box_append (GTK_BOX (col), GTK_WIDGET (cap));
  if (out_icon != NULL)
    *out_icon = GTK_IMAGE (ic);
  *out_value = val;
  return col;
}

static GtkWidget *
make_shortcut_tile (HaLayerDashboard *dash,
                    const char       *icon_name,
                    const char       *label_text,
                    const char       *tile_class,
                    GCallback         cb,
                    gpointer          user_data,
                    int               carousel_idx)
{
  GtkWidget *btn = gtk_button_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *badge = ha_glass_icon_new (dash->wallpaper,
                                        dash->root_overlay,
                                        icon_name,
                                        ha_glass_tint_from_class (tile_class),
                                        64,
                                        28,
                                        HA_RADIUS_ICON_SHORTCUT);
  GtkWidget *lbl = gtk_label_new (label_text);

  gtk_widget_add_css_class (btn, "hv-shortcut-btn");
  gtk_widget_set_halign (box, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (lbl, "hv-shortcut-label");
  gtk_box_append (GTK_BOX (box), badge);
  gtk_box_append (GTK_BOX (box), lbl);
  gtk_button_set_child (GTK_BUTTON (btn), box);
  if (carousel_idx >= 0)
    g_object_set_data (G_OBJECT (btn), "ha-carousel-idx", GINT_TO_POINTER (carousel_idx));
  g_signal_connect (btn, "clicked", cb, user_data);
  return btn;
}

static GtkWidget *
build_bento_page (HaLayerDashboard *dash)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 18);
  GtkWidget *hero_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16);

  gtk_widget_set_valign (page, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (page, TRUE);
  gtk_widget_set_vexpand (page, TRUE);

  gtk_box_set_homogeneous (GTK_BOX (hero_row), TRUE);

  /* Column 1: Weather Glass Widget */
  GtkWidget *w_inner = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);
  GtkWidget *w_top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *w_metrics = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  dash->weather_icon = GTK_IMAGE (gtk_image_new_from_icon_name ("kukui-weather-sunny-symbolic"));
  gtk_image_set_pixel_size (dash->weather_icon, 22);
  dash->weather_loc = make_label (zh ? "室外天气" : "Outdoor Weather", "bento-card-head", PANGO_ELLIPSIZE_END, FALSE);
  gtk_box_append (GTK_BOX (w_top), GTK_WIDGET (dash->weather_icon));
  gtk_box_append (GTK_BOX (w_top), GTK_WIDGET (dash->weather_loc));
  dash->weather_temp = make_label ("--°", "hv-weather-temp", PANGO_ELLIPSIZE_END, FALSE);
  dash->weather_hint = make_label ("", "bento-card-meta", PANGO_ELLIPSIZE_END, FALSE);
  gtk_widget_set_vexpand (GTK_WIDGET (dash->weather_hint), TRUE);

  gtk_box_append (GTK_BOX (w_metrics), make_metric_col ("kukui-weather-sunny-symbolic", &dash->weather_m_cond_icon, &dash->weather_m_cond, zh ? "天气" : "Sky"));
  gtk_box_append (GTK_BOX (w_metrics), make_metric_col ("weather-showers-symbolic", NULL, &dash->weather_m_hum, zh ? "湿度" : "Humidity"));
  gtk_box_append (GTK_BOX (w_metrics), make_metric_col ("weather-windy-symbolic", NULL, &dash->weather_m_aqi, zh ? "空气质量" : "AQI"));

  gtk_widget_add_css_class (w_inner, "hv-hero-pad");
  gtk_box_append (GTK_BOX (w_inner), w_top);
  gtk_box_append (GTK_BOX (w_inner), GTK_WIDGET (dash->weather_temp));
  gtk_box_append (GTK_BOX (w_inner), GTK_WIDGET (dash->weather_hint));
  gtk_box_append (GTK_BOX (w_inner), w_metrics);
  GtkWidget *w_card = ha_glass_wrap (dash->wallpaper, dash->root_overlay, HA_RADIUS_HERO, w_inner);
  gtk_widget_set_hexpand (w_card, TRUE);
  gtk_widget_set_vexpand (w_card, TRUE);
  gtk_widget_set_size_request (w_card, -1, 304);

  /* Column 2: My Home Glass Widget */
  GtkWidget *h_inner = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  GtkWidget *h_top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *h_badge = ha_glass_icon_new (dash->wallpaper,
                                          dash->root_overlay,
                                          "user-home-symbolic",
                                          HA_GLASS_TINT_AMBER,
                                          32,
                                          16,
                                          HA_RADIUS_ICON_SM);
  GtkWidget *h_temps = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 18);
  GtkWidget *h_tcol = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *h_hcol = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *h_minis_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *h_footer = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);

  gtk_widget_set_halign (h_badge, GTK_ALIGN_START);
  gtk_widget_set_valign (h_badge, GTK_ALIGN_CENTER);

  dash->home_title = make_label (zh ? "我的家" : "My Home", "bento-card-head", PANGO_ELLIPSIZE_END, FALSE);
  dash->home_dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_size_request (dash->home_dot, 8, 8);
  gtk_widget_set_valign (dash->home_dot, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (dash->home_dot, "ha-status-dot");
  gtk_box_append (GTK_BOX (h_top), h_badge);
  gtk_box_append (GTK_BOX (h_top), GTK_WIDGET (dash->home_title));
  gtk_box_append (GTK_BOX (h_top), dash->home_dot);

  dash->home_temp = make_label ("--°", "hv-home-big", PANGO_ELLIPSIZE_END, FALSE);
  gtk_box_append (GTK_BOX (h_tcol), GTK_WIDGET (dash->home_temp));
  gtk_box_append (GTK_BOX (h_tcol), GTK_WIDGET (make_label (zh ? "室内温度" : "Indoor", "bento-metric-cap", PANGO_ELLIPSIZE_END, FALSE)));
  dash->home_hum = make_label ("--%", "hv-home-big", PANGO_ELLIPSIZE_END, FALSE);
  gtk_box_append (GTK_BOX (h_hcol), GTK_WIDGET (dash->home_hum));
  gtk_box_append (GTK_BOX (h_hcol), GTK_WIDGET (make_label (zh ? "相对湿度" : "Humidity", "bento-metric-cap", PANGO_ELLIPSIZE_END, FALSE)));
  gtk_box_append (GTK_BOX (h_temps), h_tcol);
  gtk_box_append (GTK_BOX (h_temps), h_hcol);

  gtk_box_set_homogeneous (GTK_BOX (h_minis_row), TRUE);
  for (int i = 0; i < 2; i++) {
    GtkWidget *m_inner = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *m_top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *m_bot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *m_pwr = gtk_button_new_from_icon_name ("kukui-power-symbolic");
    GtkWidget *m_more = gtk_button_new_from_icon_name ("view-more-symbolic");
    GtkWidget *m_wrap;
    GtkGesture *click = gtk_gesture_click_new ();

    gtk_widget_add_css_class (m_inner, "hv-mini-pad");
    dash->home_minis[i].icon = GTK_IMAGE (gtk_image_new_from_icon_name ("kukui-light-symbolic"));
    gtk_image_set_pixel_size (dash->home_minis[i].icon, 18);
    gtk_widget_set_hexpand (GTK_WIDGET (dash->home_minis[i].icon), TRUE);
    gtk_widget_set_halign (GTK_WIDGET (dash->home_minis[i].icon), GTK_ALIGN_START);

    gtk_widget_add_css_class (m_pwr, "hv-mini-pwr-btn");
    g_object_set_data (G_OBJECT (m_pwr), "ha-mini-index", GINT_TO_POINTER (i));
    g_signal_connect (m_pwr, "clicked", G_CALLBACK (on_mini_pwr_clicked), dash);
    gtk_box_append (GTK_BOX (m_top), GTK_WIDGET (dash->home_minis[i].icon));
    gtk_box_append (GTK_BOX (m_top), m_pwr);

    dash->home_minis[i].title = make_label ("--", "bento-card-meta", PANGO_ELLIPSIZE_END, FALSE);
    gtk_widget_set_vexpand (GTK_WIDGET (dash->home_minis[i].title), TRUE);
    gtk_widget_set_valign (GTK_WIDGET (dash->home_minis[i].title), GTK_ALIGN_END);

    dash->home_minis[i].value = make_label ("--", "bento-metric-cap", PANGO_ELLIPSIZE_END, FALSE);
    gtk_widget_add_css_class (m_more, "bento-detail-btn");
    g_object_set_data (G_OBJECT (m_more), "ha-mini-index", GINT_TO_POINTER (i));
    g_signal_connect (m_more, "clicked", G_CALLBACK (on_mini_detail_clicked), dash);
    dash->home_minis[i].detail_btn = m_more;
    gtk_box_append (GTK_BOX (m_bot), GTK_WIDGET (dash->home_minis[i].value));
    gtk_box_append (GTK_BOX (m_bot), m_more);

    gtk_box_append (GTK_BOX (m_inner), m_top);
    gtk_box_append (GTK_BOX (m_inner), GTK_WIDGET (dash->home_minis[i].title));
    gtk_box_append (GTK_BOX (m_inner), m_bot);

    m_wrap = ha_glass_wrap (dash->wallpaper, dash->root_overlay, HA_RADIUS_MINI_TILE, m_inner);
    gtk_widget_add_css_class (m_wrap, "hv-mini-tile");
    gtk_widget_set_size_request (m_wrap, -1, 88);
    g_object_set_data (G_OBJECT (m_wrap), "ha-mini-index", GINT_TO_POINTER (i));
    g_signal_connect (click, "released", G_CALLBACK (on_mini_tile_clicked), dash);
    gtk_widget_add_controller (m_wrap, GTK_EVENT_CONTROLLER (click));

    dash->home_minis[i].wrapper = m_wrap;
    gtk_box_append (GTK_BOX (h_minis_row), m_wrap);
  }

  dash->home_target = make_label (zh ? "查看你的家" : "View Home", "bento-card-meta", PANGO_ELLIPSIZE_END, FALSE);
  GtkWidget *h_chev = gtk_image_new_from_icon_name ("go-next-symbolic");
  gtk_box_append (GTK_BOX (h_footer), GTK_WIDGET (dash->home_target));
  gtk_box_append (GTK_BOX (h_footer), h_chev);
  GtkGesture *view_home_tap = gtk_gesture_click_new ();
  g_signal_connect (view_home_tap, "released", G_CALLBACK (on_view_home_released), dash);
  gtk_widget_add_controller (h_footer, GTK_EVENT_CONTROLLER (view_home_tap));

  gtk_widget_add_css_class (h_inner, "hv-hero-pad");
  gtk_box_append (GTK_BOX (h_inner), h_top);
  gtk_box_append (GTK_BOX (h_inner), h_temps);
  gtk_box_append (GTK_BOX (h_inner), h_minis_row);
  gtk_box_append (GTK_BOX (h_inner), h_footer);
  GtkWidget *h_card = ha_glass_wrap (dash->wallpaper, dash->root_overlay, HA_RADIUS_HERO, h_inner);
  gtk_widget_set_hexpand (h_card, TRUE);
  gtk_widget_set_vexpand (h_card, TRUE);
  gtk_widget_set_size_request (h_card, -1, 304);

  /* Column 3: Top Photo Card + Bottom Dual Square Tiles (Media + Voice) */
  GtkWidget *right_col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);
  gtk_widget_set_hexpand (right_col, TRUE);
  gtk_widget_set_vexpand (right_col, TRUE);
  gtk_widget_set_size_request (right_col, -1, 304);

  GtkWidget *photo_overlay = gtk_overlay_new ();
  GtkWidget *photo_labels = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkGesture *photo_tap = gtk_gesture_click_new ();

  dash->photo_area = gtk_drawing_area_new ();
  gtk_widget_set_hexpand (dash->photo_area, TRUE);
  gtk_widget_set_vexpand (dash->photo_area, TRUE);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (dash->photo_area), on_photo_thumb_draw, dash, NULL);
  gtk_widget_set_valign (photo_labels, GTK_ALIGN_END);
  gtk_widget_set_margin_start (photo_labels, 16);
  gtk_widget_set_margin_bottom (photo_labels, 12);
  gtk_box_append (GTK_BOX (photo_labels), GTK_WIDGET (make_label (zh ? "回忆" : "Memories", "bento-metric-cap", PANGO_ELLIPSIZE_END, FALSE)));
  gtk_box_append (GTK_BOX (photo_labels), GTK_WIDGET (make_label (zh ? "桌面壁纸与相册" : "Wallpaper & Photos", "bento-card-head", PANGO_ELLIPSIZE_END, FALSE)));
  gtk_overlay_set_child (GTK_OVERLAY (photo_overlay), dash->photo_area);
  gtk_overlay_add_overlay (GTK_OVERLAY (photo_overlay), photo_labels);
  gtk_widget_set_overflow (photo_overlay, GTK_OVERFLOW_HIDDEN);
  gtk_widget_set_hexpand (photo_overlay, TRUE);
  gtk_widget_set_vexpand (photo_overlay, TRUE);
  gtk_widget_set_size_request (photo_overlay, -1, 144);
  g_signal_connect (photo_tap, "released", G_CALLBACK (on_photo_card_released), dash);
  gtk_widget_add_controller (photo_overlay, GTK_EVENT_CONTROLLER (photo_tap));

  GtkWidget *sub_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
  gtk_box_set_homogeneous (GTK_BOX (sub_row), TRUE);
  gtk_widget_set_vexpand (sub_row, TRUE);

  /* Media square card */
  GtkWidget *m_card_in = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *m_card_top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *m_card_wrap;
  GtkGesture *media_tap = gtk_gesture_click_new ();

  gtk_widget_add_css_class (m_card_in, "hv-mini-pad");
  dash->media_mini_title = make_label ("HomePod", "bento-card-head", PANGO_ELLIPSIZE_END, FALSE);
  dash->media_mini_state = make_label (zh ? "空闲" : "Idle", "bento-card-meta", PANGO_ELLIPSIZE_END, FALSE);
  gtk_widget_set_vexpand (GTK_WIDGET (dash->media_mini_state), TRUE);
  dash->media_mini_btn = gtk_button_new_from_icon_name ("kukui-play-symbolic");
  gtk_widget_add_css_class (dash->media_mini_btn, "hv-media-play-btn");
  gtk_widget_set_halign (dash->media_mini_btn, GTK_ALIGN_START);
  g_signal_connect (dash->media_mini_btn, "clicked", G_CALLBACK (on_media_mini_btn_clicked), dash);
  gtk_box_append (GTK_BOX (m_card_top), GTK_WIDGET (gtk_image_new_from_icon_name ("kukui-media-symbolic")));
  gtk_box_append (GTK_BOX (m_card_top), GTK_WIDGET (dash->media_mini_title));
  gtk_box_append (GTK_BOX (m_card_in), m_card_top);
  gtk_box_append (GTK_BOX (m_card_in), GTK_WIDGET (dash->media_mini_state));
  gtk_box_append (GTK_BOX (m_card_in), dash->media_mini_btn);
  m_card_wrap = ha_glass_wrap (dash->wallpaper, dash->root_overlay, HA_RADIUS_CARD, m_card_in);
  gtk_widget_add_css_class (m_card_wrap, "hv-media-accent");
  gtk_widget_set_vexpand (m_card_wrap, TRUE);
  gtk_widget_set_size_request (m_card_wrap, -1, 146);
  g_signal_connect (media_tap, "released", G_CALLBACK (on_media_mini_card_released), dash);
  gtk_widget_add_controller (m_card_wrap, GTK_EVENT_CONTROLLER (media_tap));

  /* Voice square card */
  GtkWidget *v_card_in = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *v_card_top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *v_card_wrap;
  GtkGesture *voice_tap = gtk_gesture_click_new ();

  gtk_widget_add_css_class (v_card_in, "hv-mini-pad");
  gtk_box_append (GTK_BOX (v_card_top), GTK_WIDGET (gtk_image_new_from_icon_name ("kukui-mic-symbolic")));
  gtk_box_append (GTK_BOX (v_card_top), GTK_WIDGET (make_label (zh ? "语音助手" : "Voice", "bento-card-head", PANGO_ELLIPSIZE_END, FALSE)));
  dash->voice_mini_state = make_label (zh ? "待命 · 轻触唤醒" : "Ready · Tap to talk", "bento-card-meta", PANGO_ELLIPSIZE_END, TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (dash->voice_mini_state), TRUE);
  gtk_box_append (GTK_BOX (v_card_in), v_card_top);
  gtk_box_append (GTK_BOX (v_card_in), GTK_WIDGET (dash->voice_mini_state));
  gtk_box_append (GTK_BOX (v_card_in), GTK_WIDGET (make_label (zh ? "本地语音助手" : "Voice Assistant", "bento-metric-cap", PANGO_ELLIPSIZE_END, FALSE)));
  v_card_wrap = ha_glass_wrap (dash->wallpaper, dash->root_overlay, HA_RADIUS_CARD, v_card_in);
  gtk_widget_add_css_class (v_card_wrap, "hv-voice-accent");
  gtk_widget_set_vexpand (v_card_wrap, TRUE);
  gtk_widget_set_size_request (v_card_wrap, -1, 146);
  g_signal_connect (voice_tap, "released", G_CALLBACK (on_voice_card_released), dash);
  gtk_widget_add_controller (v_card_wrap, GTK_EVENT_CONTROLLER (voice_tap));

  gtk_box_append (GTK_BOX (sub_row), m_card_wrap);
  gtk_box_append (GTK_BOX (sub_row), v_card_wrap);
  gtk_box_append (GTK_BOX (right_col), photo_overlay);
  gtk_box_append (GTK_BOX (right_col), sub_row);

  gtk_box_append (GTK_BOX (hero_row), w_card);
  gtk_box_append (GTK_BOX (hero_row), h_card);
  gtk_box_append (GTK_BOX (hero_row), right_col);

  /* Quick Shortcuts Row (unique utilities complementing the Dock) */
  GtkWidget *shortcuts = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 32);
  gtk_widget_set_halign (shortcuts, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (shortcuts), make_shortcut_tile (dash, "preferences-system-time-symbolic", zh ? "待机表盘" : "Standby", "badge-indigo", G_CALLBACK (on_open_standby_cb), dash, -1));
  gtk_box_append (GTK_BOX (shortcuts), make_shortcut_tile (dash, "audio-input-microphone-symbolic", zh ? "语音助手" : "Voice", "badge-teal", G_CALLBACK (on_open_voice_cb), dash, -1));
  gtk_box_append (GTK_BOX (shortcuts), make_shortcut_tile (dash, "preferences-other-symbolic", zh ? "控制中心" : "Controls", "badge-blue", G_CALLBACK (on_open_controls_cb), dash, -1));
  gtk_box_append (GTK_BOX (shortcuts), make_shortcut_tile (dash, "image-x-generic-symbolic", zh ? "壁纸外观" : "Wallpaper", "badge-amber", G_CALLBACK (on_open_wallpaper_cb), dash, -1));
  gtk_box_append (GTK_BOX (shortcuts), make_shortcut_tile (dash, "kukui-sensor-symbolic", zh ? "系统状态" : "Status", "badge-slate", G_CALLBACK (on_scroll_page_clicked), dash, 3));

  gtk_box_append (GTK_BOX (page), hero_row);
  gtk_box_append (GTK_BOX (page), shortcuts);
  return page;
}

static GtkWidget *
build_media_page (HaLayerDashboard *dash)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 16);
  GtkWidget *inner = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);
  GtkWidget *top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *ic = gtk_image_new_from_icon_name ("kukui-media-symbolic");
  GtkWidget *card;

  gtk_widget_set_halign (page, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (page, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (page, TRUE);
  gtk_widget_set_vexpand (page, TRUE);

  gtk_widget_add_css_class (inner, "hv-hero-pad");
  gtk_image_set_pixel_size (GTK_IMAGE (ic), 36);
  dash->media_hero_title = make_label ("HomePod mini", "ha-overlay-title", PANGO_ELLIPSIZE_END, FALSE);
  gtk_box_append (GTK_BOX (top), ic);
  gtk_box_append (GTK_BOX (top), GTK_WIDGET (dash->media_hero_title));

  dash->media_hero_state = make_label (zh ? "空闲" : "Idle", "hv-home-big", PANGO_ELLIPSIZE_END, FALSE);
  dash->media_hero_detail = make_label (zh ? "等待媒体状态…" : "Waiting for media…", "bento-card-meta", PANGO_ELLIPSIZE_END, FALSE);
  dash->media_actions_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_box_set_homogeneous (GTK_BOX (dash->media_actions_box), TRUE);

  gtk_box_append (GTK_BOX (inner), top);
  gtk_box_append (GTK_BOX (inner), GTK_WIDGET (dash->media_hero_state));
  gtk_box_append (GTK_BOX (inner), GTK_WIDGET (dash->media_hero_detail));
  gtk_box_append (GTK_BOX (inner), dash->media_actions_box);

  card = ha_glass_wrap (dash->wallpaper, dash->root_overlay, HA_RADIUS_HERO, inner);
  gtk_widget_set_size_request (card, 640, 290);
  gtk_box_append (GTK_BOX (page), card);
  return page;
}

static GtkWidget *
build_rooms_page (HaLayerDashboard *dash)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  GtkWidget *scroll = gtk_scrolled_window_new ();

  gtk_widget_set_hexpand (page, TRUE);
  gtk_widget_set_vexpand (page, TRUE);

  dash->nav_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_box_append (GTK_BOX (page), dash->nav_box);

  dash->empty_label = make_label (zh ? "正在等待 kukui-display dashboard.json…" : "Waiting for dashboard.json…",
                                  "bento-card-meta",
                                  PANGO_ELLIPSIZE_NONE,
                                  TRUE);
  gtk_box_append (GTK_BOX (page), GTK_WIDGET (dash->empty_label));

  dash->grid = GTK_FLOW_BOX (gtk_flow_box_new ());
  gtk_flow_box_set_selection_mode (dash->grid, GTK_SELECTION_NONE);
  gtk_flow_box_set_homogeneous (dash->grid, TRUE);
  gtk_flow_box_set_min_children_per_line (dash->grid, 2);
  gtk_flow_box_set_max_children_per_line (dash->grid, 3);
  gtk_flow_box_set_column_spacing (dash->grid, 14);
  gtk_flow_box_set_row_spacing (dash->grid, 14);

  gtk_widget_set_vexpand (scroll, TRUE);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), GTK_WIDGET (dash->grid));
  gtk_box_append (GTK_BOX (page), scroll);
  return page;
}

static GtkWidget *
build_diag_page (HaLayerDashboard *dash)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);
  GtkWidget *hdr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *scroll = gtk_scrolled_window_new ();
  GtkWidget *settings_btn = gtk_button_new_with_label (zh ? "打开设置" : "Open Settings");

  gtk_widget_set_hexpand (page, TRUE);
  gtk_widget_set_vexpand (page, TRUE);
  gtk_box_append (GTK_BOX (hdr), GTK_WIDGET (make_label (zh ? "系统与 Home Assistant 诊断" : "System & HA Diagnostics",
                                                         "ha-overlay-title", PANGO_ELLIPSIZE_END, FALSE)));
  gtk_widget_add_css_class (settings_btn, "ha-pill-button");
  g_signal_connect (settings_btn, "clicked", G_CALLBACK (on_open_settings_cb), dash);
  gtk_box_append (GTK_BOX (hdr), settings_btn);

  dash->diag_grid = GTK_FLOW_BOX (gtk_flow_box_new ());
  gtk_flow_box_set_selection_mode (dash->diag_grid, GTK_SELECTION_NONE);
  gtk_flow_box_set_homogeneous (dash->diag_grid, TRUE);
  gtk_flow_box_set_min_children_per_line (dash->diag_grid, 2);
  gtk_flow_box_set_max_children_per_line (dash->diag_grid, 2);
  gtk_flow_box_set_column_spacing (dash->diag_grid, 14);
  gtk_flow_box_set_row_spacing (dash->diag_grid, 14);

  gtk_widget_set_vexpand (scroll, TRUE);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), GTK_WIDGET (dash->diag_grid));

  gtk_box_append (GTK_BOX (page), hdr);
  gtk_box_append (GTK_BOX (page), scroll);
  return page;
}

static GtkWidget *
make_dock_icon (HaLayerDashboard *dash,
                const char       *icon_name,
                const char       *tooltip,
                const char       *badge_class,
                GCallback         cb,
                gpointer          user_data,
                int               carousel_idx)
{
  GtkWidget *btn = gtk_button_new ();
  GtkWidget *icon = ha_glass_icon_new (dash->wallpaper,
                                       dash->root_overlay,
                                       icon_name,
                                       ha_glass_tint_from_class (badge_class),
                                       56,
                                       26,
                                       HA_RADIUS_ICON_DOCK);

  gtk_widget_add_css_class (btn, "hv-dock-btn");
  gtk_widget_set_size_request (btn, 56, 56);
  gtk_widget_set_valign (btn, GTK_ALIGN_CENTER);
  gtk_widget_set_vexpand (btn, FALSE);
  gtk_widget_set_hexpand (btn, FALSE);
  gtk_widget_set_tooltip_text (btn, tooltip);
  gtk_button_set_child (GTK_BUTTON (btn), icon);
  if (carousel_idx >= 0)
    g_object_set_data (G_OBJECT (btn), "ha-carousel-idx", GINT_TO_POINTER (carousel_idx));
  g_signal_connect (btn, "clicked", cb, user_data);
  return btn;
}

HaLayerDashboard *
ha_layer_dashboard_new (GtkApplication             *app,
                        gboolean                    windowed,
                        HaWallpaper                *wallpaper,
                        HaDashboardOverlayAction    on_open_controls,
                        HaDashboardOverlayAction    on_open_apps,
                        HaDashboardOverlayAction    on_open_voice,
                        HaDashboardOverlayAction    on_open_settings,
                        HaDashboardOverlayAction    on_open_standby,
                        HaDashboardOverlayAction    on_open_wallpaper,
                        HaDashboardSummaryCallback  on_summary,
                        gpointer                    user_data)
{
  HaLayerDashboard *dash = g_new0 (HaLayerDashboard, 1);
  gboolean zh = ha_i18n_language_is_zh ();
  const char *configured = g_getenv ("KUKUI_DASHBOARD_FILE");
  g_autofree char *parent = NULL;
  g_autoptr (GFile) dir = NULL;
  GtkWidget *fg_box, *dots, *dock_wrap, *dock_inner, *dock_glass, *indicator;

  dash->cancellable = g_cancellable_new ();
  dash->wallpaper = wallpaper;
  dash->on_open_controls = on_open_controls;
  dash->on_open_apps = on_open_apps;
  dash->on_open_voice = on_open_voice;
  dash->on_open_settings = on_open_settings;
  dash->on_open_standby = on_open_standby;
  dash->on_open_wallpaper = on_open_wallpaper;
  dash->on_summary = on_summary;
  dash->user_data = user_data;
  dash->path = (configured != NULL && *configured != '\0')
    ? g_strdup (configured)
    : g_build_filename (g_get_user_state_dir (), "kukui-display", "dashboard.json", NULL);

  dash->window = GTK_WINDOW (gtk_application_window_new (app));
  gtk_window_set_title (dash->window, "ha-shell-dashboard");
  gtk_window_set_decorated (dash->window, FALSE);
  gtk_window_set_default_size (dash->window, 1280, 760);
  gtk_widget_add_css_class (GTK_WIDGET (dash->window), "ha-dashboard-window");

  if (!windowed && gtk_layer_is_supported ()) {
    gtk_layer_init_for_window (dash->window);
    gtk_layer_set_namespace (dash->window, "ha-shell-dashboard");
    gtk_layer_set_layer (dash->window, GTK_LAYER_SHELL_LAYER_BOTTOM);
    gtk_layer_set_anchor (dash->window, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor (dash->window, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor (dash->window, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor (dash->window, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_exclusive_zone (dash->window, -1);
    gtk_layer_set_keyboard_mode (dash->window,
                                 gtk_layer_get_protocol_version () >= 4
                                   ? GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND
                                   : GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
  }

  dash->root_overlay = gtk_overlay_new ();
  dash->wallpaper_area = gtk_drawing_area_new ();
  gtk_widget_set_hexpand (dash->wallpaper_area, TRUE);
  gtk_widget_set_vexpand (dash->wallpaper_area, TRUE);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (dash->wallpaper_area), on_wallpaper_bg_draw, dash, NULL);
  gtk_overlay_set_child (GTK_OVERLAY (dash->root_overlay), dash->wallpaper_area);

  if (dash->wallpaper != NULL)
    dash->wp_listener_id = ha_wallpaper_add_listener (dash->wallpaper, on_wallpaper_changed, dash);

  fg_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);
  gtk_widget_add_css_class (fg_box, "ha-dashboard-fg");

  dash->carousel = ADW_CAROUSEL (adw_carousel_new ());
  gtk_widget_set_vexpand (GTK_WIDGET (dash->carousel), TRUE);
  gtk_widget_set_hexpand (GTK_WIDGET (dash->carousel), TRUE);
  adw_carousel_set_interactive (dash->carousel, TRUE);
  adw_carousel_set_allow_mouse_drag (dash->carousel, TRUE);
  adw_carousel_set_allow_long_swipes (dash->carousel, TRUE);
  adw_carousel_set_spacing (dash->carousel, 24);

  dash->page_media = build_media_page (dash);
  dash->page_bento = build_bento_page (dash);
  dash->page_rooms = build_rooms_page (dash);
  dash->page_diag = build_diag_page (dash);

  adw_carousel_append (dash->carousel, dash->page_media);
  adw_carousel_append (dash->carousel, dash->page_bento);
  adw_carousel_append (dash->carousel, dash->page_rooms);
  adw_carousel_append (dash->carousel, dash->page_diag);
  g_signal_connect (dash->carousel, "page-changed", G_CALLBACK (on_carousel_page_changed), dash);
  g_signal_connect (fg_box, "map", G_CALLBACK (on_dashboard_mapped), dash);

  dots = adw_carousel_indicator_dots_new ();
  adw_carousel_indicator_dots_set_carousel (ADW_CAROUSEL_INDICATOR_DOTS (dots), dash->carousel);
  gtk_widget_set_halign (dots, GTK_ALIGN_CENTER);

  dock_wrap = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_halign (dock_wrap, GTK_ALIGN_CENTER);
  dock_inner = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 18);
  gtk_widget_add_css_class (dock_inner, "hv-dock-inner");

  gtk_box_append (GTK_BOX (dock_inner), make_dock_icon (dash, "go-home-symbolic", zh ? "主页 Bento" : "Home Bento", "badge-amber", G_CALLBACK (on_scroll_page_clicked), dash, 1));
  gtk_box_append (GTK_BOX (dock_inner), make_dock_icon (dash, "view-grid-symbolic", zh ? "全部房间" : "Rooms", "badge-teal", G_CALLBACK (on_scroll_page_clicked), dash, 2));
  gtk_box_append (GTK_BOX (dock_inner), make_dock_icon (dash, "audio-x-generic-symbolic", zh ? "媒体中心" : "Media", "badge-rose", G_CALLBACK (on_scroll_page_clicked), dash, 0));
  gtk_box_append (GTK_BOX (dock_inner), make_dock_icon (dash, "view-app-grid-symbolic", zh ? "应用与多任务" : "Apps & Recents", "badge-blue", G_CALLBACK (on_open_apps_cb), dash, -1));
  gtk_box_append (GTK_BOX (dock_inner), make_dock_icon (dash, "emblem-system-symbolic", zh ? "系统设置" : "Settings", "badge-slate", G_CALLBACK (on_open_settings_cb), dash, -1));

  dock_glass = ha_glass_wrap (dash->wallpaper, dash->root_overlay, HA_RADIUS_DOCK, dock_inner);
  gtk_widget_add_css_class (dock_glass, "hv-dock-glass");
  gtk_widget_set_vexpand (dock_wrap, FALSE);
  gtk_widget_set_vexpand (dock_glass, FALSE);
  gtk_widget_set_valign (dock_glass, GTK_ALIGN_CENTER);
  {
    GtkGesture *swipe_up = gtk_gesture_drag_new ();
    g_signal_connect (swipe_up, "drag-end", G_CALLBACK (on_dock_drag_end), dash);
    gtk_widget_add_controller (dock_wrap, GTK_EVENT_CONTROLLER (swipe_up));
  }
  indicator = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_size_request (indicator, 128, 4);
  gtk_widget_set_halign (indicator, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (indicator, "hv-home-indicator");

  gtk_box_append (GTK_BOX (dock_wrap), dock_glass);
  gtk_box_append (GTK_BOX (dock_wrap), indicator);

  gtk_box_append (GTK_BOX (fg_box), GTK_WIDGET (dash->carousel));
  gtk_box_append (GTK_BOX (fg_box), dots);
  gtk_box_append (GTK_BOX (fg_box), dock_wrap);
  gtk_overlay_add_overlay (GTK_OVERLAY (dash->root_overlay), fg_box);

  {
    GtkEventController *legacy = gtk_event_controller_legacy_new ();
    gtk_event_controller_set_propagation_phase (legacy, GTK_PHASE_CAPTURE);
    g_signal_connect (legacy, "event", G_CALLBACK (on_dash_capture_event), dash);
    gtk_widget_add_controller (dash->root_overlay, legacy);
  }

  if (!windowed) {
    gtk_window_set_child (dash->window, dash->root_overlay);
    gtk_window_present (dash->window);
  }

  parent = g_path_get_dirname (dash->path);
  dir = g_file_new_for_path (parent);
  dash->monitor = g_file_monitor_directory (dir, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
  if (dash->monitor != NULL)
    g_signal_connect (dash->monitor, "changed", G_CALLBACK (on_dashboard_dir_changed), dash);

  ha_layer_dashboard_refresh (dash);
  return dash;
}

void
ha_layer_dashboard_free (HaLayerDashboard *dash)
{
  if (dash == NULL)
    return;

  if (dash->wallpaper != NULL && dash->wp_listener_id != 0)
    ha_wallpaper_remove_listener (dash->wallpaper, dash->wp_listener_id);
  g_clear_handle_id (&dash->initial_scroll_id, g_source_remove);
  if (dash->cancellable != NULL)
    g_cancellable_cancel (dash->cancellable);
  if (dash->monitor != NULL)
    g_file_monitor_cancel (dash->monitor);
  g_clear_object (&dash->monitor);
  g_clear_object (&dash->cancellable);
  g_clear_pointer (&dash->model, ha_dashboard_model_free);
  g_free (dash->path);
  g_free (dash->page_id);
  g_free (dash->nav_sig);
  g_free (dash->media_mini_payload);
  for (int i = 0; i < 2; i++) {
    g_free (dash->home_minis[i].payload);
    g_clear_pointer (&dash->home_minis[i].card_node, json_node_free);
  }
  if (dash->window != NULL)
    gtk_window_destroy (dash->window);
  g_free (dash);
}

GtkWindow *ha_layer_dashboard_get_window (HaLayerDashboard *dash) { return dash->window; }
GtkWidget *ha_layer_dashboard_get_root_widget (HaLayerDashboard *dash) { return dash->root_overlay; }

void
ha_layer_dashboard_scroll_home (HaLayerDashboard *dash)
{
  if (dash != NULL && dash->page_bento != NULL)
    adw_carousel_scroll_to (dash->carousel, dash->page_bento, TRUE);
}

void
ha_layer_dashboard_scroll_to_page (HaLayerDashboard *dash, guint page_index)
{
  GtkWidget *target;
  if (dash == NULL || dash->carousel == NULL)
    return;
  target = adw_carousel_get_nth_page (dash->carousel, page_index);
  if (target != NULL)
    adw_carousel_scroll_to (dash->carousel, target, TRUE);
}

JsonObject *
ha_layer_dashboard_find_card (HaLayerDashboard *dash, const char *card_id)
{
  JsonObject *root;
  JsonArray *pages;

  if (dash == NULL || dash->model == NULL || dash->model->root == NULL ||
      card_id == NULL || *card_id == '\0')
    return NULL;

  root = json_node_get_object (dash->model->root);
  pages = ha_dashboard_array (root, "pages");
  for (guint p = 0; pages != NULL && p < json_array_get_length (pages); p++) {
    JsonArray *cards = ha_dashboard_array (json_array_get_object_element (pages, p), "cards");
    for (guint c = 0; cards != NULL && c < json_array_get_length (cards); c++) {
      JsonObject *card = json_array_get_object_element (cards, c);
      if (g_strcmp0 (ha_dashboard_string (card, "id"), card_id) == 0)
        return card;
    }
  }
  return NULL;
}

void
ha_layer_dashboard_set_device_callback (HaLayerDashboard          *dashboard,
                                        HaDashboardDeviceCallback  callback,
                                        gpointer                   user_data)
{
  g_return_if_fail (dashboard != NULL);
  dashboard->on_open_device_detail = callback;
  dashboard->device_user_data = user_data;
}

void
ha_layer_dashboard_set_activity_callback (HaLayerDashboard         *dashboard,
                                          HaDashboardOverlayAction  callback,
                                          gpointer                  user_data)
{
  g_return_if_fail (dashboard != NULL);
  dashboard->on_activity = callback;
  dashboard->activity_user_data = user_data;
}

static void
parse_two_segments (const char *detail, char *first_out, gsize fsz, char *second_out, gsize ssz)
{
  const char *sep = detail != NULL ? strstr (detail, "·") : NULL;
  if (sep != NULL) {
    gsize len1 = (gsize) (sep - detail);
    g_strlcpy (first_out, detail, MIN (fsz, len1 + 1));
    g_strstrip (first_out);
    g_strlcpy (second_out, sep + strlen ("·"), ssz);
    g_strstrip (second_out);
  } else {
    g_strlcpy (first_out, detail != NULL ? detail : "--", fsz);
    g_strlcpy (second_out, "--", ssz);
  }
}

static void
strip_metric_prefix (const char *src, char *out, gsize out_sz)
{
  static const char *const PREFIXES[] = {
    "湿度 ", "湿度:", "湿度：",
    "Humidity ", "Humidity:",
    "AQI ", "AQI:",
    "目标 ", "Target ",
  };
  const char *p = src != NULL ? src : "--";

  for (guint i = 0; i < G_N_ELEMENTS (PREFIXES); i++) {
    gsize plen = strlen (PREFIXES[i]);
    if (g_str_has_prefix (p, PREFIXES[i])) {
      p += plen;
      break;
    }
  }
  g_strlcpy (out, p, out_sz);
  g_strstrip (out);
  if (*out == '\0')
    g_strlcpy (out, "--", out_sz);
}

static void
update_bento_hero (HaLayerDashboard *dash, JsonObject *root)
{
  JsonObject *weather = ha_dashboard_object (root, "weather");
  JsonObject *room = ha_dashboard_object (root, "room");
  JsonArray *pages = ha_dashboard_array (root, "pages");
  gboolean zh = ha_i18n_language_is_zh ();
  gboolean ha_live = ha_dashboard_bool (root, "ha_available");
  JsonObject *media_card = NULL;

  if (weather != NULL) {
    const char *wicon = ha_dashboard_string (weather, "icon");
    const char *wcond = ha_dashboard_string (weather, "condition");
    const char *wtemp = ha_dashboard_string (weather, "temperature");
    const char *wdet = ha_dashboard_string (weather, "detail");
    const char *whint = ha_dashboard_string (weather, "hint");
    char seg1[64] = {0}, seg2[64] = {0};
    char hum_val[64] = {0}, aqi_val[64] = {0};
    const char *icon_final = *wicon ? wicon : "kukui-weather-sunny-symbolic";

    parse_two_segments (wdet, seg1, sizeof (seg1), seg2, sizeof (seg2));
    strip_metric_prefix (seg1, hum_val, sizeof (hum_val));
    strip_metric_prefix (seg2, aqi_val, sizeof (aqi_val));
    gtk_image_set_from_icon_name (dash->weather_icon, icon_final);
    if (dash->weather_m_cond_icon != NULL)
      gtk_image_set_from_icon_name (dash->weather_m_cond_icon, icon_final);
    gtk_label_set_text (dash->weather_loc, zh ? "室外天气" : "Outdoor Weather");
    gtk_label_set_text (dash->weather_temp, *wtemp ? wtemp : "--°");
    gtk_label_set_text (dash->weather_hint, *whint ? whint : wdet);
    gtk_label_set_text (dash->weather_m_cond, *wcond ? wcond : "--");
    gtk_label_set_text (dash->weather_m_hum, hum_val);
    gtk_label_set_text (dash->weather_m_aqi, aqi_val);
  }

  if (room != NULL) {
    const char *rtitle = ha_dashboard_string (room, "title");
    const char *rtemp = ha_dashboard_string (room, "temperature");
    const char *rdet = ha_dashboard_string (room, "detail");
    char seg1[64] = {0}, seg2[64] = {0};
    char hum_val[64] = {0};
    g_autofree char *heading = *rtitle
      ? g_strdup_printf ("%s · %s", zh ? "我的家" : "My Home", rtitle)
      : g_strdup (zh ? "我的家" : "My Home");

    parse_two_segments (rdet, seg1, sizeof (seg1), seg2, sizeof (seg2));
    strip_metric_prefix (seg1, hum_val, sizeof (hum_val));
    gtk_label_set_text (dash->home_title, heading);
    gtk_label_set_text (dash->home_temp, *rtemp ? rtemp : "--°");
    gtk_label_set_text (dash->home_hum, hum_val);
    if (*seg2) {
      g_autofree char *view_txt = g_strdup_printf ("%s · %s", zh ? "查看你的家" : "View Home", seg2);
      gtk_label_set_text (dash->home_target, view_txt);
    }
  }

  if (ha_live)
    gtk_widget_add_css_class (dash->home_dot, "connected");
  else
    gtk_widget_remove_css_class (dash->home_dot, "connected");

  /* Populate 2 inline mini device tiles and find Media card */
  int mini_idx = 0;
  for (guint p = 0; pages != NULL && p < json_array_get_length (pages); p++) {
    JsonArray *cards = ha_dashboard_array (json_array_get_object_element (pages, p), "cards");
    for (guint c = 0; cards != NULL && c < json_array_get_length (cards); c++) {
      JsonObject *card = json_array_get_object_element (cards, c);
      const char *ctype = ha_dashboard_string (card, "type");
      const char *cid = ha_dashboard_string (card, "id");
      JsonArray *acts = ha_dashboard_array (card, "actions");

      if (g_strcmp0 (ctype, "media") == 0 && media_card == NULL)
        media_card = card;

      if (mini_idx < 2 && ha_dashboard_bool (card, "available") &&
          acts != NULL && json_array_get_length (acts) > 0 &&
          g_strcmp0 (ctype, "media") != 0) {
        const char *primary_id = ha_dashboard_string (json_array_get_object_element (acts, 0), "id");
        const char *icon_name = ha_dashboard_string (card, "icon");
        gtk_image_set_from_icon_name (dash->home_minis[mini_idx].icon, *icon_name ? icon_name : "kukui-light-symbolic");
        gtk_label_set_text (dash->home_minis[mini_idx].title, ha_dashboard_string (card, "title"));
        gtk_label_set_text (dash->home_minis[mini_idx].value, ha_dashboard_string (card, "value"));
        g_free (dash->home_minis[mini_idx].payload);
        dash->home_minis[mini_idx].payload = build_action_payload (cid, primary_id);
        g_clear_pointer (&dash->home_minis[mini_idx].card_node, json_node_free);
        dash->home_minis[mini_idx].card_node = box_card_node (card);
        if (ha_dashboard_bool (card, "active"))
          gtk_widget_add_css_class (dash->home_minis[mini_idx].wrapper, "active");
        else
          gtk_widget_remove_css_class (dash->home_minis[mini_idx].wrapper, "active");
        mini_idx++;
      }
    }
  }

  /* Bind Media mini & Media hero page */
  if (media_card != NULL) {
    const char *m_id = ha_dashboard_string (media_card, "id");
    const char *m_title = ha_dashboard_string (media_card, "title");
    const char *m_val = ha_dashboard_string (media_card, "value");
    const char *m_det = ha_dashboard_string (media_card, "detail");
    JsonArray *m_acts = ha_dashboard_array (media_card, "actions");
    GtkWidget *child;
    g_autofree char *mini_state_txt = (*m_det != '\0' && *m_val != '\0')
      ? g_strdup_printf ("%s · %s", m_val, m_det)
      : g_strdup (*m_val ? m_val : "--");

    gtk_label_set_text (dash->media_mini_title, *m_title ? m_title : "Media");
    gtk_label_set_text (dash->media_mini_state, mini_state_txt);
    gtk_label_set_text (dash->media_hero_title, *m_title ? m_title : "Media");
    gtk_label_set_text (dash->media_hero_state, *m_val ? m_val : "--");
    gtk_label_set_text (dash->media_hero_detail, *m_det ? m_det : "");

    while ((child = gtk_widget_get_first_child (dash->media_actions_box)) != NULL)
      gtk_box_remove (GTK_BOX (dash->media_actions_box), child);

    g_clear_pointer (&dash->media_mini_payload, g_free);
    for (guint a = 0; m_acts != NULL && a < json_array_get_length (m_acts); a++) {
      JsonObject *act = json_array_get_object_element (m_acts, a);
      const char *aid = ha_dashboard_string (act, "id");
      const char *aicon = ha_dashboard_string (act, "icon");
      GtkWidget *btn = gtk_button_new_from_icon_name (*aicon ? aicon : "kukui-play-symbolic");
      if (a == 0)
        dash->media_mini_payload = build_action_payload (m_id, aid);
      gtk_widget_add_css_class (btn, "bento-action-btn");
      g_object_set_data_full (G_OBJECT (btn), "ha-action-payload", build_action_payload (m_id, aid), g_free);
      g_signal_connect (btn, "clicked", G_CALLBACK (on_card_action_clicked), dash);
      gtk_box_append (GTK_BOX (dash->media_actions_box), btn);
    }
  }
}

void
ha_layer_dashboard_refresh (HaLayerDashboard *dash)
{
  g_autofree char *contents = NULL;
  g_autoptr (GError) error = NULL;
  HaDashboardModel *parsed;
  JsonObject *root, *weather, *room, *sys;
  struct stat st;
  gint64 mtime_sec = -1, mtime_nsec = -1, sz = -1;
  gboolean zh = ha_i18n_language_is_zh ();
  g_autofree char *weather_pill = NULL;
  g_autofree char *room_pill = NULL;

  g_return_if_fail (dash != NULL);

  if (stat (dash->path, &st) == 0) {
    mtime_sec = (gint64) st.st_mtim.tv_sec;
    mtime_nsec = (gint64) st.st_mtim.tv_nsec;
    sz = (gint64) st.st_size;
    if (dash->file_seen && dash->available &&
        dash->file_mtime_sec == mtime_sec &&
        dash->file_mtime_nsec == mtime_nsec &&
        dash->file_size == sz)
      return;
  }

  dash->file_seen = TRUE;
  dash->file_mtime_sec = mtime_sec;
  dash->file_mtime_nsec = mtime_nsec;
  dash->file_size = sz;

  if (!g_file_get_contents (dash->path, &contents, NULL, &error) ||
      (parsed = ha_dashboard_model_parse (contents, &error)) == NULL) {
    dash->available = FALSE;
    gtk_widget_set_visible (GTK_WIDGET (dash->empty_label), TRUE);
    if (dash->on_summary != NULL)
      dash->on_summary (FALSE, NULL, zh ? "HA 离线" : "HA offline", NULL, dash->user_data);
    return;
  }

  g_clear_pointer (&dash->model, ha_dashboard_model_free);
  dash->model = parsed;
  dash->available = TRUE;
  gtk_widget_set_visible (GTK_WIDGET (dash->empty_label), FALSE);

  root = json_node_get_object (parsed->root);
  weather = ha_dashboard_object (root, "weather");
  room = ha_dashboard_object (root, "room");
  sys = ha_dashboard_object (root, "system");
  gboolean ha_live = ha_dashboard_bool (root, "ha_available");

  if (weather != NULL) {
    weather_pill = g_strdup_printf ("%s %s",
                                    ha_dashboard_string (weather, "condition"),
                                    ha_dashboard_string (weather, "temperature"));
  }
  if (room != NULL) {
    room_pill = g_strdup_printf ("%s %s",
                                 ha_dashboard_string (room, "title"),
                                 ha_dashboard_string (room, "temperature"));
  }

  update_bento_hero (dash, root);
  render_active_page (dash);

  if (dash->on_summary != NULL) {
    const char *sys_summary = sys != NULL ? ha_dashboard_string (sys, "summary") : "";
    dash->on_summary (ha_live, weather_pill, sys_summary, room_pill, dash->user_data);
  }
}

void
ha_layer_dashboard_update_diagnostics (HaLayerDashboard *dash, const HaStatusModel *model)
{
  const HaStatusRow *rows[4];
  const char *titles[4];
  gboolean zh = ha_i18n_language_is_zh ();

  if (dash == NULL || dash->diag_grid == NULL || model == NULL)
    return;

  if (dash->voice_mini_state != NULL && model->voice.summary != NULL) {
    if (strstr (model->voice.summary, "ASR") != NULL || strstr (model->voice.summary, "待命") != NULL)
      gtk_label_set_text (dash->voice_mini_state, zh ? "待命 · 轻触唤醒" : "Ready · Tap to talk");
    else
      gtk_label_set_text (dash->voice_mini_state, model->voice.summary);
  }

  gtk_flow_box_remove_all (dash->diag_grid);

  titles[0] = zh ? "Docker 容器" : "Docker";
  rows[0] = &model->docker;
  titles[1] = "Home Assistant";
  rows[1] = &model->homeassistant;
  titles[2] = zh ? "Wyoming 语音" : "Wyoming Voice";
  rows[2] = &model->voice;
  titles[3] = zh ? "室内外环境" : "Environment";
  rows[3] = &model->environment;

  for (int i = 0; i < 4; i++) {
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *glass;
    gboolean ok = g_strcmp0 (rows[i]->status, "ok") == 0;

    gtk_widget_add_css_class (box, "bento-device-inner");
    gtk_box_append (GTK_BOX (box), GTK_WIDGET (make_label (titles[i], "bento-card-head", PANGO_ELLIPSIZE_END, FALSE)));
    gtk_box_append (GTK_BOX (box), GTK_WIDGET (make_label (rows[i]->summary ? rows[i]->summary : "--", "bento-device-value", PANGO_ELLIPSIZE_END, FALSE)));
    gtk_box_append (GTK_BOX (box), GTK_WIDGET (make_label (rows[i]->detail ? rows[i]->detail : "", "bento-card-meta", PANGO_ELLIPSIZE_NONE, TRUE)));
    glass = ha_glass_wrap (dash->wallpaper, dash->root_overlay, HA_RADIUS_CARD, box);
    if (ok)
      gtk_widget_add_css_class (glass, "active");
    gtk_widget_set_size_request (glass, -1, 128);
    gtk_flow_box_append (dash->diag_grid, glass);
  }
}
