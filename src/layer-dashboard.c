#include "layer-dashboard.h"

#include "analog-clock.h"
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
  GtkWidget *dock_page_btns[3];

  /* Page 0: Huge Bento Weather + Indoor Room */
  GtkImage *weather_icon;
  GtkLabel *weather_loc;
  GtkLabel *weather_temp;
  GtkLabel *weather_hint;
  GtkImage *weather_m_cond_icon;
  GtkLabel *weather_m_cond;
  GtkLabel *weather_m_hum;
  GtkLabel *weather_m_aqi;
  GtkWidget *analog_clock;
  GtkLabel *modular_date_sub;
  GtkLabel *modular_date_day;
  int last_clock_min;

  /* Thermostat 2x2 hero (Home Modular) */
  GtkWidget *thermo_card;
  GtkLabel *thermo_temp;
  GtkLabel *thermo_title;
  GtkLabel *thermo_sub;
  JsonNode *climate_card_node;
  char *climate_down_payload;
  char *climate_up_payload;
  char *climate_power_payload;

  /* Page 0: My Home summary + up to 4 Quick Device Bento Cards */
  GtkLabel *home_title;
  GtkWidget *home_dot;
  GtkLabel *home_temp;
  GtkLabel *home_hum;
  MiniQuickTile home_minis[4];
  int mini_count;
  gboolean skip_media_climate_in_minis;
  HaBentoLayout active_bento_layout;
  gboolean last_light_surface;
  char *last_voice_summary;

  /* Page 0: Media, Voice & Photo Bento */
  GtkWidget *photo_area;
  GtkLabel *photo_date_label;
  GtkLabel *media_mini_title;
  GtkLabel *media_mini_state;
  GtkWidget *media_mini_btn;
  char *media_mini_payload;
  GtkLabel *voice_mini_state;

  /* Page 2: Media Center */
  GtkLabel *media_hero_title;
  GtkLabel *media_hero_state;
  GtkLabel *media_hero_detail;
  GtkWidget *media_actions_box;

  /* Page 1: Rooms & Full Grid */
  GtkWidget *nav_box;
  GtkFlowBox *grid;
  GtkLabel *empty_label;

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

  HaDashboardOverlayAction on_open_controls;
  HaDashboardOverlayAction on_open_apps;
  HaDashboardOverlayAction on_open_voice;
  HaDashboardOverlayAction on_open_settings;
  HaDashboardOverlayAction on_open_standby;
  HaDashboardOverlayAction on_open_wallpaper;
  HaDashboardSummaryCallback on_summary;
  HaDashboardDeviceCallback on_open_device_detail;
  gpointer device_user_data;
  HaDashboardOverlayAction on_open_layout_picker;
  gpointer layout_picker_user_data;
  HaDashboardOverlayAction on_surface_tone_changed;
  gpointer surface_tone_user_data;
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

  if (idx >= 0 && idx < 4 && dash->home_minis[idx].payload != NULL)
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

  /* Face-specific full-bleed Apple HomeView surfaces cross-fading cleanly on carousel swipe */
  if (dash->active_bento_layout == HA_BENTO_LAYOUT_HOME_FOCUS ||
      dash->active_bento_layout == HA_BENTO_LAYOUT_CLASSIC) {
    double pos = dash->carousel != NULL ? adw_carousel_get_position (dash->carousel) : 0.0;
    double face_alpha = CLAMP (1.0 - pos, 0.0, 1.0);
    gboolean night = ha_wallpaper_get_night_glass (dash->wallpaper);

    if (face_alpha > 0.01) {
      if (dash->active_bento_layout == HA_BENTO_LAYOUT_HOME_FOCUS) {
        if (night)
          cairo_set_source_rgba (cr, 0.07, 0.08, 0.10, face_alpha);
        else
          cairo_set_source_rgba (cr, 0.95, 0.95, 0.97, face_alpha);
        cairo_paint (cr);
      } else {
        cairo_pattern_t *sage = cairo_pattern_create_linear (0, 0, w * 0.45, h);
        if (night) {
          cairo_pattern_add_color_stop_rgba (sage, 0.0, 0.035, 0.043, 0.055, face_alpha);
          cairo_pattern_add_color_stop_rgba (sage, 1.0, 0.025, 0.030, 0.040, face_alpha);
        } else {
          cairo_pattern_add_color_stop_rgba (sage, 0.0, 0.80, 0.84, 0.81, face_alpha);
          cairo_pattern_add_color_stop_rgba (sage, 1.0, 0.74, 0.79, 0.76, face_alpha);
        }
        cairo_set_source (cr, sage);
        cairo_paint (cr);
        cairo_pattern_destroy (sage);
      }
    }
  }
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
                                   h * 0.38, (double) h, 1.0);

  cairo_pattern_t *scrim = cairo_pattern_create_linear (0, h * 0.48, 0, h);
  cairo_pattern_add_color_stop_rgba (scrim, 0.0, 0.0, 0.0, 0.0, 0.0);
  cairo_pattern_add_color_stop_rgba (scrim, 1.0, 0.04, 0.07, 0.12, 0.36);
  cairo_set_source (cr, scrim);
  cairo_paint (cr);
  cairo_pattern_destroy (scrim);
  cairo_restore (cr);

  ha_cairo_smooth_rounded_rect (cr, 0.5, 0.5, w - 1.0, h - 1.0, HA_RADIUS_HERO);
  cairo_set_source_rgba (cr, 0.95, 0.97, 1.0, 0.36);
  cairo_set_line_width (cr, 1.2);
  cairo_stroke (cr);
}

static void
on_photo_clock_draw (GtkDrawingArea *area,
                     cairo_t        *cr,
                     int             w,
                     int             h,
                     gpointer        user_data)
{
  HaLayerDashboard *dash = user_data;
  cairo_surface_t *surf;
  g_autoptr (GDateTime) now = NULL;
  g_autofree char *hhmm = NULL;
  cairo_text_extents_t ext;
  cairo_pattern_t *fill_grad, *scrim;
  double font_sz, scale_x = 0.80, tx, ty;
  int sw, sh;
  (void) area;

  if (dash->wallpaper == NULL || w < 16 || h < 16)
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

  /* Giant Apple Photo Clock translucent condensed Liquid Glass numerals */
  now = g_date_time_new_now_local ();
  hhmm = now != NULL ? g_date_time_format (now, "%H:%M") : g_strdup ("08:50");
  font_sz = CLAMP (MIN ((double) w * 0.34, (double) h * 0.44), 64.0, 210.0);

  cairo_save (cr);
  cairo_select_font_face (cr, "Adwaita Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
  cairo_set_font_size (cr, font_sz);
  cairo_text_extents (cr, hhmm, &ext);
  tx = ((double) w / scale_x) * 0.5 - (ext.x_bearing + ext.width * 0.5);
  ty = (double) h * 0.42 - (ext.y_bearing + ext.height * 0.5);
  cairo_scale (cr, scale_x, 1.0);

  cairo_new_path (cr);
  cairo_move_to (cr, tx, ty + 4.0);
  cairo_text_path (cr, hhmm);
  cairo_set_source_rgba (cr, 0.0, 0.0, 0.0, 0.18);
  cairo_fill (cr);

  cairo_new_path (cr);
  cairo_move_to (cr, tx, ty);
  cairo_text_path (cr, hhmm);
  fill_grad = cairo_pattern_create_linear (0.0, ty - ext.height, 0.0, ty + 6.0);
  cairo_pattern_add_color_stop_rgba (fill_grad, 0.0, 1.0, 1.0, 1.0, 0.56);
  cairo_pattern_add_color_stop_rgba (fill_grad, 0.55, 0.94, 0.97, 1.0, 0.22);
  cairo_pattern_add_color_stop_rgba (fill_grad, 1.0, 1.0, 1.0, 1.0, 0.42);
  cairo_set_source (cr, fill_grad);
  cairo_fill_preserve (cr);
  cairo_pattern_destroy (fill_grad);

  cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.78);
  cairo_set_line_width (cr, 2.0);
  cairo_stroke (cr);
  cairo_restore (cr);

  /* Progressive blur + soft scrim at bottom for date/memory caption */
  ha_cairo_paint_progressive_blur (cr, dash->wallpaper, 0.0, 0.0, (double) w, (double) h,
                                   h * 0.46, (double) h, 1.0);
  scrim = cairo_pattern_create_linear (0, h * 0.54, 0, h);
  cairo_pattern_add_color_stop_rgba (scrim, 0.0, 0.0, 0.0, 0.0, 0.0);
  cairo_pattern_add_color_stop_rgba (scrim, 1.0, 0.04, 0.06, 0.10, 0.40);
  cairo_set_source (cr, scrim);
  cairo_paint (cr);
  cairo_pattern_destroy (scrim);
  cairo_restore (cr);

  ha_cairo_smooth_rounded_rect (cr, 0.5, 0.5, w - 1.0, h - 1.0, HA_RADIUS_HERO);
  cairo_set_source_rgba (cr, 0.96, 0.98, 1.0, 0.44);
  cairo_set_line_width (cr, 1.2);
  cairo_stroke (cr);
}

static void
sync_high_contrast_class (HaLayerDashboard *dash)
{
  if (dash->root_overlay == NULL)
    return;
  if (dash->wallpaper != NULL && ha_wallpaper_get_high_contrast_care (dash->wallpaper))
    gtk_widget_add_css_class (dash->root_overlay, "ha-care-high-contrast");
  else
    gtk_widget_remove_css_class (dash->root_overlay, "ha-care-high-contrast");

  if (dash->wallpaper != NULL && ha_wallpaper_get_night_glass (dash->wallpaper))
    gtk_widget_add_css_class (dash->root_overlay, "ha-night-glass");
  else
    gtk_widget_remove_css_class (dash->root_overlay, "ha-night-glass");
}

static void
sync_surface_tone (HaLayerDashboard *dash)
{
  gboolean light = ha_layer_dashboard_is_light_surface (dash);

  if (dash->root_overlay != NULL) {
    if (light)
      gtk_widget_add_css_class (dash->root_overlay, "ha-light-surface");
    else
      gtk_widget_remove_css_class (dash->root_overlay, "ha-light-surface");
  }
  if (dash->last_light_surface != light) {
    dash->last_light_surface = light;
    if (dash->on_surface_tone_changed != NULL)
      dash->on_surface_tone_changed (dash->surface_tone_user_data);
  }
}

static void
sync_dock_active_page (HaLayerDashboard *dash, guint index)
{
  for (guint i = 0; i < G_N_ELEMENTS (dash->dock_page_btns); i++) {
    if (dash->dock_page_btns[i] == NULL)
      continue;
    if (i == index)
      gtk_widget_add_css_class (dash->dock_page_btns[i], "hv-dock-active");
    else
      gtk_widget_remove_css_class (dash->dock_page_btns[i], "hv-dock-active");
  }
}

static void rebuild_bento_layout (HaLayerDashboard *dash);

static void
on_wallpaper_changed (HaWallpaper *wp, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  gboolean night = wp != NULL && ha_wallpaper_get_night_glass (wp);
  sync_high_contrast_class (dash);
  if (wp != NULL && dash->page_bento != NULL &&
      ha_wallpaper_get_bento_layout (wp) != dash->active_bento_layout) {
    rebuild_bento_layout (dash);
  } else if (dash->analog_clock != NULL &&
             (dash->active_bento_layout == HA_BENTO_LAYOUT_HOME_FOCUS ||
              dash->active_bento_layout == HA_BENTO_LAYOUT_CLASSIC)) {
    ha_analog_clock_set_dark_ink (dash->analog_clock, !night);
  }
  if (dash->page_bento != NULL && dash->active_bento_layout == HA_BENTO_LAYOUT_CLASSIC) {
    GtkWidget *grid = gtk_widget_get_first_child (dash->page_bento);
    if (grid != NULL) {
      if (night) {
        gtk_widget_remove_css_class (grid, "hv-modular-light");
        gtk_widget_add_css_class (grid, "hv-modular-dark");
      } else {
        gtk_widget_remove_css_class (grid, "hv-modular-dark");
        gtk_widget_add_css_class (grid, "hv-modular-light");
      }
    }
  }
  sync_surface_tone (dash);
  if (GTK_IS_WIDGET (dash->wallpaper_area))
    gtk_widget_queue_draw (dash->wallpaper_area);
  if (GTK_IS_WIDGET (dash->photo_area))
    gtk_widget_queue_draw (dash->photo_area);
}

static void
on_carousel_page_changed (AdwCarousel *carousel, guint index, HaLayerDashboard *dash)
{
  (void) carousel;
  sync_dock_active_page (dash, index);
  sync_surface_tone (dash);
  if (dash->wallpaper != NULL)
    ha_wallpaper_touch (dash->wallpaper);
}

static void
on_carousel_position_changed (GObject *obj, GParamSpec *pspec, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) obj;
  (void) pspec;
  sync_surface_tone (dash);
  if (GTK_IS_WIDGET (dash->wallpaper_area))
    gtk_widget_queue_draw (dash->wallpaper_area);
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
on_back_home_clicked (GtkButton *btn, HaLayerDashboard *dash)
{
  (void) btn;
  ha_layer_dashboard_scroll_home (dash);
}

static void
on_view_home_released (GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) gesture;
  (void) n_press;
  (void) x;
  (void) y;
  ha_layer_dashboard_scroll_to_page (dash, 1);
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
  ha_layer_dashboard_scroll_to_page (dash, 2);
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

static JsonNode *
box_card_node (JsonObject *card)
{
  JsonNode *node = json_node_new (JSON_NODE_OBJECT);
  json_node_set_object (node, card);
  return node;
}

static void
on_standby_tile_released (GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) gesture;
  (void) n_press;
  (void) x;
  (void) y;
  if (dash->on_open_standby != NULL)
    dash->on_open_standby (dash->user_data);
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
on_mini_detail_long_press (GtkGestureLongPress *gesture, double x, double y, gpointer user_data)
{
  GtkWidget *w = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (gesture));
  HaLayerDashboard *dash = user_data;
  int idx = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (w), "ha-mini-index"));
  (void) x;
  (void) y;

  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  if (idx < 0 || idx >= 4 || dash->on_open_device_detail == NULL)
    return;
  if (dash->home_minis[idx].card_node != NULL &&
      JSON_NODE_HOLDS_OBJECT (dash->home_minis[idx].card_node)) {
    dash->on_open_device_detail (json_node_get_object (dash->home_minis[idx].card_node),
                                 dash->device_user_data);
  }
}

static void
on_thermo_down_clicked (GtkButton *btn, HaLayerDashboard *dash)
{
  (void) btn;
  if (dash->climate_down_payload != NULL)
    dispatch_card_action (dash, dash->thermo_card, dash->climate_down_payload);
}

static void
on_thermo_up_clicked (GtkButton *btn, HaLayerDashboard *dash)
{
  (void) btn;
  if (dash->climate_up_payload != NULL)
    dispatch_card_action (dash, dash->thermo_card, dash->climate_up_payload);
}

static void
on_thermo_detail_released (GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) gesture;
  (void) n_press;
  (void) x;
  (void) y;
  if (dash->climate_card_node != NULL && JSON_NODE_HOLDS_OBJECT (dash->climate_card_node) &&
      dash->on_open_device_detail != NULL) {
    dash->on_open_device_detail (json_node_get_object (dash->climate_card_node),
                                 dash->device_user_data);
  } else if (dash->climate_power_payload != NULL) {
    dispatch_card_action (dash, dash->thermo_card, dash->climate_power_payload);
  }
}

static void
on_thermo_long_pressed (GtkGestureLongPress *gesture, double x, double y, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) x;
  (void) y;
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  if (dash->climate_power_payload != NULL)
    dispatch_card_action (dash, dash->thermo_card, dash->climate_power_payload);
}

static void
on_bento_long_pressed (GtkGestureLongPress *gesture, double x, double y, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) gesture;
  (void) x;
  (void) y;
  if (dash->on_open_layout_picker != NULL)
    dash->on_open_layout_picker (dash->layout_picker_user_data);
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

static GtkLabel *
make_center_label (const char *text, const char *css_class, PangoEllipsizeMode ellipsize, gboolean wrap)
{
  GtkLabel *lbl = make_label (text, css_class, ellipsize, wrap);
  gtk_label_set_xalign (lbl, 0.5f);
  gtk_label_set_justify (lbl, GTK_JUSTIFY_CENTER);
  return lbl;
}

static GtkWidget *
make_hv_device_tile (HaLayerDashboard *dash,
                     int               idx,
                     gboolean          is_pastel,
                     const char       *default_icon,
                     gboolean          compact)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *inner = gtk_box_new (GTK_ORIENTATION_VERTICAL, compact ? 4 : 8);
  GtkWidget *icon = gtk_image_new_from_icon_name (default_icon != NULL ? default_icon : "kukui-light-symbolic");
  GtkWidget *wrap;
  GtkGesture *click = gtk_gesture_click_new ();
  GtkGesture *lp = gtk_gesture_long_press_new ();

  gtk_widget_add_css_class (inner, compact ? "hv-mini-pad" : "hv-hero-pad");
  gtk_widget_set_valign (inner, GTK_ALIGN_CENTER);
  gtk_widget_set_vexpand (inner, TRUE);

  gtk_image_set_pixel_size (GTK_IMAGE (icon), compact ? 32 : 42);
  gtk_widget_add_css_class (icon, "hv-tile-glyph");
  gtk_widget_set_halign (icon, GTK_ALIGN_CENTER);
  dash->home_minis[idx].icon = GTK_IMAGE (icon);

  dash->home_minis[idx].title = make_center_label ("--", "hv-tile-title", PANGO_ELLIPSIZE_END, FALSE);
  dash->home_minis[idx].value = make_center_label (zh ? "已关闭" : "Off", "hv-tile-sub", PANGO_ELLIPSIZE_END, FALSE);

  gtk_box_append (GTK_BOX (inner), icon);
  gtk_box_append (GTK_BOX (inner), GTK_WIDGET (dash->home_minis[idx].title));
  gtk_box_append (GTK_BOX (inner), GTK_WIDGET (dash->home_minis[idx].value));

  wrap = ha_glass_wrap (dash->wallpaper, dash->root_overlay, HA_RADIUS_HERO, inner);
  gtk_widget_add_css_class (wrap, is_pastel ? "hv-pastel-tile" : "hv-liquid-tile");
  gtk_widget_set_hexpand (wrap, TRUE);
  gtk_widget_set_vexpand (wrap, TRUE);
  g_object_set_data (G_OBJECT (wrap), "ha-mini-index", GINT_TO_POINTER (idx));
  g_signal_connect (click, "released", G_CALLBACK (on_mini_tile_clicked), dash);
  gtk_widget_add_controller (wrap, GTK_EVENT_CONTROLLER (click));
  g_signal_connect (lp, "pressed", G_CALLBACK (on_mini_detail_long_press), dash);
  gtk_widget_add_controller (wrap, GTK_EVENT_CONTROLLER (lp));

  dash->home_minis[idx].wrapper = wrap;
  return wrap;
}

static GtkWidget *
make_hv_device_pill (HaLayerDashboard *dash, int idx, const char *default_icon)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *pill = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *ic = gtk_image_new_from_icon_name (default_icon != NULL ? default_icon : "kukui-light-symbolic");
  GtkGesture *click = gtk_gesture_click_new ();
  GtkGesture *lp = gtk_gesture_long_press_new ();

  gtk_widget_add_css_class (pill, "hv-mod-pill");
  gtk_widget_set_hexpand (pill, TRUE);
  gtk_image_set_pixel_size (GTK_IMAGE (ic), 22);
  dash->home_minis[idx].icon = GTK_IMAGE (ic);
  dash->home_minis[idx].title = make_label ("--", "hv-mod-pill-title", PANGO_ELLIPSIZE_END, FALSE);
  dash->home_minis[idx].value = GTK_LABEL (gtk_label_new (zh ? "已关闭" : "Off"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->home_minis[idx].value), "hv-mod-pill-state");

  gtk_box_append (GTK_BOX (pill), ic);
  gtk_box_append (GTK_BOX (pill), GTK_WIDGET (dash->home_minis[idx].title));
  gtk_box_append (GTK_BOX (pill), GTK_WIDGET (dash->home_minis[idx].value));

  g_object_set_data (G_OBJECT (pill), "ha-mini-index", GINT_TO_POINTER (idx));
  g_signal_connect (click, "released", G_CALLBACK (on_mini_tile_clicked), dash);
  gtk_widget_add_controller (pill, GTK_EVENT_CONTROLLER (click));
  g_signal_connect (lp, "pressed", G_CALLBACK (on_mini_detail_long_press), dash);
  gtk_widget_add_controller (pill, GTK_EVENT_CONTROLLER (lp));

  dash->home_minis[idx].wrapper = pill;
  return pill;
}

static GtkWidget *
make_hv_thermostat_hero (HaLayerDashboard *dash)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *inner = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *ctrl_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *cap_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *btn_down = gtk_button_new_from_icon_name ("go-down-symbolic");
  GtkWidget *btn_up = gtk_button_new_from_icon_name ("go-up-symbolic");
  GtkGesture *tap_temp = gtk_gesture_click_new ();
  GtkGesture *tap_cap = gtk_gesture_click_new ();
  GtkGesture *lp = gtk_gesture_long_press_new ();
  GtkWidget *wrap;

  gtk_widget_add_css_class (inner, "hv-hero-pad");
  dash->thermo_temp = make_center_label ("--°", "hv-thermostat-temp", PANGO_ELLIPSIZE_NONE, FALSE);
  gtk_widget_set_vexpand (GTK_WIDGET (dash->thermo_temp), TRUE);
  gtk_widget_set_valign (GTK_WIDGET (dash->thermo_temp), GTK_ALIGN_CENTER);
  g_signal_connect (tap_temp, "released", G_CALLBACK (on_thermo_detail_released), dash);
  gtk_widget_add_controller (GTK_WIDGET (dash->thermo_temp), GTK_EVENT_CONTROLLER (tap_temp));

  gtk_widget_add_css_class (btn_down, "hv-thermo-step-btn");
  gtk_widget_set_valign (btn_down, GTK_ALIGN_CENTER);
  g_signal_connect (btn_down, "clicked", G_CALLBACK (on_thermo_down_clicked), dash);

  gtk_widget_add_css_class (btn_up, "hv-thermo-step-btn");
  gtk_widget_set_valign (btn_up, GTK_ALIGN_CENTER);
  g_signal_connect (btn_up, "clicked", G_CALLBACK (on_thermo_up_clicked), dash);

  dash->thermo_title = make_center_label (zh ? "卧室空调" : "Thermostat", "hv-thermo-title", PANGO_ELLIPSIZE_END, FALSE);
  dash->thermo_sub = make_center_label (zh ? "卧室 · 等待数据" : "Room · Waiting", "hv-thermo-sub", PANGO_ELLIPSIZE_END, FALSE);
  gtk_widget_set_hexpand (cap_box, TRUE);
  gtk_widget_set_valign (cap_box, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (cap_box), GTK_WIDGET (dash->thermo_title));
  gtk_box_append (GTK_BOX (cap_box), GTK_WIDGET (dash->thermo_sub));
  g_signal_connect (tap_cap, "released", G_CALLBACK (on_thermo_detail_released), dash);
  gtk_widget_add_controller (cap_box, GTK_EVENT_CONTROLLER (tap_cap));

  gtk_widget_set_margin_start (ctrl_row, 8);
  gtk_widget_set_margin_end (ctrl_row, 8);
  gtk_widget_set_margin_bottom (ctrl_row, 6);
  gtk_box_append (GTK_BOX (ctrl_row), btn_down);
  gtk_box_append (GTK_BOX (ctrl_row), cap_box);
  gtk_box_append (GTK_BOX (ctrl_row), btn_up);

  gtk_box_append (GTK_BOX (inner), GTK_WIDGET (dash->thermo_temp));
  gtk_box_append (GTK_BOX (inner), ctrl_row);

  wrap = ha_glass_wrap (dash->wallpaper, dash->root_overlay, HA_RADIUS_HERO, inner);
  gtk_widget_add_css_class (wrap, "hv-liquid-tile");
  gtk_widget_set_hexpand (wrap, TRUE);
  gtk_widget_set_vexpand (wrap, TRUE);
  g_signal_connect (lp, "pressed", G_CALLBACK (on_thermo_long_pressed), dash);
  gtk_widget_add_controller (wrap, GTK_EVENT_CONTROLLER (lp));

  dash->thermo_card = wrap;
  return wrap;
}

static GtkWidget *
make_hv_clock_tile (HaLayerDashboard   *dash,
                    HaAnalogClockStyle  style,
                    gboolean            dark_ink,
                    gboolean            liquid_circle)
{
  GtkWidget *aspect = gtk_aspect_frame_new (0.5f, 0.5f, 1.0f, FALSE);
  GtkWidget *clk = ha_analog_clock_new (style, dark_ink);
  GtkGesture *tap = gtk_gesture_click_new ();

  dash->analog_clock = clk;
  gtk_widget_set_hexpand (aspect, TRUE);
  gtk_widget_set_vexpand (aspect, TRUE);
  gtk_widget_set_margin_top (aspect, 2);
  gtk_widget_set_margin_bottom (aspect, 2);

  if (liquid_circle) {
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *circle;
    gtk_widget_set_hexpand (box, TRUE);
    gtk_widget_set_vexpand (box, TRUE);
    gtk_box_append (GTK_BOX (box), clk);
    circle = ha_glass_wrap (dash->wallpaper, dash->root_overlay, HA_RADIUS_HERO, box);
    gtk_widget_add_css_class (circle, "hv-glass-circle");
    gtk_widget_set_hexpand (circle, TRUE);
    gtk_widget_set_vexpand (circle, TRUE);
    gtk_aspect_frame_set_child (GTK_ASPECT_FRAME (aspect), circle);
  } else {
    gtk_aspect_frame_set_child (GTK_ASPECT_FRAME (aspect), clk);
  }

  g_signal_connect (tap, "released", G_CALLBACK (on_standby_tile_released), dash);
  gtk_widget_add_controller (aspect, GTK_EVENT_CONTROLLER (tap));
  return aspect;
}

static GtkWidget *
make_hv_weather_tile (HaLayerDashboard *dash, gboolean is_pastel)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *inner = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *bot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *wrap;
  GtkGesture *tap = gtk_gesture_click_new ();

  gtk_widget_add_css_class (inner, "hv-mini-pad");
  gtk_widget_set_valign (inner, GTK_ALIGN_CENTER);
  gtk_widget_set_vexpand (inner, TRUE);

  gtk_widget_set_halign (top, GTK_ALIGN_CENTER);
  dash->weather_icon = GTK_IMAGE (gtk_image_new_from_icon_name ("kukui-weather-sunny-symbolic"));
  gtk_image_set_pixel_size (dash->weather_icon, 22);
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_icon), "hv-tile-glyph");
  dash->weather_loc = GTK_LABEL (gtk_label_new (zh ? "室外天气" : "Weather"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_loc), "hv-tile-sub");
  gtk_box_append (GTK_BOX (top), GTK_WIDGET (dash->weather_icon));
  gtk_box_append (GTK_BOX (top), GTK_WIDGET (dash->weather_loc));

  dash->weather_temp = make_center_label ("--°", "hv-tile-temp", PANGO_ELLIPSIZE_END, FALSE);

  gtk_widget_set_halign (bot, GTK_ALIGN_CENTER);
  dash->weather_m_cond = GTK_LABEL (gtk_label_new ("--"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_m_cond), "hv-tile-sub");
  dash->weather_m_hum = GTK_LABEL (gtk_label_new ("--%"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_m_hum), "hv-tile-sub");
  {
    GtkWidget *sep = gtk_label_new ("·");
    gtk_widget_add_css_class (sep, "hv-tile-sub");
    gtk_box_append (GTK_BOX (bot), GTK_WIDGET (dash->weather_m_cond));
    gtk_box_append (GTK_BOX (bot), sep);
    gtk_box_append (GTK_BOX (bot), GTK_WIDGET (dash->weather_m_hum));
  }

  gtk_box_append (GTK_BOX (inner), top);
  gtk_box_append (GTK_BOX (inner), GTK_WIDGET (dash->weather_temp));
  gtk_box_append (GTK_BOX (inner), bot);

  wrap = ha_glass_wrap (dash->wallpaper, dash->root_overlay, HA_RADIUS_HERO, inner);
  gtk_widget_add_css_class (wrap, is_pastel ? "hv-pastel-tile" : "hv-liquid-tile");
  gtk_widget_set_hexpand (wrap, TRUE);
  gtk_widget_set_vexpand (wrap, TRUE);
  g_signal_connect (tap, "released", G_CALLBACK (on_view_home_released), dash);
  gtk_widget_add_controller (wrap, GTK_EVENT_CONTROLLER (tap));
  return wrap;
}

static GtkWidget *
make_voice_bento_card (HaLayerDashboard *dash, gboolean is_pastel, gboolean compact)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *v_card_in;
  GtkWidget *v_icon = gtk_image_new_from_icon_name ("kukui-mic-symbolic");
  GtkWidget *v_card_wrap;
  GtkGesture *voice_tap = gtk_gesture_click_new ();

  if (compact) {
    GtkWidget *v_card_top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
    v_card_in = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class (v_card_in, "hv-mini-pad");
    gtk_image_set_pixel_size (GTK_IMAGE (v_icon), 20);
    gtk_widget_add_css_class (v_icon, "hv-tile-glyph");
    gtk_box_append (GTK_BOX (v_card_top), v_icon);
    gtk_box_append (GTK_BOX (v_card_top), GTK_WIDGET (make_label (zh ? "语音助手" : "Voice Assistant",
                                                                   "hv-tile-title",
                                                                   PANGO_ELLIPSIZE_END, FALSE)));
    dash->voice_mini_state = make_label (zh ? "待命 · 轻触说话" : "Ready · Tap to speak",
                                         "hv-tile-sub",
                                         PANGO_ELLIPSIZE_END, TRUE);
    gtk_widget_set_vexpand (GTK_WIDGET (dash->voice_mini_state), TRUE);
    gtk_box_append (GTK_BOX (v_card_in), v_card_top);
    gtk_box_append (GTK_BOX (v_card_in), GTK_WIDGET (dash->voice_mini_state));
  } else {
    v_card_in = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class (v_card_in, "hv-mini-pad");
    gtk_widget_set_valign (v_card_in, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand (v_card_in, TRUE);
    gtk_image_set_pixel_size (GTK_IMAGE (v_icon), 38);
    gtk_widget_add_css_class (v_icon, "hv-tile-glyph");
    gtk_widget_set_halign (v_icon, GTK_ALIGN_CENTER);
    dash->voice_mini_state = make_center_label (zh ? "轻触说话" : "Tap to speak",
                                                "hv-tile-sub",
                                                PANGO_ELLIPSIZE_END, FALSE);
    gtk_box_append (GTK_BOX (v_card_in), v_icon);
    gtk_box_append (GTK_BOX (v_card_in), GTK_WIDGET (make_center_label (zh ? "语音助手" : "Siri Voice",
                                                                         "hv-tile-title",
                                                                         PANGO_ELLIPSIZE_END, FALSE)));
    gtk_box_append (GTK_BOX (v_card_in), GTK_WIDGET (dash->voice_mini_state));
  }

  v_card_wrap = ha_glass_wrap (dash->wallpaper, dash->root_overlay, HA_RADIUS_HERO, v_card_in);
  gtk_widget_add_css_class (v_card_wrap, "hv-voice-accent");
  gtk_widget_add_css_class (v_card_wrap, is_pastel ? "hv-pastel-tile" : "hv-liquid-tile");
  gtk_widget_set_hexpand (v_card_wrap, TRUE);
  gtk_widget_set_vexpand (v_card_wrap, !compact);
  g_signal_connect (voice_tap, "released", G_CALLBACK (on_voice_card_released), dash);
  gtk_widget_add_controller (v_card_wrap, GTK_EVENT_CONTROLLER (voice_tap));
  return v_card_wrap;
}

static GtkWidget *
make_media_bento_card (HaLayerDashboard *dash, gboolean tile_mode)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *m_card_in = gtk_box_new (GTK_ORIENTATION_VERTICAL, tile_mode ? 5 : 8);
  GtkWidget *m_card_ic = gtk_image_new_from_icon_name ("kukui-media-symbolic");
  GtkWidget *m_play_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *m_play_ic = gtk_image_new_from_icon_name ("kukui-play-symbolic");
  GtkWidget *m_card_wrap;
  GtkGesture *media_tap = gtk_gesture_click_new ();

  if (tile_mode) {
    gtk_widget_add_css_class (m_card_in, "hv-mini-pad");
    gtk_widget_set_valign (m_card_in, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand (m_card_in, TRUE);
    gtk_image_set_pixel_size (GTK_IMAGE (m_card_ic), 30);
    gtk_widget_add_css_class (m_card_ic, "hv-tile-glyph");
    gtk_widget_set_halign (m_card_ic, GTK_ALIGN_CENTER);
    dash->media_mini_title = make_center_label ("HomePod mini", "hv-tile-title", PANGO_ELLIPSIZE_END, FALSE);
    dash->media_mini_state = make_center_label (zh ? "空闲" : "Idle", "hv-tile-sub", PANGO_ELLIPSIZE_END, FALSE);
    gtk_image_set_pixel_size (GTK_IMAGE (m_play_ic), 15);
    gtk_box_append (GTK_BOX (m_play_box), m_play_ic);
    gtk_box_append (GTK_BOX (m_play_box), gtk_label_new (zh ? "播放" : "Play"));
    dash->media_mini_btn = gtk_button_new ();
    gtk_button_set_child (GTK_BUTTON (dash->media_mini_btn), m_play_box);
    gtk_widget_add_css_class (dash->media_mini_btn, "hv-media-tile-btn");
    gtk_widget_set_halign (dash->media_mini_btn, GTK_ALIGN_CENTER);
    g_signal_connect (dash->media_mini_btn, "clicked", G_CALLBACK (on_media_mini_btn_clicked), dash);

    gtk_box_append (GTK_BOX (m_card_in), m_card_ic);
    gtk_box_append (GTK_BOX (m_card_in), GTK_WIDGET (dash->media_mini_title));
    gtk_box_append (GTK_BOX (m_card_in), GTK_WIDGET (dash->media_mini_state));
    gtk_box_append (GTK_BOX (m_card_in), dash->media_mini_btn);
  } else {
    GtkWidget *m_card_top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class (m_card_in, "hv-hero-pad");
    gtk_image_set_pixel_size (GTK_IMAGE (m_card_ic), 24);
    dash->media_mini_title = make_label ("HomePod mini", "bento-huge-head", PANGO_ELLIPSIZE_END, FALSE);
    dash->media_mini_state = make_label (zh ? "空闲" : "Idle", "hv-huge-hint", PANGO_ELLIPSIZE_END, TRUE);
    gtk_widget_set_vexpand (GTK_WIDGET (dash->media_mini_state), TRUE);

    gtk_image_set_pixel_size (GTK_IMAGE (m_play_ic), 18);
    gtk_box_append (GTK_BOX (m_play_box), m_play_ic);
    gtk_box_append (GTK_BOX (m_play_box), gtk_label_new (zh ? "播放 / 暂停" : "Play / Pause"));
    dash->media_mini_btn = gtk_button_new ();
    gtk_button_set_child (GTK_BUTTON (dash->media_mini_btn), m_play_box);
    gtk_widget_add_css_class (dash->media_mini_btn, "hv-media-play-pill");
    gtk_widget_set_halign (dash->media_mini_btn, GTK_ALIGN_START);
    g_signal_connect (dash->media_mini_btn, "clicked", G_CALLBACK (on_media_mini_btn_clicked), dash);

    gtk_box_append (GTK_BOX (m_card_top), m_card_ic);
    gtk_box_append (GTK_BOX (m_card_top), GTK_WIDGET (dash->media_mini_title));
    gtk_box_append (GTK_BOX (m_card_in), m_card_top);
    gtk_box_append (GTK_BOX (m_card_in), GTK_WIDGET (dash->media_mini_state));
    gtk_box_append (GTK_BOX (m_card_in), dash->media_mini_btn);
  }

  m_card_wrap = ha_glass_wrap (dash->wallpaper, dash->root_overlay, HA_RADIUS_HERO, m_card_in);
  gtk_widget_add_css_class (m_card_wrap, "hv-media-accent");
  gtk_widget_add_css_class (m_card_wrap, "hv-liquid-tile");
  gtk_widget_set_hexpand (m_card_wrap, TRUE);
  gtk_widget_set_vexpand (m_card_wrap, TRUE);
  g_signal_connect (media_tap, "released", G_CALLBACK (on_media_mini_card_released), dash);
  gtk_widget_add_controller (m_card_wrap, GTK_EVENT_CONTROLLER (media_tap));
  return m_card_wrap;
}

static GtkWidget *
make_photo_bento_card (HaLayerDashboard *dash, gboolean photo_clock)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *photo_overlay = gtk_overlay_new ();
  GtkWidget *photo_labels = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkGesture *photo_tap = gtk_gesture_click_new ();

  dash->photo_area = gtk_drawing_area_new ();
  gtk_widget_set_hexpand (dash->photo_area, TRUE);
  gtk_widget_set_vexpand (dash->photo_area, TRUE);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (dash->photo_area),
                                  photo_clock ? on_photo_clock_draw : on_photo_thumb_draw,
                                  dash, NULL);

  gtk_widget_set_valign (photo_labels, GTK_ALIGN_END);
  gtk_widget_set_margin_start (photo_labels, photo_clock ? 22 : 16);
  gtk_widget_set_margin_end (photo_labels, 16);
  gtk_widget_set_margin_bottom (photo_labels, photo_clock ? 20 : 14);
  if (photo_clock) {
    dash->photo_date_label = make_label (zh ? "精选回忆" : "Featured Memories", "hv-huge-hint", PANGO_ELLIPSIZE_END, FALSE);
    gtk_box_append (GTK_BOX (photo_labels), GTK_WIDGET (dash->photo_date_label));
    gtk_box_append (GTK_BOX (photo_labels), GTK_WIDGET (make_label (zh ? "桌面壁纸与相册" : "Photos & Memories", "bento-huge-head", PANGO_ELLIPSIZE_END, FALSE)));
  } else {
    gtk_box_append (GTK_BOX (photo_labels), GTK_WIDGET (make_label (zh ? "回忆" : "Memories", "hv-tile-sub", PANGO_ELLIPSIZE_END, FALSE)));
    gtk_box_append (GTK_BOX (photo_labels), GTK_WIDGET (make_label (zh ? "相册与壁纸" : "Photos", "bento-huge-head", PANGO_ELLIPSIZE_END, FALSE)));
  }

  gtk_overlay_set_child (GTK_OVERLAY (photo_overlay), dash->photo_area);
  gtk_overlay_add_overlay (GTK_OVERLAY (photo_overlay), photo_labels);
  gtk_widget_set_overflow (photo_overlay, GTK_OVERFLOW_HIDDEN);
  gtk_widget_set_hexpand (photo_overlay, TRUE);
  gtk_widget_set_vexpand (photo_overlay, TRUE);
  g_signal_connect (photo_tap, "released", G_CALLBACK (on_photo_card_released), dash);
  gtk_widget_add_controller (photo_overlay, GTK_EVENT_CONTROLLER (photo_tap));
  return photo_overlay;
}

static GtkWidget *
build_bento_modular (HaLayerDashboard *dash)
{
  GtkWidget *grid = gtk_grid_new ();

  dash->mini_count = 3;
  dash->skip_media_climate_in_minis = TRUE;

  gtk_grid_set_row_spacing (GTK_GRID (grid), 14);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 14);
  gtk_grid_set_row_homogeneous (GTK_GRID (grid), TRUE);
  gtk_grid_set_column_homogeneous (GTK_GRID (grid), TRUE);
  gtk_widget_set_hexpand (grid, TRUE);
  gtk_widget_set_vexpand (grid, TRUE);

  /* (0..1, 0..1): 2x2 Giant Apple Thermostat Hero */
  gtk_grid_attach (GTK_GRID (grid), make_hv_thermostat_hero (dash), 0, 0, 2, 2);

  /* (2, 0): 1:1 Circular Liquid Glass Analog Clock */
  gtk_grid_attach (GTK_GRID (grid), make_hv_clock_tile (dash, HA_ANALOG_CLOCK_LIQUID_GLASS, FALSE, TRUE), 2, 0, 1, 1);

  /* (3, 0): Outdoor Weather Liquid Glass Tile */
  gtk_grid_attach (GTK_GRID (grid), make_hv_weather_tile (dash, FALSE), 3, 0, 1, 1);

  /* (2, 1): Memories / Photo Tile */
  gtk_grid_attach (GTK_GRID (grid), make_photo_bento_card (dash, FALSE), 2, 1, 1, 1);

  /* (3, 1): HomePod mini Media Liquid Glass Tile */
  gtk_grid_attach (GTK_GRID (grid), make_media_bento_card (dash, TRUE), 3, 1, 1, 1);

  /* Row 2 (0..2): 3 Centered-Icon Liquid Glass Control Tiles */
  gtk_grid_attach (GTK_GRID (grid), make_hv_device_tile (dash, 0, FALSE, "kukui-light-symbolic", FALSE), 0, 2, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), make_hv_device_tile (dash, 1, FALSE, "kukui-fan-symbolic", FALSE), 1, 2, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), make_hv_device_tile (dash, 2, FALSE, "kukui-light-symbolic", FALSE), 2, 2, 1, 1);

  /* Row 2 (3): Siri / Voice Liquid Glass Tile */
  gtk_grid_attach (GTK_GRID (grid), make_voice_bento_card (dash, FALSE, FALSE), 3, 2, 1, 1);

  return grid;
}

static GtkWidget *
build_bento_home_focus (HaLayerDashboard *dash)
{
  gboolean night = dash->wallpaper != NULL && ha_wallpaper_get_night_glass (dash->wallpaper);
  GtkWidget *grid = gtk_grid_new ();

  dash->mini_count = 4;
  dash->skip_media_climate_in_minis = FALSE;

  gtk_grid_set_row_spacing (GTK_GRID (grid), 16);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 16);
  gtk_grid_set_row_homogeneous (GTK_GRID (grid), TRUE);
  gtk_grid_set_column_homogeneous (GTK_GRID (grid), TRUE);
  gtk_widget_set_hexpand (grid, TRUE);
  gtk_widget_set_vexpand (grid, TRUE);

  /* Row 0: Circular White Numeral Clock, Pastel Weather, Photo Memories, Voice Tile */
  gtk_grid_attach (GTK_GRID (grid), make_hv_clock_tile (dash, HA_ANALOG_CLOCK_LIGHT_NUMERALS, !night, FALSE), 0, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), make_hv_weather_tile (dash, TRUE), 1, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), make_photo_bento_card (dash, FALSE), 2, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), make_voice_bento_card (dash, TRUE, FALSE), 3, 0, 1, 1);

  /* Row 1: 4 Giant Centered-Icon Pastel Home Controls */
  gtk_grid_attach (GTK_GRID (grid), make_hv_device_tile (dash, 0, TRUE, "kukui-light-symbolic", FALSE), 0, 1, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), make_hv_device_tile (dash, 1, TRUE, "kukui-fan-symbolic", FALSE), 1, 1, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), make_hv_device_tile (dash, 2, TRUE, "kukui-climate-symbolic", FALSE), 2, 1, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), make_hv_device_tile (dash, 3, TRUE, "kukui-media-symbolic", FALSE), 3, 1, 1, 1);

  return grid;
}

static GtkWidget *
build_bento_gallery (HaLayerDashboard *dash)
{
  GtkWidget *cols = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16);
  GtkWidget *photo_hero = make_photo_bento_card (dash, TRUE);
  GtkWidget *env_pill = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *right_col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);
  GtkWidget *m_card = make_media_bento_card (dash, FALSE);
  GtkWidget *dev_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
  GtkWidget *v_card = make_voice_bento_card (dash, FALSE, TRUE);
  GtkGesture *view_home_tap = gtk_gesture_click_new ();

  dash->mini_count = 2;
  dash->skip_media_climate_in_minis = TRUE;
  gtk_widget_set_hexpand (cols, TRUE);
  gtk_widget_set_vexpand (cols, TRUE);

  gtk_widget_add_css_class (env_pill, "hv-gallery-pill");
  gtk_widget_set_halign (env_pill, GTK_ALIGN_START);
  gtk_widget_set_valign (env_pill, GTK_ALIGN_START);
  gtk_widget_set_margin_start (env_pill, 18);
  gtk_widget_set_margin_top (env_pill, 18);
  dash->weather_icon = GTK_IMAGE (gtk_image_new_from_icon_name ("kukui-weather-sunny-symbolic"));
  gtk_image_set_pixel_size (dash->weather_icon, 20);
  dash->weather_temp = GTK_LABEL (gtk_label_new ("--°"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_temp), "hv-room-inline-val");
  dash->home_temp = GTK_LABEL (gtk_label_new ("--°"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->home_temp), "hv-room-inline-val");
  dash->home_hum = GTK_LABEL (gtk_label_new ("--%"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->home_hum), "hv-room-inline-val");
  dash->home_dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_size_request (dash->home_dot, 8, 8);
  gtk_widget_set_valign (dash->home_dot, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (dash->home_dot, "ha-status-dot");

  gtk_box_append (GTK_BOX (env_pill), dash->home_dot);
  gtk_box_append (GTK_BOX (env_pill), GTK_WIDGET (dash->weather_icon));
  gtk_box_append (GTK_BOX (env_pill), GTK_WIDGET (dash->weather_temp));
  gtk_box_append (GTK_BOX (env_pill), gtk_label_new ("·"));
  gtk_box_append (GTK_BOX (env_pill), GTK_WIDGET (dash->home_temp));
  gtk_box_append (GTK_BOX (env_pill), GTK_WIDGET (dash->home_hum));
  g_signal_connect (view_home_tap, "released", G_CALLBACK (on_view_home_released), dash);
  gtk_widget_add_controller (env_pill, GTK_EVENT_CONTROLLER (view_home_tap));
  gtk_overlay_add_overlay (GTK_OVERLAY (photo_hero), env_pill);

  gtk_widget_set_size_request (right_col, 460, -1);
  gtk_widget_set_hexpand (right_col, FALSE);
  gtk_widget_set_vexpand (right_col, TRUE);

  gtk_box_set_homogeneous (GTK_BOX (dev_row), TRUE);
  gtk_widget_set_vexpand (dev_row, FALSE);
  gtk_widget_set_size_request (dev_row, -1, 170);
  gtk_box_append (GTK_BOX (dev_row), make_hv_device_tile (dash, 0, FALSE, "kukui-light-symbolic", TRUE));
  gtk_box_append (GTK_BOX (dev_row), make_hv_device_tile (dash, 1, FALSE, "kukui-fan-symbolic", TRUE));

  gtk_widget_set_vexpand (v_card, FALSE);
  gtk_widget_set_size_request (v_card, -1, 102);

  gtk_box_append (GTK_BOX (right_col), m_card);
  gtk_box_append (GTK_BOX (right_col), dev_row);
  gtk_box_append (GTK_BOX (right_col), v_card);

  gtk_box_append (GTK_BOX (cols), photo_hero);
  gtk_box_append (GTK_BOX (cols), right_col);
  return cols;
}

static void
format_modular_date (GtkLabel *sub_lbl, GtkLabel *day_lbl, GtkLabel *photo_lbl)
{
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  gboolean zh = ha_i18n_language_is_zh ();

  if (now == NULL)
    return;
  if (sub_lbl != NULL) {
    static const char *const WD_ZH[] = { "", "周一", "周二", "周三", "周四", "周五", "周六", "周日" };
    static const char *const WD_EN[] = { "", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" };
    int dow = CLAMP (g_date_time_get_day_of_week (now), 1, 7);
    int mon = g_date_time_get_month (now);
    g_autofree char *s = zh
      ? g_strdup_printf ("%s · %d月", WD_ZH[dow], mon)
      : g_strdup_printf ("%s %s", WD_EN[dow], g_date_time_format (now, "%b"));
    gtk_label_set_text (sub_lbl, s);
  }
  if (day_lbl != NULL) {
    g_autofree char *d = g_strdup_printf ("%d", g_date_time_get_day_of_month (now));
    gtk_label_set_text (day_lbl, d);
  }
  if (photo_lbl != NULL) {
    g_autofree char *pd = zh
      ? g_date_time_format (now, "%m月%d日 · 精选回忆")
      : g_date_time_format (now, "%a %b %e · Memories");
    gtk_label_set_text (photo_lbl, pd);
  }
}

static GtkWidget *
build_bento_classic (HaLayerDashboard *dash)
{
  gboolean zh = ha_i18n_language_is_zh ();
  gboolean night = dash->wallpaper != NULL && ha_wallpaper_get_night_glass (dash->wallpaper);
  GtkWidget *grid = gtk_grid_new ();
  GtkWidget *date_col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *weather_col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  GtkWidget *w_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *media_col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *media_top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *media_badge = ha_glass_icon_new (dash->wallpaper, dash->root_overlay,
                                              "audio-x-generic-symbolic", HA_GLASS_TINT_ROSE,
                                              48, 22, HA_RADIUS_ICON_DOCK);
  GtkWidget *media_meta = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *m_play_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *m_play_ic = gtk_image_new_from_icon_name ("kukui-play-symbolic");
  GtkWidget *room_col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  GtkWidget *room_top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *room_bot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *pills_col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);
  GtkWidget *voice_pill = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *voice_ic = gtk_image_new_from_icon_name ("kukui-mic-symbolic");
  GtkGesture *room_tap = gtk_gesture_click_new ();
  GtkGesture *media_tap = gtk_gesture_click_new ();
  GtkGesture *voice_tap = gtk_gesture_click_new ();

  dash->mini_count = 2;
  dash->skip_media_climate_in_minis = TRUE;

  gtk_grid_set_row_spacing (GTK_GRID (grid), 22);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 26);
  gtk_grid_set_row_homogeneous (GTK_GRID (grid), TRUE);
  gtk_grid_set_column_homogeneous (GTK_GRID (grid), TRUE);
  gtk_widget_set_hexpand (grid, TRUE);
  gtk_widget_set_vexpand (grid, TRUE);
  gtk_widget_set_margin_start (grid, 14);
  gtk_widget_set_margin_end (grid, 14);
  gtk_widget_set_margin_top (grid, 6);
  gtk_widget_set_margin_bottom (grid, 6);
  gtk_widget_add_css_class (grid, night ? "hv-modular-dark" : "hv-modular-light");

  /* (0,0) Giant Date Typography */
  gtk_widget_set_valign (date_col, GTK_ALIGN_CENTER);
  dash->modular_date_sub = make_label ("", "hv-mod-date-sub", PANGO_ELLIPSIZE_END, FALSE);
  dash->modular_date_day = make_label ("--", "hv-mod-date-day", PANGO_ELLIPSIZE_NONE, FALSE);
  format_modular_date (dash->modular_date_sub, dash->modular_date_day, NULL);
  gtk_box_append (GTK_BOX (date_col), GTK_WIDGET (dash->modular_date_sub));
  gtk_box_append (GTK_BOX (date_col), GTK_WIDGET (dash->modular_date_day));
  gtk_grid_attach (GTK_GRID (grid), date_col, 0, 0, 1, 1);

  /* (1,0) Borderless Analog Clock */
  gtk_grid_attach (GTK_GRID (grid), make_hv_clock_tile (dash, HA_ANALOG_CLOCK_BORDERLESS, !night, FALSE), 1, 0, 1, 1);

  /* (2,0) Borderless Weather */
  gtk_widget_set_valign (weather_col, GTK_ALIGN_CENTER);
  dash->weather_loc = make_label (zh ? "室外天气" : "Outdoor Weather", "hv-mod-caption", PANGO_ELLIPSIZE_END, FALSE);
  dash->weather_temp = make_label ("--°", "hv-mod-big-num", PANGO_ELLIPSIZE_END, FALSE);
  dash->weather_icon = GTK_IMAGE (gtk_image_new_from_icon_name ("kukui-weather-sunny-symbolic"));
  gtk_image_set_pixel_size (dash->weather_icon, 20);
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_icon), "hv-mod-sub");
  dash->weather_m_cond = GTK_LABEL (gtk_label_new ("--"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_m_cond), "hv-mod-sub");
  dash->weather_m_hum = GTK_LABEL (gtk_label_new ("--%"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_m_hum), "hv-mod-sub");
  dash->weather_hint = make_label ("", "hv-mod-sub", PANGO_ELLIPSIZE_END, FALSE);
  gtk_box_append (GTK_BOX (w_row), GTK_WIDGET (dash->weather_icon));
  gtk_box_append (GTK_BOX (w_row), GTK_WIDGET (dash->weather_m_cond));
  gtk_box_append (GTK_BOX (w_row), gtk_label_new ("·"));
  gtk_box_append (GTK_BOX (w_row), GTK_WIDGET (dash->weather_m_hum));
  gtk_box_append (GTK_BOX (weather_col), GTK_WIDGET (dash->weather_loc));
  gtk_box_append (GTK_BOX (weather_col), GTK_WIDGET (dash->weather_temp));
  gtk_box_append (GTK_BOX (weather_col), w_row);
  gtk_box_append (GTK_BOX (weather_col), GTK_WIDGET (dash->weather_hint));
  gtk_grid_attach (GTK_GRID (grid), weather_col, 2, 0, 1, 1);

  /* (0,1) Borderless Media / Now Playing */
  gtk_widget_set_valign (media_col, GTK_ALIGN_CENTER);
  dash->media_mini_title = make_label ("HomePod mini", "hv-mod-head", PANGO_ELLIPSIZE_END, FALSE);
  dash->media_mini_state = make_label (zh ? "空闲" : "Idle", "hv-mod-sub", PANGO_ELLIPSIZE_END, FALSE);
  gtk_box_append (GTK_BOX (media_meta), GTK_WIDGET (dash->media_mini_title));
  gtk_box_append (GTK_BOX (media_meta), GTK_WIDGET (dash->media_mini_state));
  gtk_box_append (GTK_BOX (media_top), media_badge);
  gtk_box_append (GTK_BOX (media_top), media_meta);
  g_signal_connect (media_tap, "released", G_CALLBACK (on_media_mini_card_released), dash);
  gtk_widget_add_controller (media_top, GTK_EVENT_CONTROLLER (media_tap));

  gtk_image_set_pixel_size (GTK_IMAGE (m_play_ic), 16);
  gtk_box_append (GTK_BOX (m_play_box), m_play_ic);
  gtk_box_append (GTK_BOX (m_play_box), gtk_label_new (zh ? "播放 / 暂停" : "Play / Pause"));
  dash->media_mini_btn = gtk_button_new ();
  gtk_button_set_child (GTK_BUTTON (dash->media_mini_btn), m_play_box);
  gtk_widget_add_css_class (dash->media_mini_btn, "hv-mod-pill");
  gtk_widget_set_halign (dash->media_mini_btn, GTK_ALIGN_START);
  g_signal_connect (dash->media_mini_btn, "clicked", G_CALLBACK (on_media_mini_btn_clicked), dash);
  gtk_box_append (GTK_BOX (media_col), media_top);
  gtk_box_append (GTK_BOX (media_col), dash->media_mini_btn);
  gtk_grid_attach (GTK_GRID (grid), media_col, 0, 1, 1, 1);

  /* (1,1) Borderless Indoor Climate */
  gtk_widget_set_valign (room_col, GTK_ALIGN_CENTER);
  dash->home_dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_size_request (dash->home_dot, 8, 8);
  gtk_widget_set_valign (dash->home_dot, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (dash->home_dot, "ha-status-dot");
  dash->home_title = make_label (zh ? "我的家" : "My Home", "hv-mod-caption", PANGO_ELLIPSIZE_END, FALSE);
  gtk_box_append (GTK_BOX (room_top), dash->home_dot);
  gtk_box_append (GTK_BOX (room_top), GTK_WIDGET (dash->home_title));

  dash->home_temp = make_label ("--°", "hv-mod-big-num", PANGO_ELLIPSIZE_END, FALSE);
  dash->home_hum = GTK_LABEL (gtk_label_new ("--%"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->home_hum), "hv-mod-sub");
  gtk_box_append (GTK_BOX (room_bot), GTK_WIDGET (make_label (zh ? "相对湿度" : "Humidity", "hv-mod-sub", PANGO_ELLIPSIZE_NONE, FALSE)));
  gtk_widget_set_hexpand (gtk_widget_get_first_child (room_bot), FALSE);
  gtk_box_append (GTK_BOX (room_bot), GTK_WIDGET (dash->home_hum));
  gtk_box_append (GTK_BOX (room_col), room_top);
  gtk_box_append (GTK_BOX (room_col), GTK_WIDGET (dash->home_temp));
  gtk_box_append (GTK_BOX (room_col), room_bot);
  g_signal_connect (room_tap, "released", G_CALLBACK (on_view_home_released), dash);
  gtk_widget_add_controller (room_col, GTK_EVENT_CONTROLLER (room_tap));
  gtk_grid_attach (GTK_GRID (grid), room_col, 1, 1, 1, 1);

  /* (2,1) Borderless Quick Control Pills */
  gtk_widget_set_valign (pills_col, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (pills_col), make_hv_device_pill (dash, 0, "kukui-light-symbolic"));
  gtk_box_append (GTK_BOX (pills_col), make_hv_device_pill (dash, 1, "kukui-fan-symbolic"));

  gtk_widget_add_css_class (voice_pill, "hv-mod-pill");
  gtk_widget_set_hexpand (voice_pill, TRUE);
  gtk_image_set_pixel_size (GTK_IMAGE (voice_ic), 22);
  dash->voice_mini_state = GTK_LABEL (gtk_label_new (zh ? "待命" : "Ready"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->voice_mini_state), "hv-mod-pill-state");
  gtk_box_append (GTK_BOX (voice_pill), voice_ic);
  gtk_box_append (GTK_BOX (voice_pill), GTK_WIDGET (make_label (zh ? "语音助手" : "Siri Voice", "hv-mod-pill-title", PANGO_ELLIPSIZE_END, FALSE)));
  gtk_box_append (GTK_BOX (voice_pill), GTK_WIDGET (dash->voice_mini_state));
  g_signal_connect (voice_tap, "released", G_CALLBACK (on_voice_card_released), dash);
  gtk_widget_add_controller (voice_pill, GTK_EVENT_CONTROLLER (voice_tap));
  gtk_box_append (GTK_BOX (pills_col), voice_pill);
  gtk_grid_attach (GTK_GRID (grid), pills_col, 2, 1, 1, 1);

  return grid;
}

static void update_bento_hero (HaLayerDashboard *dash, JsonObject *root);

static void
reset_bento_refs (HaLayerDashboard *dash)
{
  dash->weather_icon = NULL;
  dash->weather_loc = NULL;
  dash->weather_temp = NULL;
  dash->weather_hint = NULL;
  dash->weather_m_cond_icon = NULL;
  dash->weather_m_cond = NULL;
  dash->weather_m_hum = NULL;
  dash->weather_m_aqi = NULL;
  dash->analog_clock = NULL;
  dash->modular_date_sub = NULL;
  dash->modular_date_day = NULL;
  dash->last_clock_min = -1;
  dash->skip_media_climate_in_minis = FALSE;
  dash->thermo_card = NULL;
  dash->thermo_temp = NULL;
  dash->thermo_title = NULL;
  dash->thermo_sub = NULL;
  g_clear_pointer (&dash->climate_card_node, json_node_free);
  g_clear_pointer (&dash->climate_down_payload, g_free);
  g_clear_pointer (&dash->climate_up_payload, g_free);
  g_clear_pointer (&dash->climate_power_payload, g_free);
  dash->home_title = NULL;
  dash->home_dot = NULL;
  dash->home_temp = NULL;
  dash->home_hum = NULL;
  dash->photo_area = NULL;
  dash->photo_date_label = NULL;
  dash->media_mini_title = NULL;
  dash->media_mini_state = NULL;
  dash->media_mini_btn = NULL;
  dash->voice_mini_state = NULL;
  for (int i = 0; i < 4; i++) {
    g_clear_pointer (&dash->home_minis[i].payload, g_free);
    g_clear_pointer (&dash->home_minis[i].card_node, json_node_free);
    memset (&dash->home_minis[i], 0, sizeof (dash->home_minis[i]));
  }
}

static void
rebuild_bento_layout (HaLayerDashboard *dash)
{
  GtkWidget *child, *content;
  HaBentoLayout layout;

  if (dash->page_bento == NULL)
    return;

  while ((child = gtk_widget_get_first_child (dash->page_bento)) != NULL)
    gtk_box_remove (GTK_BOX (dash->page_bento), child);

  reset_bento_refs (dash);
  layout = dash->wallpaper != NULL ? ha_wallpaper_get_bento_layout (dash->wallpaper) : HA_BENTO_LAYOUT_MODULAR;
  dash->active_bento_layout = layout;

  switch (layout) {
  case HA_BENTO_LAYOUT_HOME_FOCUS:
    content = build_bento_home_focus (dash);
    break;
  case HA_BENTO_LAYOUT_GALLERY:
    content = build_bento_gallery (dash);
    break;
  case HA_BENTO_LAYOUT_CLASSIC:
    content = build_bento_classic (dash);
    break;
  case HA_BENTO_LAYOUT_MODULAR:
  default:
    content = build_bento_modular (dash);
    break;
  }

  gtk_box_append (GTK_BOX (dash->page_bento), content);

  if (dash->model != NULL && dash->model->root != NULL)
    update_bento_hero (dash, json_node_get_object (dash->model->root));
  if (dash->voice_mini_state != NULL && dash->last_voice_summary != NULL)
    gtk_label_set_text (dash->voice_mini_state, dash->last_voice_summary);
  if (dash->photo_date_label != NULL)
    format_modular_date (NULL, NULL, dash->photo_date_label);
  sync_surface_tone (dash);
  if (GTK_IS_WIDGET (dash->wallpaper_area))
    gtk_widget_queue_draw (dash->wallpaper_area);
}

static GtkWidget *
build_bento_page (HaLayerDashboard *dash)
{
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkGesture *lp = gtk_gesture_long_press_new ();

  gtk_widget_set_hexpand (page, TRUE);
  gtk_widget_set_vexpand (page, TRUE);
  dash->page_bento = page;
  g_signal_connect (lp, "pressed", G_CALLBACK (on_bento_long_pressed), dash);
  gtk_widget_add_controller (page, GTK_EVENT_CONTROLLER (lp));
  rebuild_bento_layout (dash);
  return page;
}

static GtkWidget *
build_media_page (HaLayerDashboard *dash)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 16);
  GtkWidget *back_btn = gtk_button_new_with_label (zh ? "‹ 返回首页" : "‹ Home");
  GtkWidget *inner = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);
  GtkWidget *top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *ic = gtk_image_new_from_icon_name ("kukui-media-symbolic");
  GtkWidget *card;

  gtk_widget_set_halign (page, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (page, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (page, TRUE);
  gtk_widget_set_vexpand (page, TRUE);

  gtk_widget_add_css_class (back_btn, "ha-pill-button");
  gtk_widget_add_css_class (back_btn, "ha-home-pill");
  gtk_widget_set_halign (back_btn, GTK_ALIGN_START);
  g_signal_connect (back_btn, "clicked", G_CALLBACK (on_back_home_clicked), dash);
  gtk_box_append (GTK_BOX (page), back_btn);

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
  GtkWidget *hdr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *back_btn = gtk_button_new_with_label (zh ? "‹ 返回首页" : "‹ Home");
  GtkWidget *scroll = gtk_scrolled_window_new ();

  gtk_widget_set_hexpand (page, TRUE);
  gtk_widget_set_vexpand (page, TRUE);

  gtk_widget_add_css_class (back_btn, "ha-pill-button");
  gtk_widget_add_css_class (back_btn, "ha-home-pill");
  g_signal_connect (back_btn, "clicked", G_CALLBACK (on_back_home_clicked), dash);
  dash->nav_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_box_append (GTK_BOX (hdr), back_btn);
  gtk_box_append (GTK_BOX (hdr), dash->nav_box);
  gtk_box_append (GTK_BOX (page), hdr);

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
make_dock_icon (HaLayerDashboard *dash,
                const char       *icon_name,
                const char       *label_text,
                const char       *badge_class,
                GCallback         cb,
                gpointer          user_data,
                int               carousel_idx)
{
  GtkWidget *btn = gtk_button_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *icon = ha_glass_icon_new (dash->wallpaper,
                                       dash->root_overlay,
                                       icon_name,
                                       ha_glass_tint_from_class (badge_class),
                                       48,
                                       22,
                                       HA_RADIUS_ICON_DOCK);
  GtkWidget *lbl = gtk_label_new (label_text);

  gtk_widget_add_css_class (btn, "hv-dock-btn");
  gtk_widget_set_valign (btn, GTK_ALIGN_CENTER);
  gtk_widget_set_vexpand (btn, FALSE);
  gtk_widget_set_hexpand (btn, FALSE);
  gtk_widget_add_css_class (lbl, "hv-dock-label");
  gtk_box_append (GTK_BOX (box), icon);
  gtk_box_append (GTK_BOX (box), lbl);
  gtk_button_set_child (GTK_BUTTON (btn), box);
  if (carousel_idx >= 0) {
    g_object_set_data (G_OBJECT (btn), "ha-carousel-idx", GINT_TO_POINTER (carousel_idx));
    if (carousel_idx < (int) G_N_ELEMENTS (dash->dock_page_btns))
      dash->dock_page_btns[carousel_idx] = btn;
  }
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

  sync_high_contrast_class (dash);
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

  dash->page_bento = build_bento_page (dash);
  dash->page_rooms = build_rooms_page (dash);
  dash->page_media = build_media_page (dash);

  adw_carousel_append (dash->carousel, dash->page_bento);
  adw_carousel_append (dash->carousel, dash->page_rooms);
  adw_carousel_append (dash->carousel, dash->page_media);
  g_signal_connect (dash->carousel, "page-changed", G_CALLBACK (on_carousel_page_changed), dash);
  g_signal_connect (dash->carousel, "notify::position", G_CALLBACK (on_carousel_position_changed), dash);
  sync_surface_tone (dash);

  dots = adw_carousel_indicator_dots_new ();
  adw_carousel_indicator_dots_set_carousel (ADW_CAROUSEL_INDICATOR_DOTS (dots), dash->carousel);
  gtk_widget_set_halign (dots, GTK_ALIGN_CENTER);

  dock_wrap = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_halign (dock_wrap, GTK_ALIGN_CENTER);
  dock_inner = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  gtk_widget_add_css_class (dock_inner, "hv-dock-inner");

  gtk_box_append (GTK_BOX (dock_inner), make_dock_icon (dash, "go-home-symbolic", zh ? "主页" : "Home", "badge-amber", G_CALLBACK (on_scroll_page_clicked), dash, 0));
  gtk_box_append (GTK_BOX (dock_inner), make_dock_icon (dash, "view-grid-symbolic", zh ? "设备" : "Devices", "badge-teal", G_CALLBACK (on_scroll_page_clicked), dash, 1));
  gtk_box_append (GTK_BOX (dock_inner), make_dock_icon (dash, "audio-x-generic-symbolic", zh ? "媒体" : "Media", "badge-rose", G_CALLBACK (on_scroll_page_clicked), dash, 2));
  gtk_box_append (GTK_BOX (dock_inner), make_dock_icon (dash, "preferences-system-time-symbolic", zh ? "时钟" : "Clock", "badge-indigo", G_CALLBACK (on_open_standby_cb), dash, -1));
  gtk_box_append (GTK_BOX (dock_inner), make_dock_icon (dash, "view-app-grid-symbolic", zh ? "应用" : "Apps", "badge-blue", G_CALLBACK (on_open_apps_cb), dash, -1));
  gtk_box_append (GTK_BOX (dock_inner), make_dock_icon (dash, "emblem-system-symbolic", zh ? "设置" : "Settings", "badge-slate", G_CALLBACK (on_open_settings_cb), dash, -1));
  sync_dock_active_page (dash, 0);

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
  g_free (dash->last_voice_summary);
  g_free (dash->climate_down_payload);
  g_free (dash->climate_up_payload);
  g_free (dash->climate_power_payload);
  g_clear_pointer (&dash->climate_card_node, json_node_free);
  for (int i = 0; i < 4; i++) {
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

void
ha_layer_dashboard_set_layout_picker_callback (HaLayerDashboard         *dashboard,
                                               HaDashboardOverlayAction  callback,
                                               gpointer                  user_data)
{
  g_return_if_fail (dashboard != NULL);
  dashboard->on_open_layout_picker = callback;
  dashboard->layout_picker_user_data = user_data;
}

void
ha_layer_dashboard_set_surface_tone_callback (HaLayerDashboard         *dashboard,
                                              HaDashboardOverlayAction  callback,
                                              gpointer                  user_data)
{
  g_return_if_fail (dashboard != NULL);
  dashboard->on_surface_tone_changed = callback;
  dashboard->surface_tone_user_data = user_data;
}

gboolean
ha_layer_dashboard_is_light_surface (HaLayerDashboard *dash)
{
  double pos;
  gboolean night_glass;

  if (dash == NULL)
    return FALSE;
  night_glass = dash->wallpaper != NULL && ha_wallpaper_get_night_glass (dash->wallpaper);
  if (night_glass)
    return FALSE;
  pos = dash->carousel != NULL ? adw_carousel_get_position (dash->carousel) : 0.0;
  if (pos >= 0.5)
    return FALSE;
  return dash->active_bento_layout == HA_BENTO_LAYOUT_HOME_FOCUS ||
         dash->active_bento_layout == HA_BENTO_LAYOUT_CLASSIC;
}

void
ha_layer_dashboard_tick_clock (HaLayerDashboard *dash)
{
  g_autoptr (GDateTime) now = NULL;
  int min_now;

  if (dash == NULL)
    return;
  if (dash->analog_clock != NULL)
    ha_analog_clock_tick (dash->analog_clock);

  now = g_date_time_new_now_local ();
  if (now == NULL)
    return;
  min_now = g_date_time_get_hour (now) * 60 + g_date_time_get_minute (now);
  if (min_now != dash->last_clock_min) {
    dash->last_clock_min = min_now;
    if (dash->modular_date_sub != NULL || dash->modular_date_day != NULL || dash->photo_date_label != NULL)
      format_modular_date (dash->modular_date_sub, dash->modular_date_day, dash->photo_date_label);
    if (dash->photo_area != NULL && dash->active_bento_layout == HA_BENTO_LAYOUT_GALLERY)
      gtk_widget_queue_draw (dash->photo_area);
  }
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
format_thermostat_numeral (const char *raw, char *out, gsize out_sz)
{
  gsize len;
  if (raw == NULL || *raw == '\0') {
    g_strlcpy (out, "--°", out_sz);
    return;
  }
  g_strlcpy (out, raw, out_sz);
  g_strstrip (out);
  len = strlen (out);
  if (len > 1 && (out[len - 1] == 'C' || out[len - 1] == 'c' || out[len - 1] == 'F' || out[len - 1] == 'f'))
    out[len - 1] = '\0';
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
  JsonObject *climate_card = NULL;
  int max_minis = CLAMP (dash->mini_count, 0, 4);
  char room_temp_str[32] = "--°";
  char room_hum_str[32] = "--%";
  const char *room_title_str = zh ? "我的家" : "My Home";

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
    if (dash->weather_icon != NULL)
      gtk_image_set_from_icon_name (dash->weather_icon, icon_final);
    if (dash->weather_m_cond_icon != NULL)
      gtk_image_set_from_icon_name (dash->weather_m_cond_icon, icon_final);
    if (dash->weather_loc != NULL)
      gtk_label_set_text (dash->weather_loc, zh ? "室外天气" : "Weather");
    if (dash->weather_temp != NULL)
      gtk_label_set_text (dash->weather_temp, *wtemp ? wtemp : "--°");
    if (dash->weather_hint != NULL)
      gtk_label_set_text (dash->weather_hint, *whint ? whint : wdet);
    if (dash->weather_m_cond != NULL)
      gtk_label_set_text (dash->weather_m_cond, *wcond ? wcond : "--");
    if (dash->weather_m_hum != NULL)
      gtk_label_set_text (dash->weather_m_hum, hum_val);
    if (dash->weather_m_aqi != NULL)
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
    if (*rtitle)
      room_title_str = rtitle;
    if (*rtemp)
      g_strlcpy (room_temp_str, rtemp, sizeof (room_temp_str));
    if (*hum_val)
      g_strlcpy (room_hum_str, hum_val, sizeof (room_hum_str));

    if (dash->home_title != NULL)
      gtk_label_set_text (dash->home_title, heading);
    if (dash->home_temp != NULL)
      gtk_label_set_text (dash->home_temp, *rtemp ? rtemp : "--°");
    if (dash->home_hum != NULL)
      gtk_label_set_text (dash->home_hum, hum_val);
  }

  if (dash->home_dot != NULL) {
    if (ha_live)
      gtk_widget_add_css_class (dash->home_dot, "connected");
    else
      gtk_widget_remove_css_class (dash->home_dot, "connected");
  }

  /* Populate up to max_minis device Bento tiles and locate Media + Climate hero cards */
  int mini_idx = 0;
  for (guint p = 0; pages != NULL && p < json_array_get_length (pages); p++) {
    JsonArray *cards = ha_dashboard_array (json_array_get_object_element (pages, p), "cards");
    for (guint c = 0; cards != NULL && c < json_array_get_length (cards); c++) {
      JsonObject *card = json_array_get_object_element (cards, c);
      const char *ctype = ha_dashboard_string (card, "type");
      const char *cid = ha_dashboard_string (card, "id");
      JsonArray *acts = ha_dashboard_array (card, "actions");
      gboolean is_media = g_strcmp0 (ctype, "media") == 0;
      gboolean is_climate = g_strcmp0 (ctype, "climate") == 0;
      gboolean skip_mini = dash->skip_media_climate_in_minis && (is_media || is_climate);

      if (is_media && media_card == NULL)
        media_card = card;
      if (is_climate && climate_card == NULL && ha_dashboard_bool (card, "available"))
        climate_card = card;

      if (!skip_mini &&
          mini_idx < max_minis && dash->home_minis[mini_idx].wrapper != NULL &&
          ha_dashboard_bool (card, "available") &&
          acts != NULL && json_array_get_length (acts) > 0 &&
          (!is_media || max_minis > 2)) {
        const char *primary_id = ha_dashboard_string (json_array_get_object_element (acts, 0), "id");
        const char *icon_name = ha_dashboard_string (card, "icon");
        const char *cval = ha_dashboard_string (card, "value");
        gboolean active = ha_dashboard_bool (card, "active");
        const char *state_txt;

        if (*cval != '\0' && g_strcmp0 (cval, "开") != 0 && g_strcmp0 (cval, "关") != 0 &&
            g_ascii_strcasecmp (cval, "on") != 0 && g_ascii_strcasecmp (cval, "off") != 0)
          state_txt = cval;
        else if (active)
          state_txt = zh ? "已开启" : "On";
        else
          state_txt = zh ? "已关闭" : "Off";

        if (dash->home_minis[mini_idx].icon != NULL)
          gtk_image_set_from_icon_name (dash->home_minis[mini_idx].icon, *icon_name ? icon_name : "kukui-light-symbolic");
        if (dash->home_minis[mini_idx].title != NULL)
          gtk_label_set_text (dash->home_minis[mini_idx].title, ha_dashboard_string (card, "title"));
        if (dash->home_minis[mini_idx].value != NULL)
          gtk_label_set_text (dash->home_minis[mini_idx].value, state_txt);

        g_free (dash->home_minis[mini_idx].payload);
        dash->home_minis[mini_idx].payload = build_action_payload (cid, primary_id);
        g_clear_pointer (&dash->home_minis[mini_idx].card_node, json_node_free);
        dash->home_minis[mini_idx].card_node = box_card_node (card);
        if (active)
          gtk_widget_add_css_class (dash->home_minis[mini_idx].wrapper, "active");
        else
          gtk_widget_remove_css_class (dash->home_minis[mini_idx].wrapper, "active");
        mini_idx++;
      }
    }
  }

  /* Bind Thermostat 2x2 Hero */
  g_clear_pointer (&dash->climate_card_node, json_node_free);
  g_clear_pointer (&dash->climate_down_payload, g_free);
  g_clear_pointer (&dash->climate_up_payload, g_free);
  g_clear_pointer (&dash->climate_power_payload, g_free);
  if (climate_card != NULL) {
    const char *cid = ha_dashboard_string (climate_card, "id");
    const char *ctitle = ha_dashboard_string (climate_card, "title");
    const char *cval = ha_dashboard_string (climate_card, "value");
    gboolean cactive = ha_dashboard_bool (climate_card, "active");
    JsonArray *cacts = ha_dashboard_array (climate_card, "actions");
    char num_buf[32] = {0};
    g_autofree char *sub_txt = g_strdup_printf (zh ? "%s · 室内 %s · %s" : "%s · Indoor %s · %s",
                                                room_title_str, room_temp_str, room_hum_str);

    format_thermostat_numeral (*cval ? cval : room_temp_str, num_buf, sizeof (num_buf));
    dash->climate_card_node = box_card_node (climate_card);
    for (guint a = 0; cacts != NULL && a < json_array_get_length (cacts); a++) {
      JsonObject *act = json_array_get_object_element (cacts, a);
      const char *aid = ha_dashboard_string (act, "id");
      if (g_strcmp0 (aid, "temp_down") == 0 && dash->climate_down_payload == NULL)
        dash->climate_down_payload = build_action_payload (cid, aid);
      else if (g_strcmp0 (aid, "temp_up") == 0 && dash->climate_up_payload == NULL)
        dash->climate_up_payload = build_action_payload (cid, aid);
      else if ((g_strcmp0 (aid, "power") == 0 || g_strcmp0 (aid, "toggle") == 0) && dash->climate_power_payload == NULL)
        dash->climate_power_payload = build_action_payload (cid, aid);
    }

    if (dash->thermo_temp != NULL)
      gtk_label_set_text (dash->thermo_temp, num_buf);
    if (dash->thermo_title != NULL)
      gtk_label_set_text (dash->thermo_title, *ctitle ? ctitle : (zh ? "卧室空调" : "Thermostat"));
    if (dash->thermo_sub != NULL)
      gtk_label_set_text (dash->thermo_sub, sub_txt);
    if (dash->thermo_card != NULL) {
      if (cactive)
        gtk_widget_add_css_class (dash->thermo_card, "active");
      else
        gtk_widget_remove_css_class (dash->thermo_card, "active");
    }
  } else if (dash->thermo_temp != NULL) {
    gtk_label_set_text (dash->thermo_temp, room_temp_str);
    if (dash->thermo_title != NULL)
      gtk_label_set_text (dash->thermo_title, room_title_str);
    if (dash->thermo_sub != NULL) {
      g_autofree char *sub_txt = g_strdup_printf (zh ? "相对湿度 %s" : "Humidity %s", room_hum_str);
      gtk_label_set_text (dash->thermo_sub, sub_txt);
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

    if (dash->media_mini_title != NULL)
      gtk_label_set_text (dash->media_mini_title, *m_title ? m_title : "Media");
    if (dash->media_mini_state != NULL)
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
  gboolean zh = ha_i18n_language_is_zh ();

  if (dash == NULL || model == NULL)
    return;

  if (model->voice.summary != NULL) {
    const char *clean_voice =
      (strstr (model->voice.summary, "ASR") != NULL || strstr (model->voice.summary, "待命") != NULL)
        ? (zh ? "待命 · 轻触说话" : "Ready · Tap to speak")
        : model->voice.summary;
    g_free (dash->last_voice_summary);
    dash->last_voice_summary = g_strdup (clean_voice);
    if (dash->voice_mini_state != NULL)
      gtk_label_set_text (dash->voice_mini_state, clean_voice);
  }
}
