#include "layer-dashboard.h"

#include "analog-clock.h"
#include "calendar-view.h"
#include "glass-card.h"
#include "glass-icon.h"
#include "ha-agent-client.h"
#include "ha-dashboard-model.h"
#include "ha-i18n.h"
#include "ha-log.h"
#include "ha-spring.h"
#include "ha-status-source.h"
#include "ha-type-scale.h"
#include "motion-stage.h"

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

/* GPU-Native Full-Screen Backdrop Widget (Single GPU Texture Quad, Zero Per-Frame Blur) */
#define HA_TYPE_BACKDROP_WIDGET (ha_backdrop_widget_get_type ())
G_DECLARE_FINAL_TYPE (HaBackdropWidget, ha_backdrop_widget, HA, BACKDROP_WIDGET, GtkWidget)

struct _HaBackdropWidget {
  GtkWidget parent_instance;
  HaWallpaper *wp;
  HaBentoLayout cur_layout;
  HaBentoLayout next_layout;
  double blend_p;
};

G_DEFINE_TYPE (HaBackdropWidget, ha_backdrop_widget, GTK_TYPE_WIDGET)

static inline GdkRGBA
bd_rgba (double r, double g, double b, double a)
{
  return (GdkRGBA) { (float) r, (float) g, (float) b, (float) a };
}

static void
ha_backdrop_widget_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  HaBackdropWidget *self = HA_BACKDROP_WIDGET (widget);
  int w = gtk_widget_get_width (widget);
  int h = gtk_widget_get_height (widget);
  graphene_rect_t full;
  gboolean night;
  double p, w_cur, w_next;
  double w_white = 0.0, w_sage = 0.0, total_solid = 0.0;

  if (w < 2 || h < 2 || self->wp == NULL)
    return;

  if (ha_wallpaper_get_width (self->wp) != w ||
      ha_wallpaper_get_height (self->wp) != h)
    ha_wallpaper_set_size (self->wp, w, h);

  full = GRAPHENE_RECT_INIT (0.0f, 0.0f, (float) w, (float) h);
  night = ha_wallpaper_get_night_glass (self->wp);
  p = CLAMP (self->blend_p, 0.0, 1.0);
  w_cur = 1.0 - p;
  w_next = p;

  if (self->cur_layout == HA_BENTO_LAYOUT_HOME_FOCUS)
    w_white += w_cur;
  else if (self->cur_layout == HA_BENTO_LAYOUT_CLASSIC)
    w_sage += w_cur;

  if (self->next_layout == HA_BENTO_LAYOUT_HOME_FOCUS)
    w_white += w_next;
  else if (self->next_layout == HA_BENTO_LAYOUT_CLASSIC)
    w_sage += w_next;

  total_solid = CLAMP (w_white + w_sage, 0.0, 1.0);

  if (total_solid < 0.999) {
    GdkTexture *tex = ha_wallpaper_get_base_texture (self->wp);
    if (tex != NULL)
      gtk_snapshot_append_texture (snapshot, tex, &full);
    else {
      GdkRGBA bg = bd_rgba (0.06, 0.08, 0.12, 1.0);
      gtk_snapshot_append_color (snapshot, &bg, &full);
    }

    /* Light 48 px GPU bottom vignette for Home Grabber legibility */
    if (h > 48) {
      graphene_rect_t vr = GRAPHENE_RECT_INIT (0.0f, (float) (h - 48), (float) w, 48.0f);
      GskColorStop stops[2] = {
        { 0.0f, bd_rgba (0.0, 0.0, 0.0, 0.0) },
        { 1.0f, bd_rgba (0.02, 0.03, 0.06, 0.24 * (1.0 - total_solid)) },
      };
      gtk_snapshot_append_linear_gradient (snapshot,
                                           &vr,
                                           &GRAPHENE_POINT_INIT (0.0f, (float) (h - 48)),
                                           &GRAPHENE_POINT_INIT (0.0f, (float) h),
                                           stops,
                                           2);
    }
  }

  if (w_white > 0.005) {
    GdkRGBA c = night
      ? bd_rgba (0.07, 0.08, 0.10, w_white)
      : bd_rgba (0.95, 0.95, 0.97, w_white);
    gtk_snapshot_append_color (snapshot, &c, &full);
  }

  if (w_sage > 0.005) {
    GskColorStop stops[2];
    if (night) {
      stops[0] = (GskColorStop) { 0.0f, bd_rgba (0.035, 0.043, 0.055, w_sage) };
      stops[1] = (GskColorStop) { 1.0f, bd_rgba (0.025, 0.030, 0.040, w_sage) };
    } else {
      stops[0] = (GskColorStop) { 0.0f, bd_rgba (0.80, 0.84, 0.81, w_sage) };
      stops[1] = (GskColorStop) { 1.0f, bd_rgba (0.74, 0.79, 0.76, w_sage) };
    }
    gtk_snapshot_append_linear_gradient (snapshot,
                                         &full,
                                         &GRAPHENE_POINT_INIT (0.0f, 0.0f),
                                         &GRAPHENE_POINT_INIT ((float) w * 0.45f, (float) h),
                                         stops,
                                         2);
  }
}

static void
ha_backdrop_widget_class_init (HaBackdropWidgetClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);
  widget_class->snapshot = ha_backdrop_widget_snapshot;
}

static void
ha_backdrop_widget_init (HaBackdropWidget *self)
{
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (self), TRUE);
  gtk_widget_set_can_target (GTK_WIDGET (self), FALSE);
}

#define HA_FACE_BINDINGS_FIELDS                     \
  GtkImage *weather_icon;                           \
  GtkLabel *weather_loc;                            \
  GtkLabel *weather_temp;                           \
  GtkLabel *weather_hint;                           \
  GtkImage *weather_m_cond_icon;                    \
  GtkLabel *weather_m_cond;                         \
  GtkLabel *weather_m_hum;                          \
  GtkLabel *weather_m_aqi;                          \
  GtkWidget *weather_sep;                           \
  GtkWidget *weather_aqi_sep;                       \
  GtkWidget *analog_clock;                          \
  GtkLabel *clock_hh;                               \
  GtkLabel *clock_mm;                               \
  GtkLabel *clock_date;                             \
  GtkWidget *calendar_view;                         \
  GtkLabel *cal_greeting;                           \
  GtkLabel *cal_time_pill;                          \
  GtkWidget *cal_progress_bar;                      \
  GtkLabel *modular_date_sub;                       \
  GtkLabel *modular_date_day;                       \
  int last_clock_min;                               \
  GtkWidget *thermo_card;                           \
  GtkLabel *thermo_temp;                            \
  GtkLabel *thermo_title;                           \
  GtkLabel *thermo_sub;                             \
  JsonNode *climate_card_node;                      \
  char *climate_down_payload;                       \
  char *climate_up_payload;                         \
  char *climate_power_payload;                      \
  GtkLabel *home_title;                             \
  GtkWidget *home_dot;                              \
  GtkLabel *home_temp;                              \
  GtkLabel *home_hum;                               \
  GtkLabel *home_target;                            \
  GtkWidget *home_hum_box;                          \
  GtkLabel *home_room_tag;                          \
  GtkWidget *env_sep;                               \
  MiniQuickTile home_minis[4];                      \
  int mini_count;                                   \
  gboolean skip_media_climate_in_minis;             \
  GtkWidget *photo_area;                            \
  GtkLabel *photo_date_label;                       \
  GtkLabel *media_mini_title;                       \
  GtkLabel *media_mini_state;                       \
  GtkWidget *media_mini_btn;                        \
  char *media_mini_payload;                         \
  GtkLabel *voice_mini_state;

typedef struct {
  HA_FACE_BINDINGS_FIELDS
} HaFaceBindings;

typedef enum {
  DRAG_MODE_NONE = 0,
  DRAG_MODE_FACE_SWIPE,
  DRAG_MODE_CONSUMED,
} DashDragMode;

struct _HaLayerDashboard {
  GtkWindow *window;
  GtkWidget *root_overlay;
  GtkWidget *wallpaper_area;
  HaWallpaper *wallpaper;
  guint wp_listener_id;

  GtkWidget *face_stage;
  GtkWidget *face_indicator_pill;
  GtkWidget *face_dots[6];
  GtkLabel *face_indicator_label;
  guint face_indicator_timer_id;
  guint save_prefs_timer_id;
  guint reload_timer_id;
  int reload_fail_streak;
  GtkWidget *grabber_hit;

  GtkGesture *stage_long_press;
  gboolean edit_mode;
  gint64 last_lp_us;
  gboolean drag_moved;
  gint64 last_drag_us;
  GtkWidget *edit_top_bar;
  GtkLabel *edit_title_label;
  GtkWidget *edit_dots[6];
  GtkWidget *edit_bottom_bar;
  GtkWidget *edit_tint_btns[4];
  GtkWidget *edit_night_btn;

  HaVelocityTracker vel_tracker;
  DashDragMode drag_mode;
  double drag_start_x;
  double drag_start_y;
  double drag_base_offset;
  gboolean updating_layout_from_swipe;

  union {
    HaFaceBindings bindings;
    struct {
      HA_FACE_BINDINGS_FIELDS
    };
  };
  HaFaceBindings staged_bindings;
  GtkWidget *cached_faces[6];
  HaFaceBindings cached_bindings[6];
  guint64 cached_model_gen[6];
  guint64 cached_diag_gen[6];
  int cached_clock_min[6];
  guint64 model_gen;
  guint64 diag_gen;
  HaBentoLayout active_bento_layout;
  HaBentoLayout neighbor_layout;
  gboolean last_solid_active;
  gboolean last_light_surface;
  char *last_voice_summary;

  GFileMonitor *monitor;
  char *watch_dir;
  char *watch_basename;
  guint sync_timer_id;
  GCancellable *cancellable;
  HaDashboardModel *model;
  char *path;
  gint64 file_mtime_sec;
  gint64 file_mtime_nsec;
  gint64 file_size;
  guint64 file_ino;
  gboolean file_seen;
  gboolean state_seen;
  gboolean available;
  gboolean ha_live;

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
  HaDashboardDrawerCallback on_open_drawer;
  gpointer drawer_user_data;
  HaDashboardModelCallback on_model_updated;
  gpointer model_user_data;
  HaDashboardMotionCallback on_motion_active;
  gpointer motion_user_data;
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

  if (GTK_IS_WIDGET (widget)) {
    GtkWidget *stage_w = gtk_widget_get_ancestor (widget, HA_TYPE_MOTION_STAGE);
    gtk_widget_remove_css_class (widget, "pending");
    if (stage_w != NULL)
      ha_motion_stage_invalidate_child (HA_MOTION_STAGE (stage_w),
                                        ha_motion_stage_get_current (HA_MOTION_STAGE (stage_w)));
  }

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
  if (dash->face_stage != NULL)
    ha_motion_stage_invalidate_child (HA_MOTION_STAGE (dash->face_stage),
                                      ha_motion_stage_get_current (HA_MOTION_STAGE (dash->face_stage)));
  ha_agent_client_post_json_async (G_OBJECT (widget != NULL ? widget : dash->root_overlay),
                                   "/dashboard/action",
                                   payload,
                                   dash->cancellable,
                                   on_agent_post_done,
                                   NULL);
}

static gboolean
recent_long_press (const HaLayerDashboard *dash)
{
  return dash->last_lp_us > 0 &&
         (g_get_monotonic_time () - dash->last_lp_us) < 250000;
}

static gboolean
recent_drag_suppressed (const HaLayerDashboard *dash)
{
  if (dash->drag_mode != DRAG_MODE_NONE || dash->drag_moved)
    return TRUE;
  return dash->last_drag_us > 0 &&
         (g_get_monotonic_time () - dash->last_drag_us) < 120000;
}

static gboolean
click_allowed_on_widget (const HaLayerDashboard *dash,
                         GtkGestureClick        *gesture,
                         double                  x,
                         double                  y)
{
  GtkWidget *w;
  if (recent_long_press (dash) || recent_drag_suppressed (dash))
    return FALSE;
  w = gesture != NULL ? gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (gesture)) : NULL;
  if (w != NULL) {
    int ww = gtk_widget_get_width (w);
    int wh = gtk_widget_get_height (w);
    if (ww > 0 && wh > 0 &&
        (x < -4.0 || y < -4.0 || x > (double) ww + 4.0 || y > (double) wh + 4.0))
      return FALSE;
  }
  return TRUE;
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

  if (!click_allowed_on_widget (dash, gesture, x, y))
    return;
  if (idx >= 0 && idx < 4 && dash->home_minis[idx].payload != NULL)
    dispatch_card_action (dash, w, dash->home_minis[idx].payload);
}

static void
sync_backdrop_rest (HaLayerDashboard *dash)
{
  HaBackdropWidget *bd;
  if (dash == NULL || dash->wallpaper_area == NULL)
    return;
  bd = HA_BACKDROP_WIDGET (dash->wallpaper_area);
  bd->cur_layout = dash->active_bento_layout;
  bd->next_layout = dash->active_bento_layout;
  bd->blend_p = 0.0;
  dash->last_solid_active =
    (dash->active_bento_layout == HA_BENTO_LAYOUT_HOME_FOCUS ||
     dash->active_bento_layout == HA_BENTO_LAYOUT_CLASSIC);
  gtk_widget_queue_draw (dash->wallpaper_area);
}

#define HA_TYPE_PHOTO_CARD (ha_photo_card_get_type ())
G_DECLARE_FINAL_TYPE (HaPhotoCard, ha_photo_card, HA, PHOTO_CARD, GtkWidget)

struct _HaPhotoCard {
  GtkWidget parent_instance;
  HaWallpaper *wp;
  gboolean photo_clock;
  GdkTexture *cached_tex;
  int cached_w;
  int cached_h;
  guint64 cached_wp_gen;
  char cached_hhmm[8];
};

G_DEFINE_TYPE (HaPhotoCard, ha_photo_card, GTK_TYPE_WIDGET)

static GdkTexture *
bake_photo_card_texture (HaPhotoCard *self, int w, int h, const char *hhmm)
{
  cairo_surface_t *src_surf = ha_wallpaper_get_base_surface (self->wp);
  if (src_surf == NULL)
    return NULL;

  int sw = cairo_image_surface_get_width (src_surf);
  int sh = cairo_image_surface_get_height (src_surf);
  cairo_surface_t *surf = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, w, h);
  cairo_t *cr = cairo_create (surf);

  cairo_save (cr);
  if (self->photo_clock) {
    ha_cairo_smooth_rounded_rect_corners (cr, 0.5, 0.5, w - 1.0, h - 1.0,
                                          HA_RADIUS_OUTER, HA_RADIUS_INNER,
                                          HA_RADIUS_INNER, HA_RADIUS_OUTER);
  } else {
    ha_cairo_smooth_rounded_rect (cr, 0.5, 0.5, w - 1.0, h - 1.0, HA_RADIUS_INNER);
  }
  cairo_clip (cr);

  cairo_save (cr);
  cairo_scale (cr, (double) w / (double) sw, (double) h / (double) sh);
  cairo_set_source_surface (cr, src_surf, 0, 0);
  cairo_pattern_set_filter (cairo_get_source (cr), CAIRO_FILTER_BILINEAR);
  cairo_paint (cr);
  cairo_restore (cr);

  if (self->photo_clock && hhmm != NULL) {
    double font_sz = CLAMP (MIN ((double) w * 0.36, (double) h * 0.46), 72.0, 224.0);
    cairo_save (cr);
    {
      PangoLayout *layout = pango_cairo_create_layout (cr);
      PangoFontDescription *desc = pango_font_description_new ();
      PangoAttrList *attrs = pango_attr_list_new ();
      PangoRectangle ink = {0};
      cairo_pattern_t *fill_grad;
      double lx, ly;

      pango_font_description_set_family (desc, "Roboto Flex");
      pango_font_description_set_absolute_size (desc, font_sz * PANGO_SCALE);
      pango_font_description_set_variations (desc, HA_VAR_PHOTO_CLOCK);
      pango_layout_set_font_description (layout, desc);
      pango_attr_list_insert (attrs, pango_attr_font_features_new ("tnum=1"));
      pango_layout_set_attributes (layout, attrs);
      pango_layout_set_text (layout, hhmm, -1);
      pango_layout_get_pixel_extents (layout, &ink, NULL);

      lx = (double) w * 0.5 - ((double) ink.x + (double) ink.width * 0.5);
      ly = (double) h * 0.40 - ((double) ink.y + (double) ink.height * 0.5);

      cairo_new_path (cr);
      cairo_move_to (cr, lx, ly + 4.0);
      pango_cairo_layout_path (cr, layout);
      cairo_set_source_rgba (cr, 0.0, 0.0, 0.0, 0.18);
      cairo_fill (cr);

      cairo_new_path (cr);
      cairo_move_to (cr, lx, ly);
      pango_cairo_layout_path (cr, layout);
      fill_grad = cairo_pattern_create_linear (0.0, ly + ink.y, 0.0, ly + ink.y + ink.height);
      cairo_pattern_add_color_stop_rgba (fill_grad, 0.0, 1.0, 1.0, 1.0, 0.58);
      cairo_pattern_add_color_stop_rgba (fill_grad, 0.55, 0.94, 0.97, 1.0, 0.22);
      cairo_pattern_add_color_stop_rgba (fill_grad, 1.0, 1.0, 1.0, 1.0, 0.44);
      cairo_set_source (cr, fill_grad);
      cairo_fill_preserve (cr);
      cairo_pattern_destroy (fill_grad);

      cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.80);
      cairo_set_line_width (cr, 2.0);
      cairo_stroke (cr);

      pango_attr_list_unref (attrs);
      pango_font_description_free (desc);
      g_object_unref (layout);
    }
    cairo_restore (cr);

    ha_cairo_paint_progressive_blur (cr, self->wp, 0.0, 0.0, (double) w, (double) h,
                                     h * 0.46, (double) h, 1.0);
    cairo_pattern_t *scrim = cairo_pattern_create_linear (0, h * 0.54, 0, h);
    cairo_pattern_add_color_stop_rgba (scrim, 0.0, 0.0, 0.0, 0.0, 0.0);
    cairo_pattern_add_color_stop_rgba (scrim, 1.0, 0.04, 0.06, 0.10, 0.40);
    cairo_set_source (cr, scrim);
    cairo_paint (cr);
    cairo_pattern_destroy (scrim);
  } else {
    ha_cairo_paint_progressive_blur (cr, self->wp, 0.0, 0.0, (double) w, (double) h,
                                     h * 0.38, (double) h, 1.0);
    cairo_pattern_t *scrim = cairo_pattern_create_linear (0, h * 0.48, 0, h);
    cairo_pattern_add_color_stop_rgba (scrim, 0.0, 0.0, 0.0, 0.0, 0.0);
    cairo_pattern_add_color_stop_rgba (scrim, 1.0, 0.04, 0.07, 0.12, 0.36);
    cairo_set_source (cr, scrim);
    cairo_paint (cr);
    cairo_pattern_destroy (scrim);
  }
  cairo_restore (cr);

  {
    cairo_pattern_t *rim = cairo_pattern_create_linear (0.0, 0.0, (double) w, (double) h);
    cairo_pattern_add_color_stop_rgba (rim, 0.0, 1.0, 1.0, 1.0, 0.72);
    cairo_pattern_add_color_stop_rgba (rim, 0.48, 0.95, 0.97, 1.0, 0.12);
    cairo_pattern_add_color_stop_rgba (rim, 1.0, 0.96, 0.98, 1.0, 0.38);
    if (self->photo_clock) {
      ha_cairo_smooth_rounded_rect_corners (cr, 0.5, 0.5, w - 1.0, h - 1.0,
                                            HA_RADIUS_OUTER, HA_RADIUS_INNER,
                                            HA_RADIUS_INNER, HA_RADIUS_OUTER);
    } else {
      ha_cairo_smooth_rounded_rect (cr, 0.5, 0.5, w - 1.0, h - 1.0, HA_RADIUS_INNER);
    }
    cairo_set_source (cr, rim);
    cairo_set_line_width (cr, 1.25);
    cairo_stroke (cr);
    cairo_pattern_destroy (rim);
  }

  cairo_destroy (cr);
  cairo_surface_flush (surf);
  int stride = cairo_image_surface_get_stride (surf);
  const unsigned char *data = cairo_image_surface_get_data (surf);
  g_autoptr (GBytes) bytes = g_bytes_new (data, (gsize) stride * (gsize) h);
  GdkTexture *tex = gdk_memory_texture_new (w, h, GDK_MEMORY_B8G8R8A8_PREMULTIPLIED, bytes, (gsize) stride);
  cairo_surface_destroy (surf);
  return tex;
}

static void
ha_photo_card_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  HaPhotoCard *self = HA_PHOTO_CARD (widget);
  int w = gtk_widget_get_width (widget);
  int h = gtk_widget_get_height (widget);

  if (self->wp == NULL || w < 16 || h < 16)
    return;

  guint64 wp_gen = ha_wallpaper_get_generation (self->wp);
  char hhmm_buf[8] = "";
  if (self->photo_clock) {
    g_autoptr (GDateTime) now = g_date_time_new_now_local ();
    if (now != NULL)
      g_snprintf (hhmm_buf, sizeof (hhmm_buf), "%02d:%02d",
                  g_date_time_get_hour (now), g_date_time_get_minute (now));
    else
      g_strlcpy (hhmm_buf, "08:50", sizeof (hhmm_buf));
  }

  graphene_rect_t rect = GRAPHENE_RECT_INIT (0.0f, 0.0f, (float) w, (float) h);
  if (self->cached_tex != NULL &&
      self->cached_w == w &&
      self->cached_h == h &&
      self->cached_wp_gen == wp_gen &&
      (!self->photo_clock || g_strcmp0 (self->cached_hhmm, hhmm_buf) == 0)) {
    gtk_snapshot_append_texture (snapshot, self->cached_tex, &rect);
    return;
  }

  g_clear_object (&self->cached_tex);
  self->cached_tex = bake_photo_card_texture (self, w, h, self->photo_clock ? hhmm_buf : NULL);
  self->cached_w = w;
  self->cached_h = h;
  self->cached_wp_gen = wp_gen;
  g_strlcpy (self->cached_hhmm, hhmm_buf, sizeof (self->cached_hhmm));

  if (self->cached_tex != NULL)
    gtk_snapshot_append_texture (snapshot, self->cached_tex, &rect);
}

static void
ha_photo_card_dispose (GObject *obj)
{
  HaPhotoCard *self = HA_PHOTO_CARD (obj);
  g_clear_object (&self->cached_tex);
  self->wp = NULL;
  G_OBJECT_CLASS (ha_photo_card_parent_class)->dispose (obj);
}

static void
ha_photo_card_class_init (HaPhotoCardClass *klass)
{
  GObjectClass *obj_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  obj_class->dispose = ha_photo_card_dispose;
  widget_class->snapshot = ha_photo_card_snapshot;
}

static void
ha_photo_card_init (HaPhotoCard *self)
{
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (self), TRUE);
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
clear_face_bindings_owned (HaFaceBindings *b)
{
  if (b == NULL)
    return;
  g_clear_pointer (&b->climate_card_node, json_node_free);
  g_clear_pointer (&b->climate_down_payload, g_free);
  g_clear_pointer (&b->climate_up_payload, g_free);
  g_clear_pointer (&b->climate_power_payload, g_free);
  g_clear_pointer (&b->media_mini_payload, g_free);
  for (int i = 0; i < 4; i++) {
    g_clear_pointer (&b->home_minis[i].payload, g_free);
    g_clear_pointer (&b->home_minis[i].card_node, json_node_free);
  }
  memset (b, 0, sizeof (*b));
}

static void
move_face_bindings (HaFaceBindings *dst, HaFaceBindings *src)
{
  if (dst == src || dst == NULL || src == NULL)
    return;
  clear_face_bindings_owned (dst);
  *dst = *src;
  memset (src, 0, sizeof (*src));
}

static void
park_face_bindings (HaLayerDashboard *dash, HaBentoLayout layout, HaFaceBindings *src)
{
  int idx = CLAMP ((int) layout, 0, 5);
  move_face_bindings (&dash->cached_bindings[idx], src);
}

static gboolean
hide_face_indicator_tick (gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  dash->face_indicator_timer_id = 0;
  if (dash->face_indicator_pill != NULL)
    gtk_widget_set_opacity (dash->face_indicator_pill, 0.0);
  return G_SOURCE_REMOVE;
}

static const char *
face_layout_name (int idx)
{
  gboolean zh = ha_i18n_language_is_zh ();
  static const char *const NAMES_ZH[6] = {
    "居家模块", "明亮九宫格", "光影时钟相册", "极简无边框", "立体光影时钟", "月历日程"
  };
  static const char *const NAMES_EN[6] = {
    "Home Modular", "Home Grid", "Photo Clock", "Borderless Modular", "Fade Clock", "Calendar"
  };
  int clamped = CLAMP (idx, 0, 5);
  return zh ? NAMES_ZH[clamped] : NAMES_EN[clamped];
}

static void
sync_edit_chrome (HaLayerDashboard *dash)
{
  static const char *const TINT_IDS[4] = { "dunes", "forest", "alpine", "midnight" };
  int active = CLAMP ((int) dash->active_bento_layout, 0, 5);
  const char *cur_preset;
  gboolean night;

  if (dash->edit_title_label != NULL)
    gtk_label_set_text (dash->edit_title_label, face_layout_name (active));

  for (int i = 0; i < 6; i++) {
    if (dash->edit_dots[i] != NULL) {
      if (i == active)
        gtk_widget_add_css_class (dash->edit_dots[i], "active");
      else
        gtk_widget_remove_css_class (dash->edit_dots[i], "active");
    }
  }

  cur_preset = dash->wallpaper != NULL ? ha_wallpaper_get_preset_id (dash->wallpaper) : "dunes";
  for (int i = 0; i < 4; i++) {
    if (dash->edit_tint_btns[i] != NULL) {
      if (g_strcmp0 (cur_preset, TINT_IDS[i]) == 0)
        gtk_widget_add_css_class (dash->edit_tint_btns[i], "active");
      else
        gtk_widget_remove_css_class (dash->edit_tint_btns[i], "active");
    }
  }

  night = dash->wallpaper != NULL && ha_wallpaper_get_night_glass (dash->wallpaper);
  if (dash->edit_night_btn != NULL) {
    if (night)
      gtk_widget_add_css_class (dash->edit_night_btn, "active");
    else
      gtk_widget_remove_css_class (dash->edit_night_btn, "active");
  }
}

static void
show_face_indicator (HaLayerDashboard *dash)
{
  int active = CLAMP ((int) dash->active_bento_layout, 0, 5);

  if (dash->face_indicator_pill == NULL || dash->edit_mode)
    return;

  for (int i = 0; i < 6; i++) {
    if (dash->face_dots[i] != NULL) {
      if (i == active)
        gtk_widget_add_css_class (dash->face_dots[i], "active");
      else
        gtk_widget_remove_css_class (dash->face_dots[i], "active");
    }
  }
  if (dash->face_indicator_label != NULL)
    gtk_label_set_text (dash->face_indicator_label, face_layout_name (active));

  gtk_widget_set_opacity (dash->face_indicator_pill, 1.0);
  g_clear_handle_id (&dash->face_indicator_timer_id, g_source_remove);
  dash->face_indicator_timer_id = g_timeout_add (2200, hide_face_indicator_tick, dash);
}

static void
open_drawer (HaLayerDashboard *dash, const char *tab_name)
{
  if (dash->on_open_drawer != NULL)
    dash->on_open_drawer (tab_name, dash->drawer_user_data);
  else if (dash->on_open_apps != NULL)
    dash->on_open_apps (dash->user_data);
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

static void rebuild_bento_layout (HaLayerDashboard *dash);

static void sync_face_theme_accents (HaLayerDashboard *dash);

static GtkWidget *acquire_face_for_layout (HaLayerDashboard *dash,
                                           HaBentoLayout     layout,
                                           HaFaceBindings   *out_bindings);

static void
on_wallpaper_changed (HaWallpaper *wp, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  gboolean night = wp != NULL && ha_wallpaper_get_night_glass (wp);

  if (dash->updating_layout_from_swipe)
    return;

  sync_high_contrast_class (dash);
  if (wp != NULL && dash->face_stage != NULL &&
      ha_wallpaper_get_bento_layout (wp) != dash->active_bento_layout) {
    rebuild_bento_layout (dash);
    show_face_indicator (dash);
  } else if (dash->analog_clock != NULL &&
             (dash->active_bento_layout == HA_BENTO_LAYOUT_HOME_FOCUS ||
              dash->active_bento_layout == HA_BENTO_LAYOUT_CLASSIC)) {
    ha_analog_clock_set_dark_ink (dash->analog_clock, !night);
  }
  sync_face_theme_accents (dash);
  if (dash->face_stage != NULL && dash->active_bento_layout == HA_BENTO_LAYOUT_CLASSIC) {
    GtkWidget *grid = ha_motion_stage_get_current (HA_MOTION_STAGE (dash->face_stage));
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
  if (dash->photo_area != NULL)
    gtk_widget_queue_draw (dash->photo_area);
  for (int i = 0; i < 6; i++) {
    if (dash->cached_bindings[i].photo_area != NULL)
      gtk_widget_queue_draw (dash->cached_bindings[i].photo_area);
  }
  sync_backdrop_rest (dash);
  sync_surface_tone (dash);
  sync_edit_chrome (dash);
  if (dash->face_stage != NULL)
    ha_motion_stage_invalidate_all (HA_MOTION_STAGE (dash->face_stage));
}

static void
on_stage_progress (double offset_x, double width, int dir, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  HaBackdropWidget *bd;
  gboolean solid_now;
  double p;

  if (dash->wallpaper_area == NULL)
    return;
  bd = HA_BACKDROP_WIDGET (dash->wallpaper_area);
  p = CLAMP (fabs (offset_x) / MAX (1.0, width), 0.0, 1.0);
  bd->cur_layout = dash->active_bento_layout;
  bd->next_layout = dir != 0 ? dash->neighbor_layout : dash->active_bento_layout;
  bd->blend_p = p;

  solid_now =
    (bd->cur_layout == HA_BENTO_LAYOUT_HOME_FOCUS ||
     bd->cur_layout == HA_BENTO_LAYOUT_CLASSIC) ||
    (dir != 0 &&
     (bd->next_layout == HA_BENTO_LAYOUT_HOME_FOCUS ||
      bd->next_layout == HA_BENTO_LAYOUT_CLASSIC));
  if (solid_now || dash->last_solid_active) {
    dash->last_solid_active = solid_now;
    gtk_widget_queue_draw (dash->wallpaper_area);
  }
}

static gboolean
save_prefs_debounced_cb (gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  dash->save_prefs_timer_id = 0;
  if (dash->wallpaper != NULL)
    ha_wallpaper_save_prefs (dash->wallpaper);
  return G_SOURCE_REMOVE;
}

static void
schedule_save_prefs (HaLayerDashboard *dash)
{
  g_clear_handle_id (&dash->save_prefs_timer_id, g_source_remove);
  dash->save_prefs_timer_id = g_timeout_add (1500, save_prefs_debounced_cb, dash);
}

static void
on_stage_settled (gboolean committed, int dir, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  GtkWidget *neighbor = ha_motion_stage_get_neighbor (HA_MOTION_STAGE (dash->face_stage));
  (void) dir;

  if (committed && neighbor != NULL) {
    park_face_bindings (dash, dash->active_bento_layout, &dash->bindings);
    move_face_bindings (&dash->bindings, &dash->staged_bindings);
    ha_motion_stage_promote_neighbor (HA_MOTION_STAGE (dash->face_stage));
    dash->active_bento_layout = dash->neighbor_layout;
    if (dash->wallpaper != NULL) {
      dash->updating_layout_from_swipe = TRUE;
      ha_wallpaper_set_bento_layout (dash->wallpaper, dash->active_bento_layout);
      schedule_save_prefs (dash);
      dash->updating_layout_from_swipe = FALSE;
    }
    show_face_indicator (dash);
  } else {
    if (neighbor != NULL)
      park_face_bindings (dash, dash->neighbor_layout, &dash->staged_bindings);
    ha_motion_stage_clear_neighbor (HA_MOTION_STAGE (dash->face_stage));
    clear_face_bindings_owned (&dash->staged_bindings);
  }

  sync_backdrop_rest (dash);
  sync_surface_tone (dash);
  sync_edit_chrome (dash);
}

static void
cancel_stage_long_press (HaLayerDashboard *dash)
{
  if (dash->stage_long_press != NULL)
    gtk_event_controller_reset (GTK_EVENT_CONTROLLER (dash->stage_long_press));
  if (dash->face_stage != NULL)
    ha_motion_stage_set_holding (HA_MOTION_STAGE (dash->face_stage), FALSE);
}

static void
on_capture_drag_begin (GtkGestureDrag *gesture, double x, double y, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  dash->drag_start_x = x;
  dash->drag_start_y = y;
  dash->drag_mode = DRAG_MODE_NONE;
  dash->drag_moved = FALSE;
  ha_velocity_tracker_reset (&dash->vel_tracker);
  ha_velocity_tracker_add (&dash->vel_tracker, g_get_monotonic_time (), x, y);

  if (dash->face_stage != NULL && ha_motion_stage_is_animating (HA_MOTION_STAGE (dash->face_stage))) {
    dash->drag_base_offset = ha_motion_stage_begin_drag (HA_MOTION_STAGE (dash->face_stage));
    if (fabs (dash->drag_base_offset) > 1.0) {
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
      dash->drag_mode = DRAG_MODE_FACE_SWIPE;
      dash->drag_moved = TRUE;
      cancel_stage_long_press (dash);
    }
  } else {
    dash->drag_base_offset = 0.0;
  }
}

static void
on_capture_drag_update (GtkGestureDrag *gesture, double dx, double dy, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  int h;
  double dist = hypot (dx, dy);

  ha_velocity_tracker_add (&dash->vel_tracker,
                           g_get_monotonic_time (),
                           dash->drag_start_x + dx,
                           dash->drag_start_y + dy);

  if (dist >= 12.0) {
    dash->drag_moved = TRUE;
    cancel_stage_long_press (dash);
  }

  if (dash->drag_mode == DRAG_MODE_CONSUMED)
    return;

  h = gtk_widget_get_height (dash->root_overlay);

  if (dash->drag_mode == DRAG_MODE_NONE) {
    gboolean in_edge_zone = !dash->edit_mode &&
      (dash->drag_start_y <= 76.0 || (h > 0 && dash->drag_start_y >= (double) h - 96.0));

    if (!dash->edit_mode && dash->drag_start_y <= 76.0 && dy >= 36.0 && fabs (dy) > fabs (dx) * 1.25) {
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
      dash->drag_mode = DRAG_MODE_CONSUMED;
      dash->drag_moved = TRUE;
      cancel_stage_long_press (dash);
      if (dash->on_open_controls != NULL)
        dash->on_open_controls (dash->user_data);
      return;
    }
    if (!dash->edit_mode && h > 0 && dash->drag_start_y >= (double) h - 96.0 && dy <= -36.0 && fabs (dy) > fabs (dx) * 1.25) {
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
      dash->drag_mode = DRAG_MODE_CONSUMED;
      dash->drag_moved = TRUE;
      cancel_stage_long_press (dash);
      open_drawer (dash, "devices");
      return;
    }
    if (fabs (dx) >= 14.0 && fabs (dx) > fabs (dy) * 1.25) {
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
      dash->drag_mode = DRAG_MODE_FACE_SWIPE;
      dash->drag_moved = TRUE;
      cancel_stage_long_press (dash);
    } else if ((!in_edge_zone && dist >= 22.0) || (in_edge_zone && dist >= 48.0)) {
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
      dash->drag_mode = DRAG_MODE_CONSUMED;
      dash->drag_moved = TRUE;
      cancel_stage_long_press (dash);
      return;
    }
  }

  if (dash->drag_mode == DRAG_MODE_FACE_SWIPE && dash->face_stage != NULL) {
    double total_x = dash->drag_base_offset + dx;
    int dir = (total_x < 0.0) ? 1 : -1;
    HaMotionStage *stage = HA_MOTION_STAGE (dash->face_stage);

    if (ha_motion_stage_get_neighbor (stage) == NULL ||
        dir != ha_motion_stage_get_neighbor_dir (stage)) {
      if (ha_motion_stage_get_neighbor (stage) != NULL)
        park_face_bindings (dash, dash->neighbor_layout, &dash->staged_bindings);
      HaBentoLayout target = (HaBentoLayout) (((int) dash->active_bento_layout + (dir > 0 ? 1 : 5)) % 6);
      GtkWidget *nw = acquire_face_for_layout (dash, target, &dash->staged_bindings);
      dash->neighbor_layout = target;
      ha_motion_stage_set_neighbor (stage, nw, dir);
    }
    ha_motion_stage_update_drag (stage, total_x);
  }
}

static void
on_capture_drag_end (GtkGestureDrag *gesture, double dx, double dy, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) gesture;
  (void) dx;
  (void) dy;

  if (dash->drag_mode == DRAG_MODE_FACE_SWIPE && dash->face_stage != NULL) {
    double vx = 0.0;
    ha_velocity_tracker_get (&dash->vel_tracker, &vx, NULL);
    ha_motion_stage_release_drag (HA_MOTION_STAGE (dash->face_stage), vx);
  }
  if (dash->drag_moved || dash->drag_mode != DRAG_MODE_NONE)
    dash->last_drag_us = g_get_monotonic_time ();
  dash->drag_moved = FALSE;
  dash->drag_mode = DRAG_MODE_NONE;
}

static void
on_grabber_tap_released (GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) n_press;
  if (dash->edit_mode || !click_allowed_on_widget (dash, gesture, x, y))
    return;
  open_drawer (dash, "devices");
}

static void
on_grabber_long_pressed (GtkGestureLongPress *gesture, double x, double y, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) x;
  (void) y;
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  dash->last_lp_us = g_get_monotonic_time ();
  if (dash->on_open_standby != NULL)
    dash->on_open_standby (dash->user_data);
}

static void
on_view_home_released (GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) n_press;
  if (!click_allowed_on_widget (dash, gesture, x, y))
    return;
  open_drawer (dash, "devices");
}

static void
on_photo_card_released (GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) n_press;
  if (!click_allowed_on_widget (dash, gesture, x, y))
    return;
  if (dash->on_open_wallpaper != NULL)
    dash->on_open_wallpaper (dash->user_data);
}

static void
on_media_mini_card_released (GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) n_press;
  if (!click_allowed_on_widget (dash, gesture, x, y))
    return;
  open_drawer (dash, "media");
}

static void
on_media_mini_btn_clicked (GtkButton *button, HaLayerDashboard *dash)
{
  if (recent_long_press (dash) || recent_drag_suppressed (dash))
    return;
  if (dash->media_mini_payload != NULL)
    dispatch_card_action (dash, GTK_WIDGET (button), dash->media_mini_payload);
}

static void
on_voice_card_released (GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) n_press;
  if (!click_allowed_on_widget (dash, gesture, x, y))
    return;
  if (dash->on_open_voice != NULL)
    dash->on_open_voice (dash->user_data);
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
  (void) n_press;
  if (!click_allowed_on_widget (dash, gesture, x, y))
    return;
  if (dash->on_open_standby != NULL)
    dash->on_open_standby (dash->user_data);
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
  dash->last_lp_us = g_get_monotonic_time ();
  if (dash->face_stage != NULL)
    ha_motion_stage_set_holding (HA_MOTION_STAGE (dash->face_stage), FALSE);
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
  if (recent_long_press (dash) || recent_drag_suppressed (dash))
    return;
  if (dash->climate_down_payload != NULL)
    dispatch_card_action (dash, dash->thermo_card, dash->climate_down_payload);
}

static void
on_thermo_up_clicked (GtkButton *btn, HaLayerDashboard *dash)
{
  (void) btn;
  if (recent_long_press (dash) || recent_drag_suppressed (dash))
    return;
  if (dash->climate_up_payload != NULL)
    dispatch_card_action (dash, dash->thermo_card, dash->climate_up_payload);
}

static void
on_thermo_detail_released (GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) n_press;
  if (!click_allowed_on_widget (dash, gesture, x, y))
    return;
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
  dash->last_lp_us = g_get_monotonic_time ();
  if (dash->face_stage != NULL)
    ha_motion_stage_set_holding (HA_MOTION_STAGE (dash->face_stage), FALSE);
  if (dash->climate_power_payload != NULL)
    dispatch_card_action (dash, dash->thermo_card, dash->climate_power_payload);
}

static void
on_stage_lp_begin (GtkGesture *gesture, GdkEventSequence *seq, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  double px = 0.0, py = 0.0;
  if (dash->edit_mode || dash->drag_mode != DRAG_MODE_NONE || dash->drag_moved || dash->face_stage == NULL)
    return;
  if (gtk_gesture_get_point (gesture, seq, &px, &py)) {
    GtkWidget *picked = gtk_widget_pick (dash->face_stage, px, py, GTK_PICK_DEFAULT);
    if (picked != NULL &&
        (GTK_IS_BUTTON (picked) || gtk_widget_get_ancestor (picked, GTK_TYPE_BUTTON) != NULL))
      return;
  }
  ha_motion_stage_set_holding (HA_MOTION_STAGE (dash->face_stage), TRUE);
}

static void
on_stage_lp_end (GtkGesture *gesture, GdkEventSequence *seq, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) gesture;
  (void) seq;
  if (dash->face_stage != NULL)
    ha_motion_stage_set_holding (HA_MOTION_STAGE (dash->face_stage), FALSE);
}

static void
on_bento_long_pressed (GtkGestureLongPress *gesture, double x, double y, gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) x;
  (void) y;
  if (dash->edit_mode || dash->drag_mode != DRAG_MODE_NONE || dash->drag_moved ||
      (dash->face_stage != NULL && ha_motion_stage_is_animating (HA_MOTION_STAGE (dash->face_stage))))
    return;
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  dash->last_lp_us = g_get_monotonic_time ();
  if (dash->face_stage != NULL)
    ha_motion_stage_set_holding (HA_MOTION_STAGE (dash->face_stage), FALSE);
  ha_layer_dashboard_set_edit_mode (dash, TRUE);
}

static void
on_stage_capture_click_released (GtkGestureClick *gesture,
                                 int              n_press,
                                 double           x,
                                 double           y,
                                 gpointer         user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) n_press;
  (void) x;
  (void) y;
  if (!dash->edit_mode || recent_long_press (dash) || recent_drag_suppressed (dash))
    return;
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  ha_layer_dashboard_set_edit_mode (dash, FALSE);
}

static void
on_stage_double_tap_released (GtkGestureClick *gesture,
                              int              n_press,
                              double           x,
                              double           y,
                              gpointer         user_data)
{
  HaLayerDashboard *dash = user_data;
  (void) x;
  (void) y;
  if (dash->edit_mode || n_press != 2 || recent_long_press (dash) || recent_drag_suppressed (dash))
    return;
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  if (dash->on_open_standby != NULL)
    dash->on_open_standby (dash->user_data);
}

static gboolean
on_dash_capture_event (GtkEventControllerLegacy *ctrl,
                       GdkEvent                 *event,
                       HaLayerDashboard         *dash)
{
  GdkEventType et;
  (void) ctrl;
  if (event == NULL)
    return GDK_EVENT_PROPAGATE;
  et = gdk_event_get_event_type (event);
  if (dash->edit_mode && et == GDK_KEY_PRESS &&
      gdk_key_event_get_keyval (event) == GDK_KEY_Escape) {
    ha_layer_dashboard_set_edit_mode (dash, FALSE);
    return GDK_EVENT_STOP;
  }
  if (dash->on_activity != NULL &&
      (et == GDK_BUTTON_PRESS || et == GDK_TOUCH_BEGIN ||
       et == GDK_SCROLL || et == GDK_KEY_PRESS || et == GDK_MOTION_NOTIFY)) {
    dash->on_activity (dash->activity_user_data);
  }
  return GDK_EVENT_PROPAGATE;
}

static gboolean
file_matches_name (GFile *file, const char *expected)
{
  g_autofree char *name = NULL;
  if (file == NULL || expected == NULL || *expected == '\0')
    return FALSE;
  name = g_file_get_basename (file);
  return g_strcmp0 (name, expected) == 0;
}

static gboolean
reload_dashboard_debounced_cb (gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  dash->reload_timer_id = 0;
  ha_layer_dashboard_refresh (dash);
  return G_SOURCE_REMOVE;
}

static void
on_dashboard_dir_changed (GFileMonitor      *monitor,
                          GFile             *file,
                          GFile             *other_file,
                          GFileMonitorEvent  event_type,
                          HaLayerDashboard  *dash)
{
  const char *expected;
  (void) monitor;

  if (dash == NULL || !ha_status_source_monitor_event_should_refresh (event_type))
    return;

  expected = (dash->watch_basename != NULL && *dash->watch_basename != '\0')
    ? dash->watch_basename
    : "dashboard.json";
  if ((file == NULL && other_file == NULL) ||
      file_matches_name (file, expected) ||
      file_matches_name (other_file, expected)) {
    g_clear_handle_id (&dash->reload_timer_id, g_source_remove);
    dash->reload_timer_id = g_timeout_add (80, reload_dashboard_debounced_cb, dash);
  }
}

static void
ensure_dashboard_monitor (HaLayerDashboard *dash)
{
  g_autofree char *resolved = NULL;
  g_autofree char *dir_path = NULL;
  g_autofree char *base = NULL;
  g_autoptr (GFile) dir = NULL;

  if (dash == NULL || dash->path == NULL || *dash->path == '\0')
    return;

  resolved = ha_status_source_resolve_watch_path (dash->path);
  dir_path = g_path_get_dirname (resolved);
  base = g_path_get_basename (resolved);
  if (dash->monitor != NULL &&
      g_strcmp0 (dash->watch_dir, dir_path) == 0 &&
      g_strcmp0 (dash->watch_basename, base) == 0)
    return;

  if (dash->monitor != NULL) {
    g_signal_handlers_disconnect_by_data (dash->monitor, dash);
    g_file_monitor_cancel (dash->monitor);
    g_clear_object (&dash->monitor);
  }
  g_free (dash->watch_dir);
  dash->watch_dir = g_steal_pointer (&dir_path);
  g_free (dash->watch_basename);
  dash->watch_basename = g_steal_pointer (&base);

  dir = g_file_new_for_path (dash->watch_dir);
  dash->monitor = g_file_monitor_directory (dir, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
  if (dash->monitor != NULL) {
    g_signal_connect (dash->monitor, "changed", G_CALLBACK (on_dashboard_dir_changed), dash);
    ha_log_event (G_LOG_LEVEL_INFO, "ha-dashboard", "dashboard_watch_attached", NULL,
                  "path=%s dir=%s basename=%s", dash->path, dash->watch_dir, dash->watch_basename);
  } else {
    ha_log_event (G_LOG_LEVEL_WARNING, "ha-dashboard", "dashboard_watch_failed", NULL,
                  "path=%s dir=%s", dash->path, dash->watch_dir);
  }
}

static void schedule_dashboard_sync_timer (HaLayerDashboard *dash);

static gboolean
dashboard_sync_timer_cb (gpointer user_data)
{
  HaLayerDashboard *dash = user_data;
  const char *configured = g_getenv ("KUKUI_DASHBOARD_FILE");

  dash->sync_timer_id = 0;
  if (configured == NULL || *configured == '\0') {
    g_autofree char *preferred = ha_status_source_resolve_runtime_path (NULL, "dashboard.json");
    if (g_strcmp0 (preferred, dash->path) != 0) {
      g_free (dash->path);
      dash->path = g_steal_pointer (&preferred);
      dash->file_seen = FALSE;
    }
  }
  ensure_dashboard_monitor (dash);
  ha_layer_dashboard_refresh (dash);
  schedule_dashboard_sync_timer (dash);
  return G_SOURCE_REMOVE;
}

static void
schedule_dashboard_sync_timer (HaLayerDashboard *dash)
{
  guint interval_s;
  if (dash == NULL)
    return;
  g_clear_handle_id (&dash->sync_timer_id, g_source_remove);
  interval_s = (dash->available && dash->ha_live) ? 30 : 2;
  dash->sync_timer_id = g_timeout_add_seconds (interval_s, dashboard_sync_timer_cb, dash);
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
                     gboolean          compact,
                     double            r_tl,
                     double            r_tr,
                     double            r_br,
                     double            r_bl)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *inner = gtk_box_new (GTK_ORIENTATION_VERTICAL, compact ? 4 : 8);
  GtkWidget *icon = gtk_image_new_from_icon_name (default_icon != NULL ? default_icon : "kukui-light-symbolic");
  GtkWidget *wrap;
  GtkGesture *click = gtk_gesture_click_new ();
  GtkGesture *lp = gtk_gesture_long_press_new ();

  HaTileMetrics tm;

  ha_type_scale_compute_tile (compact ? HA_TILE_1X1_COMPACT : HA_TILE_1X1_STANDARD,
                              compact ? 220.0 : 290.0,
                              compact ? 170.0 : 230.0,
                              &tm);

  gtk_widget_add_css_class (inner, compact ? "hv-mini-pad" : "hv-hero-pad");
  gtk_widget_set_valign (inner, GTK_ALIGN_CENTER);
  gtk_widget_set_vexpand (inner, TRUE);

  gtk_image_set_pixel_size (GTK_IMAGE (icon), tm.icon_px);
  gtk_widget_add_css_class (icon, "hv-tile-glyph");
  gtk_widget_set_halign (icon, GTK_ALIGN_CENTER);
  dash->home_minis[idx].icon = GTK_IMAGE (icon);

  dash->home_minis[idx].title = make_center_label ("--", "hv-tile-title", PANGO_ELLIPSIZE_END, FALSE);
  dash->home_minis[idx].value = make_center_label (zh ? "已关闭" : "Off", "hv-tile-sub", PANGO_ELLIPSIZE_END, FALSE);

  gtk_box_append (GTK_BOX (inner), icon);
  gtk_box_append (GTK_BOX (inner), GTK_WIDGET (dash->home_minis[idx].title));
  gtk_box_append (GTK_BOX (inner), GTK_WIDGET (dash->home_minis[idx].value));

  wrap = ha_glass_wrap_corners (dash->wallpaper, dash->root_overlay,
                                r_tl, r_tr, r_br, r_bl, inner);
  gtk_widget_add_css_class (wrap, is_pastel ? "hv-pastel-tile" : "hv-liquid-tile");
  gtk_widget_set_hexpand (wrap, TRUE);
  gtk_widget_set_vexpand (wrap, TRUE);
  g_object_set_data (G_OBJECT (wrap), "ha-mini-index", GINT_TO_POINTER (idx));
  gtk_gesture_group (click, lp);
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
  gtk_gesture_group (click, lp);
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

  wrap = ha_glass_wrap_corners (dash->wallpaper, dash->root_overlay,
                                HA_RADIUS_OUTER, HA_RADIUS_INNER,
                                HA_RADIUS_INNER, HA_RADIUS_INNER, inner);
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
make_hv_weather_tile (HaLayerDashboard *dash,
                      gboolean          is_pastel,
                      double            r_tl,
                      double            r_tr,
                      double            r_br,
                      double            r_bl)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *inner = gtk_box_new (GTK_ORIENTATION_VERTICAL, 5);
  GtkWidget *top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *bot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *wrap;
  GtkGesture *tap = gtk_gesture_click_new ();

  gtk_widget_add_css_class (inner, "hv-mini-pad");
  gtk_widget_set_valign (inner, GTK_ALIGN_CENTER);
  gtk_widget_set_vexpand (inner, TRUE);

  gtk_widget_set_halign (top, GTK_ALIGN_CENTER);
  dash->weather_icon = GTK_IMAGE (gtk_image_new_from_icon_name ("kukui-weather-sunny-symbolic"));
  gtk_image_set_pixel_size (dash->weather_icon, 20);
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_icon), "hv-tile-glyph");
  dash->weather_loc = GTK_LABEL (gtk_label_new (zh ? "室外天气" : "Weather"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_loc), "hv-tile-sub");
  gtk_box_append (GTK_BOX (top), GTK_WIDGET (dash->weather_icon));
  gtk_box_append (GTK_BOX (top), GTK_WIDGET (dash->weather_loc));

  dash->weather_temp = make_center_label ("--°", "hv-tile-temp", PANGO_ELLIPSIZE_NONE, FALSE);

  gtk_widget_set_halign (bot, GTK_ALIGN_CENTER);
  dash->weather_m_cond = GTK_LABEL (gtk_label_new ("--"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_m_cond), "hv-tile-sub");
  dash->weather_m_hum = GTK_LABEL (gtk_label_new ("--%"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_m_hum), "hv-tile-sub");
  dash->weather_sep = gtk_label_new ("·");
  gtk_widget_add_css_class (dash->weather_sep, "hv-tile-sub");
  gtk_box_append (GTK_BOX (bot), GTK_WIDGET (dash->weather_m_cond));
  gtk_box_append (GTK_BOX (bot), dash->weather_sep);
  gtk_box_append (GTK_BOX (bot), GTK_WIDGET (dash->weather_m_hum));

  dash->weather_hint = make_center_label ("", "hv-weather-hint-compact", PANGO_ELLIPSIZE_END, FALSE);
  gtk_widget_set_visible (GTK_WIDGET (dash->weather_hint), FALSE);

  gtk_box_append (GTK_BOX (inner), top);
  gtk_box_append (GTK_BOX (inner), GTK_WIDGET (dash->weather_temp));
  gtk_box_append (GTK_BOX (inner), bot);
  gtk_box_append (GTK_BOX (inner), GTK_WIDGET (dash->weather_hint));

  wrap = ha_glass_wrap_corners (dash->wallpaper, dash->root_overlay,
                                r_tl, r_tr, r_br, r_bl, inner);
  gtk_widget_add_css_class (wrap, is_pastel ? "hv-pastel-tile" : "hv-liquid-tile");
  gtk_widget_set_hexpand (wrap, TRUE);
  gtk_widget_set_vexpand (wrap, TRUE);
  g_signal_connect (tap, "released", G_CALLBACK (on_view_home_released), dash);
  gtk_widget_add_controller (wrap, GTK_EVENT_CONTROLLER (tap));
  return wrap;
}

static GtkWidget *
make_voice_bento_card (HaLayerDashboard *dash,
                       gboolean          is_pastel,
                       gboolean          compact,
                       double            r_tl,
                       double            r_tr,
                       double            r_br,
                       double            r_bl)
{
  gboolean zh = ha_i18n_language_is_zh ();
  HaTileMetrics tm;
  GtkWidget *v_card_in;
  GtkWidget *v_icon = gtk_image_new_from_icon_name ("kukui-mic-symbolic");
  GtkWidget *v_card_wrap;
  GtkGesture *voice_tap = gtk_gesture_click_new ();

  ha_type_scale_compute_tile (compact ? HA_TILE_2X1_WIDE : HA_TILE_1X1_STANDARD,
                              compact ? 460.0 : 290.0,
                              compact ? 110.0 : 230.0,
                              &tm);

  if (compact) {
    v_card_in = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_add_css_class (v_card_in, "hv-hero-pad");
    gtk_widget_set_valign (v_card_in, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand (v_card_in, TRUE);
    gtk_image_set_pixel_size (GTK_IMAGE (v_icon), 24);
    gtk_widget_add_css_class (v_icon, "hv-tile-glyph");
    gtk_widget_set_valign (v_icon, GTK_ALIGN_CENTER);
    GtkLabel *v_title = make_label (zh ? "语音助手" : "Voice", "hv-tile-title", PANGO_ELLIPSIZE_END, FALSE);
    gtk_widget_set_hexpand (GTK_WIDGET (v_title), TRUE);
    gtk_widget_set_valign (GTK_WIDGET (v_title), GTK_ALIGN_CENTER);
    dash->voice_mini_state = GTK_LABEL (gtk_label_new (zh ? "待命" : "Ready"));
    gtk_widget_add_css_class (GTK_WIDGET (dash->voice_mini_state), "hv-clock-date-pill");
    gtk_widget_set_halign (GTK_WIDGET (dash->voice_mini_state), GTK_ALIGN_END);
    gtk_widget_set_valign (GTK_WIDGET (dash->voice_mini_state), GTK_ALIGN_CENTER);
    gtk_box_append (GTK_BOX (v_card_in), v_icon);
    gtk_box_append (GTK_BOX (v_card_in), GTK_WIDGET (v_title));
    gtk_box_append (GTK_BOX (v_card_in), GTK_WIDGET (dash->voice_mini_state));
  } else {
    v_card_in = gtk_box_new (GTK_ORIENTATION_VERTICAL, tm.icon_to_title_gap);
    gtk_widget_add_css_class (v_card_in, "hv-mini-pad");
    gtk_widget_set_valign (v_card_in, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand (v_card_in, TRUE);
    gtk_image_set_pixel_size (GTK_IMAGE (v_icon), tm.icon_px);
    gtk_widget_add_css_class (v_icon, "hv-tile-glyph");
    gtk_widget_set_halign (v_icon, GTK_ALIGN_CENTER);
    dash->voice_mini_state = make_center_label (zh ? "待命" : "Ready",
                                                "hv-tile-sub",
                                                PANGO_ELLIPSIZE_END, FALSE);
    gtk_box_append (GTK_BOX (v_card_in), v_icon);
    gtk_box_append (GTK_BOX (v_card_in), GTK_WIDGET (make_center_label (zh ? "语音助手" : "Siri Voice",
                                                                         "hv-tile-title",
                                                                         PANGO_ELLIPSIZE_END, FALSE)));
    gtk_box_append (GTK_BOX (v_card_in), GTK_WIDGET (dash->voice_mini_state));
  }

  v_card_wrap = ha_glass_wrap_corners (dash->wallpaper, dash->root_overlay,
                                       r_tl, r_tr, r_br, r_bl, v_card_in);
  gtk_widget_add_css_class (v_card_wrap, "hv-voice-accent");
  gtk_widget_add_css_class (v_card_wrap, is_pastel ? "hv-pastel-tile" : "hv-liquid-tile");
  gtk_widget_set_hexpand (v_card_wrap, TRUE);
  gtk_widget_set_vexpand (v_card_wrap, !compact);
  g_signal_connect (voice_tap, "released", G_CALLBACK (on_voice_card_released), dash);
  gtk_widget_add_controller (v_card_wrap, GTK_EVENT_CONTROLLER (voice_tap));
  return v_card_wrap;
}

static GtkWidget *
make_media_bento_card (HaLayerDashboard *dash,
                       gboolean          tile_mode,
                       double            r_tl,
                       double            r_tr,
                       double            r_br,
                       double            r_bl)
{
  gboolean zh = ha_i18n_language_is_zh ();
  HaTileMetrics tm;
  GtkWidget *m_card_in = gtk_box_new (GTK_ORIENTATION_VERTICAL, tile_mode ? 5 : 8);
  GtkWidget *m_card_ic = gtk_image_new_from_icon_name ("kukui-media-symbolic");
  GtkWidget *m_play_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *m_play_ic = gtk_image_new_from_icon_name ("kukui-play-symbolic");
  GtkWidget *m_card_wrap;
  GtkGesture *media_tap = gtk_gesture_click_new ();

  ha_type_scale_compute_tile (HA_TILE_1X1_COMPACT, 220.0, 170.0, &tm);

  if (tile_mode) {
    gtk_widget_add_css_class (m_card_in, "hv-mini-pad");
    gtk_widget_set_valign (m_card_in, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand (m_card_in, TRUE);
    gtk_image_set_pixel_size (GTK_IMAGE (m_card_ic), tm.icon_px);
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
    gtk_box_set_spacing (GTK_BOX (m_card_in), 12);
    gtk_widget_add_css_class (m_card_in, "hv-hero-pad");
    gtk_widget_set_valign (m_card_in, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand (m_card_in, TRUE);
    gtk_image_set_pixel_size (GTK_IMAGE (m_card_ic), 56);
    gtk_widget_add_css_class (m_card_ic, "hv-tile-glyph");
    gtk_widget_set_halign (m_card_ic, GTK_ALIGN_CENTER);
    dash->media_mini_title = make_center_label ("HomePod mini", "bento-huge-head", PANGO_ELLIPSIZE_END, FALSE);
    dash->media_mini_state = make_center_label (zh ? "空闲" : "Idle", "hv-huge-hint", PANGO_ELLIPSIZE_END, TRUE);

    gtk_image_set_pixel_size (GTK_IMAGE (m_play_ic), 18);
    gtk_box_append (GTK_BOX (m_play_box), m_play_ic);
    gtk_box_append (GTK_BOX (m_play_box), gtk_label_new (zh ? "播放 / 暂停" : "Play / Pause"));
    dash->media_mini_btn = gtk_button_new ();
    gtk_button_set_child (GTK_BUTTON (dash->media_mini_btn), m_play_box);
    gtk_widget_add_css_class (dash->media_mini_btn, "hv-media-play-pill");
    gtk_widget_set_halign (dash->media_mini_btn, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top (dash->media_mini_btn, 8);
    g_signal_connect (dash->media_mini_btn, "clicked", G_CALLBACK (on_media_mini_btn_clicked), dash);

    gtk_box_append (GTK_BOX (m_card_in), m_card_ic);
    gtk_box_append (GTK_BOX (m_card_in), GTK_WIDGET (dash->media_mini_title));
    gtk_box_append (GTK_BOX (m_card_in), GTK_WIDGET (dash->media_mini_state));
    gtk_box_append (GTK_BOX (m_card_in), dash->media_mini_btn);
  }

  m_card_wrap = ha_glass_wrap_corners (dash->wallpaper, dash->root_overlay,
                                       r_tl, r_tr, r_br, r_bl, m_card_in);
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

  HaPhotoCard *pc = g_object_new (HA_TYPE_PHOTO_CARD, NULL);
  pc->wp = dash->wallpaper;
  pc->photo_clock = photo_clock;
  dash->photo_area = GTK_WIDGET (pc);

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

  gtk_grid_set_row_spacing (GTK_GRID (grid), 12);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 12);
  gtk_grid_set_row_homogeneous (GTK_GRID (grid), TRUE);
  gtk_grid_set_column_homogeneous (GTK_GRID (grid), TRUE);
  gtk_widget_set_hexpand (grid, TRUE);
  gtk_widget_set_vexpand (grid, TRUE);

  /* (0..1, 0..1): 2x2 Giant Apple Thermostat Hero */
  gtk_grid_attach (GTK_GRID (grid), make_hv_thermostat_hero (dash), 0, 0, 2, 2);

  /* (2, 0): 1:1 Circular Liquid Glass Analog Clock */
  gtk_grid_attach (GTK_GRID (grid), make_hv_clock_tile (dash, HA_ANALOG_CLOCK_LIQUID_GLASS, FALSE, TRUE), 2, 0, 1, 1);

  /* (3, 0): Outdoor Weather Liquid Glass Tile */
  gtk_grid_attach (GTK_GRID (grid), make_hv_weather_tile (dash, FALSE, HA_RADIUS_INNER, HA_RADIUS_OUTER, HA_RADIUS_INNER, HA_RADIUS_INNER), 3, 0, 1, 1);

  /* (2, 1): Memories / Photo Tile */
  gtk_grid_attach (GTK_GRID (grid), make_photo_bento_card (dash, FALSE), 2, 1, 1, 1);

  /* (3, 1): HomePod mini Media Liquid Glass Tile */
  gtk_grid_attach (GTK_GRID (grid), make_media_bento_card (dash, TRUE, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER), 3, 1, 1, 1);

  /* Row 2 (0..2): 3 Centered-Icon Liquid Glass Control Tiles */
  gtk_grid_attach (GTK_GRID (grid), make_hv_device_tile (dash, 0, FALSE, "kukui-light-symbolic", FALSE, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_OUTER), 0, 2, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), make_hv_device_tile (dash, 1, FALSE, "kukui-fan-symbolic", FALSE, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER), 1, 2, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), make_hv_device_tile (dash, 2, FALSE, "kukui-light-symbolic", FALSE, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER), 2, 2, 1, 1);

  /* Row 2 (3): Siri / Voice Liquid Glass Tile */
  gtk_grid_attach (GTK_GRID (grid), make_voice_bento_card (dash, FALSE, FALSE, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_OUTER, HA_RADIUS_INNER), 3, 2, 1, 1);

  return grid;
}

static GtkWidget *
build_bento_home_focus (HaLayerDashboard *dash)
{
  gboolean night = dash->wallpaper != NULL && ha_wallpaper_get_night_glass (dash->wallpaper);
  GtkWidget *grid = gtk_grid_new ();

  dash->mini_count = 4;
  dash->skip_media_climate_in_minis = FALSE;

  gtk_grid_set_row_spacing (GTK_GRID (grid), 12);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 12);
  gtk_grid_set_row_homogeneous (GTK_GRID (grid), TRUE);
  gtk_grid_set_column_homogeneous (GTK_GRID (grid), TRUE);
  gtk_widget_set_hexpand (grid, TRUE);
  gtk_widget_set_vexpand (grid, TRUE);

  /* Row 0: Circular White Numeral Clock, Pastel Weather, Photo Memories, Voice Tile */
  gtk_grid_attach (GTK_GRID (grid), make_hv_clock_tile (dash, HA_ANALOG_CLOCK_LIGHT_NUMERALS, !night, FALSE), 0, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), make_hv_weather_tile (dash, TRUE, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER), 1, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), make_photo_bento_card (dash, FALSE), 2, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), make_voice_bento_card (dash, TRUE, FALSE, HA_RADIUS_INNER, HA_RADIUS_OUTER, HA_RADIUS_INNER, HA_RADIUS_INNER), 3, 0, 1, 1);

  /* Row 1: 4 Giant Centered-Icon Pastel Home Controls */
  gtk_grid_attach (GTK_GRID (grid), make_hv_device_tile (dash, 0, TRUE, "kukui-light-symbolic", FALSE, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_OUTER), 0, 1, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), make_hv_device_tile (dash, 1, TRUE, "kukui-fan-symbolic", FALSE, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER), 1, 1, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), make_hv_device_tile (dash, 2, TRUE, "kukui-climate-symbolic", FALSE, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER), 2, 1, 1, 1);
  gtk_grid_attach (GTK_GRID (grid), make_hv_device_tile (dash, 3, TRUE, "kukui-media-symbolic", FALSE, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_OUTER, HA_RADIUS_INNER), 3, 1, 1, 1);

  return grid;
}

static GtkWidget *
build_bento_gallery (HaLayerDashboard *dash)
{
  GtkWidget *cols = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *photo_hero = make_photo_bento_card (dash, TRUE);
  GtkWidget *env_pill = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *right_col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  GtkWidget *m_card = make_media_bento_card (dash, FALSE, HA_RADIUS_INNER, HA_RADIUS_OUTER, HA_RADIUS_INNER, HA_RADIUS_INNER);
  GtkWidget *dev_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *v_card = make_voice_bento_card (dash, FALSE, TRUE, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_OUTER, HA_RADIUS_INNER);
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
  dash->weather_m_cond = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_m_cond), "hv-tile-sub");
  dash->env_sep = gtk_label_new ("·");
  gtk_widget_add_css_class (dash->env_sep, "hv-tile-sub");
  dash->home_room_tag = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (dash->home_room_tag), "hv-room-tag");
  dash->home_temp = GTK_LABEL (gtk_label_new ("--°"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->home_temp), "hv-room-inline-val");
  dash->home_hum = GTK_LABEL (gtk_label_new ("--%"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->home_hum), "hv-tile-sub");
  dash->home_dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_size_request (dash->home_dot, 8, 8);
  gtk_widget_set_valign (dash->home_dot, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (dash->home_dot, "ha-status-dot");

  gtk_box_append (GTK_BOX (env_pill), dash->home_dot);
  gtk_box_append (GTK_BOX (env_pill), GTK_WIDGET (dash->weather_icon));
  gtk_box_append (GTK_BOX (env_pill), GTK_WIDGET (dash->weather_m_cond));
  gtk_box_append (GTK_BOX (env_pill), GTK_WIDGET (dash->weather_temp));
  gtk_box_append (GTK_BOX (env_pill), dash->env_sep);
  gtk_box_append (GTK_BOX (env_pill), GTK_WIDGET (dash->home_room_tag));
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
  gtk_box_append (GTK_BOX (dev_row), make_hv_device_tile (dash, 0, FALSE, "kukui-light-symbolic", TRUE, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER));
  gtk_box_append (GTK_BOX (dev_row), make_hv_device_tile (dash, 1, FALSE, "kukui-fan-symbolic", TRUE, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER));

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

static void
sync_face_theme_accents (HaLayerDashboard *dash)
{
  double ar = 0.95, ag = 0.45, ab = 0.26;
  gboolean night = dash->wallpaper != NULL && ha_wallpaper_get_night_glass (dash->wallpaper);

  if (dash->wallpaper != NULL)
    ha_wallpaper_get_tonal_rgb (dash->wallpaper, 14.0, 0.72, night ? 0.58 : 0.64, &ar, &ag, &ab);

  if (dash->analog_clock != NULL && dash->active_bento_layout == HA_BENTO_LAYOUT_CLOCK_STUDIO) {
    ha_analog_clock_set_dark_ink (dash->analog_clock, FALSE);
    ha_analog_clock_set_accent_rgb (dash->analog_clock, ar, ag, ab);
  }
  if (dash->calendar_view != NULL) {
    ha_calendar_view_set_palette (dash->calendar_view, TRUE, FALSE, ar, ag, ab);
  }
}

static void
format_face_time_widgets (HaLayerDashboard *dash)
{
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  gboolean zh = ha_i18n_language_is_zh ();
  int hour, minute;

  if (now == NULL)
    return;

  hour = g_date_time_get_hour (now);
  minute = g_date_time_get_minute (now);

  if (dash->clock_hh != NULL) {
    g_autofree char *hh = g_strdup_printf ("%02d", hour);
    gtk_label_set_text (dash->clock_hh, hh);
  }
  if (dash->clock_mm != NULL) {
    g_autofree char *mm = g_strdup_printf ("%02d", minute);
    gtk_label_set_text (dash->clock_mm, mm);
  }
  if (dash->clock_date != NULL) {
    static const char *const WD_ZH[] = { "", "周一", "周二", "周三", "周四", "周五", "周六", "周日" };
    int dow = CLAMP (g_date_time_get_day_of_week (now), 1, 7);
    g_autofree char *ds = zh
      ? g_strdup_printf ("%s · %d月%d日", WD_ZH[dow], g_date_time_get_month (now), g_date_time_get_day_of_month (now))
      : g_date_time_format (now, "%a, %b %e");
    gtk_label_set_text (dash->clock_date, ds);
  }
  if (dash->cal_time_pill != NULL) {
    g_autofree char *hm = g_strdup_printf ("%02d:%02d", hour, minute);
    gtk_label_set_text (dash->cal_time_pill, hm);
  }
  if (dash->cal_greeting != NULL) {
    const char *greet;
    if (hour >= 5 && hour < 12)
      greet = zh ? "早上好" : "Good Morning";
    else if (hour >= 12 && hour < 18)
      greet = zh ? "下午好" : "Good Afternoon";
    else
      greet = zh ? "晚上好" : "Good Evening";
    gtk_label_set_text (dash->cal_greeting, greet);
  }
  if (dash->cal_progress_bar != NULL) {
    double frac = CLAMP (((double) hour * 60.0 + (double) minute) / 1440.0, 0.02, 1.0);
    gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (dash->cal_progress_bar), frac);
  }
  if (dash->calendar_view != NULL)
    ha_calendar_view_refresh (dash->calendar_view);
}

static GtkWidget *
build_bento_clock_studio (HaLayerDashboard *dash)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *cols = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *left_overlay = gtk_overlay_new ();
  GtkWidget *clk = ha_analog_clock_new (HA_ANALOG_CLOCK_DIMENSIONAL_FADE, FALSE);
  GtkWidget *clk_pad = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *left_glass;
  GtkWidget *right_col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  GtkWidget *top_in = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
  GtkWidget *time_stack = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 2);
  GtkWidget *colon_lbl;
  GtkWidget *wx_col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  GtkWidget *wx_top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *wx_room = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *top_glass;
  GtkWidget *dev_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *v_card;
  GtkGesture *clk_tap = gtk_gesture_click_new ();
  GtkGesture *wx_tap = gtk_gesture_click_new ();

  dash->mini_count = 2;
  dash->skip_media_climate_in_minis = TRUE;
  dash->analog_clock = clk;

  gtk_widget_set_hexpand (cols, TRUE);
  gtk_widget_set_vexpand (cols, TRUE);

  /* Left: Dimensional Fade Analog Clock Hero */
  gtk_widget_set_hexpand (clk_pad, TRUE);
  gtk_widget_set_vexpand (clk_pad, TRUE);
  gtk_widget_add_css_class (clk_pad, "hv-hero-pad");
  gtk_box_append (GTK_BOX (clk_pad), clk);

  dash->clock_date = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (dash->clock_date), "hv-clock-date-pill");
  gtk_widget_set_halign (GTK_WIDGET (dash->clock_date), GTK_ALIGN_START);
  gtk_widget_set_valign (GTK_WIDGET (dash->clock_date), GTK_ALIGN_START);
  gtk_widget_set_margin_start (GTK_WIDGET (dash->clock_date), 18);
  gtk_widget_set_margin_top (GTK_WIDGET (dash->clock_date), 16);

  gtk_overlay_set_child (GTK_OVERLAY (left_overlay), clk_pad);
  gtk_overlay_add_overlay (GTK_OVERLAY (left_overlay), GTK_WIDGET (dash->clock_date));

  left_glass = ha_glass_wrap_corners (dash->wallpaper, dash->root_overlay,
                                      HA_RADIUS_OUTER, HA_RADIUS_INNER,
                                      HA_RADIUS_INNER, HA_RADIUS_OUTER, left_overlay);
  gtk_widget_add_css_class (left_glass, "hv-liquid-tile");
  gtk_widget_set_hexpand (left_glass, TRUE);
  gtk_widget_set_vexpand (left_glass, TRUE);
  g_signal_connect (clk_tap, "released", G_CALLBACK (on_standby_tile_released), dash);
  gtk_widget_add_controller (left_glass, GTK_EVENT_CONTROLLER (clk_tap));

  /* Right: Split-tone Digital Time + Weather/Indoor + 2 Devices + Voice */
  gtk_widget_set_size_request (right_col, 500, -1);
  gtk_widget_set_hexpand (right_col, FALSE);
  gtk_widget_set_vexpand (right_col, TRUE);

  gtk_widget_add_css_class (top_in, "hv-hero-pad");
  gtk_widget_set_valign (top_in, GTK_ALIGN_CENTER);
  dash->clock_hh = GTK_LABEL (gtk_label_new ("--"));
  dash->clock_mm = GTK_LABEL (gtk_label_new ("--"));
  colon_lbl = gtk_label_new (":");
  gtk_widget_add_css_class (GTK_WIDGET (dash->clock_hh), "hv-clock-digital-hh");
  gtk_widget_add_css_class (colon_lbl, "hv-clock-digital-mm");
  gtk_widget_add_css_class (GTK_WIDGET (dash->clock_mm), "hv-clock-digital-mm");
  gtk_box_append (GTK_BOX (time_stack), GTK_WIDGET (dash->clock_hh));
  gtk_box_append (GTK_BOX (time_stack), colon_lbl);
  gtk_box_append (GTK_BOX (time_stack), GTK_WIDGET (dash->clock_mm));
  gtk_widget_set_valign (time_stack, GTK_ALIGN_CENTER);

  gtk_widget_set_hexpand (wx_col, TRUE);
  gtk_widget_set_valign (wx_col, GTK_ALIGN_CENTER);
  gtk_widget_set_halign (wx_top, GTK_ALIGN_END);
  dash->weather_icon = GTK_IMAGE (gtk_image_new_from_icon_name ("kukui-weather-sunny-symbolic"));
  gtk_image_set_pixel_size (dash->weather_icon, 22);
  dash->weather_temp = GTK_LABEL (gtk_label_new ("--°"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_temp), "hv-strip-temp");
  dash->weather_m_cond = GTK_LABEL (gtk_label_new ("--"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_m_cond), "hv-tile-sub");
  gtk_box_append (GTK_BOX (wx_top), GTK_WIDGET (dash->weather_icon));
  gtk_box_append (GTK_BOX (wx_top), GTK_WIDGET (dash->weather_temp));

  gtk_widget_set_halign (wx_room, GTK_ALIGN_END);
  dash->home_dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_size_request (dash->home_dot, 8, 8);
  gtk_widget_set_valign (dash->home_dot, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (dash->home_dot, "ha-status-dot");
  dash->env_sep = gtk_label_new ("·");
  gtk_widget_add_css_class (dash->env_sep, "hv-tile-sub");
  dash->home_room_tag = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (dash->home_room_tag), "hv-room-tag");
  dash->home_temp = GTK_LABEL (gtk_label_new ("--°"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->home_temp), "hv-tile-sub");
  dash->home_hum = GTK_LABEL (gtk_label_new ("--%"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->home_hum), "hv-tile-sub");
  gtk_box_append (GTK_BOX (wx_room), dash->home_dot);
  gtk_box_append (GTK_BOX (wx_room), GTK_WIDGET (dash->weather_m_cond));
  gtk_box_append (GTK_BOX (wx_room), dash->env_sep);
  gtk_box_append (GTK_BOX (wx_room), GTK_WIDGET (dash->home_room_tag));
  gtk_box_append (GTK_BOX (wx_room), GTK_WIDGET (dash->home_temp));
  gtk_box_append (GTK_BOX (wx_room), GTK_WIDGET (dash->home_hum));
  gtk_box_append (GTK_BOX (wx_col), wx_top);
  gtk_box_append (GTK_BOX (wx_col), wx_room);

  gtk_box_append (GTK_BOX (top_in), time_stack);
  gtk_box_append (GTK_BOX (top_in), wx_col);
  top_glass = ha_glass_wrap_corners (dash->wallpaper, dash->root_overlay,
                                     HA_RADIUS_INNER, HA_RADIUS_OUTER,
                                     HA_RADIUS_INNER, HA_RADIUS_INNER, top_in);
  gtk_widget_add_css_class (top_glass, "hv-liquid-tile");
  gtk_widget_set_size_request (top_glass, -1, 142);
  g_signal_connect (wx_tap, "released", G_CALLBACK (on_view_home_released), dash);
  gtk_widget_add_controller (top_glass, GTK_EVENT_CONTROLLER (wx_tap));

  gtk_box_set_homogeneous (GTK_BOX (dev_row), TRUE);
  gtk_widget_set_vexpand (dev_row, TRUE);
  gtk_box_append (GTK_BOX (dev_row), make_hv_device_tile (dash, 0, FALSE, "kukui-light-symbolic", TRUE,
                                                          HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER));
  gtk_box_append (GTK_BOX (dev_row), make_hv_device_tile (dash, 1, FALSE, "kukui-fan-symbolic", TRUE,
                                                          HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER));

  v_card = make_voice_bento_card (dash, FALSE, TRUE,
                                  HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_OUTER, HA_RADIUS_INNER);
  gtk_widget_set_vexpand (v_card, FALSE);
  gtk_widget_set_size_request (v_card, -1, 108);
  (void) zh;

  gtk_box_append (GTK_BOX (right_col), top_glass);
  gtk_box_append (GTK_BOX (right_col), dev_row);
  gtk_box_append (GTK_BOX (right_col), v_card);

  gtk_box_append (GTK_BOX (cols), left_glass);
  gtk_box_append (GTK_BOX (cols), right_col);

  format_face_time_widgets (dash);
  sync_face_theme_accents (dash);
  return cols;
}

static GtkWidget *
build_bento_calendar (HaLayerDashboard *dash)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *cols = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *left_in = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *left_top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *left_glass;
  GtkWidget *right_col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  GtkWidget *brief_in = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);
  GtkWidget *brief_hdr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *brief_metrics = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *brief_glass;
  GtkWidget *dev_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *bot_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *m_card, *v_card;
  GtkGesture *cal_tap = gtk_gesture_click_new ();
  GtkGesture *brief_tap = gtk_gesture_click_new ();

  dash->mini_count = 2;
  dash->skip_media_climate_in_minis = TRUE;
  gtk_widget_set_hexpand (cols, TRUE);
  gtk_widget_set_vexpand (cols, TRUE);

  /* Left Column: Giant Typographic Date + Live Duo-Tone Month Grid */
  gtk_widget_add_css_class (left_in, "hv-hero-pad");
  gtk_widget_set_hexpand (left_in, TRUE);
  gtk_widget_set_vexpand (left_in, TRUE);

  dash->modular_date_sub = make_label ("", "hv-cal-month-head", PANGO_ELLIPSIZE_END, FALSE);
  dash->cal_time_pill = GTK_LABEL (gtk_label_new ("--:--"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->cal_time_pill), "hv-clock-date-pill");
  gtk_box_append (GTK_BOX (left_top), GTK_WIDGET (dash->modular_date_sub));
  gtk_box_append (GTK_BOX (left_top), GTK_WIDGET (dash->cal_time_pill));

  dash->modular_date_day = make_label ("--", "hv-cal-day-hero", PANGO_ELLIPSIZE_NONE, FALSE);
  format_modular_date (dash->modular_date_sub, dash->modular_date_day, NULL);

  dash->calendar_view = ha_calendar_view_new ();
  gtk_widget_set_vexpand (dash->calendar_view, TRUE);

  gtk_box_append (GTK_BOX (left_in), left_top);
  gtk_box_append (GTK_BOX (left_in), GTK_WIDGET (dash->modular_date_day));
  gtk_box_append (GTK_BOX (left_in), dash->calendar_view);

  left_glass = ha_glass_wrap_corners (dash->wallpaper, dash->root_overlay,
                                      HA_RADIUS_OUTER, HA_RADIUS_INNER,
                                      HA_RADIUS_INNER, HA_RADIUS_OUTER, left_in);
  gtk_widget_add_css_class (left_glass, "hv-liquid-tile");
  gtk_widget_set_size_request (left_glass, 500, -1);
  gtk_widget_set_hexpand (left_glass, FALSE);
  gtk_widget_set_vexpand (left_glass, TRUE);
  g_signal_connect (cal_tap, "released", G_CALLBACK (on_standby_tile_released), dash);
  gtk_widget_add_controller (left_glass, GTK_EVENT_CONTROLLER (cal_tap));

  /* Right Column: Daily Briefing Card + 2 Devices + Media & Voice Row */
  gtk_widget_set_hexpand (right_col, TRUE);
  gtk_widget_set_vexpand (right_col, TRUE);

  gtk_widget_add_css_class (brief_in, "hv-hero-pad");
  dash->cal_greeting = make_label (zh ? "你好" : "Hello", "hv-cal-greeting", PANGO_ELLIPSIZE_END, FALSE);
  dash->home_dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_size_request (dash->home_dot, 8, 8);
  gtk_widget_set_valign (dash->home_dot, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (dash->home_dot, "ha-status-dot");
  dash->home_title = GTK_LABEL (gtk_label_new (zh ? "我的家" : "My Home"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->home_title), "hv-tile-sub");
  gtk_box_append (GTK_BOX (brief_hdr), GTK_WIDGET (dash->cal_greeting));
  gtk_box_append (GTK_BOX (brief_hdr), dash->home_dot);
  gtk_box_append (GTK_BOX (brief_hdr), GTK_WIDGET (dash->home_title));

  dash->cal_progress_bar = gtk_progress_bar_new ();
  gtk_widget_add_css_class (dash->cal_progress_bar, "hv-cal-progress");

  dash->weather_icon = GTK_IMAGE (gtk_image_new_from_icon_name ("kukui-weather-sunny-symbolic"));
  gtk_image_set_pixel_size (dash->weather_icon, 20);
  dash->weather_temp = GTK_LABEL (gtk_label_new ("--°"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_temp), "hv-room-inline-val");
  dash->weather_m_cond = GTK_LABEL (gtk_label_new ("--"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_m_cond), "hv-tile-sub");
  dash->env_sep = gtk_label_new ("·");
  gtk_widget_add_css_class (dash->env_sep, "hv-tile-sub");
  dash->home_room_tag = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (dash->home_room_tag), "hv-room-tag");
  dash->home_temp = GTK_LABEL (gtk_label_new ("--°"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->home_temp), "hv-room-inline-val");
  dash->home_hum = GTK_LABEL (gtk_label_new ("--%"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->home_hum), "hv-tile-sub");

  gtk_box_append (GTK_BOX (brief_metrics), GTK_WIDGET (dash->weather_icon));
  gtk_box_append (GTK_BOX (brief_metrics), GTK_WIDGET (dash->weather_temp));
  gtk_box_append (GTK_BOX (brief_metrics), GTK_WIDGET (dash->weather_m_cond));
  gtk_box_append (GTK_BOX (brief_metrics), dash->env_sep);
  gtk_box_append (GTK_BOX (brief_metrics), GTK_WIDGET (dash->home_room_tag));
  gtk_box_append (GTK_BOX (brief_metrics), GTK_WIDGET (dash->home_temp));
  gtk_box_append (GTK_BOX (brief_metrics), GTK_WIDGET (dash->home_hum));

  gtk_box_append (GTK_BOX (brief_in), brief_hdr);
  gtk_box_append (GTK_BOX (brief_in), dash->cal_progress_bar);
  gtk_box_append (GTK_BOX (brief_in), brief_metrics);
  brief_glass = ha_glass_wrap_corners (dash->wallpaper, dash->root_overlay,
                                       HA_RADIUS_INNER, HA_RADIUS_OUTER,
                                       HA_RADIUS_INNER, HA_RADIUS_INNER, brief_in);
  gtk_widget_add_css_class (brief_glass, "hv-liquid-tile");
  g_signal_connect (brief_tap, "released", G_CALLBACK (on_view_home_released), dash);
  gtk_widget_add_controller (brief_glass, GTK_EVENT_CONTROLLER (brief_tap));

  gtk_box_set_homogeneous (GTK_BOX (dev_row), TRUE);
  gtk_widget_set_vexpand (dev_row, TRUE);
  gtk_box_append (GTK_BOX (dev_row), make_hv_device_tile (dash, 0, FALSE, "kukui-light-symbolic", TRUE,
                                                          HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER));
  gtk_box_append (GTK_BOX (dev_row), make_hv_device_tile (dash, 1, FALSE, "kukui-fan-symbolic", TRUE,
                                                          HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER));

  gtk_box_set_homogeneous (GTK_BOX (bot_row), TRUE);
  gtk_widget_set_vexpand (bot_row, TRUE);
  m_card = make_media_bento_card (dash, TRUE,
                                  HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_INNER);
  v_card = make_voice_bento_card (dash, FALSE, FALSE,
                                  HA_RADIUS_INNER, HA_RADIUS_INNER, HA_RADIUS_OUTER, HA_RADIUS_INNER);
  gtk_box_append (GTK_BOX (bot_row), m_card);
  gtk_box_append (GTK_BOX (bot_row), v_card);

  gtk_box_append (GTK_BOX (right_col), brief_glass);
  gtk_box_append (GTK_BOX (right_col), dev_row);
  gtk_box_append (GTK_BOX (right_col), bot_row);

  gtk_box_append (GTK_BOX (cols), left_glass);
  gtk_box_append (GTK_BOX (cols), right_col);

  format_face_time_widgets (dash);
  sync_face_theme_accents (dash);
  return cols;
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
  dash->weather_temp = make_label ("--°", "hv-mod-big-num", PANGO_ELLIPSIZE_NONE, FALSE);
  dash->weather_icon = GTK_IMAGE (gtk_image_new_from_icon_name ("kukui-weather-sunny-symbolic"));
  gtk_image_set_pixel_size (dash->weather_icon, 20);
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_icon), "hv-mod-sub");
  dash->weather_m_cond = GTK_LABEL (gtk_label_new ("--"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_m_cond), "hv-mod-sub");
  dash->weather_sep = gtk_label_new ("·");
  gtk_widget_add_css_class (dash->weather_sep, "hv-mod-sub");
  dash->weather_m_hum = GTK_LABEL (gtk_label_new ("--%"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_m_hum), "hv-mod-sub");
  dash->weather_aqi_sep = gtk_label_new ("·");
  gtk_widget_add_css_class (dash->weather_aqi_sep, "hv-mod-sub");
  dash->weather_m_aqi = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (dash->weather_m_aqi), "hv-mod-sub");
  gtk_widget_set_visible (dash->weather_aqi_sep, FALSE);
  gtk_widget_set_visible (GTK_WIDGET (dash->weather_m_aqi), FALSE);
  dash->weather_hint = make_label ("", "hv-mod-sub", PANGO_ELLIPSIZE_END, FALSE);
  gtk_box_append (GTK_BOX (w_row), GTK_WIDGET (dash->weather_icon));
  gtk_box_append (GTK_BOX (w_row), GTK_WIDGET (dash->weather_m_cond));
  gtk_box_append (GTK_BOX (w_row), dash->weather_sep);
  gtk_box_append (GTK_BOX (w_row), GTK_WIDGET (dash->weather_m_hum));
  gtk_box_append (GTK_BOX (w_row), dash->weather_aqi_sep);
  gtk_box_append (GTK_BOX (w_row), GTK_WIDGET (dash->weather_m_aqi));
  gtk_box_append (GTK_BOX (weather_col), GTK_WIDGET (dash->weather_loc));
  gtk_box_append (GTK_BOX (weather_col), GTK_WIDGET (dash->weather_temp));
  gtk_box_append (GTK_BOX (weather_col), w_row);
  gtk_box_append (GTK_BOX (weather_col), GTK_WIDGET (dash->weather_hint));
  {
    GtkGesture *wx_tap = gtk_gesture_click_new ();
    g_signal_connect (wx_tap, "released", G_CALLBACK (on_view_home_released), dash);
    gtk_widget_add_controller (weather_col, GTK_EVENT_CONTROLLER (wx_tap));
  }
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

  dash->home_temp = make_label ("--°", "hv-mod-big-num", PANGO_ELLIPSIZE_NONE, FALSE);
  dash->home_hum = GTK_LABEL (gtk_label_new ("--%"));
  gtk_widget_add_css_class (GTK_WIDGET (dash->home_hum), "hv-mod-sub");
  dash->home_hum_box = room_bot;
  gtk_box_append (GTK_BOX (room_bot), GTK_WIDGET (make_label (zh ? "相对湿度" : "Humidity", "hv-mod-sub", PANGO_ELLIPSIZE_NONE, FALSE)));
  gtk_widget_set_hexpand (gtk_widget_get_first_child (room_bot), FALSE);
  gtk_box_append (GTK_BOX (room_bot), GTK_WIDGET (dash->home_hum));
  dash->home_target = make_label ("", "hv-mod-sub", PANGO_ELLIPSIZE_END, FALSE);
  gtk_widget_set_visible (GTK_WIDGET (dash->home_target), FALSE);
  gtk_box_append (GTK_BOX (room_col), room_top);
  gtk_box_append (GTK_BOX (room_col), GTK_WIDGET (dash->home_temp));
  gtk_box_append (GTK_BOX (room_col), room_bot);
  gtk_box_append (GTK_BOX (room_col), GTK_WIDGET (dash->home_target));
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

static GtkWidget *
build_face_for_layout (HaLayerDashboard *dash,
                       HaBentoLayout     layout,
                       HaFaceBindings   *out_bindings)
{
  HaFaceBindings saved = dash->bindings;
  HaBentoLayout saved_layout = dash->active_bento_layout;
  GtkWidget *content;

  memset (&dash->bindings, 0, sizeof (dash->bindings));
  dash->last_clock_min = -1;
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
  case HA_BENTO_LAYOUT_CLOCK_STUDIO:
    content = build_bento_clock_studio (dash);
    break;
  case HA_BENTO_LAYOUT_CALENDAR:
    content = build_bento_calendar (dash);
    break;
  case HA_BENTO_LAYOUT_MODULAR:
  default:
    content = build_bento_modular (dash);
    break;
  }

  if (dash->model != NULL && dash->model->root != NULL)
    update_bento_hero (dash, json_node_get_object (dash->model->root));
  if (dash->voice_mini_state != NULL && dash->last_voice_summary != NULL)
    gtk_label_set_text (dash->voice_mini_state, dash->last_voice_summary);
  if (dash->photo_date_label != NULL)
    format_modular_date (NULL, NULL, dash->photo_date_label);

  {
    int bidx = CLAMP ((int) layout, 0, 5);
    g_autoptr (GDateTime) now = g_date_time_new_now_local ();
    dash->cached_model_gen[bidx] = dash->model_gen;
    dash->cached_diag_gen[bidx] = dash->diag_gen;
    dash->cached_clock_min[bidx] = now != NULL
      ? g_date_time_get_hour (now) * 60 + g_date_time_get_minute (now)
      : -1;
  }
  *out_bindings = dash->bindings;
  dash->bindings = saved;
  dash->active_bento_layout = saved_layout;
  return content;
}

static GtkWidget *
acquire_face_for_layout (HaLayerDashboard *dash,
                         HaBentoLayout     layout,
                         HaFaceBindings   *out_bindings)
{
  int idx = CLAMP ((int) layout, 0, 5);
  gboolean night = dash->wallpaper != NULL && ha_wallpaper_get_night_glass (dash->wallpaper);

  if (dash->cached_faces[idx] == NULL) {
    GtkWidget *w = build_face_for_layout (dash, (HaBentoLayout) idx, out_bindings);
    dash->cached_faces[idx] = g_object_ref_sink (w);
    return w;
  }

  HaFaceBindings saved = dash->bindings;
  HaBentoLayout saved_layout = dash->active_bento_layout;

  memset (&dash->bindings, 0, sizeof (dash->bindings));
  move_face_bindings (&dash->bindings, &dash->cached_bindings[idx]);
  dash->last_clock_min = -1;
  dash->active_bento_layout = (HaBentoLayout) idx;

  if (idx == HA_BENTO_LAYOUT_HOME_FOCUS) {
    dash->mini_count = 4;
    dash->skip_media_climate_in_minis = FALSE;
    if (dash->analog_clock != NULL)
      ha_analog_clock_set_dark_ink (dash->analog_clock, !night);
  } else if (idx == HA_BENTO_LAYOUT_MODULAR) {
    dash->mini_count = 3;
    dash->skip_media_climate_in_minis = TRUE;
  } else {
    dash->mini_count = 2;
    dash->skip_media_climate_in_minis = TRUE;
  }

  if (idx == HA_BENTO_LAYOUT_CLASSIC) {
    if (dash->analog_clock != NULL)
      ha_analog_clock_set_dark_ink (dash->analog_clock, !night);
    if (night) {
      gtk_widget_remove_css_class (dash->cached_faces[idx], "hv-modular-light");
      gtk_widget_add_css_class (dash->cached_faces[idx], "hv-modular-dark");
    } else {
      gtk_widget_remove_css_class (dash->cached_faces[idx], "hv-modular-dark");
      gtk_widget_add_css_class (dash->cached_faces[idx], "hv-modular-light");
    }
  }

  gboolean face_mutated = FALSE;
  if (dash->cached_model_gen[idx] != dash->model_gen) {
    if (dash->model != NULL && dash->model->root != NULL)
      update_bento_hero (dash, json_node_get_object (dash->model->root));
    dash->cached_model_gen[idx] = dash->model_gen;
    face_mutated = TRUE;
  }
  if (dash->cached_diag_gen[idx] != dash->diag_gen) {
    if (dash->voice_mini_state != NULL && dash->last_voice_summary != NULL)
      gtk_label_set_text (dash->voice_mini_state, dash->last_voice_summary);
    dash->cached_diag_gen[idx] = dash->diag_gen;
    face_mutated = TRUE;
  }
  {
    g_autoptr (GDateTime) now = g_date_time_new_now_local ();
    int cur_min = now != NULL
      ? g_date_time_get_hour (now) * 60 + g_date_time_get_minute (now)
      : -1;
    if (cur_min < 0 || dash->cached_clock_min[idx] != cur_min) {
      if (dash->modular_date_sub != NULL || dash->modular_date_day != NULL || dash->photo_date_label != NULL)
        format_modular_date (dash->modular_date_sub, dash->modular_date_day, dash->photo_date_label);
      format_face_time_widgets (dash);
      dash->cached_clock_min[idx] = cur_min;
      face_mutated = TRUE;
    }
  }
  sync_face_theme_accents (dash);
  if (face_mutated && dash->face_stage != NULL)
    ha_motion_stage_invalidate_child (HA_MOTION_STAGE (dash->face_stage), dash->cached_faces[idx]);

  move_face_bindings (out_bindings, &dash->bindings);
  dash->bindings = saved;
  dash->active_bento_layout = saved_layout;
  return dash->cached_faces[idx];
}

static void
rebuild_bento_layout (HaLayerDashboard *dash)
{
  HaBentoLayout layout;
  HaFaceBindings next_bindings = {0};
  GtkWidget *content;

  if (dash->face_stage == NULL)
    return;

  HaMotionStage *stage = HA_MOTION_STAGE (dash->face_stage);
  if (ha_motion_stage_get_neighbor (stage) != NULL) {
    park_face_bindings (dash, dash->neighbor_layout, &dash->staged_bindings);
    ha_motion_stage_clear_neighbor (stage);
  }
  park_face_bindings (dash, dash->active_bento_layout, &dash->bindings);
  ha_motion_stage_set_current (stage, NULL);

  layout = dash->wallpaper != NULL ? ha_wallpaper_get_bento_layout (dash->wallpaper) : HA_BENTO_LAYOUT_MODULAR;
  content = acquire_face_for_layout (dash, layout, &next_bindings);

  move_face_bindings (&dash->bindings, &next_bindings);
  dash->active_bento_layout = layout;

  ha_motion_stage_set_current (stage, content);
  sync_backdrop_rest (dash);
  sync_surface_tone (dash);
  sync_edit_chrome (dash);
  if (dash->face_stage != NULL)
    ha_motion_stage_invalidate_all (HA_MOTION_STAGE (dash->face_stage));
}

static void
on_edit_tint_clicked (GtkButton *btn, HaLayerDashboard *dash)
{
  const char *tid = g_object_get_data (G_OBJECT (btn), "ha-edit-tint");
  if (tid != NULL && dash->wallpaper != NULL) {
    ha_wallpaper_set_preset_id (dash->wallpaper, tid);
    schedule_save_prefs (dash);
  }
}

static void
on_edit_night_clicked (GtkButton *btn, HaLayerDashboard *dash)
{
  (void) btn;
  if (dash->wallpaper != NULL) {
    ha_wallpaper_set_night_glass (dash->wallpaper,
                                  !ha_wallpaper_get_night_glass (dash->wallpaper));
    schedule_save_prefs (dash);
  }
}

static void
on_edit_photos_clicked (GtkButton *btn, HaLayerDashboard *dash)
{
  (void) btn;
  ha_layer_dashboard_set_edit_mode (dash, FALSE);
  if (dash->on_open_wallpaper != NULL)
    dash->on_open_wallpaper (dash->user_data);
}

static void
on_edit_done_clicked (GtkButton *btn, HaLayerDashboard *dash)
{
  (void) btn;
  ha_layer_dashboard_set_edit_mode (dash, FALSE);
}

static void
build_edit_mode_overlays (HaLayerDashboard *dash)
{
  gboolean zh = ha_i18n_language_is_zh ();
  static const char *const TINT_IDS[4] = { "dunes", "forest", "alpine", "midnight" };
  static const char *const TINT_ZH[4] = { "香槟", "翡翠", "钴蓝", "琥珀" };
  static const char *const TINT_EN[4] = { "Champagne", "Emerald", "Cobalt", "Amber" };
  GtkWidget *top_dots = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 5);
  GtkWidget *hint = gtk_label_new (zh ? "左右滑动切换表盘 · 点击表盘或完成退出" : "Swipe to switch · Tap face or Done");
  GtkWidget *photos_btn;
  GtkWidget *done_btn;

  dash->edit_top_bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_widget_add_css_class (dash->edit_top_bar, "hv-edit-top-bar");
  gtk_widget_set_halign (dash->edit_top_bar, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (dash->edit_top_bar, GTK_ALIGN_START);
  gtk_widget_set_margin_top (dash->edit_top_bar, 18);
  gtk_widget_set_can_target (dash->edit_top_bar, FALSE);
  gtk_widget_set_visible (dash->edit_top_bar, FALSE);

  dash->edit_title_label = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (dash->edit_title_label), "hv-edit-title");
  gtk_widget_set_valign (top_dots, GTK_ALIGN_CENTER);
  for (int i = 0; i < 6; i++) {
    GtkWidget *d = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class (d, "hv-face-dot");
    dash->edit_dots[i] = d;
    gtk_box_append (GTK_BOX (top_dots), d);
  }
  gtk_widget_add_css_class (hint, "hv-edit-hint");
  gtk_box_append (GTK_BOX (dash->edit_top_bar), GTK_WIDGET (dash->edit_title_label));
  gtk_box_append (GTK_BOX (dash->edit_top_bar), top_dots);
  gtk_box_append (GTK_BOX (dash->edit_top_bar), hint);

  dash->edit_bottom_bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_add_css_class (dash->edit_bottom_bar, "hv-edit-dock");
  gtk_widget_set_halign (dash->edit_bottom_bar, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (dash->edit_bottom_bar, GTK_ALIGN_END);
  gtk_widget_set_margin_bottom (dash->edit_bottom_bar, 20);
  gtk_widget_set_visible (dash->edit_bottom_bar, FALSE);

  for (int i = 0; i < 4; i++) {
    GtkWidget *btn = gtk_button_new_with_label (zh ? TINT_ZH[i] : TINT_EN[i]);
    gtk_widget_add_css_class (btn, "hv-edit-chip");
    g_object_set_data (G_OBJECT (btn), "ha-edit-tint", (gpointer) TINT_IDS[i]);
    g_signal_connect (btn, "clicked", G_CALLBACK (on_edit_tint_clicked), dash);
    dash->edit_tint_btns[i] = btn;
    gtk_box_append (GTK_BOX (dash->edit_bottom_bar), btn);
  }

  dash->edit_night_btn = gtk_button_new_with_label (zh ? "夜间玻璃" : "Night Glass");
  gtk_widget_add_css_class (dash->edit_night_btn, "hv-edit-chip");
  g_signal_connect (dash->edit_night_btn, "clicked", G_CALLBACK (on_edit_night_clicked), dash);
  gtk_box_append (GTK_BOX (dash->edit_bottom_bar), dash->edit_night_btn);

  photos_btn = gtk_button_new_with_label (zh ? "相册" : "Photos");
  gtk_widget_add_css_class (photos_btn, "hv-edit-chip");
  g_signal_connect (photos_btn, "clicked", G_CALLBACK (on_edit_photos_clicked), dash);
  gtk_box_append (GTK_BOX (dash->edit_bottom_bar), photos_btn);

  done_btn = gtk_button_new_with_label (zh ? "完成" : "Done");
  gtk_widget_add_css_class (done_btn, "hv-edit-done-btn");
  g_signal_connect (done_btn, "clicked", G_CALLBACK (on_edit_done_clicked), dash);
  gtk_box_append (GTK_BOX (dash->edit_bottom_bar), done_btn);

  sync_edit_chrome (dash);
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
  GtkWidget *fg_box, *dots_box, *indicator;
  HaBackdropWidget *bd;

  dash->cancellable = g_cancellable_new ();
  dash->wallpaper = wallpaper;
  for (int i = 0; i < 6; i++)
    dash->cached_clock_min[i] = -1;
  dash->on_open_controls = on_open_controls;
  dash->on_open_apps = on_open_apps;
  dash->on_open_voice = on_open_voice;
  dash->on_open_settings = on_open_settings;
  dash->on_open_standby = on_open_standby;
  dash->on_open_wallpaper = on_open_wallpaper;
  dash->on_summary = on_summary;
  dash->user_data = user_data;
  dash->path = ha_status_source_resolve_runtime_path ("KUKUI_DASHBOARD_FILE", "dashboard.json");

  dash->window = GTK_WINDOW (gtk_application_window_new (app));
  gtk_window_set_title (dash->window, "ha-shell-dashboard");
  gtk_window_set_decorated (dash->window, FALSE);
  gtk_window_set_default_size (dash->window, 1280, 800);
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
  dash->wallpaper_area = g_object_new (HA_TYPE_BACKDROP_WIDGET, NULL);
  bd = HA_BACKDROP_WIDGET (dash->wallpaper_area);
  bd->wp = wallpaper;
  gtk_overlay_set_child (GTK_OVERLAY (dash->root_overlay), dash->wallpaper_area);

  sync_high_contrast_class (dash);
  if (dash->wallpaper != NULL)
    dash->wp_listener_id = ha_wallpaper_add_listener (dash->wallpaper, on_wallpaper_changed, dash);

  fg_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (fg_box, "ha-dashboard-fg");

  dash->face_stage = ha_motion_stage_new ();
  ha_motion_stage_set_callbacks (HA_MOTION_STAGE (dash->face_stage),
                                 on_stage_progress,
                                 on_stage_settled,
                                 dash);

  gtk_box_append (GTK_BOX (fg_box), dash->face_stage);
  gtk_overlay_add_overlay (GTK_OVERLAY (dash->root_overlay), fg_box);

  /* Touch & Hold on Face -> HomeView Zoom-Out Edit Mode */
  {
    GtkGesture *lp = gtk_gesture_long_press_new ();
    gtk_gesture_long_press_set_delay_factor (GTK_GESTURE_LONG_PRESS (lp), 0.90);
    g_signal_connect (lp, "begin", G_CALLBACK (on_stage_lp_begin), dash);
    g_signal_connect (lp, "end", G_CALLBACK (on_stage_lp_end), dash);
    g_signal_connect (lp, "cancel", G_CALLBACK (on_stage_lp_end), dash);
    g_signal_connect (lp, "pressed", G_CALLBACK (on_bento_long_pressed), dash);
    dash->stage_long_press = lp;
    gtk_widget_add_controller (dash->face_stage, GTK_EVENT_CONTROLLER (lp));
  }

  /* Capture tap exits Edit Mode without triggering child tile actions */
  {
    GtkGesture *exit_tap = gtk_gesture_click_new ();
    gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (exit_tap), GTK_PHASE_CAPTURE);
    g_signal_connect (exit_tap, "released", G_CALLBACK (on_stage_capture_click_released), dash);
    gtk_widget_add_controller (dash->face_stage, GTK_EVENT_CONTROLLER (exit_tap));
  }

  /* Double-tap anywhere outside interactive widgets enters StandBy */
  {
    GtkGesture *dbl_tap = gtk_gesture_click_new ();
    g_signal_connect (dbl_tap, "released", G_CALLBACK (on_stage_double_tap_released), dash);
    gtk_widget_add_controller (dash->face_stage, GTK_EVENT_CONTROLLER (dbl_tap));
  }

  /* HomeView Edit Mode top header + bottom customization dock */
  build_edit_mode_overlays (dash);
  gtk_overlay_add_overlay (GTK_OVERLAY (dash->root_overlay), dash->edit_top_bar);
  gtk_overlay_add_overlay (GTK_OVERLAY (dash->root_overlay), dash->edit_bottom_bar);

  /* Auto-fading Face indicator pill */
  dash->face_indicator_pill = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  gtk_widget_add_css_class (dash->face_indicator_pill, "hv-face-indicator-pill");
  gtk_widget_set_can_target (dash->face_indicator_pill, FALSE);
  gtk_widget_set_halign (dash->face_indicator_pill, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (dash->face_indicator_pill, GTK_ALIGN_END);
  gtk_widget_set_margin_bottom (dash->face_indicator_pill, 28);
  gtk_widget_set_opacity (dash->face_indicator_pill, 0.0);

  dots_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 5);
  gtk_widget_set_valign (dots_box, GTK_ALIGN_CENTER);
  for (int i = 0; i < 6; i++) {
    GtkWidget *dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class (dot, "hv-face-dot");
    dash->face_dots[i] = dot;
    gtk_box_append (GTK_BOX (dots_box), dot);
  }
  dash->face_indicator_label = GTK_LABEL (gtk_label_new (""));
  gtk_box_append (GTK_BOX (dash->face_indicator_pill), dots_box);
  gtk_box_append (GTK_BOX (dash->face_indicator_pill), GTK_WIDGET (dash->face_indicator_label));
  gtk_overlay_add_overlay (GTK_OVERLAY (dash->root_overlay), dash->face_indicator_pill);

  /* Sleek Home Grabber Pill at bottom edge */
  dash->grabber_hit = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (dash->grabber_hit, "hv-grabber-hit");
  gtk_widget_set_halign (dash->grabber_hit, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (dash->grabber_hit, GTK_ALIGN_END);
  gtk_widget_set_size_request (dash->grabber_hit, 260, 22);
  indicator = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_size_request (indicator, 136, 5);
  gtk_widget_set_halign (indicator, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (indicator, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (indicator, TRUE);
  gtk_widget_add_css_class (indicator, "hv-home-indicator");
  gtk_box_append (GTK_BOX (dash->grabber_hit), indicator);
  {
    GtkGesture *tap = gtk_gesture_click_new ();
    GtkGesture *grabber_lp = gtk_gesture_long_press_new ();
    gtk_gesture_group (tap, grabber_lp);
    g_signal_connect (tap, "released", G_CALLBACK (on_grabber_tap_released), dash);
    g_signal_connect (grabber_lp, "pressed", G_CALLBACK (on_grabber_long_pressed), dash);
    gtk_widget_add_controller (dash->grabber_hit, GTK_EVENT_CONTROLLER (tap));
    gtk_widget_add_controller (dash->grabber_hit, GTK_EVENT_CONTROLLER (grabber_lp));
  }
  gtk_overlay_add_overlay (GTK_OVERLAY (dash->root_overlay), dash->grabber_hit);

  /* Unified Capture-Phase 4-Way Edge & Horizontal Face Swipe Gesture */
  {
    GtkGesture *drag = gtk_gesture_drag_new ();
    gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (drag), GTK_PHASE_CAPTURE);
    g_signal_connect (drag, "drag-begin", G_CALLBACK (on_capture_drag_begin), dash);
    g_signal_connect (drag, "drag-update", G_CALLBACK (on_capture_drag_update), dash);
    g_signal_connect (drag, "drag-end", G_CALLBACK (on_capture_drag_end), dash);
    gtk_widget_add_controller (dash->root_overlay, GTK_EVENT_CONTROLLER (drag));
  }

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

  ensure_dashboard_monitor (dash);
  ha_layer_dashboard_refresh (dash);
  rebuild_bento_layout (dash);
  schedule_dashboard_sync_timer (dash);
  return dash;
}

void
ha_layer_dashboard_free (HaLayerDashboard *dash)
{
  if (dash == NULL)
    return;

  g_clear_handle_id (&dash->face_indicator_timer_id, g_source_remove);
  g_clear_handle_id (&dash->save_prefs_timer_id, g_source_remove);
  g_clear_handle_id (&dash->reload_timer_id, g_source_remove);
  g_clear_handle_id (&dash->sync_timer_id, g_source_remove);
  if (dash->wallpaper != NULL && dash->wp_listener_id != 0)
    ha_wallpaper_remove_listener (dash->wallpaper, dash->wp_listener_id);
  if (dash->cancellable != NULL)
    g_cancellable_cancel (dash->cancellable);
  if (dash->monitor != NULL) {
    g_signal_handlers_disconnect_by_data (dash->monitor, dash);
    g_file_monitor_cancel (dash->monitor);
  }
  g_clear_object (&dash->monitor);
  g_clear_pointer (&dash->watch_dir, g_free);
  g_clear_pointer (&dash->watch_basename, g_free);
  g_clear_object (&dash->cancellable);
  g_clear_pointer (&dash->model, ha_dashboard_model_free);
  g_free (dash->path);
  g_free (dash->last_voice_summary);
  clear_face_bindings_owned (&dash->bindings);
  clear_face_bindings_owned (&dash->staged_bindings);
  for (int i = 0; i < 6; i++) {
    clear_face_bindings_owned (&dash->cached_bindings[i]);
    g_clear_object (&dash->cached_faces[i]);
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
  if (dash == NULL || dash->face_stage == NULL)
    return;
  HaMotionStage *stage = HA_MOTION_STAGE (dash->face_stage);
  if (ha_motion_stage_get_neighbor (stage) != NULL)
    park_face_bindings (dash, dash->neighbor_layout, &dash->staged_bindings);
  ha_motion_stage_clear_neighbor (stage);
}

void
ha_layer_dashboard_step_face (HaLayerDashboard *dash, int dir)
{
  if (dash == NULL || dash->face_stage == NULL)
    return;
  HaMotionStage *stage = HA_MOTION_STAGE (dash->face_stage);
  if (ha_motion_stage_is_animating (stage))
    return;
  if (ha_motion_stage_get_neighbor (stage) != NULL) {
    park_face_bindings (dash, dash->neighbor_layout, &dash->staged_bindings);
    ha_motion_stage_clear_neighbor (stage);
  }
  int dir_norm = (dir >= 0) ? 1 : -1;
  HaBentoLayout target = (HaBentoLayout) (((int) dash->active_bento_layout + (dir_norm > 0 ? 1 : 5)) % 6);
  GtkWidget *nw = acquire_face_for_layout (dash, target, &dash->staged_bindings);
  dash->neighbor_layout = target;
  ha_motion_stage_animate_to_neighbor (stage, nw, dir_norm);
}

void
ha_layer_dashboard_scroll_to_page (HaLayerDashboard *dash, guint page_index)
{
  if (dash == NULL)
    return;
  if (page_index == 1)
    open_drawer (dash, "devices");
  else if (page_index == 2)
    open_drawer (dash, "media");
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

void
ha_layer_dashboard_set_drawer_callback (HaLayerDashboard          *dashboard,
                                        HaDashboardDrawerCallback  callback,
                                        gpointer                   user_data)
{
  g_return_if_fail (dashboard != NULL);
  dashboard->on_open_drawer = callback;
  dashboard->drawer_user_data = user_data;
}

void
ha_layer_dashboard_set_model_callback (HaLayerDashboard         *dashboard,
                                       HaDashboardModelCallback  callback,
                                       gpointer                  user_data)
{
  g_return_if_fail (dashboard != NULL);
  dashboard->on_model_updated = callback;
  dashboard->model_user_data = user_data;
}

void
ha_layer_dashboard_set_motion_callback (HaLayerDashboard          *dashboard,
                                        HaDashboardMotionCallback  callback,
                                        gpointer                   user_data)
{
  g_return_if_fail (dashboard != NULL);
  dashboard->on_motion_active = callback;
  dashboard->motion_user_data = user_data;
  if (dashboard->face_stage != NULL) {
    ha_motion_stage_set_motion_callback (HA_MOTION_STAGE (dashboard->face_stage),
                                         callback,
                                         user_data);
  }
}

void
ha_layer_dashboard_set_animation_speed (HaLayerDashboard *dashboard, double speed)
{
  g_return_if_fail (dashboard != NULL);
  if (dashboard->face_stage != NULL)
    ha_motion_stage_set_animation_speed (HA_MOTION_STAGE (dashboard->face_stage), speed);
}

JsonObject *
ha_layer_dashboard_get_model_root (HaLayerDashboard *dashboard)
{
  if (dashboard == NULL || dashboard->model == NULL || dashboard->model->root == NULL)
    return NULL;
  if (!JSON_NODE_HOLDS_OBJECT (dashboard->model->root))
    return NULL;
  return json_node_get_object (dashboard->model->root);
}

gboolean
ha_layer_dashboard_is_light_surface (HaLayerDashboard *dash)
{
  gboolean night_glass;

  if (dash == NULL)
    return FALSE;
  night_glass = dash->wallpaper != NULL && ha_wallpaper_get_night_glass (dash->wallpaper);
  if (night_glass)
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
  if (dash->staged_bindings.analog_clock != NULL)
    ha_analog_clock_tick (dash->staged_bindings.analog_clock);

  now = g_date_time_new_now_local ();
  if (now == NULL)
    return;
  min_now = g_date_time_get_hour (now) * 60 + g_date_time_get_minute (now);
  if (min_now != dash->last_clock_min) {
    dash->last_clock_min = min_now;
    if (dash->modular_date_sub != NULL || dash->modular_date_day != NULL || dash->photo_date_label != NULL)
      format_modular_date (dash->modular_date_sub, dash->modular_date_day, dash->photo_date_label);
    format_face_time_widgets (dash);
    if (dash->photo_area != NULL && dash->active_bento_layout == HA_BENTO_LAYOUT_GALLERY)
      gtk_widget_queue_draw (dash->photo_area);
    if (dash->face_stage != NULL)
      ha_motion_stage_invalidate_all (HA_MOTION_STAGE (dash->face_stage));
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

static gboolean
is_valid_metric (const char *s)
{
  if (s == NULL)
    return FALSE;
  g_autofree char *trimmed = g_strdup (s);
  g_strstrip (trimmed);
  if (*trimmed == '\0')
    return FALSE;
  if (g_strcmp0 (trimmed, "--") == 0 ||
      g_strcmp0 (trimmed, "--°") == 0 ||
      g_strcmp0 (trimmed, "--%") == 0 ||
      g_strcmp0 (trimmed, "离线") == 0 ||
      g_ascii_strcasecmp (trimmed, "Offline") == 0 ||
      g_ascii_strcasecmp (trimmed, "unavailable") == 0 ||
      g_ascii_strcasecmp (trimmed, "unknown") == 0)
    return FALSE;
  return TRUE;
}

static void
extract_detail_metrics (const char *detail,
                        char       *hum_out,
                        gsize       hum_sz,
                        char       *sec_out,
                        gsize       sec_sz,
                        gboolean   *has_hum_out,
                        gboolean   *has_sec_out)
{
  char seg1[64] = {0}, seg2[64] = {0};
  const char *segs[2] = { seg1, seg2 };

  g_strlcpy (hum_out, "--%", hum_sz);
  g_strlcpy (sec_out, "", sec_sz);
  *has_hum_out = FALSE;
  *has_sec_out = FALSE;

  if (detail == NULL || *detail == '\0')
    return;

  parse_two_segments (detail, seg1, sizeof (seg1), seg2, sizeof (seg2));
  for (int i = 0; i < 2; i++) {
    const char *s = segs[i];
    if (!is_valid_metric (s))
      continue;
    if (!*has_hum_out &&
        (strchr (s, '%') != NULL ||
         g_str_has_prefix (s, "湿度") ||
         g_str_has_prefix (s, "Humidity"))) {
      strip_metric_prefix (s, hum_out, hum_sz);
      if (is_valid_metric (hum_out))
        *has_hum_out = TRUE;
    } else if (!*has_sec_out) {
      g_strlcpy (sec_out, s, sec_sz);
      g_strstrip (sec_out);
      *has_sec_out = is_valid_metric (sec_out);
    }
  }
}

static void
degree_markup_params_for_layout (HaBentoLayout  layout,
                                 gboolean       is_weather,
                                 int           *pct_out,
                                 int           *rise_out)
{
  switch (layout) {
  case HA_BENTO_LAYOUT_CLASSIC:
    *pct_out = 56;
    *rise_out = 10000;
    break;
  case HA_BENTO_LAYOUT_MODULAR:
  case HA_BENTO_LAYOUT_HOME_FOCUS:
    *pct_out = is_weather ? 58 : 78;
    *rise_out = is_weather ? 8500 : 0;
    break;
  case HA_BENTO_LAYOUT_CLOCK_STUDIO:
    *pct_out = is_weather ? 62 : 86;
    *rise_out = is_weather ? 4200 : 0;
    break;
  case HA_BENTO_LAYOUT_GALLERY:
  case HA_BENTO_LAYOUT_CALENDAR:
  default:
    *pct_out = 78;
    *rise_out = 0;
    break;
  }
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
  gboolean room_has_temp = FALSE;
  gboolean room_has_hum = FALSE;
  const char *room_title_str = zh ? "我的家" : "My Home";
  gboolean weather_has_temp = FALSE;

  if (weather != NULL) {
    const char *wicon = ha_dashboard_string (weather, "icon");
    const char *wcond = ha_dashboard_string (weather, "condition");
    const char *wtemp = ha_dashboard_string (weather, "temperature");
    const char *wdet = ha_dashboard_string (weather, "detail");
    const char *whint = ha_dashboard_string (weather, "hint");
    char hum_val[64] = {0}, aqi_raw[64] = {0};
    gboolean has_hum = FALSE, has_aqi = FALSE;
    const char *icon_final = *wicon ? wicon : "kukui-weather-sunny-symbolic";
    const char *cond_final = (*wcond != '\0') ? wcond : (ha_live ? "--" : (zh ? "离线" : "Offline"));
    const char *temp_final = is_valid_metric (wtemp) ? wtemp : "--°";
    int w_pct = 58, w_rise = 0;

    weather_has_temp = is_valid_metric (wtemp);
    extract_detail_metrics (wdet, hum_val, sizeof (hum_val), aqi_raw, sizeof (aqi_raw), &has_hum, &has_aqi);
    degree_markup_params_for_layout (dash->active_bento_layout, TRUE, &w_pct, &w_rise);

    if (dash->weather_icon != NULL)
      gtk_image_set_from_icon_name (dash->weather_icon, icon_final);
    if (dash->weather_m_cond_icon != NULL)
      gtk_image_set_from_icon_name (dash->weather_m_cond_icon, icon_final);
    if (dash->weather_loc != NULL) {
      gtk_label_set_text (dash->weather_loc,
                          dash->active_bento_layout == HA_BENTO_LAYOUT_CLASSIC
                            ? (zh ? "室外天气" : "Outdoor Weather")
                            : (zh ? "室外天气" : "Weather"));
    }
    if (dash->weather_temp != NULL) {
      g_autofree char *wm = ha_type_format_metric_markup (temp_final, w_pct, w_rise);
      gtk_label_set_markup (dash->weather_temp, wm);
    }
    if (dash->weather_m_cond != NULL) {
      gtk_label_set_text (dash->weather_m_cond, cond_final);
      gtk_widget_set_visible (GTK_WIDGET (dash->weather_m_cond), *cond_final != '\0');
    }
    if (dash->weather_m_hum != NULL) {
      if (has_hum) {
        g_autofree char *hum_disp =
          (dash->active_bento_layout == HA_BENTO_LAYOUT_MODULAR ||
           dash->active_bento_layout == HA_BENTO_LAYOUT_HOME_FOCUS ||
           dash->active_bento_layout == HA_BENTO_LAYOUT_CLASSIC)
            ? g_strdup_printf (zh ? "湿度 %s" : "Hum %s", hum_val)
            : g_strdup (hum_val);
        gtk_label_set_text (dash->weather_m_hum, hum_disp);
        gtk_widget_set_visible (GTK_WIDGET (dash->weather_m_hum), TRUE);
      } else {
        gtk_label_set_text (dash->weather_m_hum, "");
        gtk_widget_set_visible (GTK_WIDGET (dash->weather_m_hum), FALSE);
      }
    }
    if (dash->weather_sep != NULL)
      gtk_widget_set_visible (dash->weather_sep, has_hum);
    if (dash->weather_m_aqi != NULL) {
      if (has_aqi) {
        gtk_label_set_text (dash->weather_m_aqi, aqi_raw);
        gtk_widget_set_visible (GTK_WIDGET (dash->weather_m_aqi), TRUE);
      } else {
        gtk_label_set_text (dash->weather_m_aqi, "");
        gtk_widget_set_visible (GTK_WIDGET (dash->weather_m_aqi), FALSE);
      }
    }
    if (dash->weather_aqi_sep != NULL)
      gtk_widget_set_visible (dash->weather_aqi_sep, has_aqi);
    if (dash->weather_hint != NULL) {
      const char *hint_src = (*whint != '\0') ? whint : (has_aqi && dash->weather_m_aqi == NULL ? aqi_raw : "");
      if (!ha_live && *hint_src == '\0')
        hint_src = zh ? "等待 Home Assistant 同步" : "Waiting for Home Assistant";
      gtk_label_set_text (dash->weather_hint, hint_src);
      gtk_widget_set_visible (GTK_WIDGET (dash->weather_hint), *hint_src != '\0');
    }
  }

  if (room != NULL) {
    const char *rtitle = ha_dashboard_string (room, "title");
    const char *rtemp = ha_dashboard_string (room, "temperature");
    const char *rdet = ha_dashboard_string (room, "detail");
    char hum_val[64] = {0}, target_raw[64] = {0};
    gboolean has_hum = FALSE, has_target = FALSE;
    int h_pct = 78, h_rise = 0;
    g_autofree char *heading = *rtitle
      ? g_strdup_printf ("%s · %s", zh ? "我的家" : "My Home", rtitle)
      : g_strdup (zh ? "我的家" : "My Home");

    extract_detail_metrics (rdet, hum_val, sizeof (hum_val), target_raw, sizeof (target_raw), &has_hum, &has_target);
    room_has_temp = is_valid_metric (rtemp);
    room_has_hum = has_hum;
    if (*rtitle)
      room_title_str = rtitle;
    if (room_has_temp)
      g_strlcpy (room_temp_str, rtemp, sizeof (room_temp_str));
    if (has_hum)
      g_strlcpy (room_hum_str, hum_val, sizeof (room_hum_str));

    degree_markup_params_for_layout (dash->active_bento_layout, FALSE, &h_pct, &h_rise);

    if (dash->home_title != NULL)
      gtk_label_set_text (dash->home_title, heading);
    if (dash->home_room_tag != NULL) {
      const char *tag = *rtitle ? rtitle : (zh ? "室内" : "Indoor");
      gtk_label_set_text (dash->home_room_tag, tag);
      gtk_widget_set_visible (GTK_WIDGET (dash->home_room_tag), room_has_temp || has_hum);
    }
    if (dash->env_sep != NULL)
      gtk_widget_set_visible (dash->env_sep, weather_has_temp || room_has_temp);
    if (dash->home_temp != NULL) {
      const char *temp_final = room_has_temp ? rtemp : "--°";
      g_autofree char *hm = ha_type_format_metric_markup (temp_final, h_pct, h_rise);
      gtk_label_set_markup (dash->home_temp, hm);
    }
    if (dash->home_hum != NULL) {
      if (has_hum) {
        g_autofree char *pm = ha_type_format_metric_markup (hum_val, 74, 0);
        gtk_label_set_markup (dash->home_hum, pm);
        gtk_widget_set_visible (GTK_WIDGET (dash->home_hum), TRUE);
      } else {
        gtk_label_set_text (dash->home_hum, "");
        gtk_widget_set_visible (GTK_WIDGET (dash->home_hum), FALSE);
      }
    }
    if (dash->home_hum_box != NULL)
      gtk_widget_set_visible (dash->home_hum_box, has_hum);
    if (dash->home_target != NULL) {
      if (has_target) {
        g_autofree char *tline = g_str_has_prefix (target_raw, "目标") || g_str_has_prefix (target_raw, "Target")
          ? g_strdup (target_raw)
          : g_strdup_printf (zh ? "目标 %s" : "Target %s", target_raw);
        gtk_label_set_text (dash->home_target, tline);
        gtk_widget_set_visible (GTK_WIDGET (dash->home_target), TRUE);
      } else if (!ha_live && !has_hum) {
        gtk_label_set_text (dash->home_target, zh ? "等待室内传感器" : "Waiting for sensors");
        gtk_widget_set_visible (GTK_WIDGET (dash->home_target), TRUE);
      } else {
        gtk_label_set_text (dash->home_target, "");
        gtk_widget_set_visible (GTK_WIDGET (dash->home_target), FALSE);
      }
    }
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

  for (int i = mini_idx; i < max_minis; i++) {
    if (dash->home_minis[i].wrapper == NULL)
      continue;
    if (dash->home_minis[i].title != NULL)
      gtk_label_set_text (dash->home_minis[i].title, "--");
    if (dash->home_minis[i].value != NULL)
      gtk_label_set_text (dash->home_minis[i].value, ha_live ? (zh ? "未配置" : "Empty") : (zh ? "离线" : "Offline"));
    g_clear_pointer (&dash->home_minis[i].payload, g_free);
    g_clear_pointer (&dash->home_minis[i].card_node, json_node_free);
    gtk_widget_remove_css_class (dash->home_minis[i].wrapper, "active");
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
    char target_buf[32] = {0};
    g_autoptr (GString) sub_txt = g_string_new (room_title_str);

    format_thermostat_numeral (cval, target_buf, sizeof (target_buf));
    if (cactive || !room_has_temp)
      format_thermostat_numeral (*cval ? cval : room_temp_str, num_buf, sizeof (num_buf));
    else
      format_thermostat_numeral (room_temp_str, num_buf, sizeof (num_buf));

    if (!cactive && room_has_temp) {
      g_string_append (sub_txt, zh ? " · 空调已关" : " · AC Off");
      if (is_valid_metric (target_buf))
        g_string_append_printf (sub_txt, zh ? " · 目标 %s" : " · Target %s", target_buf);
    } else if (room_has_temp) {
      g_string_append_printf (sub_txt, zh ? " · 室内 %s" : " · Indoor %s", room_temp_str);
    }
    if (room_has_hum)
      g_string_append_printf (sub_txt, " · %s", room_hum_str);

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

    if (dash->thermo_temp != NULL) {
      g_autofree char *tm = ha_type_format_metric_markup (num_buf, 54, 24000);
      gtk_label_set_markup (dash->thermo_temp, tm);
    }
    if (dash->thermo_title != NULL)
      gtk_label_set_text (dash->thermo_title, *ctitle ? ctitle : (zh ? "卧室空调" : "Thermostat"));
    if (dash->thermo_sub != NULL)
      gtk_label_set_text (dash->thermo_sub, sub_txt->str);
    if (dash->thermo_card != NULL) {
      if (cactive)
        gtk_widget_add_css_class (dash->thermo_card, "active");
      else
        gtk_widget_remove_css_class (dash->thermo_card, "active");
    }
  } else if (dash->thermo_temp != NULL) {
    g_autofree char *tm = ha_type_format_metric_markup (room_temp_str, 54, 24000);
    gtk_label_set_markup (dash->thermo_temp, tm);
    if (dash->thermo_title != NULL)
      gtk_label_set_text (dash->thermo_title, room_title_str);
    if (dash->thermo_sub != NULL) {
      g_autofree char *sub_txt = room_has_hum
        ? g_strdup_printf (zh ? "相对湿度 %s" : "Humidity %s", room_hum_str)
        : g_strdup (ha_live ? (zh ? "室内环境" : "Indoor") : (zh ? "等待同步" : "Waiting"));
      gtk_label_set_text (dash->thermo_sub, sub_txt);
    }
    if (dash->thermo_card != NULL)
      gtk_widget_remove_css_class (dash->thermo_card, "active");
  }

  /* Bind Media mini */
  if (media_card != NULL) {
    const char *m_id = ha_dashboard_string (media_card, "id");
    const char *m_title = ha_dashboard_string (media_card, "title");
    const char *m_val = ha_dashboard_string (media_card, "value");
    const char *m_det = ha_dashboard_string (media_card, "detail");
    JsonArray *m_acts = ha_dashboard_array (media_card, "actions");
    g_autofree char *mini_state_txt = (*m_det != '\0' && *m_val != '\0')
      ? g_strdup_printf ("%s · %s", m_val, m_det)
      : g_strdup (*m_val ? m_val : "--");

    if (dash->media_mini_title != NULL)
      gtk_label_set_text (dash->media_mini_title, *m_title ? m_title : "Media");
    if (dash->media_mini_state != NULL)
      gtk_label_set_text (dash->media_mini_state, mini_state_txt);

    g_clear_pointer (&dash->media_mini_payload, g_free);
    if (m_acts != NULL && json_array_get_length (m_acts) > 0) {
      JsonObject *act = json_array_get_object_element (m_acts, 0);
      const char *aid = ha_dashboard_string (act, "id");
      dash->media_mini_payload = build_action_payload (m_id, aid);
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
  guint64 ino = 0;
  gboolean zh = ha_i18n_language_is_zh ();
  g_autofree char *weather_pill = NULL;
  g_autofree char *room_pill = NULL;

  g_return_if_fail (dash != NULL);

  if (stat (dash->path, &st) == 0) {
    mtime_sec = (gint64) st.st_mtim.tv_sec;
    mtime_nsec = (gint64) st.st_mtim.tv_nsec;
    sz = (gint64) st.st_size;
    ino = (guint64) st.st_ino;
    if (dash->file_seen && dash->available &&
        dash->file_mtime_sec == mtime_sec &&
        dash->file_mtime_nsec == mtime_nsec &&
        dash->file_size == sz &&
        dash->file_ino == ino)
      return;
  }

  dash->file_seen = TRUE;
  dash->file_mtime_sec = mtime_sec;
  dash->file_mtime_nsec = mtime_nsec;
  dash->file_size = sz;
  dash->file_ino = ino;

  if (!g_file_get_contents (dash->path, &contents, NULL, &error) ||
      (parsed = ha_dashboard_model_parse (contents, &error)) == NULL) {
    gboolean prev_avail = dash->available;
    gboolean prev_live = dash->ha_live;
    gboolean had_state = dash->state_seen;

    dash->reload_fail_streak++;
    ha_log_event (G_LOG_LEVEL_WARNING, "ha-dashboard", "dashboard_refresh_failed", NULL,
                  "path=%s streak=%d error=%s",
                  dash->path,
                  dash->reload_fail_streak,
                  error != NULL ? error->message : "parse_failed");
    if (dash->model != NULL && dash->reload_fail_streak < 3)
      return;
    dash->available = FALSE;
    dash->ha_live = FALSE;
    dash->state_seen = TRUE;
    if (!had_state || prev_avail || prev_live) {
      ha_log_event (G_LOG_LEVEL_INFO, "ha-dashboard", "dashboard_state_changed", NULL,
                    "available=%d ha_live=%d reason=refresh_failed",
                    dash->available, dash->ha_live);
    }
    if (dash->home_dot != NULL)
      gtk_widget_remove_css_class (dash->home_dot, "connected");
    if (dash->on_summary != NULL)
      dash->on_summary (FALSE, "", zh ? "HA 离线" : "HA offline", "", dash->user_data);
    schedule_dashboard_sync_timer (dash);
    return;
  }

  gboolean prev_avail = dash->available;
  gboolean prev_live = dash->ha_live;
  gboolean had_state = dash->state_seen;

  dash->reload_fail_streak = 0;
  g_clear_pointer (&dash->model, ha_dashboard_model_free);
  dash->model = parsed;
  dash->available = TRUE;
  dash->model_gen++;
  if (dash->face_stage != NULL)
    ha_motion_stage_invalidate_all (HA_MOTION_STAGE (dash->face_stage));

  root = json_node_get_object (parsed->root);
  weather = ha_dashboard_object (root, "weather");
  room = ha_dashboard_object (root, "room");
  sys = ha_dashboard_object (root, "system");
  gboolean ha_live = ha_dashboard_bool (root, "ha_available");
  dash->ha_live = ha_live;
  dash->state_seen = TRUE;

  if (!had_state || prev_avail != dash->available || prev_live != dash->ha_live) {
    ha_log_event (G_LOG_LEVEL_INFO, "ha-dashboard", "dashboard_state_changed", NULL,
                  "available=%d ha_live=%d gen=%" G_GUINT64_FORMAT,
                  dash->available, dash->ha_live, dash->model_gen);
  } else {
    ha_log_event (G_LOG_LEVEL_DEBUG, "ha-dashboard", "dashboard_refreshed", NULL,
                  "available=%d ha_live=%d size=%" G_GINT64_FORMAT " mtime=%" G_GINT64_FORMAT,
                  dash->available, dash->ha_live, sz, mtime_sec);
  }

  if (weather != NULL && ha_live) {
    const char *wcond = ha_dashboard_string (weather, "condition");
    const char *wtemp = ha_dashboard_string (weather, "temperature");
    gboolean has_cond = is_valid_metric (wcond);
    gboolean has_temp = is_valid_metric (wtemp);
    if (has_cond && has_temp)
      weather_pill = g_strdup_printf ("%s %s", wcond, wtemp);
    else if (has_temp)
      weather_pill = g_strdup (wtemp);
    else if (has_cond)
      weather_pill = g_strdup (wcond);
    else
      weather_pill = g_strdup ("");
  } else {
    weather_pill = g_strdup ("");
  }

  if (room != NULL && ha_live) {
    const char *rtitle = ha_dashboard_string (room, "title");
    const char *rtemp = ha_dashboard_string (room, "temperature");
    if (is_valid_metric (rtemp)) {
      room_pill = (*rtitle != '\0')
        ? g_strdup_printf ("%s %s", rtitle, rtemp)
        : g_strdup (rtemp);
    } else {
      room_pill = g_strdup ("");
    }
  } else {
    room_pill = g_strdup ("");
  }

  update_bento_hero (dash, root);
  {
    int bidx = CLAMP ((int) dash->active_bento_layout, 0, 5);
    dash->cached_model_gen[bidx] = dash->model_gen;
  }
  if (dash->on_model_updated != NULL)
    dash->on_model_updated (root, dash->model_user_data);

  if (dash->on_summary != NULL) {
    const char *sys_summary = sys != NULL ? ha_dashboard_string (sys, "summary") : "";
    dash->on_summary (ha_live, weather_pill, sys_summary, room_pill, dash->user_data);
  }
  schedule_dashboard_sync_timer (dash);
}

void
ha_layer_dashboard_update_diagnostics (HaLayerDashboard *dash, const HaStatusModel *model)
{
  gboolean zh = ha_i18n_language_is_zh ();

  if (dash == NULL || model == NULL)
    return;

  if (model->voice.summary != NULL || model->voice_event_active) {
    const char *clean_voice = NULL;
    if (model->voice_event_active && model->voice_event_phase != NULL) {
      if (g_strcmp0 (model->voice_event_phase, "listening") == 0)
        clean_voice = zh ? "聆听中" : "Listening";
      else if (g_strcmp0 (model->voice_event_phase, "stt") == 0)
        clean_voice = zh ? "识别中" : "Recognizing";
      else if (g_strcmp0 (model->voice_event_phase, "thinking") == 0)
        clean_voice = zh ? "思考中" : "Thinking";
      else if (g_strcmp0 (model->voice_event_phase, "searching") == 0)
        clean_voice = zh ? "搜索中" : "Searching";
      else if (g_strcmp0 (model->voice_event_phase, "executing") == 0)
        clean_voice = zh ? "执行中" : "Executing";
      else if (g_strcmp0 (model->voice_event_phase, "clarifying") == 0)
        clean_voice = zh ? "追问中" : "Clarifying";
      else if (g_strcmp0 (model->voice_event_phase, "confirming") == 0)
        clean_voice = zh ? "待确认" : "Confirming";
      else if (g_strcmp0 (model->voice_event_phase, "speaking") == 0)
        clean_voice = zh ? "播报中" : "Speaking";
      else if (g_strcmp0 (model->voice_event_phase, "paused") == 0)
        clean_voice = zh ? "已暂停" : "Paused";
      else if (g_strcmp0 (model->voice_event_phase, "error") == 0)
        clean_voice = zh ? "异常" : "Error";
    }
    if (clean_voice == NULL && model->voice.summary != NULL) {
      clean_voice =
        (strstr (model->voice.summary, "ASR") != NULL || strstr (model->voice.summary, "待命") != NULL)
          ? (zh ? "待命" : "Ready")
          : model->voice.summary;
    }
    if (clean_voice != NULL && g_strcmp0 (dash->last_voice_summary, clean_voice) != 0) {
      g_free (dash->last_voice_summary);
      dash->last_voice_summary = g_strdup (clean_voice);
      dash->diag_gen++;
      if (dash->voice_mini_state != NULL)
        gtk_label_set_text (dash->voice_mini_state, clean_voice);
      if (dash->face_stage != NULL)
        ha_motion_stage_invalidate_all (HA_MOTION_STAGE (dash->face_stage));
    }
  }
}

void
ha_layer_dashboard_set_edit_mode (HaLayerDashboard *dashboard, gboolean edit_mode)
{
  if (dashboard == NULL)
    return;
  edit_mode = !!edit_mode;
  if (dashboard->edit_mode == edit_mode)
    return;

  dashboard->edit_mode = edit_mode;
  if (dashboard->face_stage != NULL)
    ha_motion_stage_set_edit_mode (HA_MOTION_STAGE (dashboard->face_stage), edit_mode);
  if (dashboard->edit_top_bar != NULL)
    gtk_widget_set_visible (dashboard->edit_top_bar, edit_mode);
  if (dashboard->edit_bottom_bar != NULL)
    gtk_widget_set_visible (dashboard->edit_bottom_bar, edit_mode);
  if (dashboard->grabber_hit != NULL)
    gtk_widget_set_visible (dashboard->grabber_hit, !edit_mode);
  if (edit_mode && dashboard->face_indicator_pill != NULL) {
    g_clear_handle_id (&dashboard->face_indicator_timer_id, g_source_remove);
    gtk_widget_set_opacity (dashboard->face_indicator_pill, 0.0);
  }
  sync_edit_chrome (dashboard);
}

gboolean
ha_layer_dashboard_get_edit_mode (const HaLayerDashboard *dashboard)
{
  return dashboard != NULL && dashboard->edit_mode;
}
