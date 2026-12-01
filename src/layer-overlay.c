#include "layer-overlay.h"

#include "analog-clock.h"
#include "glass-card.h"
#include "glass-icon.h"
#include "ha-agent-client.h"
#include "ha-dashboard-model.h"
#include "ha-i18n.h"
#include "ha-log.h"
#include "ha-spring.h"
#include "ha-type-scale.h"
#include "settings-view.h"

#include <gtk4-layer-shell.h>
#include <math.h>
#include <string.h>

/* GPU-Transformed Vertical Spring Sheet Wrapper */
static double overlay_animation_speed (const HaLayerOverlay *overlay);

static gboolean
step_spring_scaled (HaSpringState *s, double dt, double speed)
{
  double rem = CLAMP (dt, 0.0, 0.1) * CLAMP (speed, 0.25, 2.50);
  gboolean running = TRUE;

  if (rem <= 0.0)
    return ha_spring_step (s, 0.0);
  while (rem > 0.0) {
    double chunk = rem > 0.05 ? 0.05 : rem;
    running = ha_spring_step (s, chunk);
    rem -= chunk;
    if (!running)
      break;
  }
  return running;
}

static gboolean
step_presence_veil_scaled (HaPresenceVeilState *s, double dt, double speed)
{
  double rem = CLAMP (dt, 0.0, 0.1) * CLAMP (speed, 0.25, 2.50);
  gboolean running = TRUE;

  if (rem <= 0.0)
    return ha_presence_veil_step (s, 0.0);
  while (rem > 0.0) {
    double chunk = rem > 0.05 ? 0.05 : rem;
    running = ha_presence_veil_step (s, chunk);
    rem -= chunk;
    if (!running)
      break;
  }
  return running;
}

#define HA_TYPE_OVERLAY_SHEET (ha_overlay_sheet_get_type ())
G_DECLARE_FINAL_TYPE (HaOverlaySheet, ha_overlay_sheet, HA, OVERLAY_SHEET, GtkWidget)

struct _HaOverlaySheet {
  GtkWidget parent_instance;
  GtkWidget *child;
  double offset_y;
  HaSpringState spring;
  guint tick_id;
  gint64 last_tick_us;
  gboolean dismissing;
  HaLayerOverlay *owner;
};

G_DEFINE_TYPE (HaOverlaySheet, ha_overlay_sheet, GTK_TYPE_WIDGET)

static void
overlay_sheet_stop (HaOverlaySheet *self)
{
  if (self->tick_id != 0) {
    gtk_widget_remove_tick_callback (GTK_WIDGET (self), self->tick_id);
    self->tick_id = 0;
  }
  self->last_tick_us = 0;
}

static gboolean
on_overlay_sheet_tick (GtkWidget *widget, GdkFrameClock *clock, gpointer user_data)
{
  HaOverlaySheet *self = HA_OVERLAY_SHEET (user_data);
  gint64 now_us = gdk_frame_clock_get_frame_time (clock);
  double dt;
  gboolean running;
  gboolean dismiss;

  (void) widget;
  if (now_us <= 0)
    now_us = g_get_monotonic_time ();

  dt = (self->last_tick_us > 0)
    ? (double) (now_us - self->last_tick_us) / (double) G_USEC_PER_SEC
    : (1.0 / 60.0);
  self->last_tick_us = now_us;

  running = step_spring_scaled (&self->spring, dt, overlay_animation_speed (self->owner));
  self->offset_y = self->spring.value;
  gtk_widget_queue_draw (GTK_WIDGET (self));

  if (running)
    return G_SOURCE_CONTINUE;

  self->tick_id = 0;
  self->last_tick_us = 0;
  dismiss = self->dismissing;
  self->dismissing = FALSE;
  if (dismiss && self->owner != NULL)
    ha_layer_overlay_hide (self->owner);
  return G_SOURCE_REMOVE;
}

static void
overlay_sheet_start (HaOverlaySheet *self, double target, double velocity, gboolean dismissing)
{
  overlay_sheet_stop (self);
  ha_spring_init (&self->spring, self->offset_y, HA_SPRING_SHEET);
  self->spring.velocity = CLAMP (velocity, -5000.0, 5000.0);
  self->dismissing = dismissing;
  ha_spring_set_target (&self->spring, target);

  if (!self->spring.active) {
    self->offset_y = target;
    gtk_widget_queue_draw (GTK_WIDGET (self));
    self->dismissing = FALSE;
    if (dismissing && self->owner != NULL)
      ha_layer_overlay_hide (self->owner);
    return;
  }
  self->tick_id = gtk_widget_add_tick_callback (GTK_WIDGET (self), on_overlay_sheet_tick, self, NULL);
}

static void
ha_overlay_sheet_measure (GtkWidget      *widget,
                          GtkOrientation  orientation,
                          int             for_size,
                          int            *minimum,
                          int            *natural,
                          int            *minimum_baseline,
                          int            *natural_baseline)
{
  HaOverlaySheet *self = HA_OVERLAY_SHEET (widget);
  int min_s = 0, nat_s = 0;

  if (self->child != NULL && gtk_widget_should_layout (self->child))
    gtk_widget_measure (self->child, orientation, for_size, &min_s, &nat_s, NULL, NULL);

  if (minimum != NULL)
    *minimum = min_s;
  if (natural != NULL)
    *natural = nat_s;
  if (minimum_baseline != NULL)
    *minimum_baseline = -1;
  if (natural_baseline != NULL)
    *natural_baseline = -1;
}

static void
ha_overlay_sheet_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  HaOverlaySheet *self = HA_OVERLAY_SHEET (widget);
  GtkAllocation alloc = { 0, 0, width, height };
  (void) baseline;
  if (self->child != NULL)
    gtk_widget_size_allocate (self->child, &alloc, -1);
}

static void
ha_overlay_sheet_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  HaOverlaySheet *self = HA_OVERLAY_SHEET (widget);
  int w = gtk_widget_get_width (widget);
  int h = gtk_widget_get_height (widget);
  double p;
  GskTransform *tf;

  if (self->child == NULL || w < 2 || h < 2)
    return;

  p = CLAMP (fabs (self->offset_y) / 480.0, 0.0, 1.0);
  gtk_snapshot_save (snapshot);
  tf = gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (0.0f, (float) self->offset_y));
  if (p > 0.002) {
    float sc = (float) (1.0 - 0.024 * p);
    tf = gsk_transform_translate (tf, &GRAPHENE_POINT_INIT ((float) (w * 0.5), (float) (h * 0.5)));
    tf = gsk_transform_scale (tf, sc, sc);
    tf = gsk_transform_translate (tf, &GRAPHENE_POINT_INIT ((float) (-w * 0.5), (float) (-h * 0.5)));
  }
  gtk_snapshot_transform (snapshot, tf);
  gsk_transform_unref (tf);

  gtk_widget_snapshot_child (widget, self->child, snapshot);
  gtk_snapshot_restore (snapshot);
}

static void
ha_overlay_sheet_dispose (GObject *obj)
{
  HaOverlaySheet *self = HA_OVERLAY_SHEET (obj);
  overlay_sheet_stop (self);
  g_clear_pointer (&self->child, gtk_widget_unparent);
  G_OBJECT_CLASS (ha_overlay_sheet_parent_class)->dispose (obj);
}

static void
ha_overlay_sheet_class_init (HaOverlaySheetClass *klass)
{
  GObjectClass *obj_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  obj_class->dispose = ha_overlay_sheet_dispose;
  widget_class->measure = ha_overlay_sheet_measure;
  widget_class->size_allocate = ha_overlay_sheet_size_allocate;
  widget_class->snapshot = ha_overlay_sheet_snapshot;
}

static void
ha_overlay_sheet_init (HaOverlaySheet *self)
{
  (void) self;
}

/* GPU-Transformed Metro Turnstile & Horizontal Phase Slide Stage */
enum {
  METRO_ANIM_NONE = 0,
  METRO_ANIM_ENTER_TURNSTILE = 1,
  METRO_ANIM_EXIT_TURNSTILE = 2,
  METRO_ANIM_CONTENT_SLIDE = 3,
};

#define HA_TYPE_METRO_VOICE_STAGE (ha_metro_voice_stage_get_type ())
G_DECLARE_FINAL_TYPE (HaMetroVoiceStage, ha_metro_voice_stage, HA, METRO_VOICE_STAGE, GtkWidget)

struct _HaMetroVoiceStage {
  GtkWidget parent_instance;
  GtkWidget *child;
  HaLayerOverlay *owner;
  guint tick_id;
  gint64 anim_start_us;
  double anim_elapsed_us;
  gint64 last_tick_us;
  double last_paint_ms;
  int anim_kind;
  double progress;
  gboolean dismissing;
  gboolean motion_reported;
  HaVeilPerfRing perf;
  GdkTexture *content_cache;
  graphene_rect_t content_bounds;
  int cache_w;
  int cache_h;
};

G_DEFINE_TYPE (HaMetroVoiceStage, ha_metro_voice_stage, GTK_TYPE_WIDGET)

static const char *veil_detect_renderer_name (GtkWidget *widget);
static void metro_voice_stage_report_motion (HaMetroVoiceStage *self, gboolean active);

static const char *
metro_anim_kind_name (int kind)
{
  switch (kind) {
  case METRO_ANIM_ENTER_TURNSTILE:
    return "enter_turnstile";
  case METRO_ANIM_EXIT_TURNSTILE:
    return "exit_turnstile";
  case METRO_ANIM_CONTENT_SLIDE:
    return "content_slide";
  default:
    return "none";
  }
}

static void
metro_voice_stage_ensure_content_cache (HaMetroVoiceStage *self)
{
  GtkNative *native;
  GskRenderer *renderer;
  GtkSnapshot *snap;
  g_autoptr (GskRenderNode) node = NULL;
  graphene_rect_t bounds;

  if (self == NULL || self->content_cache != NULL || self->child == NULL ||
      !gtk_widget_get_mapped (GTK_WIDGET (self)) ||
      !gtk_widget_get_child_visible (self->child) ||
      gtk_widget_get_width (self->child) < 2 ||
      gtk_widget_get_height (self->child) < 2)
    return;

  native = gtk_widget_get_native (GTK_WIDGET (self));
  renderer = native != NULL ? gtk_native_get_renderer (native) : NULL;
  if (renderer == NULL || !gsk_renderer_is_realized (renderer))
    return;

  snap = gtk_snapshot_new ();
  gtk_widget_snapshot_child (GTK_WIDGET (self), self->child, snap);
  node = gtk_snapshot_free_to_node (snap);
  if (node == NULL)
    return;

  gsk_render_node_get_bounds (node, &bounds);
  if (bounds.size.width < 2.0f || bounds.size.height < 2.0f)
    return;

  bounds.origin.x -= 2.0f;
  bounds.origin.y -= 2.0f;
  bounds.size.width += 4.0f;
  bounds.size.height += 4.0f;
  self->content_cache = gsk_renderer_render_texture (renderer, node, &bounds);
  self->content_bounds = bounds;
  self->cache_w = gtk_widget_get_width (GTK_WIDGET (self));
  self->cache_h = gtk_widget_get_height (GTK_WIDGET (self));
}

static void
metro_voice_stage_flush_perf (HaMetroVoiceStage *self, int completed_kind)
{
  const char *renderer;
  const char *override_perf;
  g_autofree char *default_perf = NULL;
  double fps = 0.0, p50 = 0.0, p95 = 0.0, p99 = 0.0, max_ms = 0.0, paint_avg = 0.0;
  guint64 total = 0, jank = 0;

  if (self == NULL || self->perf.total_frames == 0)
    return;

  renderer = veil_detect_renderer_name (GTK_WIDGET (self));
  override_perf = g_getenv ("HA_SHELL_VOICE_PERF_FILE");
  if (override_perf == NULL || *override_perf == '\0') {
    default_perf = g_build_filename (g_get_user_runtime_dir (), "ha-shell-voice-anim-perf.json", NULL);
    override_perf = default_perf;
  }

  ha_veil_perf_ring_write_json (&self->perf, renderer, override_perf);
  ha_veil_perf_ring_stats (&self->perf, &fps, &p50, &p95, &p99, &max_ms, &paint_avg, &total, &jank);
  ha_log_event (G_LOG_LEVEL_INFO, "ha-overlay", "metro_voice_anim_perf", NULL,
                "kind=%s renderer=%s fps=%.1f p50_ms=%.2f p95_ms=%.2f max_ms=%.2f paint_ms=%.2f frames=%llu jank=%llu dur_ms=%.1f",
                metro_anim_kind_name (completed_kind),
                renderer,
                fps, p50, p95, max_ms, paint_avg,
                (unsigned long long) total,
                (unsigned long long) jank,
                self->perf.last_duration_ms);
}

static void
metro_voice_stage_stop (HaMetroVoiceStage *self, gboolean flush_perf)
{
  int completed_kind;

  if (self == NULL)
    return;
  completed_kind = self->anim_kind;
  if (self->tick_id != 0) {
    gtk_widget_remove_tick_callback (GTK_WIDGET (self), self->tick_id);
    self->tick_id = 0;
  }
  g_clear_object (&self->content_cache);
  if (flush_perf)
    metro_voice_stage_flush_perf (self, completed_kind);
  metro_voice_stage_report_motion (self, FALSE);
  self->anim_start_us = 0;
  self->anim_elapsed_us = 0.0;
  self->last_tick_us = 0;
  self->last_paint_ms = 0.0;
  self->anim_kind = METRO_ANIM_NONE;
  self->progress = 1.0;
  self->dismissing = FALSE;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static gboolean
on_metro_voice_stage_tick (GtkWidget *widget, GdkFrameClock *clock, gpointer user_data)
{
  HaMetroVoiceStage *self = HA_METRO_VOICE_STAGE (user_data);
  gint64 now_us = gdk_frame_clock_get_frame_time (clock);
  double interval_ms = 0.0;
  double dur_us;
  double u;
  int completed_kind;
  gboolean dismiss;

  (void) widget;
  if (now_us <= 0)
    now_us = g_get_monotonic_time ();
  if (self->anim_start_us == 0)
    self->anim_start_us = now_us;

  if (self->last_tick_us > 0) {
    interval_ms = (double) (now_us - self->last_tick_us) / 1000.0;
    if (interval_ms > 0.0)
      self->anim_elapsed_us += MIN (interval_ms, 100.0) * 1000.0 * overlay_animation_speed (self->owner);
  }
  self->last_tick_us = now_us;

  if (self->anim_kind == METRO_ANIM_ENTER_TURNSTILE)
    dur_us = 680000.0;
  else if (self->anim_kind == METRO_ANIM_EXIT_TURNSTILE)
    dur_us = 420000.0;
  else
    dur_us = 460000.0;

  u = CLAMP (self->anim_elapsed_us / dur_us, 0.0, 1.0);
  self->progress = u;

  if (interval_ms > 0.0) {
    double dur_ms = (u >= 1.0)
      ? (double) (now_us - self->anim_start_us) / 1000.0
      : -1.0;
    ha_veil_perf_ring_record (&self->perf, interval_ms, self->last_paint_ms, dur_ms);
  }

  gtk_widget_queue_draw (GTK_WIDGET (self));

  if (u < 1.0)
    return G_SOURCE_CONTINUE;

  completed_kind = self->anim_kind;
  dismiss = self->dismissing;
  self->tick_id = 0;
  self->anim_start_us = 0;
  self->anim_elapsed_us = 0.0;
  self->last_tick_us = 0;
  self->anim_kind = METRO_ANIM_NONE;
  self->progress = 1.0;
  self->dismissing = FALSE;
  g_clear_object (&self->content_cache);
  metro_voice_stage_flush_perf (self, completed_kind);
  metro_voice_stage_report_motion (self, FALSE);

  if (dismiss && self->owner != NULL)
    ha_layer_overlay_hide (self->owner);
  return G_SOURCE_REMOVE;
}

static void
metro_voice_stage_start (HaMetroVoiceStage *self, int kind, gboolean reduced_motion)
{
  if (self == NULL)
    return;
  metro_voice_stage_stop (self, FALSE);
  ha_veil_perf_ring_reset (&self->perf);
  self->last_tick_us = 0;
  self->last_paint_ms = 0.0;

  if (reduced_motion) {
    self->anim_kind = METRO_ANIM_NONE;
    self->progress = 1.0;
    gtk_widget_queue_draw (GTK_WIDGET (self));
    if (kind == METRO_ANIM_EXIT_TURNSTILE && self->owner != NULL)
      ha_layer_overlay_hide (self->owner);
    return;
  }

  self->anim_kind = kind;
  self->progress = 0.0;
  self->anim_start_us = 0;
  self->anim_elapsed_us = 0.0;
  self->dismissing = (kind == METRO_ANIM_EXIT_TURNSTILE);
  metro_voice_stage_report_motion (self, TRUE);
  gtk_widget_queue_draw (GTK_WIDGET (self));
  self->tick_id = gtk_widget_add_tick_callback (GTK_WIDGET (self),
                                                on_metro_voice_stage_tick,
                                                self, NULL);
}

static void
ha_metro_voice_stage_measure (GtkWidget      *widget,
                              GtkOrientation  orientation,
                              int             for_size,
                              int            *minimum,
                              int            *natural,
                              int            *minimum_baseline,
                              int            *natural_baseline)
{
  HaMetroVoiceStage *self = HA_METRO_VOICE_STAGE (widget);
  int min_s = 0, nat_s = 0;

  if (self->child != NULL && gtk_widget_should_layout (self->child))
    gtk_widget_measure (self->child, orientation, for_size, &min_s, &nat_s, NULL, NULL);

  if (minimum != NULL)
    *minimum = min_s;
  if (natural != NULL)
    *natural = nat_s;
  if (minimum_baseline != NULL)
    *minimum_baseline = -1;
  if (natural_baseline != NULL)
    *natural_baseline = -1;
}

static void
ha_metro_voice_stage_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  HaMetroVoiceStage *self = HA_METRO_VOICE_STAGE (widget);
  GtkAllocation alloc = { 0, 0, width, height };
  (void) baseline;
  if (width != self->cache_w || height != self->cache_h)
    g_clear_object (&self->content_cache);
  if (self->child != NULL)
    gtk_widget_size_allocate (self->child, &alloc, -1);
}

static void
ha_metro_voice_stage_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  HaMetroVoiceStage *self = HA_METRO_VOICE_STAGE (widget);
  int w = gtk_widget_get_width (widget);
  int h = gtk_widget_get_height (widget);
  gint64 t0;

  if (self->child == NULL || w < 2 || h < 2)
    return;

  if (self->anim_kind == METRO_ANIM_NONE) {
    gtk_widget_snapshot_child (widget, self->child, snapshot);
    return;
  }

  t0 = g_get_monotonic_time ();
  if (self->content_cache == NULL)
    metro_voice_stage_ensure_content_cache (self);

  gtk_snapshot_save (snapshot);

  if (self->anim_kind == METRO_ANIM_ENTER_TURNSTILE) {
    double ease = 1.0 - pow (1.0 - self->progress, 2.8);
    float deg = (float) (-72.0 * (1.0 - ease));
    float dx = (float) (68.0 * (1.0 - ease));
    float alpha = (float) CLAMP (0.08 + 0.92 * MIN (1.0, self->progress / 0.45), 0.0, 1.0);
    GskTransform *tf = gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (0.0f, (float) (h * 0.5)));
    tf = gsk_transform_perspective (tf, 1100.0f);
    tf = gsk_transform_rotate_3d (tf, deg, graphene_vec3_y_axis ());
    tf = gsk_transform_translate (tf, &GRAPHENE_POINT_INIT (dx, (float) (-h * 0.5)));
    gtk_snapshot_transform (snapshot, tf);
    gsk_transform_unref (tf);
    gtk_snapshot_push_opacity (snapshot, alpha);
    if (self->content_cache != NULL)
      gtk_snapshot_append_texture (snapshot, self->content_cache, &self->content_bounds);
    else
      gtk_widget_snapshot_child (widget, self->child, snapshot);
    gtk_snapshot_pop (snapshot);
  } else if (self->anim_kind == METRO_ANIM_EXIT_TURNSTILE) {
    double ease = pow (self->progress, 2.2);
    float deg = (float) (62.0 * ease);
    float dx = (float) (-48.0 * ease);
    float alpha = (float) CLAMP (1.0 - ease, 0.0, 1.0);
    GskTransform *tf = gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (0.0f, (float) (h * 0.5)));
    tf = gsk_transform_perspective (tf, 1100.0f);
    tf = gsk_transform_rotate_3d (tf, deg, graphene_vec3_y_axis ());
    tf = gsk_transform_translate (tf, &GRAPHENE_POINT_INIT (dx, (float) (-h * 0.5)));
    gtk_snapshot_transform (snapshot, tf);
    gsk_transform_unref (tf);
    gtk_snapshot_push_opacity (snapshot, alpha);
    if (self->content_cache != NULL)
      gtk_snapshot_append_texture (snapshot, self->content_cache, &self->content_bounds);
    else
      gtk_widget_snapshot_child (widget, self->child, snapshot);
    gtk_snapshot_pop (snapshot);
  } else {
    double ease = 1.0 - pow (1.0 - self->progress, 2.8);
    float dx = (float) (72.0 * (1.0 - ease));
    float alpha = (float) CLAMP (0.50 + 0.50 * ease, 0.0, 1.0);
    GskTransform *tf = gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (dx, 0.0f));
    gtk_snapshot_transform (snapshot, tf);
    gsk_transform_unref (tf);
    gtk_snapshot_push_opacity (snapshot, alpha);
    if (self->content_cache != NULL)
      gtk_snapshot_append_texture (snapshot, self->content_cache, &self->content_bounds);
    else
      gtk_widget_snapshot_child (widget, self->child, snapshot);
    gtk_snapshot_pop (snapshot);
  }

  gtk_snapshot_restore (snapshot);
  self->last_paint_ms = (double) (g_get_monotonic_time () - t0) / 1000.0;
}

static void
ha_metro_voice_stage_dispose (GObject *obj)
{
  HaMetroVoiceStage *self = HA_METRO_VOICE_STAGE (obj);
  metro_voice_stage_stop (self, FALSE);
  g_clear_object (&self->content_cache);
  g_clear_pointer (&self->child, gtk_widget_unparent);
  G_OBJECT_CLASS (ha_metro_voice_stage_parent_class)->dispose (obj);
}

static void
ha_metro_voice_stage_class_init (HaMetroVoiceStageClass *klass)
{
  GObjectClass *obj_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  obj_class->dispose = ha_metro_voice_stage_dispose;
  widget_class->measure = ha_metro_voice_stage_measure;
  widget_class->size_allocate = ha_metro_voice_stage_size_allocate;
  widget_class->snapshot = ha_metro_voice_stage_snapshot;
}

static void
ha_metro_voice_stage_init (HaMetroVoiceStage *self)
{
  self->progress = 1.0;
  ha_veil_perf_ring_reset (&self->perf);
}

/* GPU-Native Spatial StandBy Veil & Ambient Recognition Wrapper */
#define HA_TYPE_STANDBY_VEIL (ha_standby_veil_get_type ())
G_DECLARE_FINAL_TYPE (HaStandbyVeil, ha_standby_veil, HA, STANDBY_VEIL, GtkWidget)

struct _HaStandbyVeil {
  GtkWidget parent_instance;
  GtkWidget *child;
  HaLayerOverlay *owner;
  HaPresenceVeilState state;
  HaPresenceZone zone;
  guint tick_id;
  gint64 last_tick_us;
  gint64 anim_start_us;
  gboolean dismissing;
  gboolean motion_reported;
  HaVeilPerfRing perf;
  GdkTexture *bg_cache;
  GdkTexture *content_cache;
  GdkTexture *halo_cache;
  graphene_rect_t content_bounds;
  guint64 cache_gen;
  int cache_w;
  int cache_h;
  HaStandbyStyle cache_style;
  gboolean cache_bedside;
  gboolean halo_cache_bedside;
};

G_DEFINE_TYPE (HaStandbyVeil, ha_standby_veil, GTK_TYPE_WIDGET)

static void standby_veil_stop (HaStandbyVeil *self, gboolean flush_perf);
static void standby_veil_kick (HaStandbyVeil *self);

static GdkTexture *
cairo_surface_to_texture (cairo_surface_t *dst)
{
  int w = cairo_image_surface_get_width (dst);
  int h = cairo_image_surface_get_height (dst);
  int stride = cairo_image_surface_get_stride (dst);
  const unsigned char *data = cairo_image_surface_get_data (dst);
  g_autoptr (GBytes) bytes = g_bytes_new (data, (gsize) stride * (gsize) h);
  GdkTexture *tex = gdk_memory_texture_new (w,
                                            h,
                                            GDK_MEMORY_B8G8R8A8_PREMULTIPLIED,
                                            bytes,
                                            (gsize) stride);
  cairo_surface_destroy (dst);
  return tex;
}

static GdkTexture *
bake_standby_bg_texture (HaWallpaper    *wp,
                         int             w,
                         int             h,
                         HaStandbyStyle  style,
                         gboolean        bedside)
{
  cairo_surface_t *dst;
  cairo_t *cr;
  int bw = w;
  int bh = h;

  if (wp == NULL) {
    bw = 8;
    bh = 8;
  } else if (style != HA_STANDBY_STYLE_PHOTO_FRAME) {
    cairo_surface_t *deep = ha_wallpaper_get_deep_glass_surface (wp);
    if (deep != NULL) {
      bw = MAX (8, cairo_image_surface_get_width (deep));
      bh = MAX (8, cairo_image_surface_get_height (deep));
    } else {
      bw = 64;
      bh = 40;
    }
  }

  dst = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, bw, bh);
  cr = cairo_create (dst);

  if (wp == NULL) {
    cairo_set_source_rgba (cr, 0.02, 0.04, 0.08, 0.68);
    cairo_paint (cr);
  } else if (style == HA_STANDBY_STYLE_PHOTO_FRAME) {
    cairo_surface_t *base = ha_wallpaper_get_base_surface (wp);
    if (base != NULL) {
      int sw = cairo_image_surface_get_width (base);
      int sh = cairo_image_surface_get_height (base);
      cairo_save (cr);
      cairo_scale (cr, (double) bw / (double) sw, (double) bh / (double) sh);
      cairo_set_source_surface (cr, base, 0, 0);
      cairo_pattern_set_filter (cairo_get_source (cr), CAIRO_FILTER_BILINEAR);
      cairo_paint (cr);
      cairo_restore (cr);
    } else {
      cairo_set_source_rgba (cr, 0.04, 0.06, 0.10, 1.0);
      cairo_paint (cr);
    }

    if (bedside) {
      cairo_set_source_rgba (cr, 0.01, 0.008, 0.008, 0.94);
      cairo_paint (cr);
    } else {
      cairo_pattern_t *scrim;
      ha_cairo_paint_progressive_blur (cr, wp, 0.0, 0.0, (double) bw, (double) bh,
                                       bh * 0.42, (double) bh, 1.0);
      scrim = cairo_pattern_create_linear (0.0, bh * 0.35, 0.0, (double) bh);
      cairo_pattern_add_color_stop_rgba (scrim, 0.0, 0.02, 0.04, 0.08, 0.0);
      cairo_pattern_add_color_stop_rgba (scrim, 1.0, 0.02, 0.04, 0.08, 0.42);
      cairo_set_source (cr, scrim);
      cairo_paint (cr);
      cairo_pattern_destroy (scrim);
    }
  } else {
    cairo_surface_t *deep = ha_wallpaper_get_deep_glass_surface (wp);
    if (deep != NULL) {
      int sw = cairo_image_surface_get_width (deep);
      int sh = cairo_image_surface_get_height (deep);
      if (sw != bw || sh != bh) {
        cairo_save (cr);
        cairo_scale (cr, (double) bw / (double) sw, (double) bh / (double) sh);
        cairo_set_source_surface (cr, deep, 0, 0);
        cairo_pattern_set_filter (cairo_get_source (cr), CAIRO_FILTER_BILINEAR);
        cairo_paint (cr);
        cairo_restore (cr);
      } else {
        cairo_set_source_surface (cr, deep, 0, 0);
        cairo_paint (cr);
      }
    }
    if (bedside)
      cairo_set_source_rgba (cr, 0.01, 0.008, 0.008, 0.94);
    else
      cairo_set_source_rgba (cr, 0.02, 0.04, 0.08, 0.68);
    cairo_paint (cr);
  }

  cairo_destroy (cr);
  cairo_surface_flush (dst);
  return cairo_surface_to_texture (dst);
}

static GdkTexture *
bake_standby_halo_texture (gboolean bedside)
{
  const int w = 160;
  const int h = 100;
  cairo_surface_t *dst = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, w, h);
  cairo_t *cr = cairo_create (dst);
  cairo_pattern_t *pat;
  cairo_matrix_t m;

  cairo_set_operator (cr, CAIRO_OPERATOR_CLEAR);
  cairo_paint (cr);
  cairo_set_operator (cr, CAIRO_OPERATOR_OVER);

  pat = cairo_pattern_create_radial (0.0, 0.0, 0.0, 0.0, 0.0, 1.0);
  if (bedside)
    cairo_pattern_add_color_stop_rgba (pat, 0.0, 0.85, 0.36, 0.26, 0.65);
  else
    cairo_pattern_add_color_stop_rgba (pat, 0.0, 0.42, 0.86, 0.66, 1.0);
  cairo_pattern_add_color_stop_rgba (pat, 1.0, 0.0, 0.0, 0.0, 0.0);

  cairo_matrix_init_scale (&m, 1.0 / 54.4, 1.0 / 38.4);
  cairo_matrix_translate (&m, -80.0, -14.0);
  cairo_pattern_set_matrix (pat, &m);
  cairo_set_source (cr, pat);
  cairo_paint (cr);
  cairo_pattern_destroy (pat);

  cairo_destroy (cr);
  cairo_surface_flush (dst);
  return cairo_surface_to_texture (dst);
}

static void
standby_veil_ensure_content_cache (HaStandbyVeil *self)
{
  GtkNative *native;
  GskRenderer *renderer;
  GtkSnapshot *snap;
  g_autoptr (GskRenderNode) node = NULL;
  graphene_rect_t bounds;

  if (self->content_cache != NULL || self->child == NULL ||
      !gtk_widget_get_mapped (GTK_WIDGET (self)) ||
      !gtk_widget_get_child_visible (self->child) ||
      gtk_widget_get_width (self->child) < 2 ||
      gtk_widget_get_height (self->child) < 2)
    return;

  native = gtk_widget_get_native (GTK_WIDGET (self));
  renderer = native != NULL ? gtk_native_get_renderer (native) : NULL;
  if (renderer == NULL || !gsk_renderer_is_realized (renderer))
    return;

  snap = gtk_snapshot_new ();
  gtk_widget_snapshot_child (GTK_WIDGET (self), self->child, snap);
  node = gtk_snapshot_free_to_node (snap);
  if (node == NULL)
    return;

  gsk_render_node_get_bounds (node, &bounds);
  if (bounds.size.width < 2.0f || bounds.size.height < 2.0f)
    return;

  bounds.origin.x -= 2.0f;
  bounds.origin.y -= 2.0f;
  bounds.size.width += 4.0f;
  bounds.size.height += 4.0f;
  self->content_cache = gsk_renderer_render_texture (renderer, node, &bounds);
  self->content_bounds = bounds;
}

static void
ha_standby_veil_measure (GtkWidget      *widget,
                         GtkOrientation  orientation,
                         int             for_size,
                         int            *minimum,
                         int            *natural,
                         int            *minimum_baseline,
                         int            *natural_baseline)
{
  HaStandbyVeil *self = HA_STANDBY_VEIL (widget);
  int min_s = 0, nat_s = 0;

  if (self->child != NULL && gtk_widget_should_layout (self->child))
    gtk_widget_measure (self->child, orientation, for_size, &min_s, &nat_s, NULL, NULL);

  if (minimum != NULL)
    *minimum = min_s;
  if (natural != NULL)
    *natural = nat_s;
  if (minimum_baseline != NULL)
    *minimum_baseline = -1;
  if (natural_baseline != NULL)
    *natural_baseline = -1;
}

static void
ha_standby_veil_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  HaStandbyVeil *self = HA_STANDBY_VEIL (widget);
  GtkAllocation alloc = { 0, 0, width, height };
  (void) baseline;
  if (self->child != NULL)
    gtk_widget_size_allocate (self->child, &alloc, -1);
}

static void
ha_standby_veil_dispose (GObject *obj)
{
  HaStandbyVeil *self = HA_STANDBY_VEIL (obj);
  standby_veil_stop (self, FALSE);
  g_clear_object (&self->bg_cache);
  g_clear_object (&self->content_cache);
  g_clear_object (&self->halo_cache);
  g_clear_pointer (&self->child, gtk_widget_unparent);
  G_OBJECT_CLASS (ha_standby_veil_parent_class)->dispose (obj);
}

static void ha_standby_veil_snapshot (GtkWidget *widget, GtkSnapshot *snapshot);

static void
ha_standby_veil_class_init (HaStandbyVeilClass *klass)
{
  GObjectClass *obj_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  obj_class->dispose = ha_standby_veil_dispose;
  widget_class->measure = ha_standby_veil_measure;
  widget_class->size_allocate = ha_standby_veil_size_allocate;
  widget_class->snapshot = ha_standby_veil_snapshot;
}

static void
ha_standby_veil_init (HaStandbyVeil *self)
{
  ha_presence_veil_init (&self->state, 1.0, FALSE);
  self->zone = HA_PRESENCE_ZONE_UNKNOWN;
  ha_veil_perf_ring_reset (&self->perf);
}

struct _HaLayerOverlay {
  GtkWindow *window;
  GtkWidget *backdrop;
  GtkWidget *center_box;
  GtkWidget *sheet_holder;
  GtkWidget *sheet_box;
  GtkStack *mode_stack;
  GtkStack *sheet_stack;

  /* CupBoard Control Center status strip + dismiss drag */
  GtkLabel *cc_clock_label;
  GtkLabel *cc_date_label;
  GtkWidget *cc_ha_dot;
  GtkImage *cc_wifi_icon;
  GtkImage *cc_batt_icon;
  GtkLabel *cc_batt_label;
  HaVelocityTracker cc_drag_vel;

  /* Unified BreadBoard Home Drawer */
  GtkStack *drawer_stack;
  GtkWidget *drawer_tab_btns[4];
  char *drawer_tab_name;
  GtkWidget *drawer_rooms_nav;
  GtkFlowBox *drawer_devices_grid;
  GtkWidget *drawer_devices_empty;
  char *drawer_room_id;
  char *drawer_room_sig;
  JsonObject *drawer_root;
  GtkWidget *drawer_env_strip;
  GtkImage *drawer_env_w_icon;
  GtkLabel *drawer_env_w_main;
  GtkLabel *drawer_env_w_sub;
  GtkLabel *drawer_env_r_main;
  GtkLabel *drawer_env_r_sub;
  GtkLabel *drawer_media_title;
  GtkLabel *drawer_media_state;
  GtkLabel *drawer_media_detail;
  GtkWidget *drawer_media_actions_box;
  HaVelocityTracker drawer_drag_vel;

  GtkScale *brightness_scale;
  GtkLabel *brightness_value;
  GtkWidget *voice_metro_root;
  GtkWidget *voice_metro_stage;
  GtkDrawingArea *voice_progress_bar;
  GtkLabel *voice_metro_kicker;
  GtkDrawingArea *voice_canvas;
  GtkWidget *voice_phase_pill;
  GtkWidget *voice_phase_dot;
  GtkLabel *voice_phase_label;
  GtkLabel *voice_user_query;
  GtkLabel *voice_summary;
  GtkLabel *voice_detail;
  GtkWidget *voice_chips_box;
  GtkWidget *voice_active_bar;
  GtkWidget *voice_stop_btn;
  GtkWidget *voice_resume_btn;
  GtkWidget *voice_mute_btn;
  GtkWidget *voice_night_btn;
  gboolean voice_auto_opened;
  gboolean voice_saw_non_idle;
  guint voice_auto_hide_id;
  guint voice_expiry_id;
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

  /* Declarative GenUI card sheet */
  GtkLabel *ui_card_title;
  GtkLabel *ui_card_subtitle;
  GtkWidget *ui_card_voice_bar;
  GtkLabel *ui_card_voice_label;
  GtkWidget *ui_card_voice_stop_btn;
  GtkWidget *ui_card_body;
  GtkWidget *ui_card_actions;
  GtkToggleButton *ui_card_pin_btn;
  guint ui_card_ttl_id;
  guint ui_card_ttl_s;
  gboolean ui_card_pinned;
  gboolean ui_card_voice_active;
  char *active_ui_card_id;

  HaOverlayActionCallback on_refresh;
  gpointer refresh_user_data;

  /* Standby Clock Face */
  GtkWidget *standby_root;
  GtkWidget *standby_layout;
  GtkLabel *standby_bedside_badge;
  GtkLabel *standby_clock;
  GtkWidget *standby_analog;
  GtkWidget *standby_stack_box;
  GtkLabel *standby_stack_hh;
  GtkLabel *standby_stack_mm;
  GtkLabel *standby_date;
  GtkWidget *standby_info_pill;
  GtkLabel *standby_weather;
  GtkWidget *standby_sep;
  GtkLabel *standby_room;
  GtkWidget *standby_dot;
  GtkLabel *standby_hint;
  gboolean standby_bedside;
  gboolean reduced_motion;
  double animation_speed;
  HaPresenceZone presence_zone;

  /* Style menu (Bento grid layout picker) */
  GtkWidget *layout_cards[6];
  GtkWidget *layout_badges[6];
  GtkWidget *layout_previews[6];
  GtkWidget *theme_chips[4];

  HaSettingsView *settings_view;
  HaDbusCompat *dbus_compat;
  HaWallpaper *wallpaper;
  GCancellable *cancellable;
  HaOverlayMode mode;
  HaVoiceMotionProfile voice_profile;
  HaVoiceMotionProfile voice_ui_profile;
  gboolean voice_ui_synced;
  gboolean voice_live_has_transcript;
  gboolean voice_live_is_final;
  gboolean voice_live_synced;
  guint voice_redraw_id;
  gint64 voice_last_tick_us;
  gint64 voice_frame_us;
  double voice_anim_s;
  double voice_last_paint_ms;
  HaVeilPerfRing voice_loop_perf;
  guint64 voice_loop_last_flush_frames;
  gboolean voice_loop_motion_reported;
  guint wp_listener_id;
  void (*motion_cb) (gboolean active, gpointer user_data);
  gpointer motion_user_data;
  gboolean updating_slider;
  gboolean windowed;
};

static double
overlay_animation_speed (const HaLayerOverlay *overlay)
{
  return overlay != NULL ? CLAMP (overlay->animation_speed, 0.25, 2.50) : 1.0;
}

static void
metro_voice_stage_report_motion (HaMetroVoiceStage *self, gboolean active)
{
  active = !!active;
  if (self == NULL || self->motion_reported == active)
    return;
  self->motion_reported = active;
  if (self->owner != NULL && self->owner->motion_cb != NULL)
    self->owner->motion_cb (active, self->owner->motion_user_data);
}

static void
voice_loop_report_motion (HaLayerOverlay *overlay, gboolean active)
{
  active = !!active;
  if (overlay == NULL || overlay->voice_loop_motion_reported == active)
    return;
  if (!active && overlay->voice_metro_stage != NULL &&
      HA_METRO_VOICE_STAGE (overlay->voice_metro_stage)->motion_reported)
    return;
  overlay->voice_loop_motion_reported = active;
  if (overlay->motion_cb != NULL)
    overlay->motion_cb (active, overlay->motion_user_data);
}

static void
flush_voice_loop_perf (HaLayerOverlay *overlay)
{
  const char *renderer;
  const char *override_perf;
  g_autofree char *default_perf = NULL;
  double fps = 0.0, p50 = 0.0, p95 = 0.0, p99 = 0.0, max_ms = 0.0, paint_avg = 0.0;
  guint64 total = 0, jank = 0;

  if (overlay == NULL || overlay->voice_loop_perf.total_frames < 10 ||
      overlay->voice_loop_perf.total_frames == overlay->voice_loop_last_flush_frames ||
      overlay->voice_canvas == NULL)
    return;

  overlay->voice_loop_last_flush_frames = overlay->voice_loop_perf.total_frames;
  renderer = veil_detect_renderer_name (GTK_WIDGET (overlay->voice_canvas));
  override_perf = g_getenv ("HA_SHELL_VOICE_LOOP_PERF_FILE");
  if (override_perf == NULL || *override_perf == '\0') {
    default_perf = g_build_filename (g_get_user_runtime_dir (), "ha-shell-voice-loop-perf.json", NULL);
    override_perf = default_perf;
  }

  ha_veil_perf_ring_write_json (&overlay->voice_loop_perf, renderer, override_perf);
  ha_veil_perf_ring_stats (&overlay->voice_loop_perf, &fps, &p50, &p95, &p99, &max_ms, &paint_avg, &total, &jank);
  ha_log_event (G_LOG_LEVEL_INFO, "ha-overlay", "metro_voice_loop_perf", NULL,
                "profile=%s renderer=%s fps=%.1f p50_ms=%.2f p95_ms=%.2f max_ms=%.2f paint_ms=%.2f frames=%llu jank=%llu",
                ha_voice_motion_profile_name (overlay->voice_profile),
                renderer,
                fps, p50, p95, max_ms, paint_avg,
                (unsigned long long) total,
                (unsigned long long) jank);
}

static void
on_voice_draw (GtkDrawingArea *area,
               cairo_t        *cr,
               int             width,
               int             height,
               gpointer        user_data)
{
  HaLayerOverlay *overlay = user_data;
  gint64 t0 = g_get_monotonic_time ();
  gint64 frame_t = overlay->voice_frame_us > 0 ? overlay->voice_frame_us : t0;
  double anim_s = overlay->voice_anim_s > 0.0
    ? overlay->voice_anim_s
    : ((double) MAX (0, frame_t) / 1000000.0);
  (void) area;
  ha_voice_motion_render_scaled (cr, width, height, overlay->voice_profile, frame_t, anim_s);
  overlay->voice_last_paint_ms += (double) (g_get_monotonic_time () - t0) / 1000.0;
}

static void
on_voice_progress_draw (GtkDrawingArea *area,
                        cairo_t        *cr,
                        int             width,
                        int             height,
                        gpointer        user_data)
{
  HaLayerOverlay *overlay = user_data;
  gint64 t0 = g_get_monotonic_time ();
  gint64 frame_t = overlay->voice_frame_us > 0 ? overlay->voice_frame_us : t0;
  double anim_s = overlay->voice_anim_s > 0.0
    ? overlay->voice_anim_s
    : ((double) MAX (0, frame_t) / 1000000.0);
  (void) area;
  ha_voice_motion_render_metro_dots_scaled (cr, width, height, overlay->voice_profile, frame_t, anim_s);
  overlay->voice_last_paint_ms += (double) (g_get_monotonic_time () - t0) / 1000.0;
}

static gboolean
on_voice_tick (GtkWidget     *widget,
               GdkFrameClock *clock,
               gpointer       user_data)
{
  HaLayerOverlay *overlay = user_data;
  gint64 now_us;

  if (overlay->mode != HA_OVERLAY_MODE_VOICE ||
      overlay->reduced_motion ||
      !ha_voice_motion_profile_animates (overlay->voice_profile)) {
    overlay->voice_redraw_id = 0;
    overlay->voice_last_tick_us = 0;
    flush_voice_loop_perf (overlay);
    voice_loop_report_motion (overlay, FALSE);
    return G_SOURCE_REMOVE;
  }

  now_us = gdk_frame_clock_get_frame_time (clock);
  if (now_us <= 0)
    now_us = g_get_monotonic_time ();

  if (overlay->voice_last_tick_us > 0) {
    double interval_ms = (double) (now_us - overlay->voice_last_tick_us) / 1000.0;
    ha_veil_perf_ring_record (&overlay->voice_loop_perf,
                              interval_ms,
                              overlay->voice_last_paint_ms,
                              -1.0);
    if (interval_ms > 0.0) {
      double dt_s = MIN (interval_ms / 1000.0, 0.1);
      overlay->voice_anim_s += dt_s * overlay_animation_speed (overlay);
    }
  } else if (overlay->voice_anim_s <= 0.0) {
    overlay->voice_anim_s = (double) MAX (0, now_us) / 1000000.0;
  }
  overlay->voice_last_paint_ms = 0.0;
  overlay->voice_last_tick_us = now_us;
  overlay->voice_frame_us = now_us;

  gtk_widget_queue_draw (widget);
  if (overlay->voice_progress_bar != NULL)
    gtk_widget_queue_draw (GTK_WIDGET (overlay->voice_progress_bar));

  if (overlay->voice_loop_perf.total_frames >= 90 &&
      (overlay->voice_loop_perf.total_frames % 90) == 0)
    flush_voice_loop_perf (overlay);

  return G_SOURCE_CONTINUE;
}

static void
sync_voice_timer (HaLayerOverlay *overlay)
{
  gboolean should_run = overlay->mode == HA_OVERLAY_MODE_VOICE &&
                        !overlay->reduced_motion &&
                        ha_voice_motion_profile_animates (overlay->voice_profile) &&
                        overlay->voice_canvas != NULL;
  if (should_run) {
    if (overlay->voice_redraw_id == 0) {
      ha_veil_perf_ring_reset (&overlay->voice_loop_perf);
      overlay->voice_last_tick_us = 0;
      overlay->voice_frame_us = g_get_monotonic_time ();
      if (overlay->voice_anim_s <= 0.0)
        overlay->voice_anim_s = (double) MAX (0, overlay->voice_frame_us) / 1000000.0;
      overlay->voice_last_paint_ms = 0.0;
      overlay->voice_loop_last_flush_frames = 0;
      voice_loop_report_motion (overlay, TRUE);
      overlay->voice_redraw_id = gtk_widget_add_tick_callback (
        GTK_WIDGET (overlay->voice_canvas), on_voice_tick, overlay, NULL);
    }
  } else if (overlay->voice_redraw_id != 0) {
    if (overlay->voice_canvas != NULL)
      gtk_widget_remove_tick_callback (GTK_WIDGET (overlay->voice_canvas), overlay->voice_redraw_id);
    overlay->voice_redraw_id = 0;
    overlay->voice_last_tick_us = 0;
    flush_voice_loop_perf (overlay);
    voice_loop_report_motion (overlay, FALSE);
  }
}

static const char *
veil_detect_renderer_name (GtkWidget *widget)
{
  GtkNative *native = gtk_widget_get_native (widget);
  GskRenderer *renderer = native != NULL ? gtk_native_get_renderer (native) : NULL;
  return renderer != NULL ? G_OBJECT_TYPE_NAME (renderer) : "unknown";
}

static void
standby_veil_report_motion (HaStandbyVeil *self, gboolean active)
{
  active = !!active;
  if (self->motion_reported == active)
    return;
  self->motion_reported = active;
  if (self->owner != NULL && self->owner->motion_cb != NULL)
    self->owner->motion_cb (active, self->owner->motion_user_data);
}

static void
standby_veil_stop (HaStandbyVeil *self, gboolean flush_perf)
{
  if (self->tick_id != 0) {
    gtk_widget_remove_tick_callback (GTK_WIDGET (self), self->tick_id);
    self->tick_id = 0;
  }
  self->last_tick_us = 0;
  g_clear_object (&self->content_cache);
  if (flush_perf) {
    const char *override_perf = g_getenv ("HA_SHELL_VEIL_PERF_FILE");
    ha_veil_perf_ring_write_json (&self->perf,
                                  veil_detect_renderer_name (GTK_WIDGET (self)),
                                  override_perf);
  }
  standby_veil_report_motion (self, FALSE);
}

static gboolean
on_standby_veil_tick (GtkWidget *widget, GdkFrameClock *clock, gpointer user_data)
{
  HaStandbyVeil *self = HA_STANDBY_VEIL (user_data);
  gint64 now_us = gdk_frame_clock_get_frame_time (clock);
  double interval_ms = 0.0;
  double dt;
  gboolean running;
  gboolean dismiss;

  if (now_us <= 0)
    now_us = g_get_monotonic_time ();

  if (self->last_tick_us > 0) {
    interval_ms = (double) (now_us - self->last_tick_us) / 1000.0;
    dt = interval_ms / 1000.0;
  } else {
    dt = 1.0 / 60.0;
  }
  self->last_tick_us = now_us;

  standby_veil_ensure_content_cache (self);

  running = step_presence_veil_scaled (&self->state, dt, overlay_animation_speed (self->owner));
  if (interval_ms > 0.0) {
    double dur_ms = self->anim_start_us > 0
      ? (double) (now_us - self->anim_start_us) / 1000.0
      : 0.0;
    ha_veil_perf_ring_record (&self->perf, interval_ms, -1.0, running ? -1.0 : dur_ms);
  } else if (!running && self->anim_start_us > 0) {
    ha_veil_perf_ring_record (&self->perf, 0.0, 0.0,
                              (double) (now_us - self->anim_start_us) / 1000.0);
  }

  gtk_widget_queue_draw (widget);

  if (running)
    return G_SOURCE_CONTINUE;

  self->tick_id = 0;
  self->last_tick_us = 0;
  self->anim_start_us = 0;
  dismiss = self->dismissing;
  self->dismissing = FALSE;
  g_clear_object (&self->content_cache);
  ha_veil_perf_ring_write_json (&self->perf,
                                veil_detect_renderer_name (widget),
                                g_getenv ("HA_SHELL_VEIL_PERF_FILE"));
  standby_veil_report_motion (self, FALSE);
  if (dismiss && self->owner != NULL && self->owner->mode == HA_OVERLAY_MODE_NONE) {
    if (self->owner->windowed)
      gtk_widget_set_visible (self->owner->backdrop, FALSE);
    else
      gtk_widget_set_visible (GTK_WIDGET (self->owner->window), FALSE);
  }
  return G_SOURCE_REMOVE;
}

static void
standby_veil_kick (HaStandbyVeil *self)
{
  if (self->tick_id != 0) {
    gtk_widget_remove_tick_callback (GTK_WIDGET (self), self->tick_id);
    self->tick_id = 0;
  }
  self->last_tick_us = 0;
  self->anim_start_us = g_get_monotonic_time ();

  if (!ha_presence_veil_is_active (&self->state)) {
    gboolean dismiss = self->dismissing;
    self->dismissing = FALSE;
    self->anim_start_us = 0;
    g_clear_object (&self->content_cache);
    standby_veil_report_motion (self, FALSE);
    gtk_widget_queue_draw (GTK_WIDGET (self));
    if (dismiss && self->owner != NULL && self->owner->mode == HA_OVERLAY_MODE_NONE) {
      if (self->owner->windowed)
        gtk_widget_set_visible (self->owner->backdrop, FALSE);
      else
        gtk_widget_set_visible (GTK_WIDGET (self->owner->window), FALSE);
    }
    return;
  }

  standby_veil_ensure_content_cache (self);
  standby_veil_report_motion (self, TRUE);
  self->tick_id = gtk_widget_add_tick_callback (GTK_WIDGET (self), on_standby_veil_tick, self, NULL);
}

static void
ha_standby_veil_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  HaStandbyVeil *self = HA_STANDBY_VEIL (widget);
  HaLayerOverlay *overlay = self->owner;
  int w = gtk_widget_get_width (widget);
  int h = gtk_widget_get_height (widget);
  gint64 t0 = g_get_monotonic_time ();
  HaPresenceVeilFrame f;
  graphene_rect_t full;

  if (w < 2 || h < 2 || overlay == NULL)
    return;

  f = ha_presence_veil_eval (&self->state);
  full = GRAPHENE_RECT_INIT (0.0f, 0.0f, (float) w, (float) h);

  if (f.bg_opacity > 0.002) {
    HaWallpaper *wp = overlay->wallpaper;
    HaStandbyStyle style = wp != NULL ? ha_wallpaper_get_standby_style (wp) : HA_STANDBY_STYLE_MINIMAL;
    guint64 gen = wp != NULL ? ha_wallpaper_get_generation (wp) : 0;

    if (wp != NULL &&
        (ha_wallpaper_get_width (wp) != w || ha_wallpaper_get_height (wp) != h))
      ha_wallpaper_set_size (wp, w, h);

    if (self->bg_cache == NULL ||
        self->cache_gen != gen ||
        self->cache_w != w ||
        self->cache_h != h ||
        self->cache_style != style ||
        self->cache_bedside != overlay->standby_bedside) {
      g_clear_object (&self->bg_cache);
      self->bg_cache = bake_standby_bg_texture (wp, w, h, style, overlay->standby_bedside);
      self->cache_gen = gen;
      self->cache_w = w;
      self->cache_h = h;
      self->cache_style = style;
      self->cache_bedside = overlay->standby_bedside;
    }

    if (self->bg_cache != NULL) {
      /* Single-texture opacity fast path: zero FBO pass on GskGLRenderer */
      if (f.bg_opacity < 0.998)
        gtk_snapshot_push_opacity (snapshot, (float) f.bg_opacity);
      gtk_snapshot_append_texture (snapshot, self->bg_cache, &full);
      if (f.bg_opacity < 0.998)
        gtk_snapshot_pop (snapshot);
    }
  }

  /* Kept outside bg push_opacity so bg_cache never allocates an offscreen FBO */
  if (f.halo_alpha > 0.002) {
    if (self->halo_cache == NULL || self->halo_cache_bedside != overlay->standby_bedside) {
      g_clear_object (&self->halo_cache);
      self->halo_cache = bake_standby_halo_texture (overlay->standby_bedside);
      self->halo_cache_bedside = overlay->standby_bedside;
    }
    if (self->halo_cache != NULL) {
      gtk_snapshot_push_opacity (snapshot, (float) f.halo_alpha);
      gtk_snapshot_append_texture (snapshot, self->halo_cache, &full);
      gtk_snapshot_pop (snapshot);
    }
  }

  if (self->child != NULL && f.content_opacity > 0.002) {
    gboolean has_xform = fabs (f.content_offset_y) > 0.15 || fabs (f.content_scale - 1.0) > 0.001;
    gboolean use_cache = (self->tick_id != 0 && self->content_cache != NULL);

    if (has_xform) {
      GskTransform *tf = gsk_transform_translate (NULL,
                                                  &GRAPHENE_POINT_INIT (0.0f, (float) f.content_offset_y));
      float sc = (float) f.content_scale;
      tf = gsk_transform_translate (tf, &GRAPHENE_POINT_INIT ((float) (w * 0.5), (float) (h * 0.5)));
      tf = gsk_transform_scale (tf, sc, sc);
      tf = gsk_transform_translate (tf, &GRAPHENE_POINT_INIT ((float) (-w * 0.5), (float) (-h * 0.5)));
      gtk_snapshot_save (snapshot);
      gtk_snapshot_transform (snapshot, tf);
      gsk_transform_unref (tf);
    }

    if (f.content_opacity < 0.998)
      gtk_snapshot_push_opacity (snapshot, (float) f.content_opacity);

    if (use_cache)
      gtk_snapshot_append_texture (snapshot, self->content_cache, &self->content_bounds);
    else
      gtk_widget_snapshot_child (widget, self->child, snapshot);

    if (f.content_opacity < 0.998)
      gtk_snapshot_pop (snapshot);

    if (has_xform)
      gtk_snapshot_restore (snapshot);
  }

  if (self->tick_id != 0 && self->perf.count > 0) {
    int prev_idx = (self->perf.head + HA_VEIL_PERF_HISTORY - 1) % HA_VEIL_PERF_HISTORY;
    self->perf.paints_ms[prev_idx] = (double) (g_get_monotonic_time () - t0) / 1000.0;
  }
}

static void
apply_standby_style_classes (HaLayerOverlay *overlay)
{
  HaStandbyStyle st = overlay->wallpaper != NULL
    ? ha_wallpaper_get_standby_style (overlay->wallpaper)
    : HA_STANDBY_STYLE_MINIMAL;
  gboolean is_analog = (st == HA_STANDBY_STYLE_ANALOG_FADE);
  gboolean is_stacked = (st == HA_STANDBY_STYLE_DIGITAL_STACKED);

  gtk_widget_remove_css_class (overlay->standby_layout, "standby-minimal");
  gtk_widget_remove_css_class (overlay->standby_layout, "standby-editorial");
  gtk_widget_remove_css_class (overlay->standby_layout, "standby-photo-frame");
  gtk_widget_remove_css_class (overlay->standby_layout, "standby-analog-fade");
  gtk_widget_remove_css_class (overlay->standby_layout, "standby-digital-stacked");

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

  if (overlay->standby_clock != NULL)
    gtk_widget_set_visible (GTK_WIDGET (overlay->standby_clock), !is_analog && !is_stacked);
  if (overlay->standby_analog != NULL) {
    gtk_widget_set_visible (overlay->standby_analog, is_analog);
    ha_analog_clock_set_red_mode (overlay->standby_analog, overlay->standby_bedside);
    if (overlay->wallpaper != NULL) {
      double ar, ag, ab;
      ha_wallpaper_get_tonal_rgb (overlay->wallpaper, 14.0, 0.72, 0.64, &ar, &ag, &ab);
      ha_analog_clock_set_accent_rgb (overlay->standby_analog, ar, ag, ab);
    }
  }
  if (overlay->standby_stack_box != NULL)
    gtk_widget_set_visible (overlay->standby_stack_box, is_stacked);

  if (is_analog) {
    gtk_widget_add_css_class (overlay->standby_layout, "standby-analog-fade");
    gtk_widget_set_halign (overlay->standby_layout, GTK_ALIGN_CENTER);
    gtk_widget_set_valign (overlay->standby_layout, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start (overlay->standby_layout, 0);
    gtk_widget_set_margin_bottom (overlay->standby_layout, 0);
  } else if (is_stacked) {
    gtk_widget_add_css_class (overlay->standby_layout, "standby-digital-stacked");
    gtk_widget_set_halign (overlay->standby_layout, GTK_ALIGN_CENTER);
    gtk_widget_set_valign (overlay->standby_layout, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start (overlay->standby_layout, 0);
    gtk_widget_set_margin_bottom (overlay->standby_layout, 0);
  } else if (st == HA_STANDBY_STYLE_EDITORIAL) {
    gtk_widget_add_css_class (overlay->standby_layout, "standby-editorial");
    gtk_widget_set_halign (overlay->standby_layout, GTK_ALIGN_START);
    gtk_widget_set_valign (overlay->standby_layout, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start (overlay->standby_layout, 72);
    gtk_widget_set_margin_bottom (overlay->standby_layout, 0);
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
  for (int i = 0; i < 6; i++) {
    if (GTK_IS_WIDGET (overlay->layout_previews[i]))
      gtk_widget_queue_draw (overlay->layout_previews[i]);
  }
  if (GTK_IS_WIDGET (overlay->standby_root)) {
    HaStandbyVeil *veil = HA_STANDBY_VEIL (overlay->standby_root);
    g_clear_object (&veil->bg_cache);
    g_clear_object (&veil->content_cache);
    gtk_widget_queue_draw (overlay->standby_root);
  }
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
  else
    ha_layer_overlay_dismiss_standby_animated (overlay);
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
  else
    ha_layer_overlay_show_standby_animated (overlay);
  ha_agent_client_post_path_async (G_OBJECT (overlay->window),
                                   "/display/off",
                                   overlay->cancellable,
                                   on_agent_done,
                                   NULL);
}

static void
set_metric_label (GtkLabel   *lbl,
                  const char *raw,
                  int         unit_scale_pct,
                  int         unit_rise_units)
{
  g_autofree char *markup = NULL;
  if (lbl == NULL)
    return;
  markup = ha_type_format_metric_markup (raw, unit_scale_pct, unit_rise_units);
  gtk_label_set_markup (lbl, markup);
}

static GtkWidget *
make_close_btn (HaLayerOverlay *overlay)
{
  GtkWidget *btn = gtk_button_new_from_icon_name ("window-close-symbolic");
  gtk_widget_add_css_class (btn, "hv-sheet-close-btn");
  gtk_widget_set_valign (btn, GTK_ALIGN_CENTER);
  g_signal_connect (btn, "clicked", G_CALLBACK (on_close_clicked), overlay);
  return btn;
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
  set_metric_label (overlay->brightness_value, label, 64, 2400);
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
make_cc_tile_btn (const char     *icon_name,
                  const char     *label,
                  const char     *endpoint,
                  const char     *extra_css,
                  HaLayerOverlay *overlay)
{
  GtkWidget *btn = gtk_button_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *ic = gtk_image_new_from_icon_name (icon_name);
  GtkWidget *lbl = gtk_label_new (label);

  gtk_widget_set_halign (box, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  gtk_image_set_pixel_size (GTK_IMAGE (ic), 18);
  gtk_widget_add_css_class (ic, "hv-cc-tile-icon");
  gtk_widget_add_css_class (lbl, "hv-cc-tile-label");
  gtk_label_set_ellipsize (GTK_LABEL (lbl), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (box), ic);
  gtk_box_append (GTK_BOX (box), lbl);
  gtk_button_set_child (GTK_BUTTON (btn), box);

  gtk_widget_add_css_class (btn, "hv-cc-tile");
  if (extra_css != NULL && *extra_css != '\0')
    gtk_widget_add_css_class (btn, extra_css);
  gtk_widget_set_hexpand (btn, TRUE);
  if (endpoint != NULL) {
    g_object_set_data_full (G_OBJECT (btn), "ha-endpoint", g_strdup (endpoint), g_free);
    g_signal_connect (btn, "clicked", G_CALLBACK (on_endpoint_clicked), overlay);
  }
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
  ha_layer_overlay_show_drawer (overlay, "settings");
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
  case HA_BENTO_LAYOUT_CLOCK_STUDIO: {
    /* Apple HomeView Fade Analog + Split-Tone Digital Clock Studio */
    double lw = dw * 0.52;
    double rw = dw - lw - g;
    double rh = (dh - g * 2.0) / 3.0;
    double cx = m + lw * 0.5, cy = m + dh * 0.5, cr_r = MIN (lw, dh) * 0.36;
    draw_preview_tile (cr, m, m, lw, dh, 0.08, 0.10, 0.14, 0.78);
    cairo_arc (cr, cx, cy, cr_r, 0.0, 2.0 * G_PI);
    cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.16);
    cairo_fill_preserve (cr);
    cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.72);
    cairo_set_line_width (cr, 1.5);
    cairo_stroke (cr);
    cairo_move_to (cr, cx, cy);
    cairo_line_to (cr, cx - cr_r * 0.45, cy - cr_r * 0.38);
    cairo_move_to (cr, cx, cy);
    cairo_line_to (cr, cx + cr_r * 0.62, cy - cr_r * 0.28);
    cairo_stroke (cr);
    draw_preview_tile (cr, m + lw + g, m, rw, rh * 1.12, 0.96, 0.96, 1.0, 0.20);
    draw_preview_tile (cr, m + lw + g, m + rh * 1.12 + g, (rw - g) * 0.5, rh * 0.94, 1.0, 1.0, 1.0, 0.24);
    draw_preview_tile (cr, m + lw + g + (rw + g) * 0.5, m + rh * 1.12 + g, (rw - g) * 0.5, rh * 0.94, 1.0, 1.0, 1.0, 0.24);
    draw_preview_tile (cr, m + lw + g, m + rh * 2.06 + g * 2.0, rw, dh - (rh * 2.06 + g * 2.0), 0.42, 0.36, 0.92, 0.66);
    break;
  }
  case HA_BENTO_LAYOUT_CALENDAR: {
    /* Apple HomeView Duo-Tone Calendar & Morning Briefing */
    double lw = dw * 0.45;
    double rw = dw - lw - g;
    double rh = (dh - g * 2.0) / 3.0;
    draw_preview_tile (cr, m, m, lw, dh, 0.08, 0.10, 0.14, 0.74);
    cairo_select_font_face (cr, "Adwaita Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size (cr, dh * 0.26);
    cairo_set_source_rgba (cr, 1.0, 0.62, 0.32, 0.95);
    cairo_move_to (cr, m + 10.0, m + dh * 0.30);
    cairo_show_text (cr, "27");
    for (int rr = 0; rr < 4; rr++) {
      for (int cc = 0; cc < 7; cc++) {
        double dx = m + 12.0 + cc * ((lw - 24.0) / 7.0);
        double dy = m + dh * 0.46 + rr * (dh * 0.11);
        cairo_arc (cr, dx + 4.0, dy, (rr == 2 && cc == 4) ? 4.0 : 2.2, 0.0, 2.0 * G_PI);
        cairo_set_source_rgba (cr, 1.0, (rr == 2 && cc == 4) ? 0.56 : 1.0, (rr == 2 && cc == 4) ? 0.28 : 1.0,
                               (rr == 2 && cc == 4) ? 0.96 : 0.44);
        cairo_fill (cr);
      }
    }
    draw_preview_tile (cr, m + lw + g, m, rw, rh * 0.98, 1.0, 0.88, 0.74, 0.24);
    draw_preview_tile (cr, m + lw + g, m + rh * 0.98 + g, (rw - g) * 0.5, rh * 0.98, 1.0, 1.0, 1.0, 0.24);
    draw_preview_tile (cr, m + lw + g + (rw + g) * 0.5, m + rh * 0.98 + g, (rw - g) * 0.5, rh * 0.98, 1.0, 1.0, 1.0, 0.24);
    draw_preview_tile (cr, m + lw + g, m + rh * 1.96 + g * 2.0, (rw - g) * 0.5, dh - (rh * 1.96 + g * 2.0), 0.84, 0.22, 0.48, 0.64);
    draw_preview_tile (cr, m + lw + g + (rw + g) * 0.5, m + rh * 1.96 + g * 2.0, (rw - g) * 0.5, dh - (rh * 1.96 + g * 2.0), 0.42, 0.36, 0.92, 0.66);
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

  for (int i = 0; i < 6; i++) {
    gboolean sel = ((HaBentoLayout) i == cur);
    if (overlay->layout_cards[i] != NULL) {
      if (sel)
        gtk_widget_add_css_class (overlay->layout_cards[i], "active");
      else
        gtk_widget_remove_css_class (overlay->layout_cards[i], "active");
    }
    if (overlay->layout_badges[i] != NULL)
      gtk_widget_set_visible (overlay->layout_badges[i], sel);
  }
  for (int i = 0; i < 4; i++) {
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
  GtkWidget *close_btn = make_close_btn (overlay);
  GtkWidget *row1 = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *row2 = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *theme_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *theme_lbl = gtk_label_new (zh ? "光影配色：" : "Glass Tint:");
  const char *titles_zh[6] = {
    "居家模块 (默认)", "明亮九宫格", "光影时钟相册",
    "极简无边框", "立体光影时钟", "月历日程"
  };
  const char *titles_en[6] = {
    "Home Modular", "Home Grid", "Photo Clock",
    "Borderless Modular", "Fade Clock", "Calendar"
  };
  const char *descs_zh[6] = {
    "2×2 空调主控、圆形玻璃时钟与居中磁贴",
    "浅色清爽磁贴网格、白盘时钟与高亮色彩",
    "全屏光影相册搭配超大透明玻璃数字时钟",
    "无卡片边框的大字日期、时钟与天气极简表盘",
    "3D 立体切面指针表盘配分色数字时钟",
    "月历九宫格高亮今日日期、晨间问候与设备控制"
  };
  const char *descs_en[6] = {
    "2×2 Thermostat hero, circular glass clock & centered tiles",
    "Crisp light pastel grid with white dial & vivid states",
    "Full-bleed photo canvas with condensed Liquid Glass clock",
    "Zero-border Sage Mist / Midnight typography face",
    "Dimensional beveled Fade clock with split-tone time",
    "Duo-tone monthly calendar hero, briefing & controls"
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

  gtk_box_append (GTK_BOX (hdr), title_col);
  gtk_box_append (GTK_BOX (hdr), close_btn);

  gtk_box_set_homogeneous (GTK_BOX (row1), TRUE);
  gtk_box_set_homogeneous (GTK_BOX (row2), TRUE);

  for (int i = 0; i < 6; i++) {
    GtkWidget *btn = gtk_button_new ();
    GtkWidget *card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *preview = gtk_drawing_area_new ();
    GtkWidget *meta_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *t_lbl = gtk_label_new (zh ? titles_zh[i] : titles_en[i]);
    GtkWidget *badge = gtk_label_new (zh ? "当前" : "Active");
    GtkWidget *d_lbl = gtk_label_new (zh ? descs_zh[i] : descs_en[i]);

    gtk_widget_add_css_class (btn, "hv-layout-card");
    gtk_widget_set_hexpand (btn, TRUE);
    gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (preview), on_layout_preview_draw, overlay, NULL);
    gtk_widget_set_size_request (preview, 240, 108);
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
    gtk_box_append (GTK_BOX (i < 3 ? row1 : row2), btn);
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

static char *build_device_action_payload (const char *card_id, const char *action_id);
static void on_device_action_clicked (GtkButton *button, HaLayerOverlay *overlay);
static void on_device_action_done (GObject *source, GAsyncResult *result, gpointer user_data);

static void
on_cc_drag_begin (GtkGestureDrag *gesture, double x, double y, HaLayerOverlay *overlay)
{
  (void) gesture;
  ha_velocity_tracker_reset (&overlay->cc_drag_vel);
  ha_velocity_tracker_add (&overlay->cc_drag_vel, g_get_monotonic_time (), x, y);
  if (overlay->sheet_holder != NULL)
    overlay_sheet_stop (HA_OVERLAY_SHEET (overlay->sheet_holder));
}

static void
on_cc_drag_update (GtkGestureDrag *gesture, double dx, double dy, HaLayerOverlay *overlay)
{
  HaOverlaySheet *sheet;
  (void) gesture;
  (void) dx;
  ha_velocity_tracker_add (&overlay->cc_drag_vel, g_get_monotonic_time (), dx, dy);
  if (overlay->sheet_holder == NULL)
    return;
  sheet = HA_OVERLAY_SHEET (overlay->sheet_holder);
  sheet->offset_y = (dy <= 0.0) ? dy : ha_rubber_band (dy, 180.0, 0.55);
  gtk_widget_queue_draw (overlay->sheet_holder);
}

static void
on_cc_drag_end (GtkGestureDrag *gesture, double dx, double dy, HaLayerOverlay *overlay)
{
  HaOverlaySheet *sheet;
  double vy = 0.0;
  double proj;
  (void) gesture;
  (void) dx;
  (void) dy;
  if (overlay->sheet_holder == NULL)
    return;
  sheet = HA_OVERLAY_SHEET (overlay->sheet_holder);
  ha_velocity_tracker_get (&overlay->cc_drag_vel, NULL, &vy);
  proj = sheet->offset_y + CLAMP (vy, -4000.0, 4000.0) * 0.14;
  if (proj < -88.0)
    overlay_sheet_start (sheet, -420.0, vy, TRUE);
  else
    overlay_sheet_start (sheet, 0.0, vy, FALSE);
}

static GtkWidget *
build_controls_page (HaLayerOverlay *overlay)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  GtkWidget *hdr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *title = gtk_label_new (zh ? "控制中心" : "Control Center");
  GtkWidget *close_btn = make_close_btn (overlay);
  GtkWidget *status_strip = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *time_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *sys_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *bright_card = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *bright_ic = gtk_image_new_from_icon_name ("display-brightness-symbolic");
  GtkWidget *row1 = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *row2 = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *row3 = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *handle_zone = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *handle_pill = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *standby_btn, *sleep_btn, *layout_btn, *set_btn;

  gtk_widget_add_css_class (title, "ha-overlay-title");
  gtk_widget_set_hexpand (title, TRUE);
  gtk_label_set_xalign (GTK_LABEL (title), 0.0f);
  gtk_box_append (GTK_BOX (hdr), title);
  gtk_box_append (GTK_BOX (hdr), close_btn);

  /* Live System Status Strip inside CupBoard Control Center */
  gtk_widget_add_css_class (status_strip, "hv-cc-status-strip");
  gtk_widget_set_hexpand (time_box, TRUE);
  overlay->cc_clock_label = GTK_LABEL (gtk_label_new ("--:--"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->cc_clock_label), "hv-cc-clock");
  overlay->cc_date_label = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->cc_date_label), "hv-cc-date");
  gtk_box_append (GTK_BOX (time_box), GTK_WIDGET (overlay->cc_clock_label));
  gtk_box_append (GTK_BOX (time_box), GTK_WIDGET (overlay->cc_date_label));

  overlay->cc_ha_dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_size_request (overlay->cc_ha_dot, 8, 8);
  gtk_widget_set_valign (overlay->cc_ha_dot, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (overlay->cc_ha_dot, "ha-status-dot");
  overlay->cc_wifi_icon = GTK_IMAGE (gtk_image_new_from_icon_name ("network-wireless-offline-symbolic"));
  gtk_image_set_pixel_size (overlay->cc_wifi_icon, 16);
  overlay->cc_batt_icon = GTK_IMAGE (gtk_image_new_from_icon_name ("battery-full-symbolic"));
  gtk_image_set_pixel_size (overlay->cc_batt_icon, 16);
  overlay->cc_batt_label = GTK_LABEL (gtk_label_new ("--%"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->cc_batt_label), "hv-cc-batt");
  gtk_box_append (GTK_BOX (sys_box), overlay->cc_ha_dot);
  gtk_box_append (GTK_BOX (sys_box), GTK_WIDGET (overlay->cc_wifi_icon));
  gtk_box_append (GTK_BOX (sys_box), GTK_WIDGET (overlay->cc_batt_icon));
  gtk_box_append (GTK_BOX (sys_box), GTK_WIDGET (overlay->cc_batt_label));
  gtk_box_append (GTK_BOX (status_strip), time_box);
  gtk_box_append (GTK_BOX (status_strip), sys_box);

  gtk_widget_add_css_class (bright_card, "hv-cc-bright-card");
  gtk_image_set_pixel_size (GTK_IMAGE (bright_ic), 18);
  gtk_widget_add_css_class (bright_ic, "hv-cc-tile-icon");
  overlay->brightness_scale = GTK_SCALE (gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, 1, 100, 1));
  gtk_widget_set_hexpand (GTK_WIDGET (overlay->brightness_scale), TRUE);
  gtk_widget_add_css_class (GTK_WIDGET (overlay->brightness_scale), "hv-cc-slider");
  overlay->brightness_value = GTK_LABEL (gtk_label_new ("75%"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->brightness_value), "hv-cc-bright-val");
  set_metric_label (overlay->brightness_value, "75%", 64, 2400);
  gtk_range_set_value (GTK_RANGE (overlay->brightness_scale),
                       overlay->dbus_compat != NULL ? ha_dbus_compat_get_brightness (overlay->dbus_compat) : 75);
  g_signal_connect (overlay->brightness_scale, "value-changed", G_CALLBACK (on_brightness_changed), overlay);

  gtk_box_append (GTK_BOX (bright_card), bright_ic);
  gtk_box_append (GTK_BOX (bright_card), GTK_WIDGET (overlay->brightness_scale));
  gtk_box_append (GTK_BOX (bright_card), GTK_WIDGET (overlay->brightness_value));

  gtk_box_set_homogeneous (GTK_BOX (row1), TRUE);
  gtk_box_append (GTK_BOX (row1),
                  make_cc_tile_btn ("audio-volume-muted-symbolic",
                                    zh ? "静音 / 取消" : "Audio Mute",
                                    "/api/v1/voice/audio/mute/toggle",
                                    NULL,
                                    overlay));
  gtk_box_append (GTK_BOX (row1),
                  make_cc_tile_btn ("weather-clear-night-symbolic",
                                    zh ? "夜间模式" : "Night Audio",
                                    "/api/v1/voice/audio/night/toggle",
                                    NULL,
                                    overlay));

  gtk_box_set_homogeneous (GTK_BOX (row2), TRUE);
  gtk_box_append (GTK_BOX (row2),
                  make_cc_tile_btn ("audio-volume-low-symbolic",
                                    zh ? "减小音量" : "Volume −",
                                    "/api/v1/voice/audio/volume/down",
                                    NULL,
                                    overlay));
  gtk_box_append (GTK_BOX (row2),
                  make_cc_tile_btn ("audio-volume-high-symbolic",
                                    zh ? "增大音量" : "Volume +",
                                    "/api/v1/voice/audio/volume/up",
                                    NULL,
                                    overlay));

  gtk_box_set_homogeneous (GTK_BOX (row3), TRUE);
  standby_btn = make_cc_tile_btn ("preferences-desktop-screensaver-symbolic",
                                  zh ? "待机" : "Standby",
                                  NULL,
                                  "hv-cc-tile-compact",
                                  overlay);
  sleep_btn = make_cc_tile_btn ("system-shutdown-symbolic",
                                zh ? "息屏" : "Sleep",
                                NULL,
                                "hv-cc-tile-compact",
                                overlay);
  layout_btn = make_cc_tile_btn ("view-grid-symbolic",
                                 zh ? "表盘" : "Faces",
                                 NULL,
                                 "hv-cc-tile-compact",
                                 overlay);
  set_btn = make_cc_tile_btn ("emblem-system-symbolic",
                              zh ? "设置" : "Settings",
                              NULL,
                              "hv-cc-tile-compact",
                              overlay);
  g_signal_connect (standby_btn, "clicked", G_CALLBACK (on_cc_standby_clicked), overlay);
  g_signal_connect (sleep_btn, "clicked", G_CALLBACK (on_sleep_clicked), overlay);
  g_signal_connect (layout_btn, "clicked", G_CALLBACK (on_cc_layout_clicked), overlay);
  g_signal_connect (set_btn, "clicked", G_CALLBACK (on_cc_settings_clicked), overlay);
  gtk_box_append (GTK_BOX (row3), standby_btn);
  gtk_box_append (GTK_BOX (row3), sleep_btn);
  gtk_box_append (GTK_BOX (row3), layout_btn);
  gtk_box_append (GTK_BOX (row3), set_btn);

  gtk_widget_set_size_request (handle_zone, 240, 20);
  gtk_widget_set_halign (handle_zone, GTK_ALIGN_CENTER);
  gtk_widget_set_halign (handle_pill, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (handle_pill, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (handle_pill, TRUE);
  gtk_widget_add_css_class (handle_pill, "hv-sheet-handle");
  gtk_box_append (GTK_BOX (handle_zone), handle_pill);
  {
    GtkGesture *drag = gtk_gesture_drag_new ();
    g_signal_connect (drag, "drag-begin", G_CALLBACK (on_cc_drag_begin), overlay);
    g_signal_connect (drag, "drag-update", G_CALLBACK (on_cc_drag_update), overlay);
    g_signal_connect (drag, "drag-end", G_CALLBACK (on_cc_drag_end), overlay);
    gtk_widget_add_controller (handle_zone, GTK_EVENT_CONTROLLER (drag));
  }

  gtk_box_append (GTK_BOX (box), hdr);
  gtk_box_append (GTK_BOX (box), status_strip);
  gtk_box_append (GTK_BOX (box), bright_card);
  gtk_box_append (GTK_BOX (box), row1);
  gtk_box_append (GTK_BOX (box), row2);
  gtk_box_append (GTK_BOX (box), row3);
  gtk_box_append (GTK_BOX (box), handle_zone);
  return box;
}

static void
sync_voice_phase_ui (HaLayerOverlay *overlay)
{
  static const char *const PHASE_CLASSES[] = {
    "hv-phase-idle",
    "hv-phase-listening",
    "hv-phase-stt",
    "hv-phase-thinking",
    "hv-phase-speaking",
    "hv-phase-paused",
    "hv-phase-error",
  };
  gboolean zh = ha_i18n_language_is_zh ();
  const char *phase_cls = "hv-phase-idle";
  const char *phase_text = zh ? "语音待命" : "ready";
  gboolean show_chips = TRUE;
  gboolean was_synced;

  if (overlay == NULL)
    return;
  if (overlay->voice_ui_synced && overlay->voice_ui_profile == overlay->voice_profile)
    return;
  was_synced = overlay->voice_ui_synced;
  overlay->voice_ui_synced = TRUE;
  overlay->voice_ui_profile = overlay->voice_profile;

  switch (overlay->voice_profile) {
  case HA_VOICE_MOTION_LISTENING:
    phase_cls = "hv-phase-listening";
    phase_text = zh ? "正在聆听" : "listening";
    show_chips = FALSE;
    break;
  case HA_VOICE_MOTION_STT:
    phase_cls = "hv-phase-stt";
    phase_text = zh ? "语音识别" : "transcribing";
    show_chips = FALSE;
    break;
  case HA_VOICE_MOTION_THINKING:
    phase_cls = "hv-phase-thinking";
    phase_text = zh ? "正在思考" : "thinking";
    show_chips = FALSE;
    break;
  case HA_VOICE_MOTION_SPEAKING:
    phase_cls = "hv-phase-speaking";
    phase_text = zh ? "正在播报" : "speaking";
    show_chips = FALSE;
    break;
  case HA_VOICE_MOTION_PAUSED:
    phase_cls = "hv-phase-paused";
    phase_text = zh ? "已暂停" : "paused";
    show_chips = TRUE;
    break;
  case HA_VOICE_MOTION_RESUME:
    phase_cls = "hv-phase-listening";
    phase_text = zh ? "继续聆听" : "resuming";
    show_chips = FALSE;
    break;
  case HA_VOICE_MOTION_ERROR:
    phase_cls = "hv-phase-error";
    phase_text = zh ? "连接异常" : "attention";
    show_chips = TRUE;
    break;
  case HA_VOICE_MOTION_IDLE:
  default:
    phase_cls = "hv-phase-idle";
    phase_text = zh ? "语音待命" : "ready";
    show_chips = TRUE;
    break;
  }

  for (guint i = 0; i < G_N_ELEMENTS (PHASE_CLASSES); i++) {
    if (overlay->voice_metro_root != NULL)
      gtk_widget_remove_css_class (overlay->voice_metro_root, PHASE_CLASSES[i]);
    if (overlay->voice_phase_pill != NULL)
      gtk_widget_remove_css_class (overlay->voice_phase_pill, PHASE_CLASSES[i]);
    if (overlay->voice_summary != NULL)
      gtk_widget_remove_css_class (GTK_WIDGET (overlay->voice_summary), PHASE_CLASSES[i]);
  }
  if (overlay->voice_metro_root != NULL)
    gtk_widget_add_css_class (overlay->voice_metro_root, phase_cls);
  if (overlay->voice_phase_pill != NULL)
    gtk_widget_add_css_class (overlay->voice_phase_pill, phase_cls);
  if (overlay->voice_summary != NULL)
    gtk_widget_add_css_class (GTK_WIDGET (overlay->voice_summary), phase_cls);
  if (overlay->voice_phase_label != NULL)
    gtk_label_set_text (overlay->voice_phase_label, phase_text);
  if (overlay->voice_chips_box != NULL)
    gtk_widget_set_visible (overlay->voice_chips_box, show_chips);
  {
    gboolean show_stop = (overlay->voice_profile == HA_VOICE_MOTION_SPEAKING ||
                          overlay->voice_profile == HA_VOICE_MOTION_THINKING);
    gboolean show_resume = (overlay->voice_profile == HA_VOICE_MOTION_PAUSED);
    if (overlay->voice_stop_btn != NULL)
      gtk_widget_set_visible (overlay->voice_stop_btn, show_stop);
    if (overlay->voice_resume_btn != NULL)
      gtk_widget_set_visible (overlay->voice_resume_btn, show_resume);
    if (overlay->voice_active_bar != NULL)
      gtk_widget_set_visible (overlay->voice_active_bar, show_stop || show_resume);
  }

  if (was_synced &&
      overlay->mode == HA_OVERLAY_MODE_VOICE &&
      overlay->voice_metro_stage != NULL) {
    HaMetroVoiceStage *stage = HA_METRO_VOICE_STAGE (overlay->voice_metro_stage);
    if (stage->anim_kind == METRO_ANIM_NONE)
      metro_voice_stage_start (stage, METRO_ANIM_CONTENT_SLIDE, overlay->reduced_motion);
  }
}

static void
on_metro_voice_close_clicked (GtkButton *btn, HaLayerOverlay *overlay)
{
  (void) btn;
  if (overlay == NULL)
    return;
  if (overlay->voice_metro_stage != NULL && !overlay->reduced_motion) {
    metro_voice_stage_start (HA_METRO_VOICE_STAGE (overlay->voice_metro_stage),
                             METRO_ANIM_EXIT_TURNSTILE, FALSE);
  } else {
    ha_layer_overlay_hide (overlay);
  }
}

static void
on_voice_chip_controls_clicked (GtkButton *btn, HaLayerOverlay *overlay)
{
  (void) btn;
  ha_layer_overlay_show_mode (overlay, HA_OVERLAY_MODE_CONTROLS);
}

static void
on_voice_chip_devices_clicked (GtkButton *btn, HaLayerOverlay *overlay)
{
  (void) btn;
  ha_layer_overlay_show_drawer (overlay, "devices");
}

static void
on_voice_chip_media_clicked (GtkButton *btn, HaLayerOverlay *overlay)
{
  (void) btn;
  ha_layer_overlay_show_drawer (overlay, "media");
}

static GtkWidget *
make_voice_shortcut_chip (const char *icon_name,
                          const char *label,
                          GCallback   cb,
                          gpointer    user_data)
{
  GtkWidget *btn = gtk_button_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *ic = gtk_image_new_from_icon_name (icon_name);
  GtkWidget *lbl = gtk_label_new (label);

  gtk_image_set_pixel_size (GTK_IMAGE (ic), 16);
  gtk_box_append (GTK_BOX (box), ic);
  gtk_box_append (GTK_BOX (box), lbl);
  gtk_button_set_child (GTK_BUTTON (btn), box);
  gtk_widget_add_css_class (btn, "hv-voice-chip");
  g_signal_connect (btn, "clicked", cb, user_data);
  return btn;
}

static GtkWidget *
make_metro_voice_tile (const char *icon_name,
                       const char *title,
                       const char *subtitle,
                       const char *tile_color_class,
                       GCallback   cb,
                       gpointer    user_data)
{
  GtkWidget *btn = gtk_button_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  GtkWidget *ic = gtk_image_new_from_icon_name (icon_name);
  GtkWidget *spacer = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *t_lbl = gtk_label_new (title);
  GtkWidget *s_lbl = gtk_label_new (subtitle);

  gtk_widget_set_hexpand (btn, TRUE);
  gtk_image_set_pixel_size (GTK_IMAGE (ic), 24);
  gtk_widget_set_halign (ic, GTK_ALIGN_START);
  gtk_widget_set_vexpand (spacer, TRUE);

  gtk_widget_add_css_class (t_lbl, "hv-metro-tile-title");
  gtk_label_set_xalign (GTK_LABEL (t_lbl), 0.0f);
  gtk_widget_add_css_class (s_lbl, "hv-metro-tile-sub");
  gtk_label_set_xalign (GTK_LABEL (s_lbl), 0.0f);

  gtk_box_append (GTK_BOX (box), ic);
  gtk_box_append (GTK_BOX (box), spacer);
  gtk_box_append (GTK_BOX (box), t_lbl);
  gtk_box_append (GTK_BOX (box), s_lbl);
  gtk_button_set_child (GTK_BUTTON (btn), box);

  gtk_widget_add_css_class (btn, "hv-voice-chip");
  gtk_widget_add_css_class (btn, "hv-metro-tile");
  if (tile_color_class != NULL && *tile_color_class != '\0')
    gtk_widget_add_css_class (btn, tile_color_class);
  g_signal_connect (btn, "clicked", cb, user_data);
  return btn;
}

static GtkWidget *
make_metro_appbar_btn (const char     *icon_name,
                       const char     *label,
                       const char     *endpoint,
                       HaLayerOverlay *overlay)
{
  GtkWidget *btn = gtk_button_new ();
  GtkWidget *col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 5);
  GtkWidget *ring = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *ic = gtk_image_new_from_icon_name (icon_name);
  GtkWidget *lbl = gtk_label_new (label);

  gtk_widget_set_halign (ring, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (ring, GTK_ALIGN_CENTER);
  gtk_widget_set_size_request (ring, 40, 40);
  gtk_widget_add_css_class (ring, "hv-metro-appbar-ring");
  gtk_image_set_pixel_size (GTK_IMAGE (ic), 17);
  gtk_widget_set_halign (ic, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (ic, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (ic, TRUE);
  gtk_box_append (GTK_BOX (ring), ic);

  gtk_widget_add_css_class (lbl, "hv-metro-appbar-label");
  gtk_widget_set_halign (lbl, GTK_ALIGN_CENTER);

  gtk_widget_set_halign (col, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (col), ring);
  gtk_box_append (GTK_BOX (col), lbl);
  gtk_button_set_child (GTK_BUTTON (btn), col);

  gtk_widget_add_css_class (btn, "hv-voice-dock-btn");
  if (endpoint != NULL)
    g_object_set_data_full (G_OBJECT (btn), "ha-endpoint", g_strdup (endpoint), g_free);
  g_signal_connect (btn, "clicked", G_CALLBACK (on_endpoint_clicked), overlay);
  return btn;
}

static GtkWidget *
build_voice_page (HaLayerOverlay *overlay)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *root = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *stage_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *hdr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16);
  GtkWidget *title_col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *close_btn = gtk_button_new_from_icon_name ("window-close-symbolic");
  GtkWidget *phase_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
  GtkWidget *main_split = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 48);
  GtkWidget *transcript_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);
  GtkWidget *visual_col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *dock = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *dock_inner = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 28);
  HaMetroVoiceStage *stage_w;

  overlay->voice_metro_root = root;
  gtk_widget_add_css_class (root, "hv-metro-voice-root");
  gtk_widget_set_hexpand (root, TRUE);
  gtk_widget_set_vexpand (root, TRUE);

  overlay->voice_progress_bar = GTK_DRAWING_AREA (gtk_drawing_area_new ());
  gtk_widget_set_hexpand (GTK_WIDGET (overlay->voice_progress_bar), TRUE);
  gtk_drawing_area_set_content_height (overlay->voice_progress_bar, 6);
  gtk_drawing_area_set_draw_func (overlay->voice_progress_bar, on_voice_progress_draw, overlay, NULL);
  gtk_widget_add_css_class (GTK_WIDGET (overlay->voice_progress_bar), "hv-metro-progress-strip");

  overlay->voice_metro_stage = g_object_new (HA_TYPE_METRO_VOICE_STAGE, NULL);
  gtk_widget_set_hexpand (overlay->voice_metro_stage, TRUE);
  gtk_widget_set_vexpand (overlay->voice_metro_stage, TRUE);
  stage_w = HA_METRO_VOICE_STAGE (overlay->voice_metro_stage);
  stage_w->owner = overlay;
  stage_w->child = stage_box;
  gtk_widget_set_parent (stage_box, overlay->voice_metro_stage);
  gtk_widget_set_hexpand (stage_box, TRUE);
  gtk_widget_set_vexpand (stage_box, TRUE);

  /* A. Top Panorama Header */
  gtk_widget_add_css_class (hdr, "hv-metro-voice-header");
  gtk_widget_set_hexpand (title_col, TRUE);
  overlay->voice_metro_kicker = GTK_LABEL (gtk_label_new (zh ? "语音指令 · KUKUI" : "KUKUI VOICE"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->voice_metro_kicker), "hv-metro-kicker");
  gtk_label_set_xalign (overlay->voice_metro_kicker, 0.0f);

  overlay->voice_phase_pill = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (overlay->voice_phase_pill, "hv-voice-phase-pill");
  gtk_widget_set_valign (overlay->voice_phase_pill, GTK_ALIGN_CENTER);

  overlay->voice_phase_dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_size_request (overlay->voice_phase_dot, 5, 44);
  gtk_widget_set_valign (overlay->voice_phase_dot, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (overlay->voice_phase_dot, "hv-voice-phase-dot");

  overlay->voice_phase_label = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->voice_phase_label), "hv-voice-phase-label");
  gtk_label_set_xalign (overlay->voice_phase_label, 0.0f);

  gtk_box_append (GTK_BOX (phase_box), overlay->voice_phase_dot);
  gtk_box_append (GTK_BOX (phase_box), GTK_WIDGET (overlay->voice_phase_label));
  gtk_box_append (GTK_BOX (overlay->voice_phase_pill), phase_box);

  gtk_box_append (GTK_BOX (title_col), GTK_WIDGET (overlay->voice_metro_kicker));
  gtk_box_append (GTK_BOX (title_col), overlay->voice_phase_pill);

  gtk_widget_add_css_class (close_btn, "hv-metro-close-btn");
  gtk_widget_set_valign (close_btn, GTK_ALIGN_CENTER);
  g_signal_connect (close_btn, "clicked", G_CALLBACK (on_metro_voice_close_clicked), overlay);

  gtk_box_append (GTK_BOX (hdr), title_col);
  gtk_box_append (GTK_BOX (hdr), close_btn);

  /* B. Split 2-Column Panorama Content */
  gtk_widget_add_css_class (main_split, "hv-metro-voice-main");
  gtk_widget_set_hexpand (main_split, TRUE);
  gtk_widget_set_vexpand (main_split, TRUE);

  overlay->voice_user_query = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->voice_user_query), "hv-voice-user-query");
  gtk_label_set_xalign (overlay->voice_user_query, 0.0f);
  gtk_label_set_justify (overlay->voice_user_query, GTK_JUSTIFY_LEFT);
  gtk_label_set_wrap (overlay->voice_user_query, TRUE);
  gtk_label_set_lines (overlay->voice_user_query, 2);
  gtk_label_set_ellipsize (overlay->voice_user_query, PANGO_ELLIPSIZE_END);
  gtk_widget_set_visible (GTK_WIDGET (overlay->voice_user_query), FALSE);

  overlay->voice_summary = GTK_LABEL (gtk_label_new (zh ? "语音助手已就绪" : "Voice assistant ready"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->voice_summary), "hv-voice-transcript");
  gtk_label_set_xalign (overlay->voice_summary, 0.0f);
  gtk_label_set_justify (overlay->voice_summary, GTK_JUSTIFY_LEFT);
  gtk_label_set_wrap (overlay->voice_summary, TRUE);
  gtk_label_set_lines (overlay->voice_summary, 5);
  gtk_label_set_ellipsize (overlay->voice_summary, PANGO_ELLIPSIZE_END);

  overlay->voice_detail = GTK_LABEL (gtk_label_new (zh ? "说唤醒词开始对话，或点按下方动态磁贴" : "Say the wake word to talk, or tap a live tile below"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->voice_detail), "hv-voice-sub");
  gtk_label_set_xalign (overlay->voice_detail, 0.0f);
  gtk_label_set_justify (overlay->voice_detail, GTK_JUSTIFY_LEFT);
  gtk_label_set_wrap (overlay->voice_detail, TRUE);
  gtk_label_set_lines (overlay->voice_detail, 2);
  gtk_label_set_ellipsize (overlay->voice_detail, PANGO_ELLIPSIZE_END);

  overlay->voice_active_bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_widget_add_css_class (overlay->voice_active_bar, "hv-voice-active-bar");
  gtk_widget_set_halign (overlay->voice_active_bar, GTK_ALIGN_START);
  gtk_widget_set_visible (overlay->voice_active_bar, FALSE);

  overlay->voice_stop_btn = make_voice_shortcut_chip ("media-playback-stop-symbolic",
                                                      zh ? "停止播报" : "Stop",
                                                      G_CALLBACK (on_endpoint_clicked),
                                                      overlay);
  gtk_widget_add_css_class (overlay->voice_stop_btn, "hv-voice-action-stop");
  g_object_set_data_full (G_OBJECT (overlay->voice_stop_btn), "ha-endpoint",
                          g_strdup ("/api/v1/voice/barge-in"), g_free);
  gtk_widget_set_visible (overlay->voice_stop_btn, FALSE);
  gtk_box_append (GTK_BOX (overlay->voice_active_bar), overlay->voice_stop_btn);

  overlay->voice_resume_btn = make_voice_shortcut_chip ("kukui-play-symbolic",
                                                        zh ? "恢复唤醒" : "Resume",
                                                        G_CALLBACK (on_endpoint_clicked),
                                                        overlay);
  gtk_widget_add_css_class (overlay->voice_resume_btn, "hv-voice-action-resume");
  g_object_set_data_full (G_OBJECT (overlay->voice_resume_btn), "ha-endpoint",
                          g_strdup ("/api/v1/voice/resume"), g_free);
  gtk_widget_set_visible (overlay->voice_resume_btn, FALSE);
  gtk_box_append (GTK_BOX (overlay->voice_active_bar), overlay->voice_resume_btn);

  gtk_widget_add_css_class (transcript_box, "hv-voice-transcript-stage");
  gtk_widget_set_hexpand (transcript_box, TRUE);
  gtk_widget_set_valign (transcript_box, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (transcript_box), GTK_WIDGET (overlay->voice_user_query));
  gtk_box_append (GTK_BOX (transcript_box), GTK_WIDGET (overlay->voice_summary));
  gtk_box_append (GTK_BOX (transcript_box), GTK_WIDGET (overlay->voice_detail));
  gtk_box_append (GTK_BOX (transcript_box), overlay->voice_active_bar);

  overlay->voice_canvas = GTK_DRAWING_AREA (gtk_drawing_area_new ());
  gtk_drawing_area_set_content_width (overlay->voice_canvas, 340);
  gtk_drawing_area_set_content_height (overlay->voice_canvas, 280);
  gtk_drawing_area_set_draw_func (overlay->voice_canvas, on_voice_draw, overlay, NULL);

  gtk_widget_add_css_class (visual_col, "hv-metro-visual-col");
  gtk_widget_set_valign (visual_col, GTK_ALIGN_CENTER);
  gtk_widget_set_halign (visual_col, GTK_ALIGN_END);
  gtk_box_append (GTK_BOX (visual_col), GTK_WIDGET (overlay->voice_canvas));

  gtk_box_append (GTK_BOX (main_split), transcript_box);
  gtk_box_append (GTK_BOX (main_split), visual_col);

  /* C. Vibrant Flat 0px Metro Live Tiles Row */
  overlay->voice_chips_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_box_set_homogeneous (GTK_BOX (overlay->voice_chips_box), TRUE);
  gtk_widget_add_css_class (overlay->voice_chips_box, "hv-voice-chips");
  gtk_widget_add_css_class (overlay->voice_chips_box, "hv-metro-tiles-row");
  gtk_box_append (GTK_BOX (overlay->voice_chips_box),
                  make_metro_voice_tile ("emblem-system-symbolic",
                                         zh ? "控制中心" : "Controls",
                                         zh ? "快捷开关与亮度" : "Quick toggles",
                                         "hv-metro-tile-cobalt",
                                         G_CALLBACK (on_voice_chip_controls_clicked),
                                         overlay));
  gtk_box_append (GTK_BOX (overlay->voice_chips_box),
                  make_metro_voice_tile ("kukui-light-symbolic",
                                         zh ? "全屋设备" : "Devices",
                                         zh ? "灯光与环境控制" : "Lights & climate",
                                         "hv-metro-tile-teal",
                                         G_CALLBACK (on_voice_chip_devices_clicked),
                                         overlay));
  gtk_box_append (GTK_BOX (overlay->voice_chips_box),
                  make_metro_voice_tile ("kukui-media-symbolic",
                                         zh ? "媒体控制" : "Media",
                                         zh ? "播放与音源切换" : "Playback & source",
                                         "hv-metro-tile-magenta",
                                         G_CALLBACK (on_voice_chip_media_clicked),
                                         overlay));
  {
    GtkWidget *pause_tile = make_metro_voice_tile ("kukui-pause-symbolic",
                                                   zh ? "暂停唤醒" : "Pause Wake",
                                                   zh ? "静默待机模式" : "Hold microphone",
                                                   "hv-metro-tile-orange",
                                                   G_CALLBACK (on_endpoint_clicked),
                                                   overlay);
    g_object_set_data_full (G_OBJECT (pause_tile), "ha-endpoint",
                            g_strdup ("/api/v1/voice/pause"), g_free);
    gtk_box_append (GTK_BOX (overlay->voice_chips_box), pause_tile);
  }

  /* D. Flush Bottom Windows Phone / Metro AppBar */
  gtk_widget_add_css_class (dock, "hv-voice-dock");
  gtk_widget_add_css_class (dock, "hv-metro-appbar");
  gtk_widget_set_hexpand (dock, TRUE);
  gtk_widget_set_vexpand (dock, FALSE);
  gtk_widget_set_valign (dock, GTK_ALIGN_END);
  gtk_widget_set_halign (dock_inner, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (dock_inner, TRUE);
  gtk_box_set_homogeneous (GTK_BOX (dock_inner), TRUE);

  overlay->voice_mute_btn = make_metro_appbar_btn ("audio-volume-muted-symbolic",
                                                   zh ? "静音" : "mute",
                                                   "/api/v1/voice/audio/mute/toggle",
                                                   overlay);
  overlay->voice_night_btn = make_metro_appbar_btn ("weather-clear-night-symbolic",
                                                    zh ? "夜间" : "night",
                                                    "/api/v1/voice/audio/night/toggle",
                                                    overlay);
  gtk_box_append (GTK_BOX (dock_inner), overlay->voice_mute_btn);
  gtk_box_append (GTK_BOX (dock_inner), overlay->voice_night_btn);
  gtk_box_append (GTK_BOX (dock_inner),
                  make_metro_appbar_btn ("audio-volume-low-symbolic",
                                         zh ? "音量 −" : "vol −",
                                         "/api/v1/voice/audio/volume/down",
                                         overlay));
  gtk_box_append (GTK_BOX (dock_inner),
                  make_metro_appbar_btn ("audio-volume-high-symbolic",
                                         zh ? "音量 +" : "vol +",
                                         "/api/v1/voice/audio/volume/up",
                                         overlay));
  gtk_box_append (GTK_BOX (dock), dock_inner);

  gtk_box_append (GTK_BOX (stage_box), hdr);
  gtk_box_append (GTK_BOX (stage_box), main_split);
  gtk_box_append (GTK_BOX (stage_box), overlay->voice_chips_box);
  gtk_box_append (GTK_BOX (stage_box), dock);

  gtk_box_append (GTK_BOX (root), GTK_WIDGET (overlay->voice_progress_bar));
  gtk_box_append (GTK_BOX (root), overlay->voice_metro_stage);

  sync_voice_phase_ui (overlay);
  return root;
}

static GtkWidget *
build_drawer_apps_tab (HaLayerOverlay *overlay)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);
  GtkWidget *rec_lbl = gtk_label_new (zh ? "正在运行" : "Running Apps");
  GtkWidget *rec_scroll = gtk_scrolled_window_new ();
  GtkWidget *scroll = gtk_scrolled_window_new ();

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

  gtk_widget_set_vexpand (scroll, TRUE);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), GTK_WIDGET (overlay->apps_grid));

  gtk_box_append (GTK_BOX (box), overlay->recents_section);
  gtk_box_append (GTK_BOX (box), GTK_WIDGET (overlay->apps_search));
  gtk_box_append (GTK_BOX (box), scroll);
  return box;
}

static void render_drawer_devices (HaLayerOverlay *overlay);

static void
on_drawer_card_detail_clicked (GtkButton *btn, HaLayerOverlay *overlay)
{
  JsonNode *node = g_object_get_data (G_OBJECT (btn), "ha-card-node");
  if (node != NULL && JSON_NODE_HOLDS_OBJECT (node))
    ha_layer_overlay_show_device_card (overlay, json_node_get_object (node));
}

static void
on_drawer_card_primary_released (GtkGestureClick *gesture,
                                 int              n_press,
                                 double           x,
                                 double           y,
                                 HaLayerOverlay  *overlay)
{
  GtkWidget *tile = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (gesture));
  const char *payload = g_object_get_data (G_OBJECT (tile), "ha-primary-payload");
  (void) n_press;

  if (payload != NULL && x >= 0 && y >= 0 &&
      x <= gtk_widget_get_width (tile) && y <= gtk_widget_get_height (tile)) {
    ha_agent_client_post_json_async (G_OBJECT (tile),
                                     "/dashboard/action",
                                     payload,
                                     overlay->cancellable,
                                     on_device_action_done,
                                     overlay);
  }
}

static void
on_drawer_room_tab_clicked (GtkButton *btn, HaLayerOverlay *overlay)
{
  const char *pid = g_object_get_data (G_OBJECT (btn), "ha-page-id");
  if (pid == NULL)
    return;
  g_free (overlay->drawer_room_id);
  overlay->drawer_room_id = g_strdup (pid);
  render_drawer_devices (overlay);
}

static GtkWidget *
build_drawer_device_card (HaLayerOverlay *overlay, JsonObject *card)
{
  GtkWidget *card_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *header = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *footer = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *actions_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *icon, *more_btn;
  GtkWidget *title, *value, *detail;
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
  JsonNode *cnode = json_node_new (JSON_NODE_OBJECT);

  json_node_set_object (cnode, card);
  gtk_widget_add_css_class (card_box, "hv-drawer-card");
  gtk_widget_add_css_class (card_box, "bento-device-inner");
  if (active)
    gtk_widget_add_css_class (card_box, "active");
  if (!available)
    gtk_widget_add_css_class (card_box, "unavailable");
  if (pending)
    gtk_widget_add_css_class (card_box, "pending");

  GtkWidget *icon_badge = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  icon = gtk_image_new_from_icon_name (*icon_name ? icon_name : "kukui-sensor-symbolic");
  gtk_image_set_pixel_size (GTK_IMAGE (icon), 18);
  gtk_widget_set_size_request (icon, 32, 32);
  gtk_widget_set_halign (icon, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (icon, GTK_ALIGN_CENTER);
  gtk_widget_set_size_request (icon_badge, 32, 32);
  gtk_widget_set_hexpand (icon_badge, FALSE);
  gtk_widget_set_vexpand (icon_badge, FALSE);
  gtk_widget_set_halign (icon_badge, GTK_ALIGN_START);
  gtk_widget_set_valign (icon_badge, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (icon_badge, "hv-drawer-card-icon");
  gtk_box_append (GTK_BOX (icon_badge), icon);

  title = gtk_label_new (ha_dashboard_string (card, "title"));
  gtk_label_set_xalign (GTK_LABEL (title), 0.0f);
  gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (title, TRUE);
  gtk_widget_add_css_class (title, "bento-card-head");

  more_btn = gtk_button_new_from_icon_name ("open-menu-symbolic");
  gtk_widget_add_css_class (more_btn, "bento-detail-btn");
  g_object_set_data_full (G_OBJECT (more_btn), "ha-card-node", cnode, (GDestroyNotify) json_node_free);
  g_signal_connect (more_btn, "clicked", G_CALLBACK (on_drawer_card_detail_clicked), overlay);

  gtk_box_append (GTK_BOX (header), icon_badge);
  gtk_box_append (GTK_BOX (header), title);
  gtk_box_append (GTK_BOX (header), more_btn);
  gtk_box_append (GTK_BOX (card_box), header);

  value = gtk_label_new (*val_str ? val_str : "--");
  gtk_label_set_xalign (GTK_LABEL (value), 0.0f);
  gtk_label_set_ellipsize (GTK_LABEL (value), PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (value, "bento-device-value");
  set_metric_label (GTK_LABEL (value), *val_str ? val_str : "--", 58, 3000);
  gtk_box_append (GTK_BOX (card_box), value);

  detail = gtk_label_new (*det_str ? det_str : " ");
  gtk_label_set_xalign (GTK_LABEL (detail), 0.0f);
  gtk_label_set_ellipsize (GTK_LABEL (detail), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (detail, TRUE);
  gtk_widget_add_css_class (detail, "bento-card-meta");
  gtk_box_append (GTK_BOX (footer), detail);

  for (guint a = 0; actions != NULL && a < json_array_get_length (actions); a++) {
    JsonObject *act = json_array_get_object_element (actions, a);
    const char *act_id = ha_dashboard_string (act, "id");
    const char *act_icon = ha_dashboard_string (act, "icon");
    GtkWidget *btn = gtk_button_new_from_icon_name (*act_icon ? act_icon : "kukui-power-symbolic");

    if (ha_dashboard_bool (act, "primary") && primary_id == NULL)
      primary_id = act_id;

    gtk_widget_add_css_class (btn, "bento-action-btn");
    gtk_widget_set_sensitive (btn, can_act);
    g_object_set_data_full (G_OBJECT (btn),
                            "ha-action-payload",
                            build_device_action_payload (card_id, act_id),
                            g_free);
    g_signal_connect (btn, "clicked", G_CALLBACK (on_device_action_clicked), overlay);
    gtk_box_append (GTK_BOX (actions_box), btn);
  }

  gtk_box_append (GTK_BOX (footer), actions_box);
  gtk_box_append (GTK_BOX (card_box), footer);

  if (can_act && primary_id != NULL) {
    GtkGesture *click = gtk_gesture_click_new ();
    g_object_set_data_full (G_OBJECT (card_box),
                            "ha-primary-payload",
                            build_device_action_payload (card_id, primary_id),
                            g_free);
    g_signal_connect (click, "released", G_CALLBACK (on_drawer_card_primary_released), overlay);
    gtk_widget_add_controller (card_box, GTK_EVENT_CONTROLLER (click));
  }

  return card_box;
}

static void
sync_drawer_env_strip (HaLayerOverlay *overlay)
{
  JsonObject *weather, *room;
  gboolean zh = ha_i18n_language_is_zh ();
  gboolean ha_live;
  gboolean show_strip = FALSE;

  if (overlay->drawer_env_strip == NULL)
    return;

  if (overlay->drawer_root == NULL) {
    gtk_widget_set_visible (overlay->drawer_env_strip, FALSE);
    return;
  }

  ha_live = ha_dashboard_bool (overlay->drawer_root, "ha_available");
  weather = ha_dashboard_object (overlay->drawer_root, "weather");
  room = ha_dashboard_object (overlay->drawer_root, "room");

  if (weather != NULL) {
    const char *wicon = ha_dashboard_string (weather, "icon");
    const char *wcond = ha_dashboard_string (weather, "condition");
    const char *wtemp = ha_dashboard_string (weather, "temperature");
    const char *wdet = ha_dashboard_string (weather, "detail");
    const char *whint = ha_dashboard_string (weather, "hint");
    g_autoptr (GString) w_main = g_string_new (zh ? "室外天气" : "Weather");
    g_autoptr (GString) w_sub = g_string_new ("");

    if (*wcond != '\0' || *wtemp != '\0') {
      g_string_assign (w_main, "");
      if (*wcond != '\0')
        g_string_append (w_main, wcond);
      if (*wtemp != '\0') {
        if (w_main->len > 0)
          g_string_append_c (w_main, ' ');
        g_string_append (w_main, wtemp);
      }
      show_strip = TRUE;
    }
    if (*wdet != '\0')
      g_string_append (w_sub, wdet);
    if (*whint != '\0') {
      if (w_sub->len > 0)
        g_string_append (w_sub, " · ");
      g_string_append (w_sub, whint);
    }
    if (!ha_live && w_sub->len == 0)
      g_string_assign (w_sub, zh ? "等待同步" : "Waiting");

    if (overlay->drawer_env_w_icon != NULL)
      gtk_image_set_from_icon_name (overlay->drawer_env_w_icon,
                                    *wicon ? wicon : "kukui-weather-sunny-symbolic");
    if (overlay->drawer_env_w_main != NULL)
      gtk_label_set_text (overlay->drawer_env_w_main, w_main->str);
    if (overlay->drawer_env_w_sub != NULL) {
      gtk_label_set_text (overlay->drawer_env_w_sub, w_sub->str);
      gtk_widget_set_visible (GTK_WIDGET (overlay->drawer_env_w_sub), w_sub->len > 0);
    }
  }

  if (room != NULL) {
    const char *rtitle = ha_dashboard_string (room, "title");
    const char *rtemp = ha_dashboard_string (room, "temperature");
    const char *rdet = ha_dashboard_string (room, "detail");
    const char *room_name = *rtitle ? rtitle : (zh ? "室内" : "Indoor");
    g_autofree char *r_main = (*rtemp != '\0' && g_strcmp0 (rtemp, "--") != 0)
      ? g_strdup_printf ("%s %s", room_name, rtemp)
      : g_strdup (room_name);

    if (*rtemp != '\0' && g_strcmp0 (rtemp, "--") != 0)
      show_strip = TRUE;

    if (overlay->drawer_env_r_main != NULL)
      gtk_label_set_text (overlay->drawer_env_r_main, r_main);
    if (overlay->drawer_env_r_sub != NULL) {
      gtk_label_set_text (overlay->drawer_env_r_sub, rdet);
      gtk_widget_set_visible (GTK_WIDGET (overlay->drawer_env_r_sub), *rdet != '\0');
    }
  }

  gtk_widget_set_visible (overlay->drawer_env_strip, show_strip);
}

static void
render_drawer_devices (HaLayerOverlay *overlay)
{
  JsonArray *pages, *cards;
  JsonObject *page;
  g_autoptr (GString) sig = g_string_new ("");
  GtkWidget *child;
  const char *active_id;

  sync_drawer_env_strip (overlay);

  if (overlay->drawer_devices_grid == NULL)
    return;

  if (overlay->drawer_root == NULL) {
    gtk_flow_box_remove_all (overlay->drawer_devices_grid);
    if (overlay->drawer_devices_empty != NULL)
      gtk_widget_set_visible (overlay->drawer_devices_empty, TRUE);
    return;
  }

  pages = ha_dashboard_array (overlay->drawer_root, "pages");
  if (pages == NULL || json_array_get_length (pages) == 0) {
    gtk_flow_box_remove_all (overlay->drawer_devices_grid);
    if (overlay->drawer_devices_empty != NULL)
      gtk_widget_set_visible (overlay->drawer_devices_empty, TRUE);
    return;
  }

  if (overlay->drawer_devices_empty != NULL)
    gtk_widget_set_visible (overlay->drawer_devices_empty, FALSE);

  page = json_array_get_object_element (pages, 0);
  for (guint p = 0; p < json_array_get_length (pages); p++) {
    JsonObject *cand = json_array_get_object_element (pages, p);
    const char *pid = ha_dashboard_string (cand, "id");
    g_string_append_printf (sig, "%s:%s|", pid, ha_dashboard_string (cand, "title"));
    if (g_strcmp0 (overlay->drawer_room_id, pid) == 0)
      page = cand;
  }
  active_id = ha_dashboard_string (page, "id");

  if (g_strcmp0 (sig->str, overlay->drawer_room_sig) != 0) {
    g_free (overlay->drawer_room_sig);
    overlay->drawer_room_sig = g_strdup (sig->str);
    while ((child = gtk_widget_get_first_child (overlay->drawer_rooms_nav)) != NULL)
      gtk_box_remove (GTK_BOX (overlay->drawer_rooms_nav), child);
    for (guint p = 0; p < json_array_get_length (pages); p++) {
      JsonObject *cand = json_array_get_object_element (pages, p);
      const char *pid = ha_dashboard_string (cand, "id");
      const char *ptitle = ha_dashboard_string (cand, "title");
      GtkWidget *btn = gtk_button_new_with_label (*ptitle ? ptitle : pid);
      gtk_widget_add_css_class (btn, "ha-pill-button");
      g_object_set_data_full (G_OBJECT (btn), "ha-page-id", g_strdup (pid), g_free);
      g_signal_connect (btn, "clicked", G_CALLBACK (on_drawer_room_tab_clicked), overlay);
      gtk_box_append (GTK_BOX (overlay->drawer_rooms_nav), btn);
    }
  }

  for (child = gtk_widget_get_first_child (overlay->drawer_rooms_nav);
       child != NULL;
       child = gtk_widget_get_next_sibling (child)) {
    const char *pid = g_object_get_data (G_OBJECT (child), "ha-page-id");
    if (g_strcmp0 (pid, active_id) == 0)
      gtk_widget_add_css_class (child, "active");
    else
      gtk_widget_remove_css_class (child, "active");
  }

  gtk_flow_box_remove_all (overlay->drawer_devices_grid);
  cards = ha_dashboard_array (page, "cards");
  for (guint c = 0; cards != NULL && c < json_array_get_length (cards); c++) {
    JsonObject *card = json_array_get_object_element (cards, c);
    gtk_flow_box_append (overlay->drawer_devices_grid, build_drawer_device_card (overlay, card));
  }
}

static void
render_drawer_media (HaLayerOverlay *overlay)
{
  gboolean zh = ha_i18n_language_is_zh ();
  JsonArray *pages;
  JsonObject *media_card = NULL;
  GtkWidget *child;

  if (overlay->drawer_media_title == NULL || overlay->drawer_root == NULL)
    return;

  pages = ha_dashboard_array (overlay->drawer_root, "pages");
  for (guint p = 0; pages != NULL && p < json_array_get_length (pages) && media_card == NULL; p++) {
    JsonArray *cards = ha_dashboard_array (json_array_get_object_element (pages, p), "cards");
    for (guint c = 0; cards != NULL && c < json_array_get_length (cards); c++) {
      JsonObject *card = json_array_get_object_element (cards, c);
      if (g_strcmp0 (ha_dashboard_string (card, "type"), "media") == 0) {
        media_card = card;
        break;
      }
    }
  }

  while ((child = gtk_widget_get_first_child (overlay->drawer_media_actions_box)) != NULL)
    gtk_box_remove (GTK_BOX (overlay->drawer_media_actions_box), child);

  if (media_card == NULL) {
    gtk_label_set_text (overlay->drawer_media_title, "HomePod mini");
    gtk_label_set_text (overlay->drawer_media_state, zh ? "空闲" : "Idle");
    gtk_label_set_text (overlay->drawer_media_detail, zh ? "暂无正在播放的媒体" : "No active media session");
    return;
  }

  {
    const char *m_id = ha_dashboard_string (media_card, "id");
    const char *m_title = ha_dashboard_string (media_card, "title");
    const char *m_val = ha_dashboard_string (media_card, "value");
    const char *m_det = ha_dashboard_string (media_card, "detail");
    JsonArray *m_acts = ha_dashboard_array (media_card, "actions");

    gtk_label_set_text (overlay->drawer_media_title, *m_title ? m_title : "Media");
    gtk_label_set_text (overlay->drawer_media_state, *m_val ? m_val : "--");
    gtk_label_set_text (overlay->drawer_media_detail, *m_det ? m_det : "");

    for (guint a = 0; m_acts != NULL && a < json_array_get_length (m_acts); a++) {
      JsonObject *act = json_array_get_object_element (m_acts, a);
      const char *aid = ha_dashboard_string (act, "id");
      const char *aicon = ha_dashboard_string (act, "icon");
      GtkWidget *btn = gtk_button_new_from_icon_name (*aicon ? aicon : "kukui-play-symbolic");
      gtk_widget_add_css_class (btn, "bento-action-btn");
      g_object_set_data_full (G_OBJECT (btn),
                              "ha-action-payload",
                              build_device_action_payload (m_id, aid),
                              g_free);
      g_signal_connect (btn, "clicked", G_CALLBACK (on_device_action_clicked), overlay);
      gtk_box_append (GTK_BOX (overlay->drawer_media_actions_box), btn);
    }
  }
}

static void
on_drawer_tab_clicked (GtkButton *btn, HaLayerOverlay *overlay)
{
  const char *tab = g_object_get_data (G_OBJECT (btn), "ha-drawer-tab");
  if (tab != NULL)
    ha_layer_overlay_show_drawer (overlay, tab);
}

static void
on_drawer_drag_begin (GtkGestureDrag *gesture, double x, double y, HaLayerOverlay *overlay)
{
  (void) gesture;
  ha_velocity_tracker_reset (&overlay->drawer_drag_vel);
  ha_velocity_tracker_add (&overlay->drawer_drag_vel, g_get_monotonic_time (), x, y);
  if (overlay->sheet_holder != NULL)
    overlay_sheet_stop (HA_OVERLAY_SHEET (overlay->sheet_holder));
}

static void
on_drawer_drag_update (GtkGestureDrag *gesture, double dx, double dy, HaLayerOverlay *overlay)
{
  HaOverlaySheet *sheet;
  (void) dx;
  if (fabs (dy) >= 10.0)
    gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  ha_velocity_tracker_add (&overlay->drawer_drag_vel, g_get_monotonic_time (), dx, dy);
  if (overlay->sheet_holder == NULL)
    return;
  sheet = HA_OVERLAY_SHEET (overlay->sheet_holder);
  sheet->offset_y = (dy >= 0.0) ? dy : ha_rubber_band (dy, 180.0, 0.55);
  gtk_widget_queue_draw (overlay->sheet_holder);
}

static void
on_drawer_drag_end (GtkGestureDrag *gesture, double dx, double dy, HaLayerOverlay *overlay)
{
  HaOverlaySheet *sheet;
  double vy = 0.0;
  double proj;
  (void) gesture;
  (void) dx;
  (void) dy;
  if (overlay->sheet_holder == NULL)
    return;
  sheet = HA_OVERLAY_SHEET (overlay->sheet_holder);
  ha_velocity_tracker_get (&overlay->drawer_drag_vel, NULL, &vy);
  proj = sheet->offset_y + CLAMP (vy, -4000.0, 4000.0) * 0.14;
  if (proj > 120.0)
    overlay_sheet_start (sheet, 520.0, vy, TRUE);
  else
    overlay_sheet_start (sheet, 0.0, vy, FALSE);
}

static GtkWidget *
build_drawer_page (HaLayerOverlay *overlay)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);
  GtkWidget *handle_zone = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *handle_pill = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *hdr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *tabs = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  GtkWidget *faces_btn = gtk_button_new_with_label (zh ? "表盘" : "Faces");
  GtkWidget *standby_btn = gtk_button_new_with_label (zh ? "待机" : "Standby");
  GtkWidget *close_btn = make_close_btn (overlay);
  static const char *const TAB_IDS[4] = { "devices", "media", "apps", "settings" };
  const char *tabs_zh[4] = { "设备", "媒体", "应用", "设置" };
  const char *tabs_en[4] = { "Devices", "Media", "Apps", "Settings" };

  gtk_widget_set_size_request (handle_zone, 360, 22);
  gtk_widget_set_halign (handle_zone, GTK_ALIGN_CENTER);
  gtk_widget_set_halign (handle_pill, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (handle_pill, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (handle_pill, TRUE);
  gtk_widget_add_css_class (handle_pill, "hv-sheet-handle");
  gtk_box_append (GTK_BOX (handle_zone), handle_pill);
  {
    GtkGesture *drag = gtk_gesture_drag_new ();
    g_signal_connect (drag, "drag-begin", G_CALLBACK (on_drawer_drag_begin), overlay);
    g_signal_connect (drag, "drag-update", G_CALLBACK (on_drawer_drag_update), overlay);
    g_signal_connect (drag, "drag-end", G_CALLBACK (on_drawer_drag_end), overlay);
    gtk_widget_add_controller (handle_zone, GTK_EVENT_CONTROLLER (drag));
  }

  gtk_widget_add_css_class (tabs, "hv-drawer-tabs");
  gtk_widget_set_hexpand (tabs, TRUE);
  gtk_widget_set_halign (tabs, GTK_ALIGN_START);
  for (int i = 0; i < 4; i++) {
    GtkWidget *tbtn = gtk_button_new_with_label (zh ? tabs_zh[i] : tabs_en[i]);
    gtk_widget_add_css_class (tbtn, "hv-drawer-tab");
    g_object_set_data (G_OBJECT (tbtn), "ha-drawer-tab", (gpointer) TAB_IDS[i]);
    g_signal_connect (tbtn, "clicked", G_CALLBACK (on_drawer_tab_clicked), overlay);
    overlay->drawer_tab_btns[i] = tbtn;
    gtk_box_append (GTK_BOX (tabs), tbtn);
  }

  gtk_widget_add_css_class (faces_btn, "ha-pill-button");
  gtk_widget_add_css_class (standby_btn, "ha-pill-button");
  g_signal_connect (faces_btn, "clicked", G_CALLBACK (on_cc_layout_clicked), overlay);
  g_signal_connect (standby_btn, "clicked", G_CALLBACK (on_cc_standby_clicked), overlay);
  gtk_box_append (GTK_BOX (hdr), tabs);
  gtk_box_append (GTK_BOX (hdr), faces_btn);
  gtk_box_append (GTK_BOX (hdr), standby_btn);
  gtk_box_append (GTK_BOX (hdr), close_btn);

  overlay->drawer_stack = GTK_STACK (gtk_stack_new ());
  gtk_stack_set_transition_type (overlay->drawer_stack, GTK_STACK_TRANSITION_TYPE_CROSSFADE);
  gtk_stack_set_transition_duration (overlay->drawer_stack, 150);
  gtk_widget_set_hexpand (GTK_WIDGET (overlay->drawer_stack), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (overlay->drawer_stack), TRUE);

  /* Tab 0: Devices & Rooms */
  {
    GtkWidget *dev_page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);
    GtkWidget *dev_scroll = gtk_scrolled_window_new ();
    GtkWidget *env_strip = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
    GtkWidget *w_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *w_text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget *env_div = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *r_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *r_text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget *r_icon = gtk_image_new_from_icon_name ("kukui-climate-symbolic");

    overlay->drawer_env_strip = env_strip;
    gtk_widget_add_css_class (env_strip, "hv-drawer-env-strip");
    gtk_widget_set_visible (env_strip, FALSE);

    overlay->drawer_env_w_icon = GTK_IMAGE (gtk_image_new_from_icon_name ("kukui-weather-sunny-symbolic"));
    gtk_image_set_pixel_size (overlay->drawer_env_w_icon, 24);
    gtk_widget_set_valign (GTK_WIDGET (overlay->drawer_env_w_icon), GTK_ALIGN_CENTER);
    overlay->drawer_env_w_main = GTK_LABEL (gtk_label_new ("--"));
    gtk_label_set_xalign (overlay->drawer_env_w_main, 0.0f);
    gtk_label_set_ellipsize (overlay->drawer_env_w_main, PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class (GTK_WIDGET (overlay->drawer_env_w_main), "hv-drawer-env-val");
    overlay->drawer_env_w_sub = GTK_LABEL (gtk_label_new (""));
    gtk_label_set_xalign (overlay->drawer_env_w_sub, 0.0f);
    gtk_label_set_ellipsize (overlay->drawer_env_w_sub, PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class (GTK_WIDGET (overlay->drawer_env_w_sub), "hv-drawer-env-sub");
    gtk_box_append (GTK_BOX (w_text), GTK_WIDGET (overlay->drawer_env_w_main));
    gtk_box_append (GTK_BOX (w_text), GTK_WIDGET (overlay->drawer_env_w_sub));
    gtk_widget_set_hexpand (w_box, TRUE);
    gtk_box_append (GTK_BOX (w_box), GTK_WIDGET (overlay->drawer_env_w_icon));
    gtk_box_append (GTK_BOX (w_box), w_text);

    gtk_widget_add_css_class (env_div, "hv-drawer-env-divider");
    gtk_widget_set_size_request (env_div, 1, 28);
    gtk_widget_set_valign (env_div, GTK_ALIGN_CENTER);

    gtk_image_set_pixel_size (GTK_IMAGE (r_icon), 22);
    gtk_widget_set_valign (r_icon, GTK_ALIGN_CENTER);
    overlay->drawer_env_r_main = GTK_LABEL (gtk_label_new ("--"));
    gtk_label_set_xalign (overlay->drawer_env_r_main, 0.0f);
    gtk_label_set_ellipsize (overlay->drawer_env_r_main, PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class (GTK_WIDGET (overlay->drawer_env_r_main), "hv-drawer-env-val");
    overlay->drawer_env_r_sub = GTK_LABEL (gtk_label_new (""));
    gtk_label_set_xalign (overlay->drawer_env_r_sub, 0.0f);
    gtk_label_set_ellipsize (overlay->drawer_env_r_sub, PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class (GTK_WIDGET (overlay->drawer_env_r_sub), "hv-drawer-env-sub");
    gtk_box_append (GTK_BOX (r_text), GTK_WIDGET (overlay->drawer_env_r_main));
    gtk_box_append (GTK_BOX (r_text), GTK_WIDGET (overlay->drawer_env_r_sub));
    gtk_widget_set_hexpand (r_box, TRUE);
    gtk_box_append (GTK_BOX (r_box), r_icon);
    gtk_box_append (GTK_BOX (r_box), r_text);

    gtk_box_append (GTK_BOX (env_strip), w_box);
    gtk_box_append (GTK_BOX (env_strip), env_div);
    gtk_box_append (GTK_BOX (env_strip), r_box);

    overlay->drawer_rooms_nav = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    overlay->drawer_devices_empty = gtk_label_new (zh ? "正在等待 dashboard.json…" : "Waiting for dashboard.json…");
    gtk_widget_add_css_class (overlay->drawer_devices_empty, "bento-card-meta");
    gtk_label_set_xalign (GTK_LABEL (overlay->drawer_devices_empty), 0.0f);

    overlay->drawer_devices_grid = GTK_FLOW_BOX (gtk_flow_box_new ());
    gtk_flow_box_set_selection_mode (overlay->drawer_devices_grid, GTK_SELECTION_NONE);
    gtk_flow_box_set_homogeneous (overlay->drawer_devices_grid, TRUE);
    gtk_flow_box_set_min_children_per_line (overlay->drawer_devices_grid, 2);
    gtk_flow_box_set_max_children_per_line (overlay->drawer_devices_grid, 3);
    gtk_flow_box_set_column_spacing (overlay->drawer_devices_grid, 12);
    gtk_flow_box_set_row_spacing (overlay->drawer_devices_grid, 12);

    gtk_widget_set_vexpand (dev_scroll, TRUE);
    gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (dev_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (dev_scroll), GTK_WIDGET (overlay->drawer_devices_grid));

    gtk_box_append (GTK_BOX (dev_page), env_strip);
    gtk_box_append (GTK_BOX (dev_page), overlay->drawer_rooms_nav);
    gtk_box_append (GTK_BOX (dev_page), overlay->drawer_devices_empty);
    gtk_box_append (GTK_BOX (dev_page), dev_scroll);
    gtk_stack_add_named (overlay->drawer_stack, dev_page, "devices");
  }

  /* Tab 1: Media Hero */
  {
    GtkWidget *m_page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 16);
    GtkWidget *m_card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);
    GtkWidget *m_top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
    GtkWidget *m_ic = ha_glass_icon_new (overlay->wallpaper,
                                         NULL,
                                         "kukui-media-symbolic",
                                         HA_GLASS_TINT_ROSE,
                                         52,
                                         26,
                                         HA_RADIUS_ICON_SHORTCUT);

    gtk_widget_set_halign (m_page, GTK_ALIGN_CENTER);
    gtk_widget_set_valign (m_page, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand (m_page, TRUE);
    gtk_widget_add_css_class (m_card, "hv-drawer-card");
    gtk_widget_add_css_class (m_card, "hv-hero-pad");
    gtk_widget_set_size_request (m_card, 640, 290);

    overlay->drawer_media_title = GTK_LABEL (gtk_label_new ("HomePod mini"));
    gtk_widget_add_css_class (GTK_WIDGET (overlay->drawer_media_title), "ha-overlay-title");
    gtk_label_set_xalign (overlay->drawer_media_title, 0.0f);
    gtk_box_append (GTK_BOX (m_top), m_ic);
    gtk_box_append (GTK_BOX (m_top), GTK_WIDGET (overlay->drawer_media_title));

    overlay->drawer_media_state = GTK_LABEL (gtk_label_new (zh ? "空闲" : "Idle"));
    gtk_widget_add_css_class (GTK_WIDGET (overlay->drawer_media_state), "hv-drawer-media-state");
    gtk_label_set_xalign (overlay->drawer_media_state, 0.0f);

    overlay->drawer_media_detail = GTK_LABEL (gtk_label_new (""));
    gtk_widget_add_css_class (GTK_WIDGET (overlay->drawer_media_detail), "bento-card-meta");
    gtk_label_set_xalign (overlay->drawer_media_detail, 0.0f);

    overlay->drawer_media_actions_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_box_set_homogeneous (GTK_BOX (overlay->drawer_media_actions_box), TRUE);

    gtk_box_append (GTK_BOX (m_card), m_top);
    gtk_box_append (GTK_BOX (m_card), GTK_WIDGET (overlay->drawer_media_state));
    gtk_box_append (GTK_BOX (m_card), GTK_WIDGET (overlay->drawer_media_detail));
    gtk_box_append (GTK_BOX (m_card), overlay->drawer_media_actions_box);
    gtk_box_append (GTK_BOX (m_page), m_card);
    gtk_stack_add_named (overlay->drawer_stack, m_page, "media");
  }

  /* Tab 2: Apps & Recents */
  gtk_stack_add_named (overlay->drawer_stack, build_drawer_apps_tab (overlay), "apps");

  gtk_box_append (GTK_BOX (box), handle_zone);
  gtk_box_append (GTK_BOX (box), hdr);
  gtk_box_append (GTK_BOX (box), GTK_WIDGET (overlay->drawer_stack));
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
  GtkWidget *title_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *icon_badge = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *close_btn = make_close_btn (overlay);
  GtkWidget *hero = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);

  overlay->device_icon = GTK_IMAGE (gtk_image_new_from_icon_name ("kukui-sensor-symbolic"));
  gtk_image_set_pixel_size (overlay->device_icon, 24);
  gtk_widget_set_size_request (GTK_WIDGET (overlay->device_icon), 46, 46);
  gtk_widget_set_halign (GTK_WIDGET (overlay->device_icon), GTK_ALIGN_CENTER);
  gtk_widget_set_valign (GTK_WIDGET (overlay->device_icon), GTK_ALIGN_CENTER);
  gtk_widget_set_size_request (icon_badge, 46, 46);
  gtk_widget_set_hexpand (icon_badge, FALSE);
  gtk_widget_set_halign (icon_badge, GTK_ALIGN_START);
  gtk_widget_set_valign (icon_badge, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (GTK_WIDGET (overlay->device_icon), "ha-device-sheet-icon");
  gtk_widget_add_css_class (icon_badge, "hv-device-icon-badge");
  gtk_box_append (GTK_BOX (icon_badge), GTK_WIDGET (overlay->device_icon));

  overlay->device_title = GTK_LABEL (gtk_label_new (zh ? "设备详情" : "Device"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->device_title), "ha-overlay-title");
  gtk_label_set_xalign (overlay->device_title, 0.0f);
  overlay->device_kind = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->device_kind), "hv-device-kind-pill");
  gtk_widget_set_valign (GTK_WIDGET (overlay->device_kind), GTK_ALIGN_CENTER);
  gtk_label_set_xalign (overlay->device_kind, 0.5f);

  gtk_widget_set_hexpand (title_box, TRUE);
  gtk_box_append (GTK_BOX (title_box), icon_badge);
  gtk_box_append (GTK_BOX (title_box), GTK_WIDGET (overlay->device_title));

  gtk_box_append (GTK_BOX (hdr), title_box);
  gtk_box_append (GTK_BOX (hdr), GTK_WIDGET (overlay->device_kind));
  gtk_box_append (GTK_BOX (hdr), close_btn);

  gtk_widget_add_css_class (hero, "hv-device-hero");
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

static void
on_ui_card_agent_post_done (GObject *source, GAsyncResult *result, gpointer user_data)
{
  HaLayerOverlay *overlay = user_data;
  g_autoptr (GError) error = NULL;
  if (!ha_agent_client_post_path_finish (source, result, &error) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
    g_warning ("ha-shell ui card request failed: %s", error->message);
    return;
  }
  if (overlay != NULL && overlay->on_refresh != NULL)
    overlay->on_refresh (overlay->refresh_user_data);
}

static gboolean
on_ui_card_ttl_expired (gpointer user_data)
{
  HaLayerOverlay *overlay = user_data;
  overlay->ui_card_ttl_id = 0;
  if (!overlay->ui_card_pinned && overlay->mode == HA_OVERLAY_MODE_UI_CARD)
    ha_layer_overlay_hide (overlay);
  return G_SOURCE_REMOVE;
}

static void
arm_ui_card_ttl (HaLayerOverlay *overlay)
{
  g_clear_handle_id (&overlay->ui_card_ttl_id, g_source_remove);
  if (overlay->ui_card_pinned)
    return;
  guint ttl_s = overlay->ui_card_ttl_s > 0 ? overlay->ui_card_ttl_s : 30;
  ttl_s = CLAMP (ttl_s, 5, 600);
  overlay->ui_card_ttl_id = g_timeout_add_seconds (ttl_s, on_ui_card_ttl_expired, overlay);
}

static void
on_ui_card_pin_toggled (GtkToggleButton *btn, HaLayerOverlay *overlay)
{
  overlay->ui_card_pinned = gtk_toggle_button_get_active (btn);
  if (overlay->ui_card_pinned) {
    g_clear_handle_id (&overlay->ui_card_ttl_id, g_source_remove);
  } else if (overlay->mode == HA_OVERLAY_MODE_UI_CARD) {
    arm_ui_card_ttl (overlay);
  }
}

static void
on_ui_card_close_clicked (GtkButton *btn, HaLayerOverlay *overlay)
{
  (void) btn;
  ha_agent_client_post_path_async (G_OBJECT (overlay->window),
                                   "/api/v1/ui/card/dismiss",
                                   overlay->cancellable,
                                   NULL,
                                   NULL);
  ha_layer_overlay_dismiss_ui_card (overlay);
}

static void
on_ui_card_action_clicked (GtkButton *btn, HaLayerOverlay *overlay)
{
  const char *payload = g_object_get_data (G_OBJECT (btn), "ha-ui-card-action");
  if (payload == NULL || *payload == '\0')
    return;
  ha_agent_client_post_json_async (G_OBJECT (btn),
                                   "/api/v1/ui/card/action",
                                   payload,
                                   overlay->cancellable,
                                   on_ui_card_agent_post_done,
                                   overlay);
}

static void
on_ui_card_check_toggled (GtkCheckButton *btn, HaLayerOverlay *overlay)
{
  const char *entity_id = g_object_get_data (G_OBJECT (btn), "ha-todo-entity");
  const char *item_id = g_object_get_data (G_OBJECT (btn), "ha-todo-item");
  const char *raw_action = g_object_get_data (G_OBJECT (btn), "ha-todo-action");
  gboolean active = gtk_check_button_get_active (btn);
  g_autofree char *payload = NULL;

  if (active)
    gtk_widget_add_css_class (GTK_WIDGET (btn), "dim-label");
  else
    gtk_widget_remove_css_class (GTK_WIDGET (btn), "dim-label");

  if (raw_action != NULL && *raw_action != '\0') {
    payload = g_strdup (raw_action);
  } else if (entity_id != NULL && *entity_id != '\0' && item_id != NULL && *item_id != '\0') {
    g_autoptr (JsonBuilder) b = json_builder_new ();
    json_builder_begin_object (b);
    json_builder_set_member_name (b, "type");
    json_builder_add_string_value (b, "ha_service");
    json_builder_set_member_name (b, "service");
    json_builder_add_string_value (b, "todo.update_item");
    json_builder_set_member_name (b, "data");
    json_builder_begin_object (b);
    json_builder_set_member_name (b, "entity_id");
    json_builder_add_string_value (b, entity_id);
    json_builder_set_member_name (b, "item");
    json_builder_add_string_value (b, item_id);
    json_builder_set_member_name (b, "status");
    json_builder_add_string_value (b, active ? "completed" : "needs_action");
    json_builder_end_object (b);
    json_builder_end_object (b);
    g_autoptr (JsonNode) node = json_builder_get_root (b);
    payload = json_to_string (node, FALSE);
  }
  if (payload != NULL) {
    ha_agent_client_post_json_async (G_OBJECT (btn),
                                     "/api/v1/ui/card/action",
                                     payload,
                                     overlay->cancellable,
                                     on_ui_card_agent_post_done,
                                     overlay);
  }
}

static void
sync_ui_card_voice_bar (HaLayerOverlay *overlay)
{
  const char *phase_txt;
  const char *sum_txt;
  gboolean show;
  gboolean can_stop;

  if (overlay == NULL || overlay->ui_card_voice_bar == NULL)
    return;

  show = overlay->ui_card_voice_active && overlay->voice_profile != HA_VOICE_MOTION_IDLE;
  if (show && overlay->ui_card_voice_label != NULL) {
    g_autofree char *joined = NULL;
    phase_txt = overlay->voice_phase_label != NULL
      ? gtk_label_get_text (overlay->voice_phase_label)
      : "";
    sum_txt = overlay->voice_summary != NULL
      ? gtk_label_get_text (overlay->voice_summary)
      : "";
    if (phase_txt != NULL && *phase_txt != '\0' &&
        sum_txt != NULL && *sum_txt != '\0' &&
        g_strcmp0 (phase_txt, sum_txt) != 0)
      joined = g_strdup_printf ("%s · %s", phase_txt, sum_txt);
    else if (sum_txt != NULL && *sum_txt != '\0')
      joined = g_strdup (sum_txt);
    else
      joined = g_strdup (phase_txt != NULL ? phase_txt : "");
    if (g_strcmp0 (gtk_label_get_text (overlay->ui_card_voice_label), joined) != 0)
      gtk_label_set_text (overlay->ui_card_voice_label, joined);
  }
  if (overlay->ui_card_voice_stop_btn != NULL) {
    can_stop = (overlay->voice_profile == HA_VOICE_MOTION_SPEAKING ||
                overlay->voice_profile == HA_VOICE_MOTION_THINKING);
    gtk_widget_set_visible (overlay->ui_card_voice_stop_btn, show && can_stop);
  }
  gtk_widget_set_visible (overlay->ui_card_voice_bar, show);
}

static GtkWidget *
build_ui_card_page (HaLayerOverlay *overlay)
{
  gboolean zh = ha_i18n_language_is_zh ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);
  GtkWidget *hdr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *title_col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *hdr_btns = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *close_btn = gtk_button_new_from_icon_name ("kukui-close-symbolic");
  GtkWidget *scroll = gtk_scrolled_window_new ();

  overlay->ui_card_title = GTK_LABEL (gtk_label_new (zh ? "智能卡片" : "Smart Card"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->ui_card_title), "ha-overlay-title");
  gtk_label_set_xalign (overlay->ui_card_title, 0.0f);
  gtk_label_set_ellipsize (overlay->ui_card_title, PANGO_ELLIPSIZE_END);

  overlay->ui_card_subtitle = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->ui_card_subtitle), "bento-card-meta");
  gtk_label_set_xalign (overlay->ui_card_subtitle, 0.0f);
  gtk_label_set_ellipsize (overlay->ui_card_subtitle, PANGO_ELLIPSIZE_END);
  gtk_widget_set_visible (GTK_WIDGET (overlay->ui_card_subtitle), FALSE);

  gtk_widget_set_hexpand (title_col, TRUE);
  gtk_box_append (GTK_BOX (title_col), GTK_WIDGET (overlay->ui_card_title));
  gtk_box_append (GTK_BOX (title_col), GTK_WIDGET (overlay->ui_card_subtitle));

  overlay->ui_card_pin_btn = GTK_TOGGLE_BUTTON (gtk_toggle_button_new_with_label (zh ? "固定" : "Pin"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->ui_card_pin_btn), "ha-pill-btn");
  g_signal_connect (overlay->ui_card_pin_btn, "toggled", G_CALLBACK (on_ui_card_pin_toggled), overlay);

  gtk_widget_add_css_class (close_btn, "ha-icon-btn");
  g_signal_connect (close_btn, "clicked", G_CALLBACK (on_ui_card_close_clicked), overlay);

  gtk_box_append (GTK_BOX (hdr_btns), GTK_WIDGET (overlay->ui_card_pin_btn));
  gtk_box_append (GTK_BOX (hdr_btns), close_btn);
  gtk_box_append (GTK_BOX (hdr), title_col);
  gtk_box_append (GTK_BOX (hdr), hdr_btns);

  overlay->ui_card_voice_bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_add_css_class (overlay->ui_card_voice_bar, "hv-voice-active-bar");
  gtk_widget_set_visible (overlay->ui_card_voice_bar, FALSE);

  overlay->ui_card_voice_label = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->ui_card_voice_label), "bento-card-meta");
  gtk_widget_set_hexpand (GTK_WIDGET (overlay->ui_card_voice_label), TRUE);
  gtk_label_set_xalign (overlay->ui_card_voice_label, 0.0f);
  gtk_label_set_ellipsize (overlay->ui_card_voice_label, PANGO_ELLIPSIZE_END);

  overlay->ui_card_voice_stop_btn = make_voice_shortcut_chip ("media-playback-stop-symbolic",
                                                              zh ? "停止" : "Stop",
                                                              G_CALLBACK (on_endpoint_clicked),
                                                              overlay);
  gtk_widget_add_css_class (overlay->ui_card_voice_stop_btn, "hv-voice-action-stop");
  g_object_set_data_full (G_OBJECT (overlay->ui_card_voice_stop_btn), "ha-endpoint",
                          g_strdup ("/api/v1/voice/barge-in"), g_free);
  gtk_widget_set_visible (overlay->ui_card_voice_stop_btn, FALSE);

  gtk_box_append (GTK_BOX (overlay->ui_card_voice_bar), GTK_WIDGET (overlay->ui_card_voice_label));
  gtk_box_append (GTK_BOX (overlay->ui_card_voice_bar), overlay->ui_card_voice_stop_btn);

  overlay->ui_card_body = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (scroll), TRUE);
  gtk_widget_set_size_request (scroll, -1, 320);
  gtk_widget_set_vexpand (scroll, TRUE);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), overlay->ui_card_body);

  overlay->ui_card_actions = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  gtk_box_set_homogeneous (GTK_BOX (overlay->ui_card_actions), TRUE);
  gtk_widget_set_visible (overlay->ui_card_actions, FALSE);

  gtk_box_append (GTK_BOX (box), hdr);
  gtk_box_append (GTK_BOX (box), overlay->ui_card_voice_bar);
  gtk_box_append (GTK_BOX (box), scroll);
  gtk_box_append (GTK_BOX (box), overlay->ui_card_actions);
  return box;
}

static GtkWidget *
build_standby_mode (HaLayerOverlay *overlay)
{
  gboolean zh = ha_i18n_language_is_zh ();
  HaStandbyVeil *veil = g_object_new (HA_TYPE_STANDBY_VEIL, NULL);
  GtkWidget *info_pill = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
  GtkWidget *sep_lbl = gtk_label_new ("·");
  GtkGesture *tap = gtk_gesture_click_new ();

  veil->owner = overlay;
  overlay->standby_root = GTK_WIDGET (veil);
  overlay->standby_layout = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  overlay->standby_bedside_badge = GTK_LABEL (gtk_label_new (zh ? "夜间床头护眼" : "Bedside Night Mode"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->standby_bedside_badge), "hv-standby-bedside-badge");
  gtk_widget_set_visible (GTK_WIDGET (overlay->standby_bedside_badge), FALSE);

  overlay->standby_clock = GTK_LABEL (gtk_label_new ("--:--"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->standby_clock), "hv-standby-clock");

  overlay->standby_analog = ha_analog_clock_new (HA_ANALOG_CLOCK_DIMENSIONAL_FADE, FALSE);
  gtk_widget_set_size_request (overlay->standby_analog, 380, 380);
  gtk_widget_set_hexpand (overlay->standby_analog, FALSE);
  gtk_widget_set_vexpand (overlay->standby_analog, FALSE);
  gtk_widget_set_halign (overlay->standby_analog, GTK_ALIGN_CENTER);
  gtk_widget_set_visible (overlay->standby_analog, FALSE);

  overlay->standby_stack_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_halign (overlay->standby_stack_box, GTK_ALIGN_CENTER);
  overlay->standby_stack_hh = GTK_LABEL (gtk_label_new ("--"));
  overlay->standby_stack_mm = GTK_LABEL (gtk_label_new ("--"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->standby_stack_hh), "hv-standby-stack-hh");
  gtk_widget_add_css_class (GTK_WIDGET (overlay->standby_stack_mm), "hv-standby-stack-mm");
  gtk_box_append (GTK_BOX (overlay->standby_stack_box), GTK_WIDGET (overlay->standby_stack_hh));
  gtk_box_append (GTK_BOX (overlay->standby_stack_box), GTK_WIDGET (overlay->standby_stack_mm));
  gtk_widget_set_visible (overlay->standby_stack_box, FALSE);

  overlay->standby_date = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->standby_date), "hv-standby-date");

  overlay->standby_info_pill = info_pill;
  gtk_widget_add_css_class (info_pill, "hv-standby-info-pill");
  overlay->standby_dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_size_request (overlay->standby_dot, 10, 10);
  gtk_widget_set_valign (overlay->standby_dot, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (overlay->standby_dot, "ha-status-dot");
  overlay->standby_weather = GTK_LABEL (gtk_label_new (""));
  overlay->standby_sep = sep_lbl;
  overlay->standby_room = GTK_LABEL (gtk_label_new (""));
  gtk_widget_set_visible (GTK_WIDGET (overlay->standby_weather), FALSE);
  gtk_widget_set_visible (overlay->standby_sep, FALSE);
  gtk_widget_set_visible (GTK_WIDGET (overlay->standby_room), FALSE);
  gtk_box_append (GTK_BOX (info_pill), overlay->standby_dot);
  gtk_box_append (GTK_BOX (info_pill), GTK_WIDGET (overlay->standby_weather));
  gtk_box_append (GTK_BOX (info_pill), sep_lbl);
  gtk_box_append (GTK_BOX (info_pill), GTK_WIDGET (overlay->standby_room));

  overlay->standby_hint = GTK_LABEL (gtk_label_new (zh ? "轻触屏幕唤醒桌面" : "Tap anywhere to wake"));
  gtk_widget_add_css_class (GTK_WIDGET (overlay->standby_hint), "bento-card-caption");

  gtk_box_append (GTK_BOX (overlay->standby_layout), GTK_WIDGET (overlay->standby_bedside_badge));
  gtk_box_append (GTK_BOX (overlay->standby_layout), GTK_WIDGET (overlay->standby_clock));
  gtk_box_append (GTK_BOX (overlay->standby_layout), overlay->standby_analog);
  gtk_box_append (GTK_BOX (overlay->standby_layout), overlay->standby_stack_box);
  gtk_box_append (GTK_BOX (overlay->standby_layout), GTK_WIDGET (overlay->standby_date));
  gtk_box_append (GTK_BOX (overlay->standby_layout), info_pill);
  gtk_box_append (GTK_BOX (overlay->standby_layout), GTK_WIDGET (overlay->standby_hint));
  apply_standby_style_classes (overlay);

  veil->child = overlay->standby_layout;
  gtk_widget_set_hexpand (GTK_WIDGET (veil), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (veil), TRUE);
  gtk_widget_set_parent (overlay->standby_layout, GTK_WIDGET (veil));
  g_signal_connect (tap, "released", G_CALLBACK (on_standby_tap_wake), overlay);
  gtk_widget_add_controller (GTK_WIDGET (veil), GTK_EVENT_CONTROLLER (tap));
  return GTK_WIDGET (veil);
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
  ha_layer_overlay_show_drawer (user_data, "apps");
}

static void
on_backdrop_released (GtkGestureClick *gesture,
                      int              n_press,
                      double           x,
                      double           y,
                      HaLayerOverlay  *overlay)
{
  graphene_rect_t bounds;
  (void) gesture;
  (void) n_press;

  if (overlay->mode == HA_OVERLAY_MODE_NONE ||
      overlay->mode == HA_OVERLAY_MODE_STANDBY ||
      overlay->mode == HA_OVERLAY_MODE_VOICE)
    return;
  if (overlay->sheet_box != NULL &&
      gtk_widget_compute_bounds (overlay->sheet_box, overlay->backdrop, &bounds)) {
    if (x < bounds.origin.x || x > bounds.origin.x + bounds.size.width ||
        y < bounds.origin.y || y > bounds.origin.y + bounds.size.height) {
      ha_layer_overlay_hide (overlay);
    }
  }
}

HaLayerOverlay *
ha_layer_overlay_new (GtkApplication *app,
                      gboolean        windowed,
                      HaDbusCompat   *dbus_compat,
                      HaWallpaper    *wallpaper)
{
  HaLayerOverlay *overlay = g_new0 (HaLayerOverlay, 1);
  GtkWidget *center_box;
  HaOverlaySheet *sheet_w;

  overlay->dbus_compat = dbus_compat;
  overlay->wallpaper = wallpaper;
  overlay->windowed = windowed;
  overlay->cancellable = g_cancellable_new ();
  overlay->voice_profile = HA_VOICE_MOTION_IDLE;
  overlay->animation_speed = 1.0;
  overlay->drawer_tab_name = g_strdup ("devices");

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
  {
    GtkGesture *bg_tap = gtk_gesture_click_new ();
    g_signal_connect (bg_tap, "released", G_CALLBACK (on_backdrop_released), overlay);
    gtk_widget_add_controller (overlay->backdrop, GTK_EVENT_CONTROLLER (bg_tap));
  }

  overlay->mode_stack = GTK_STACK (gtk_stack_new ());
  gtk_widget_set_hexpand (GTK_WIDGET (overlay->mode_stack), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (overlay->mode_stack), TRUE);

  center_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  overlay->center_box = center_box;
  gtk_widget_set_halign (center_box, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (center_box, GTK_ALIGN_CENTER);
  gtk_widget_set_vexpand (center_box, TRUE);

  overlay->sheet_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (overlay->sheet_box, "ha-overlay-sheet");
  gtk_widget_set_size_request (overlay->sheet_box, 520, -1);

  overlay->sheet_stack = GTK_STACK (gtk_stack_new ());
  gtk_stack_add_named (overlay->sheet_stack, build_controls_page (overlay), "controls");
  gtk_stack_add_named (overlay->sheet_stack, build_device_page (overlay), "device");
  gtk_stack_add_named (overlay->sheet_stack, build_ui_card_page (overlay), "ui-card");
  gtk_stack_add_named (overlay->sheet_stack, build_layout_picker_page (overlay), "layout-picker");
  gtk_stack_add_named (overlay->sheet_stack, build_drawer_page (overlay), "drawer");

  overlay->settings_view = ha_settings_view_new (wallpaper, dbus_compat,
                                                 on_settings_close,
                                                 on_settings_standby,
                                                 on_settings_voice,
                                                 on_settings_apps,
                                                 overlay);
  gtk_stack_add_named (overlay->drawer_stack, ha_settings_view_get_widget (overlay->settings_view), "settings");

  {
    GtkWidget *sheet_inner = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *sheet_glass;

    gtk_widget_add_css_class (sheet_inner, "hv-overlay-inner");
    gtk_widget_add_css_class (sheet_inner, "hv-liquid-tile");
    gtk_widget_set_hexpand (sheet_inner, TRUE);
    gtk_widget_set_vexpand (sheet_inner, TRUE);
    gtk_box_append (GTK_BOX (sheet_inner), GTK_WIDGET (overlay->sheet_stack));

    sheet_glass = ha_glass_wrap (overlay->wallpaper,
                                 overlay->backdrop,
                                 HA_RADIUS_OUTER,
                                 sheet_inner);
    gtk_widget_set_hexpand (sheet_glass, TRUE);
    gtk_widget_set_vexpand (sheet_glass, TRUE);
    gtk_box_append (GTK_BOX (overlay->sheet_box), sheet_glass);
  }

  overlay->sheet_holder = g_object_new (HA_TYPE_OVERLAY_SHEET, NULL);
  sheet_w = HA_OVERLAY_SHEET (overlay->sheet_holder);
  sheet_w->owner = overlay;
  sheet_w->child = overlay->sheet_box;
  gtk_widget_set_parent (overlay->sheet_box, overlay->sheet_holder);
  gtk_box_append (GTK_BOX (center_box), overlay->sheet_holder);

  gtk_stack_add_named (overlay->mode_stack, center_box, "sheet");
  gtk_stack_add_named (overlay->mode_stack, build_voice_page (overlay), "voice");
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
  g_clear_handle_id (&overlay->voice_auto_hide_id, g_source_remove);
  g_clear_handle_id (&overlay->voice_expiry_id, g_source_remove);
  g_clear_handle_id (&overlay->ui_card_ttl_id, g_source_remove);
  if (overlay->voice_redraw_id != 0) {
    if (overlay->voice_canvas != NULL)
      gtk_widget_remove_tick_callback (GTK_WIDGET (overlay->voice_canvas), overlay->voice_redraw_id);
    overlay->voice_redraw_id = 0;
  }
  if (overlay->cancellable != NULL)
    g_cancellable_cancel (overlay->cancellable);
  g_clear_object (&overlay->cancellable);
  g_clear_pointer (&overlay->drawer_root, json_object_unref);
  g_clear_pointer (&overlay->drawer_tab_name, g_free);
  g_clear_pointer (&overlay->drawer_room_id, g_free);
  g_clear_pointer (&overlay->drawer_room_sig, g_free);
  g_clear_pointer (&overlay->settings_view, ha_settings_view_free);
  g_clear_pointer (&overlay->active_device_id, g_free);
  g_clear_pointer (&overlay->active_ui_card_id, g_free);
  if (overlay->window != NULL)
    gtk_window_destroy (overlay->window);
  g_free (overlay);
}

static void
sync_drawer_tabs_ui (HaLayerOverlay *overlay, const char *tab_name)
{
  static const char *const TAB_IDS[4] = { "devices", "media", "apps", "settings" };
  for (int i = 0; i < 4; i++) {
    if (overlay->drawer_tab_btns[i] != NULL) {
      if (g_strcmp0 (TAB_IDS[i], tab_name) == 0)
        gtk_widget_add_css_class (overlay->drawer_tab_btns[i], "active");
      else
        gtk_widget_remove_css_class (overlay->drawer_tab_btns[i], "active");
    }
  }
}

void
ha_layer_overlay_show_drawer (HaLayerOverlay *overlay, const char *tab_name)
{
  const char *target = (tab_name != NULL && *tab_name != '\0') ? tab_name : "devices";
  g_return_if_fail (overlay != NULL);

  g_free (overlay->drawer_tab_name);
  overlay->drawer_tab_name = g_strdup (target);
  sync_drawer_tabs_ui (overlay, target);

  if (g_strcmp0 (target, "devices") == 0) {
    render_drawer_devices (overlay);
  } else if (g_strcmp0 (target, "media") == 0) {
    render_drawer_media (overlay);
  } else if (g_strcmp0 (target, "apps") == 0) {
    populate_recents (overlay);
    populate_apps_grid (overlay);
  }

  if (overlay->drawer_stack != NULL)
    gtk_stack_set_visible_child_name (overlay->drawer_stack, target);

  ha_layer_overlay_show_mode (overlay, HA_OVERLAY_MODE_DRAWER);
}

const char *
ha_layer_overlay_get_drawer_tab (const HaLayerOverlay *overlay)
{
  return (overlay != NULL && overlay->drawer_tab_name != NULL) ? overlay->drawer_tab_name : "devices";
}

static const char *
overlay_mode_name (HaOverlayMode mode)
{
  switch (mode) {
  case HA_OVERLAY_MODE_NONE:
    return "none";
  case HA_OVERLAY_MODE_CONTROLS:
    return "controls";
  case HA_OVERLAY_MODE_VOICE:
    return "voice";
  case HA_OVERLAY_MODE_APPS:
    return "apps";
  case HA_OVERLAY_MODE_STANDBY:
    return "standby";
  case HA_OVERLAY_MODE_SETTINGS:
    return "settings";
  case HA_OVERLAY_MODE_DEVICE:
    return "device";
  case HA_OVERLAY_MODE_LAYOUT_PICKER:
    return "layout-picker";
  case HA_OVERLAY_MODE_DRAWER:
    return "drawer";
  case HA_OVERLAY_MODE_UI_CARD:
    return "ui-card";
  default:
    return "unknown";
  }
}

void
ha_layer_overlay_show_mode (HaLayerOverlay *overlay, HaOverlayMode mode)
{
  HaOverlayMode prev_mode;
  HaOverlaySheet *sheet;
  g_return_if_fail (overlay != NULL);

  if (mode == HA_OVERLAY_MODE_NONE) {
    ha_layer_overlay_hide (overlay);
    return;
  }
  if (mode == HA_OVERLAY_MODE_APPS) {
    ha_layer_overlay_show_drawer (overlay, "apps");
    return;
  }
  if (mode == HA_OVERLAY_MODE_SETTINGS) {
    ha_layer_overlay_show_drawer (overlay, "settings");
    return;
  }

  prev_mode = overlay->mode;
  overlay->mode = mode;
  sheet = overlay->sheet_holder != NULL ? HA_OVERLAY_SHEET (overlay->sheet_holder) : NULL;

  if (mode == HA_OVERLAY_MODE_STANDBY) {
    if (sheet != NULL)
      overlay_sheet_stop (sheet);
    if (overlay->voice_metro_stage != NULL)
      metro_voice_stage_stop (HA_METRO_VOICE_STAGE (overlay->voice_metro_stage), FALSE);
    if (overlay->standby_root != NULL) {
      HaStandbyVeil *veil = HA_STANDBY_VEIL (overlay->standby_root);
      standby_veil_stop (veil, FALSE);
      veil->dismissing = FALSE;
      ha_presence_veil_snap (&veil->state, 1.0);
    }
    gtk_widget_remove_css_class (overlay->backdrop, "ha-overlay-backdrop");
    apply_standby_style_classes (overlay);
    gtk_stack_set_visible_child_name (overlay->mode_stack, "standby");
    gtk_widget_queue_draw (overlay->standby_root);
  } else if (mode == HA_OVERLAY_MODE_VOICE) {
    if (sheet != NULL)
      overlay_sheet_stop (sheet);
    if (overlay->standby_root != NULL) {
      HaStandbyVeil *veil = HA_STANDBY_VEIL (overlay->standby_root);
      standby_veil_stop (veil, FALSE);
      veil->dismissing = FALSE;
      ha_presence_veil_snap (&veil->state, 0.0);
    }
    overlay->voice_auto_opened = FALSE;
    gtk_widget_remove_css_class (overlay->backdrop, "ha-overlay-backdrop");
    if (overlay->voice_profile == HA_VOICE_MOTION_IDLE)
      overlay->voice_ui_synced = FALSE;
    sync_voice_phase_ui (overlay);
    gtk_stack_set_visible_child_name (overlay->mode_stack, "voice");
    if (overlay->voice_metro_stage != NULL && prev_mode != HA_OVERLAY_MODE_VOICE) {
      metro_voice_stage_start (HA_METRO_VOICE_STAGE (overlay->voice_metro_stage),
                               METRO_ANIM_ENTER_TURNSTILE,
                               overlay->reduced_motion);
    }
    if (overlay->voice_canvas != NULL)
      gtk_widget_queue_draw (GTK_WIDGET (overlay->voice_canvas));
    if (overlay->voice_progress_bar != NULL)
      gtk_widget_queue_draw (GTK_WIDGET (overlay->voice_progress_bar));
  } else {
    if (overlay->voice_metro_stage != NULL)
      metro_voice_stage_stop (HA_METRO_VOICE_STAGE (overlay->voice_metro_stage), FALSE);
    if (overlay->standby_root != NULL) {
      HaStandbyVeil *veil = HA_STANDBY_VEIL (overlay->standby_root);
      standby_veil_stop (veil, FALSE);
      veil->dismissing = FALSE;
      ha_presence_veil_snap (&veil->state, 0.0);
    }
    gtk_widget_add_css_class (overlay->backdrop, "ha-overlay-backdrop");
    gtk_stack_set_visible_child_name (overlay->mode_stack, "sheet");

    if (overlay->sheet_box != NULL) {
      gtk_widget_remove_css_class (overlay->sheet_box, "hv-cc-sheet");
      gtk_widget_remove_css_class (overlay->sheet_box, "hv-drawer-sheet");
      gtk_widget_remove_css_class (overlay->sheet_box, "hv-voice-sheet");
      gtk_widget_remove_css_class (overlay->sheet_box, "hv-device-sheet");
      gtk_widget_remove_css_class (overlay->sheet_box, "hv-picker-sheet");
    }

    if (mode == HA_OVERLAY_MODE_CONTROLS) {
      if (overlay->center_box != NULL) {
        gtk_widget_set_valign (overlay->center_box, GTK_ALIGN_START);
        gtk_widget_set_margin_top (overlay->center_box, 18);
        gtk_widget_set_margin_bottom (overlay->center_box, 0);
      }
      if (overlay->sheet_box != NULL)
        gtk_widget_add_css_class (overlay->sheet_box, "hv-cc-sheet");
      gtk_widget_set_size_request (overlay->sheet_box, 600, -1);
      ha_layer_overlay_sync_brightness (overlay,
                                        overlay->dbus_compat != NULL ? ha_dbus_compat_get_brightness (overlay->dbus_compat) : 75);
      gtk_stack_set_visible_child_name (overlay->sheet_stack, "controls");
      if (sheet != NULL && prev_mode != HA_OVERLAY_MODE_CONTROLS) {
        sheet->offset_y = -260.0;
        overlay_sheet_start (sheet, 0.0, 0.0, FALSE);
      }
    } else if (mode == HA_OVERLAY_MODE_DRAWER) {
      if (overlay->center_box != NULL) {
        gtk_widget_set_valign (overlay->center_box, GTK_ALIGN_END);
        gtk_widget_set_margin_top (overlay->center_box, 0);
        gtk_widget_set_margin_bottom (overlay->center_box, 14);
      }
      if (overlay->sheet_box != NULL)
        gtk_widget_add_css_class (overlay->sheet_box, "hv-drawer-sheet");
      gtk_widget_set_size_request (overlay->sheet_box, 1160, 668);
      gtk_stack_set_visible_child_name (overlay->sheet_stack, "drawer");
      if (sheet != NULL && prev_mode != HA_OVERLAY_MODE_DRAWER) {
        sheet->offset_y = 360.0;
        overlay_sheet_start (sheet, 0.0, 0.0, FALSE);
      }
    } else {
      if (overlay->center_box != NULL) {
        gtk_widget_set_valign (overlay->center_box, GTK_ALIGN_CENTER);
        gtk_widget_set_margin_top (overlay->center_box, 0);
        gtk_widget_set_margin_bottom (overlay->center_box, 0);
      }
      if (sheet != NULL) {
        overlay_sheet_stop (sheet);
        sheet->offset_y = 0.0;
      }
      if (mode == HA_OVERLAY_MODE_LAYOUT_PICKER) {
        if (overlay->sheet_box != NULL)
          gtk_widget_add_css_class (overlay->sheet_box, "hv-picker-sheet");
        gtk_widget_set_size_request (overlay->sheet_box, 890, 585);
        sync_layout_picker_active (overlay);
        gtk_stack_set_visible_child_name (overlay->sheet_stack, "layout-picker");
      } else if (mode == HA_OVERLAY_MODE_UI_CARD) {
        if (overlay->sheet_box != NULL)
          gtk_widget_add_css_class (overlay->sheet_box, "hv-device-sheet");
        gtk_widget_set_size_request (overlay->sheet_box, 620, -1);
        gtk_stack_set_visible_child_name (overlay->sheet_stack, "ui-card");
      } else {
        if (overlay->sheet_box != NULL)
          gtk_widget_add_css_class (overlay->sheet_box, "hv-device-sheet");
        gtk_widget_set_size_request (overlay->sheet_box, 540, -1);
        if (mode == HA_OVERLAY_MODE_DEVICE)
          gtk_stack_set_visible_child_name (overlay->sheet_stack, "device");
      }
    }
  }

  if (overlay->windowed)
    gtk_widget_set_visible (overlay->backdrop, TRUE);
  else
    gtk_window_present (overlay->window);

  if (prev_mode != mode) {
    ha_log_event (G_LOG_LEVEL_INFO, "ha-overlay", "overlay_mode_changed", NULL,
                  "prev=%s next=%s auto_opened=%d",
                  overlay_mode_name (prev_mode),
                  overlay_mode_name (mode),
                  overlay->voice_auto_opened);
  }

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
  ha_layer_overlay_show_drawer (overlay, "settings");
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
  if (overlay != NULL &&
      (overlay->mode == HA_OVERLAY_MODE_DRAWER || overlay->mode == HA_OVERLAY_MODE_APPS))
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
  set_metric_label (overlay->device_value, value && *value ? value : "--", 56, 3600);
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
      set_metric_label (GTK_LABEL (slbl), value && *value ? value : "--", 62, 2600);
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

static char *
normalize_ui_card_action_json (JsonObject *act_obj)
{
  const char *kind = NULL;
  const char *domain = NULL;
  const char *service = NULL;
  const char *text = NULL;
  JsonObject *data_obj = NULL;
  g_autoptr (JsonBuilder) b = NULL;

  if (act_obj == NULL)
    return NULL;

  if (json_object_has_member (act_obj, "type")) {
    g_autoptr (JsonNode) node = json_node_new (JSON_NODE_OBJECT);
    json_node_set_object (node, act_obj);
    return json_to_string (node, FALSE);
  }

  kind = ha_dashboard_string (act_obj, "kind");
  if (kind == NULL || *kind == '\0')
    kind = "prompt";

  domain = ha_dashboard_string (act_obj, "domain");
  service = ha_dashboard_string (act_obj, "service");
  text = ha_dashboard_string (act_obj, "text");
  data_obj = ha_dashboard_object (act_obj, "data");

  b = json_builder_new ();
  json_builder_begin_object (b);
  json_builder_set_member_name (b, "type");
  json_builder_add_string_value (b, kind);
  if (service != NULL && *service != '\0') {
    g_autofree char *full_svc = (domain != NULL && *domain != '\0' && strchr (service, '.') == NULL)
                                  ? g_strdup_printf ("%s.%s", domain, service)
                                  : g_strdup (service);
    json_builder_set_member_name (b, "service");
    json_builder_add_string_value (b, full_svc);
  }
  if (text != NULL && *text != '\0') {
    json_builder_set_member_name (b, "text");
    json_builder_add_string_value (b, text);
  }
  if (data_obj != NULL) {
    JsonNode *dnode = json_node_new (JSON_NODE_OBJECT);
    json_node_set_object (dnode, data_obj);
    json_builder_set_member_name (b, "data");
    json_builder_add_value (b, dnode);
  }
  json_builder_end_object (b);
  {
    g_autoptr (JsonNode) root = json_builder_get_root (b);
    return json_to_string (root, FALSE);
  }
}

static void
append_ui_block_stat_row (GtkWidget *body, JsonObject *blk)
{
  JsonArray *items = ha_dashboard_array (blk, "items");
  GtkWidget *row;
  guint n;

  if (items == NULL)
    return;
  n = json_array_get_length (items);
  if (n == 0)
    return;

  row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  gtk_box_set_homogeneous (GTK_BOX (row), TRUE);
  for (guint i = 0; i < n && i < 4; i++) {
    JsonNode *inode = json_array_get_element (items, i);
    JsonObject *item = JSON_NODE_HOLDS_OBJECT (inode) ? json_node_get_object (inode) : NULL;
    const char *lbl;
    const char *val;
    const char *unit;
    GtkWidget *tile;
    GtkWidget *l_lbl;
    GtkWidget *v_lbl;
    g_autofree char *val_str = NULL;

    if (item == NULL)
      continue;
    lbl = ha_dashboard_string (item, "label");
    val = ha_dashboard_string (item, "value");
    unit = ha_dashboard_string (item, "unit");
    val_str = (val != NULL && unit != NULL && *unit != '\0')
                ? g_strdup_printf ("%s %s", val, unit)
                : g_strdup (val != NULL ? val : "--");

    tile = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class (tile, "hv-device-hero");
    l_lbl = gtk_label_new (lbl != NULL ? lbl : "");
    gtk_widget_add_css_class (l_lbl, "bento-card-meta");
    gtk_label_set_xalign (GTK_LABEL (l_lbl), 0.0f);
    v_lbl = gtk_label_new (val_str);
    gtk_widget_add_css_class (v_lbl, "ha-overlay-title");
    gtk_label_set_xalign (GTK_LABEL (v_lbl), 0.0f);
    gtk_box_append (GTK_BOX (tile), l_lbl);
    gtk_box_append (GTK_BOX (tile), v_lbl);
    gtk_box_append (GTK_BOX (row), tile);
  }
  gtk_box_append (GTK_BOX (body), row);
}

static void
append_ui_block_checklist (HaLayerOverlay *overlay, GtkWidget *body, JsonObject *blk)
{
  const char *entity_id = ha_dashboard_string (blk, "entity_id");
  JsonArray *items = ha_dashboard_array (blk, "items");
  GtkWidget *list_box;
  guint n;

  if (items == NULL)
    return;
  n = json_array_get_length (items);
  list_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_add_css_class (list_box, "hv-device-hero");

  for (guint i = 0; i < n && i < 16; i++) {
    JsonNode *inode = json_array_get_element (items, i);
    JsonObject *item = JSON_NODE_HOLDS_OBJECT (inode) ? json_node_get_object (inode) : NULL;
    const char *label;
    const char *uid;
    const char *status;
    gboolean checked;
    GtkWidget *chk;
    JsonObject *act_obj;

    if (item == NULL)
      continue;
    label = ha_dashboard_string (item, "summary");
    if (label == NULL || *label == '\0')
      label = ha_dashboard_string (item, "label");
    uid = ha_dashboard_string (item, "uid");
    status = ha_dashboard_string (item, "status");
    checked = (g_strcmp0 (status, "completed") == 0) ||
              ha_dashboard_bool (item, "checked") ||
              ha_dashboard_bool (item, "done");

    chk = gtk_check_button_new_with_label (label != NULL ? label : "");
    gtk_check_button_set_active (GTK_CHECK_BUTTON (chk), checked);
    if (checked)
      gtk_widget_add_css_class (chk, "dim-label");

    if (entity_id != NULL && *entity_id != '\0')
      g_object_set_data_full (G_OBJECT (chk), "ha-todo-entity", g_strdup (entity_id), g_free);
    if (uid != NULL && *uid != '\0')
      g_object_set_data_full (G_OBJECT (chk), "ha-todo-item", g_strdup (uid), g_free);
    else if (label != NULL && *label != '\0')
      g_object_set_data_full (G_OBJECT (chk), "ha-todo-item", g_strdup (label), g_free);

    act_obj = ha_dashboard_object (item, "action");
    if (act_obj != NULL) {
      char *act_json = normalize_ui_card_action_json (act_obj);
      if (act_json != NULL)
        g_object_set_data_full (G_OBJECT (chk), "ha-todo-action", act_json, g_free);
    }
    g_signal_connect (chk, "toggled", G_CALLBACK (on_ui_card_check_toggled), overlay);
    gtk_box_append (GTK_BOX (list_box), chk);
  }
  gtk_box_append (GTK_BOX (body), list_box);
}

static void
append_ui_block_keyvalue (GtkWidget *body, JsonObject *blk)
{
  JsonArray *pairs = ha_dashboard_array (blk, "pairs");
  GtkWidget *box;
  guint n;

  if (pairs == NULL)
    pairs = ha_dashboard_array (blk, "items");
  if (pairs == NULL)
    pairs = ha_dashboard_array (blk, "rows");
  if (pairs == NULL)
    return;

  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_add_css_class (box, "hv-device-hero");
  n = json_array_get_length (pairs);
  for (guint i = 0; i < n && i < 12; i++) {
    JsonNode *pnode = json_array_get_element (pairs, i);
    JsonObject *pair = JSON_NODE_HOLDS_OBJECT (pnode) ? json_node_get_object (pnode) : NULL;
    const char *k;
    const char *v;
    GtkWidget *row;
    GtkWidget *kl;
    GtkWidget *vl;

    if (pair == NULL)
      continue;
    k = ha_dashboard_string (pair, "key");
    if (k == NULL)
      k = ha_dashboard_string (pair, "label");
    v = ha_dashboard_string (pair, "value");
    row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
    kl = gtk_label_new (k != NULL ? k : "");
    gtk_widget_add_css_class (kl, "bento-card-meta");
    gtk_label_set_xalign (GTK_LABEL (kl), 0.0f);
    gtk_widget_set_hexpand (kl, TRUE);
    vl = gtk_label_new (v != NULL ? v : "");
    gtk_label_set_xalign (GTK_LABEL (vl), 1.0f);
    gtk_box_append (GTK_BOX (row), kl);
    gtk_box_append (GTK_BOX (row), vl);
    gtk_box_append (GTK_BOX (box), row);
  }
  gtk_box_append (GTK_BOX (body), box);
}

static void
append_ui_block_timeline (GtkWidget *body, JsonObject *blk)
{
  JsonArray *items = ha_dashboard_array (blk, "items");
  GtkWidget *box;
  guint n;

  if (items == NULL)
    return;
  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_add_css_class (box, "hv-device-hero");
  n = json_array_get_length (items);
  for (guint i = 0; i < n && i < 12; i++) {
    JsonNode *inode = json_array_get_element (items, i);
    JsonObject *item = JSON_NODE_HOLDS_OBJECT (inode) ? json_node_get_object (inode) : NULL;
    const char *t;
    const char *title;
    const char *desc;
    GtkWidget *row;
    GtkWidget *tl;
    GtkWidget *dl;

    if (item == NULL)
      continue;
    t = ha_dashboard_string (item, "time");
    title = ha_dashboard_string (item, "title");
    if (title == NULL)
      title = ha_dashboard_string (item, "label");
    desc = ha_dashboard_string (item, "desc");
    if (desc == NULL)
      desc = ha_dashboard_string (item, "text");

    row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
    tl = gtk_label_new (t != NULL ? t : "•");
    gtk_widget_add_css_class (tl, "hv-device-kind-pill");
    gtk_widget_set_valign (tl, GTK_ALIGN_START);
    g_autofree char *summary = (desc != NULL && *desc != '\0')
                                 ? g_strdup_printf ("%s · %s", title != NULL ? title : "", desc)
                                 : g_strdup (title != NULL ? title : "");
    dl = gtk_label_new (summary);
    gtk_label_set_xalign (GTK_LABEL (dl), 0.0f);
    gtk_label_set_wrap (GTK_LABEL (dl), TRUE);
    gtk_widget_set_hexpand (dl, TRUE);
    gtk_box_append (GTK_BOX (row), tl);
    gtk_box_append (GTK_BOX (row), dl);
    gtk_box_append (GTK_BOX (box), row);
  }
  gtk_box_append (GTK_BOX (body), box);
}

static void
append_ui_block_table (GtkWidget *body, JsonObject *blk)
{
  JsonArray *headers = ha_dashboard_array (blk, "headers");
  JsonArray *rows = ha_dashboard_array (blk, "rows");
  GtkWidget *grid;
  int row_idx = 0;

  if (headers == NULL)
    headers = ha_dashboard_array (blk, "columns");
  if (rows == NULL && headers == NULL)
    return;

  grid = gtk_grid_new ();
  gtk_grid_set_column_spacing (GTK_GRID (grid), 12);
  gtk_grid_set_row_spacing (GTK_GRID (grid), 6);
  gtk_grid_set_column_homogeneous (GTK_GRID (grid), TRUE);
  gtk_widget_add_css_class (grid, "hv-device-hero");

  if (headers != NULL) {
    guint hn = json_array_get_length (headers);
    for (guint c = 0; c < hn && c < 6; c++) {
      JsonNode *cn = json_array_get_element (headers, c);
      const char *txt = JSON_NODE_HOLDS_VALUE (cn) ? json_node_get_string (cn) : "";
      GtkWidget *lbl = gtk_label_new (txt != NULL ? txt : "");
      gtk_widget_add_css_class (lbl, "bento-card-meta");
      gtk_label_set_xalign (GTK_LABEL (lbl), 0.0f);
      gtk_grid_attach (GTK_GRID (grid), lbl, (int) c, row_idx, 1, 1);
    }
    row_idx++;
  }
  if (rows != NULL) {
    guint rn = json_array_get_length (rows);
    for (guint r = 0; r < rn && r < 10; r++) {
      JsonNode *rnode = json_array_get_element (rows, r);
      JsonArray *cells = JSON_NODE_HOLDS_ARRAY (rnode) ? json_node_get_array (rnode) : NULL;
      guint cn_len;
      if (cells == NULL)
        continue;
      cn_len = json_array_get_length (cells);
      for (guint c = 0; c < cn_len && c < 6; c++) {
        JsonNode *cell = json_array_get_element (cells, c);
        const char *txt = JSON_NODE_HOLDS_VALUE (cell) ? json_node_get_string (cell) : "";
        GtkWidget *lbl = gtk_label_new (txt != NULL ? txt : "");
        gtk_label_set_xalign (GTK_LABEL (lbl), 0.0f);
        gtk_label_set_wrap (GTK_LABEL (lbl), TRUE);
        gtk_grid_attach (GTK_GRID (grid), lbl, (int) c, row_idx, 1, 1);
      }
      row_idx++;
    }
  }
  gtk_box_append (GTK_BOX (body), grid);
}

static void
append_ui_block_callout (GtkWidget *body, JsonObject *blk)
{
  const char *text = ha_dashboard_string (blk, "text");
  const char *tone = ha_dashboard_string (blk, "tone");
  GtkWidget *box;
  GtkWidget *lbl;

  if (text == NULL || *text == '\0')
    return;
  box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  gtk_widget_add_css_class (box, "hv-device-hero");
  if (tone != NULL && *tone != '\0') {
    GtkWidget *badge = gtk_label_new (tone);
    gtk_widget_add_css_class (badge, "hv-device-kind-pill");
    gtk_widget_set_valign (badge, GTK_ALIGN_START);
    gtk_box_append (GTK_BOX (box), badge);
  }
  lbl = gtk_label_new (text);
  gtk_label_set_xalign (GTK_LABEL (lbl), 0.0f);
  gtk_label_set_wrap (GTK_LABEL (lbl), TRUE);
  gtk_widget_set_hexpand (lbl, TRUE);
  gtk_box_append (GTK_BOX (box), lbl);
  gtk_box_append (GTK_BOX (body), box);
}

void
ha_layer_overlay_dismiss_ui_card (HaLayerOverlay *overlay)
{
  if (overlay == NULL)
    return;
  g_clear_handle_id (&overlay->ui_card_ttl_id, g_source_remove);
  overlay->ui_card_pinned = FALSE;
  if (overlay->ui_card_pin_btn != NULL)
    gtk_toggle_button_set_active (overlay->ui_card_pin_btn, FALSE);
  if (overlay->mode == HA_OVERLAY_MODE_UI_CARD)
    ha_layer_overlay_hide (overlay);
}

void
ha_layer_overlay_show_ui_card (HaLayerOverlay *overlay, const char *card_json)
{
  g_autoptr (JsonParser) parser = NULL;
  g_autoptr (GError) error = NULL;
  JsonNode *root_node;
  JsonObject *root;
  const char *card_id;
  const char *title;
  const char *subtitle;
  gboolean pin;
  gboolean same_card = FALSE;
  gint64 ttl_s = 30;
  JsonArray *blocks;
  JsonArray *actions;
  GtkWidget *child;

  g_return_if_fail (overlay != NULL);
  if (card_json == NULL || *card_json == '\0')
    return;

  parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, card_json, -1, &error)) {
    g_warning ("ha-shell invalid ui_card JSON: %s", error != NULL ? error->message : "parse_error");
    return;
  }
  root_node = json_parser_get_root (parser);
  if (root_node == NULL || !JSON_NODE_HOLDS_OBJECT (root_node))
    return;
  root = json_node_get_object (root_node);

  if (ha_dashboard_bool (root, "dismiss")) {
    ha_layer_overlay_dismiss_ui_card (overlay);
    return;
  }

  card_id = ha_dashboard_string (root, "card_id");
  same_card = (overlay->mode == HA_OVERLAY_MODE_UI_CARD &&
               card_id != NULL && *card_id != '\0' &&
               g_strcmp0 (overlay->active_ui_card_id, card_id) == 0);
  g_free (overlay->active_ui_card_id);
  overlay->active_ui_card_id = (card_id != NULL && *card_id != '\0') ? g_strdup (card_id) : NULL;

  title = ha_dashboard_string (root, "title");
  subtitle = ha_dashboard_string (root, "subtitle");
  pin = ha_dashboard_bool (root, "pin");
  if (json_object_has_member (root, "ttl_s")) {
    ttl_s = json_object_get_int_member (root, "ttl_s");
    ttl_s = CLAMP (ttl_s, 5, 600);
  }
  overlay->ui_card_ttl_s = (guint) ttl_s;
  overlay->ui_card_pinned = pin;
  if (overlay->ui_card_pin_btn != NULL)
    gtk_toggle_button_set_active (overlay->ui_card_pin_btn, pin);

  if (overlay->ui_card_title != NULL)
    gtk_label_set_text (overlay->ui_card_title, (title != NULL && *title != '\0') ? title : "智能卡片");
  if (overlay->ui_card_subtitle != NULL) {
    gboolean has_sub = (subtitle != NULL && *subtitle != '\0');
    gtk_label_set_text (overlay->ui_card_subtitle, has_sub ? subtitle : "");
    gtk_widget_set_visible (GTK_WIDGET (overlay->ui_card_subtitle), has_sub);
  }

  if (overlay->ui_card_body != NULL) {
    while ((child = gtk_widget_get_first_child (overlay->ui_card_body)) != NULL)
      gtk_box_remove (GTK_BOX (overlay->ui_card_body), child);

    blocks = ha_dashboard_array (root, "blocks");
    if (blocks != NULL) {
      guint n = json_array_get_length (blocks);
      for (guint i = 0; i < n && i < 8; i++) {
        JsonNode *bnode = json_array_get_element (blocks, i);
        JsonObject *blk = JSON_NODE_HOLDS_OBJECT (bnode) ? json_node_get_object (bnode) : NULL;
        const char *btype;
        if (blk == NULL)
          continue;
        btype = ha_dashboard_string (blk, "type");
        if (g_strcmp0 (btype, "stat_row") == 0)
          append_ui_block_stat_row (overlay->ui_card_body, blk);
        else if (g_strcmp0 (btype, "checklist") == 0)
          append_ui_block_checklist (overlay, overlay->ui_card_body, blk);
        else if (g_strcmp0 (btype, "keyvalue") == 0)
          append_ui_block_keyvalue (overlay->ui_card_body, blk);
        else if (g_strcmp0 (btype, "timeline") == 0)
          append_ui_block_timeline (overlay->ui_card_body, blk);
        else if (g_strcmp0 (btype, "table") == 0)
          append_ui_block_table (overlay->ui_card_body, blk);
        else if (g_strcmp0 (btype, "callout") == 0)
          append_ui_block_callout (overlay->ui_card_body, blk);
      }
    }
  }

  if (overlay->ui_card_actions != NULL) {
    guint act_count = 0;
    while ((child = gtk_widget_get_first_child (overlay->ui_card_actions)) != NULL)
      gtk_box_remove (GTK_BOX (overlay->ui_card_actions), child);

    actions = ha_dashboard_array (root, "actions");
    if (actions != NULL) {
      guint n = json_array_get_length (actions);
      for (guint i = 0; i < n && i < 4; i++) {
        JsonNode *anode = json_array_get_element (actions, i);
        JsonObject *act = JSON_NODE_HOLDS_OBJECT (anode) ? json_node_get_object (anode) : NULL;
        const char *lbl;
        JsonObject *act_inner;
        char *payload;
        GtkWidget *btn;

        if (act == NULL)
          continue;
        lbl = ha_dashboard_string (act, "label");
        act_inner = ha_dashboard_object (act, "action");
        if (lbl == NULL || *lbl == '\0')
          continue;
        payload = act_inner != NULL ? normalize_ui_card_action_json (act_inner) : NULL;
        btn = gtk_button_new_with_label (lbl);
        gtk_widget_add_css_class (btn, "ha-device-sheet-btn");
        if (payload != NULL)
          g_object_set_data_full (G_OBJECT (btn), "ha-ui-card-action", payload, g_free);
        g_signal_connect (btn, "clicked", G_CALLBACK (on_ui_card_action_clicked), overlay);
        gtk_box_append (GTK_BOX (overlay->ui_card_actions), btn);
        act_count++;
      }
    }
    gtk_widget_set_visible (overlay->ui_card_actions, act_count > 0);
  }

  if (!same_card)
    ha_layer_overlay_show_mode (overlay, HA_OVERLAY_MODE_UI_CARD);
  sync_ui_card_voice_bar (overlay);
  if (!same_card || overlay->ui_card_ttl_id == 0)
    arm_ui_card_ttl (overlay);
}

void
ha_layer_overlay_hide (HaLayerOverlay *overlay)
{
  HaOverlayMode prev_mode;
  gboolean was_auto_opened;

  g_return_if_fail (overlay != NULL);

  prev_mode = overlay->mode;
  was_auto_opened = overlay->voice_auto_opened;

  if (overlay->sheet_holder != NULL) {
    HaOverlaySheet *sheet = HA_OVERLAY_SHEET (overlay->sheet_holder);
    overlay_sheet_stop (sheet);
    sheet->dismissing = FALSE;
    sheet->offset_y = 0.0;
  }
  if (overlay->voice_metro_stage != NULL)
    metro_voice_stage_stop (HA_METRO_VOICE_STAGE (overlay->voice_metro_stage), FALSE);
  if (overlay->standby_root != NULL) {
    HaStandbyVeil *veil = HA_STANDBY_VEIL (overlay->standby_root);
    standby_veil_stop (veil, FALSE);
    veil->dismissing = FALSE;
    ha_presence_veil_snap (&veil->state, 0.0);
  }
  if (overlay->backdrop != NULL)
    gtk_widget_add_css_class (overlay->backdrop, "ha-overlay-backdrop");
  overlay->mode = HA_OVERLAY_MODE_NONE;
  overlay->voice_auto_opened = FALSE;
  overlay->voice_saw_non_idle = FALSE;
  g_clear_handle_id (&overlay->voice_auto_hide_id, g_source_remove);
  g_clear_handle_id (&overlay->voice_expiry_id, g_source_remove);
  g_clear_handle_id (&overlay->ui_card_ttl_id, g_source_remove);
  g_clear_pointer (&overlay->active_device_id, g_free);
  g_clear_pointer (&overlay->active_ui_card_id, g_free);
  sync_voice_timer (overlay);
  if (overlay->windowed)
    gtk_widget_set_visible (overlay->backdrop, FALSE);
  else
    gtk_widget_set_visible (GTK_WIDGET (overlay->window), FALSE);

  if (prev_mode != HA_OVERLAY_MODE_NONE) {
    ha_log_event (G_LOG_LEVEL_INFO, "ha-overlay", "overlay_mode_changed", NULL,
                  "prev=%s next=none auto_opened=%d",
                  overlay_mode_name (prev_mode),
                  was_auto_opened);
  }
}

HaOverlayMode ha_layer_overlay_get_mode (const HaLayerOverlay *overlay) { return overlay != NULL ? overlay->mode : HA_OVERLAY_MODE_NONE; }

void
ha_layer_overlay_update_clock (HaLayerOverlay *overlay,
                               const char     *time_text,
                               const char     *date_text)
{
  gboolean standby_changed = FALSE;

  if (overlay == NULL)
    return;
  if (time_text != NULL) {
    if (overlay->cc_clock_label != NULL &&
        g_strcmp0 (gtk_label_get_text (overlay->cc_clock_label), time_text) != 0)
      gtk_label_set_text (overlay->cc_clock_label, time_text);
    if (overlay->standby_clock != NULL &&
        g_strcmp0 (gtk_label_get_text (overlay->standby_clock), time_text) != 0) {
      gtk_label_set_text (overlay->standby_clock, time_text);
      standby_changed = TRUE;
    }
    if (overlay->standby_stack_hh != NULL && overlay->standby_stack_mm != NULL) {
      g_auto (GStrv) parts = g_strsplit (time_text, ":", 2);
      if (parts != NULL && parts[0] != NULL) {
        const char *mm = parts[1] != NULL ? parts[1] : "";
        if (g_strcmp0 (gtk_label_get_text (overlay->standby_stack_hh), parts[0]) != 0 ||
            g_strcmp0 (gtk_label_get_text (overlay->standby_stack_mm), mm) != 0) {
          gtk_label_set_text (overlay->standby_stack_hh, parts[0]);
          gtk_label_set_text (overlay->standby_stack_mm, mm);
          standby_changed = TRUE;
        }
      }
    }
  }
  if (overlay->standby_analog != NULL && gtk_widget_get_visible (overlay->standby_analog)) {
    ha_analog_clock_tick (overlay->standby_analog);
    standby_changed = TRUE;
  }
  if (date_text != NULL) {
    if (overlay->cc_date_label != NULL &&
        g_strcmp0 (gtk_label_get_text (overlay->cc_date_label), date_text) != 0)
      gtk_label_set_text (overlay->cc_date_label, date_text);
    if (overlay->standby_date != NULL &&
        g_strcmp0 (gtk_label_get_text (overlay->standby_date), date_text) != 0) {
      gtk_label_set_text (overlay->standby_date, date_text);
      standby_changed = TRUE;
    }
  }
  if (standby_changed && GTK_IS_WIDGET (overlay->standby_root))
    g_clear_object (&HA_STANDBY_VEIL (overlay->standby_root)->content_cache);
}

void
ha_layer_overlay_update_standby_info (HaLayerOverlay *overlay,
                                      const char     *weather_summary,
                                      const char     *room_summary,
                                      gboolean        ha_live)
{
  gboolean changed = FALSE;
  gboolean zh = ha_i18n_language_is_zh ();
  g_autofree char *w_clean = weather_summary != NULL ? g_strstrip (g_strdup (weather_summary)) : NULL;
  g_autofree char *r_clean = room_summary != NULL ? g_strstrip (g_strdup (room_summary)) : NULL;
  gboolean has_w = w_clean != NULL && *w_clean != '\0';
  gboolean has_r = r_clean != NULL && *r_clean != '\0';
  const char *w_display = has_w
    ? w_clean
    : (!has_r ? (ha_live ? (zh ? "等待环境数据" : "Syncing climate")
                         : (zh ? "Home Assistant 离线" : "Home Assistant offline"))
              : "");
  gboolean show_w = has_w || !has_r;
  gboolean show_sep = has_w && has_r;

  if (overlay == NULL)
    return;
  if (overlay->standby_weather != NULL) {
    if (g_strcmp0 (gtk_label_get_text (overlay->standby_weather), w_display) != 0) {
      gtk_label_set_text (overlay->standby_weather, w_display);
      changed = TRUE;
    }
    if (gtk_widget_get_visible (GTK_WIDGET (overlay->standby_weather)) != show_w) {
      gtk_widget_set_visible (GTK_WIDGET (overlay->standby_weather), show_w);
      changed = TRUE;
    }
  }
  if (overlay->standby_room != NULL) {
    const char *r_display = has_r ? r_clean : "";
    if (g_strcmp0 (gtk_label_get_text (overlay->standby_room), r_display) != 0) {
      gtk_label_set_text (overlay->standby_room, r_display);
      changed = TRUE;
    }
    if (gtk_widget_get_visible (GTK_WIDGET (overlay->standby_room)) != has_r) {
      gtk_widget_set_visible (GTK_WIDGET (overlay->standby_room), has_r);
      changed = TRUE;
    }
  }
  if (overlay->standby_sep != NULL &&
      gtk_widget_get_visible (overlay->standby_sep) != show_sep) {
    gtk_widget_set_visible (overlay->standby_sep, show_sep);
    changed = TRUE;
  }
  if (overlay->standby_dot != NULL) {
    gboolean was_conn = gtk_widget_has_css_class (overlay->standby_dot, "connected");
    if (ha_live && !was_conn) {
      gtk_widget_add_css_class (overlay->standby_dot, "connected");
      changed = TRUE;
    } else if (!ha_live && was_conn) {
      gtk_widget_remove_css_class (overlay->standby_dot, "connected");
      changed = TRUE;
    }
  }
  if (overlay->cc_ha_dot != NULL) {
    if (ha_live)
      gtk_widget_add_css_class (overlay->cc_ha_dot, "connected");
    else
      gtk_widget_remove_css_class (overlay->cc_ha_dot, "connected");
  }
  if (changed && GTK_IS_WIDGET (overlay->standby_root))
    g_clear_object (&HA_STANDBY_VEIL (overlay->standby_root)->content_cache);
}

void
ha_layer_overlay_update_dashboard (HaLayerOverlay *overlay, JsonObject *root)
{
  if (overlay == NULL)
    return;
  g_clear_pointer (&overlay->drawer_root, json_object_unref);
  if (root != NULL)
    overlay->drawer_root = json_object_ref (root);
  if (overlay->mode == HA_OVERLAY_MODE_DRAWER) {
    if (g_strcmp0 (overlay->drawer_tab_name, "devices") == 0)
      render_drawer_devices (overlay);
    else if (g_strcmp0 (overlay->drawer_tab_name, "media") == 0)
      render_drawer_media (overlay);
  }
}

void
ha_layer_overlay_update_sys (HaLayerOverlay     *overlay,
                             const HaSysStatus *sys)
{
  g_autofree char *batt_txt = NULL;

  if (overlay == NULL || sys == NULL)
    return;
  if (overlay->cc_wifi_icon != NULL)
    gtk_image_set_from_icon_name (overlay->cc_wifi_icon, ha_sys_status_wifi_icon (sys));
  if (overlay->cc_batt_icon != NULL)
    gtk_image_set_from_icon_name (overlay->cc_batt_icon, ha_sys_status_battery_icon (sys));
  if (overlay->cc_batt_label != NULL) {
    if (sys->has_battery && sys->battery_percent >= 0)
      batt_txt = g_strdup_printf ("%s%d%%", sys->charging ? "⚡" : "", sys->battery_percent);
    else
      batt_txt = g_strdup ("AC");
    set_metric_label (overlay->cc_batt_label, batt_txt, 68, 1800);
  }
}

void
ha_layer_overlay_set_perf_callback (HaLayerOverlay *overlay,
                                    void          (*callback) (gboolean enabled, gpointer user_data),
                                    gpointer        user_data)
{
  if (overlay != NULL && overlay->settings_view != NULL)
    ha_settings_view_set_perf_callback (overlay->settings_view, callback, user_data);
}

void
ha_layer_overlay_sync_perf_hud (HaLayerOverlay *overlay, gboolean enabled)
{
  if (overlay != NULL && overlay->settings_view != NULL)
    ha_settings_view_sync_perf_hud (overlay->settings_view, enabled);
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
  if (GTK_IS_WIDGET (overlay->standby_root)) {
    HaStandbyVeil *veil = HA_STANDBY_VEIL (overlay->standby_root);
    g_clear_object (&veil->bg_cache);
    g_clear_object (&veil->content_cache);
    gtk_widget_queue_draw (overlay->standby_root);
  }
}

gboolean
ha_layer_overlay_get_standby_bedside (const HaLayerOverlay *overlay)
{
  return overlay != NULL && overlay->standby_bedside;
}

void
ha_layer_overlay_show_standby_animated (HaLayerOverlay *overlay)
{
  HaOverlaySheet *sheet;
  HaStandbyVeil *veil;
  g_return_if_fail (overlay != NULL);

  sheet = overlay->sheet_holder != NULL ? HA_OVERLAY_SHEET (overlay->sheet_holder) : NULL;
  if (sheet != NULL)
    overlay_sheet_stop (sheet);
  if (overlay->voice_metro_stage != NULL)
    metro_voice_stage_stop (HA_METRO_VOICE_STAGE (overlay->voice_metro_stage), FALSE);

  veil = overlay->standby_root != NULL ? HA_STANDBY_VEIL (overlay->standby_root) : NULL;
  overlay->mode = HA_OVERLAY_MODE_STANDBY;
  overlay->voice_auto_opened = FALSE;
  g_clear_pointer (&overlay->active_device_id, g_free);
  sync_voice_timer (overlay);

  if (overlay->backdrop != NULL)
    gtk_widget_remove_css_class (overlay->backdrop, "ha-overlay-backdrop");
  apply_standby_style_classes (overlay);
  gtk_stack_set_visible_child_name (overlay->mode_stack, "standby");

  if (veil != NULL) {
    ha_presence_veil_set_reduced_motion (&veil->state, overlay->reduced_motion);
    veil->dismissing = FALSE;
    ha_presence_veil_start_enter (&veil->state);
  }

  if (overlay->windowed)
    gtk_widget_set_visible (overlay->backdrop, TRUE);
  else
    gtk_window_present (overlay->window);

  if (veil != NULL)
    standby_veil_kick (veil);
}

void
ha_layer_overlay_dismiss_standby_animated (HaLayerOverlay *overlay)
{
  HaStandbyVeil *veil;
  g_return_if_fail (overlay != NULL);

  veil = overlay->standby_root != NULL ? HA_STANDBY_VEIL (overlay->standby_root) : NULL;
  if (overlay->mode != HA_OVERLAY_MODE_STANDBY) {
    if (veil != NULL && veil->dismissing)
      return;
    return;
  }

  overlay->mode = HA_OVERLAY_MODE_NONE;
  if (veil == NULL) {
    ha_layer_overlay_hide (overlay);
    return;
  }

  if (overlay->backdrop != NULL)
    gtk_widget_remove_css_class (overlay->backdrop, "ha-overlay-backdrop");
  ha_presence_veil_set_reduced_motion (&veil->state, overlay->reduced_motion);
  veil->dismissing = TRUE;
  ha_presence_veil_start_exit (&veil->state);
  standby_veil_kick (veil);
}

void
ha_layer_overlay_dismiss_voice_animated (HaLayerOverlay *overlay)
{
  g_return_if_fail (overlay != NULL);
  if (overlay->mode != HA_OVERLAY_MODE_VOICE)
    return;
  on_metro_voice_close_clicked (NULL, overlay);
}

void
ha_layer_overlay_set_presence_zone (HaLayerOverlay *overlay, HaPresenceZone zone)
{
  HaStandbyVeil *veil;
  gboolean trigger_pulse;

  g_return_if_fail (overlay != NULL);
  trigger_pulse = (overlay->mode == HA_OVERLAY_MODE_STANDBY &&
                   overlay->presence_zone != HA_PRESENCE_ZONE_FAR &&
                   zone == HA_PRESENCE_ZONE_FAR);
  overlay->presence_zone = zone;

  if (overlay->standby_root == NULL)
    return;
  veil = HA_STANDBY_VEIL (overlay->standby_root);
  veil->zone = zone;
  ha_presence_veil_set_zone (&veil->state, zone, trigger_pulse);
  if (overlay->mode == HA_OVERLAY_MODE_STANDBY && ha_presence_veil_is_active (&veil->state))
    standby_veil_kick (veil);
}

void
ha_layer_overlay_set_reduced_motion (HaLayerOverlay *overlay, gboolean reduced_motion)
{
  g_return_if_fail (overlay != NULL);
  overlay->reduced_motion = !!reduced_motion;
  sync_voice_timer (overlay);
  if (overlay->reduced_motion && overlay->voice_metro_stage != NULL)
    metro_voice_stage_stop (HA_METRO_VOICE_STAGE (overlay->voice_metro_stage), FALSE);
  if (overlay->standby_root != NULL) {
    HaStandbyVeil *veil = HA_STANDBY_VEIL (overlay->standby_root);
    ha_presence_veil_set_reduced_motion (&veil->state, overlay->reduced_motion);
    gtk_widget_queue_draw (overlay->standby_root);
  }
}

void
ha_layer_overlay_set_animation_speed (HaLayerOverlay *overlay, double speed)
{
  g_return_if_fail (overlay != NULL);
  overlay->animation_speed = isfinite (speed) ? CLAMP (speed, 0.25, 2.50) : 1.0;
}

void
ha_layer_overlay_set_motion_callback (HaLayerOverlay *overlay,
                                      void          (*callback) (gboolean active, gpointer user_data),
                                      gpointer        user_data)
{
  g_return_if_fail (overlay != NULL);
  overlay->motion_cb = callback;
  overlay->motion_user_data = user_data;
}

static gboolean
on_voice_auto_hide (gpointer user_data)
{
  HaLayerOverlay *overlay = user_data;
  overlay->voice_auto_hide_id = 0;
  if (overlay->mode == HA_OVERLAY_MODE_VOICE && overlay->voice_auto_opened) {
    ha_log_event (G_LOG_LEVEL_INFO, "ha-overlay", "voice_auto_dismiss", NULL,
                  "reason=auto_hide_timer");
    ha_layer_overlay_hide (overlay);
  }
  return G_SOURCE_REMOVE;
}

void
ha_layer_overlay_update_voice (HaLayerOverlay       *overlay,
                               HaVoiceMotionProfile  profile,
                               const char           *summary,
                               const char           *detail,
                               gboolean              active)
{
  gboolean zh = ha_i18n_language_is_zh ();
  const char *target_summary;
  const char *target_detail;
  gboolean profile_changed;
  g_return_if_fail (overlay != NULL);

  profile_changed = (overlay->voice_profile != profile);
  overlay->voice_profile = profile;

  target_summary = (summary != NULL && *summary != '\0')
    ? summary
    : (zh ? "语音助手已就绪" : "Voice assistant ready");
  if (g_strcmp0 (gtk_label_get_text (overlay->voice_summary), target_summary) != 0)
    gtk_label_set_text (overlay->voice_summary, target_summary);

  if (detail != NULL && *detail != '\0')
    target_detail = detail;
  else if (profile == HA_VOICE_MOTION_IDLE)
    target_detail = zh ? "说唤醒词开始对话，或点按下方快捷入口"
                       : "Say the wake word to talk, or tap a shortcut below";
  else
    target_detail = "";
  if (g_strcmp0 (gtk_label_get_text (overlay->voice_detail), target_detail) != 0)
    gtk_label_set_text (overlay->voice_detail, target_detail);

  if (!active && profile == HA_VOICE_MOTION_IDLE)
    overlay->voice_ui_synced = FALSE;
  sync_voice_phase_ui (overlay);
  overlay->ui_card_voice_active = (active && profile != HA_VOICE_MOTION_IDLE);
  sync_ui_card_voice_bar (overlay);

  if (active && profile != HA_VOICE_MOTION_IDLE) {
    overlay->voice_saw_non_idle = TRUE;
    g_clear_handle_id (&overlay->voice_auto_hide_id, g_source_remove);
    g_clear_handle_id (&overlay->voice_expiry_id, g_source_remove);
  }

  if (active && (overlay->mode == HA_OVERLAY_MODE_NONE || overlay->mode == HA_OVERLAY_MODE_STANDBY)) {
    ha_layer_overlay_show_mode (overlay, HA_OVERLAY_MODE_VOICE);
    overlay->voice_auto_opened = TRUE;
  } else if (!active && overlay->mode == HA_OVERLAY_MODE_VOICE && overlay->voice_auto_opened) {
    ha_log_event (G_LOG_LEVEL_INFO, "ha-overlay", "voice_auto_dismiss", NULL,
                  "reason=inactive");
    ha_layer_overlay_hide (overlay);
  } else {
    if (overlay->mode == HA_OVERLAY_MODE_VOICE &&
        overlay->voice_auto_opened &&
        overlay->voice_saw_non_idle &&
        profile == HA_VOICE_MOTION_IDLE &&
        overlay->voice_auto_hide_id == 0)
      overlay->voice_auto_hide_id = g_timeout_add (2600, on_voice_auto_hide, overlay);
    sync_voice_timer (overlay);
    if (overlay->mode == HA_OVERLAY_MODE_VOICE && (profile_changed || overlay->voice_redraw_id == 0)) {
      if (overlay->voice_canvas != NULL)
        gtk_widget_queue_draw (GTK_WIDGET (overlay->voice_canvas));
      if (overlay->voice_progress_bar != NULL)
        gtk_widget_queue_draw (GTK_WIDGET (overlay->voice_progress_bar));
    }
  }
}

static gboolean
on_voice_expiry_timeout (gpointer user_data)
{
  HaLayerOverlay *overlay = user_data;
  gboolean auto_dismiss;

  overlay->voice_expiry_id = 0;
  auto_dismiss = (overlay->mode == HA_OVERLAY_MODE_VOICE && overlay->voice_auto_opened);
  ha_log_event (G_LOG_LEVEL_INFO, "ha-overlay", "voice_auto_dismiss", NULL,
                "reason=expiry_timer auto_dismiss=%d", auto_dismiss);
  if (overlay->voice_user_query != NULL)
    gtk_widget_set_visible (GTK_WIDGET (overlay->voice_user_query), FALSE);
  if (overlay->voice_summary != NULL)
    gtk_widget_remove_css_class (GTK_WIDGET (overlay->voice_summary), "hv-voice-response");
  ha_layer_overlay_update_voice (overlay, HA_VOICE_MOTION_IDLE, NULL, NULL, !auto_dismiss);
  return G_SOURCE_REMOVE;
}

void
ha_layer_overlay_set_voice_turn_content (HaLayerOverlay *overlay,
                                         const char     *user_query,
                                         const char     *assistant_response,
                                         const char     *phase,
                                         gboolean        has_transcript,
                                         gboolean        is_final,
                                         gboolean        active,
                                         gint64          expires_ms)
{
  gboolean zh = ha_i18n_language_is_zh ();
  gboolean has_query = (user_query != NULL && *user_query != '\0');
  gboolean has_resp = (assistant_response != NULL && *assistant_response != '\0');

  g_return_if_fail (overlay != NULL);

  g_clear_handle_id (&overlay->voice_expiry_id, g_source_remove);
  if (active && expires_ms > 0) {
    gint64 now_ms = g_get_real_time () / 1000;
    gint64 rem_ms = CLAMP (expires_ms - now_ms, 200, 125000);
    overlay->voice_expiry_id = g_timeout_add ((guint) (rem_ms + 150), on_voice_expiry_timeout, overlay);
    ha_log_event (G_LOG_LEVEL_DEBUG, "ha-overlay", "voice_expiry_armed", NULL,
                  "phase=%s rem_ms=%" G_GINT64_FORMAT,
                  phase != NULL ? phase : "",
                  rem_ms + 150);
  }

  if (active && has_resp) {
    if (overlay->voice_user_query != NULL) {
      if (has_query) {
        g_autofree char *quoted = g_strdup_printf ("“%s”", user_query);
        if (g_strcmp0 (gtk_label_get_text (overlay->voice_user_query), quoted) != 0)
          gtk_label_set_text (overlay->voice_user_query, quoted);
        gtk_widget_set_visible (GTK_WIDGET (overlay->voice_user_query), TRUE);
      } else {
        gtk_widget_set_visible (GTK_WIDGET (overlay->voice_user_query), FALSE);
      }
    }
    if (overlay->voice_summary != NULL) {
      gtk_widget_remove_css_class (GTK_WIDGET (overlay->voice_summary), "hv-voice-live-partial");
      gtk_widget_remove_css_class (GTK_WIDGET (overlay->voice_summary), "hv-voice-live-final");
      gtk_widget_add_css_class (GTK_WIDGET (overlay->voice_summary), "hv-voice-response");
    }
    overlay->voice_live_synced = FALSE;
    if (overlay->voice_phase_label != NULL && g_strcmp0 (phase, "playback_finished") == 0) {
      const char *done_lbl = zh ? "播报完成" : "Done";
      if (g_strcmp0 (gtk_label_get_text (overlay->voice_phase_label), done_lbl) != 0)
        gtk_label_set_text (overlay->voice_phase_label, done_lbl);
    }
    sync_ui_card_voice_bar (overlay);
    return;
  }

  if (overlay->voice_user_query != NULL)
    gtk_widget_set_visible (GTK_WIDGET (overlay->voice_user_query), FALSE);
  if (overlay->voice_summary != NULL)
    gtk_widget_remove_css_class (GTK_WIDGET (overlay->voice_summary), "hv-voice-response");

  ha_layer_overlay_set_voice_transcript_state (overlay, has_transcript && active, is_final);
  if (active && phase != NULL && overlay->voice_phase_label != NULL) {
    const char *semantic_lbl = NULL;
    if (g_strcmp0 (phase, "searching") == 0)
      semantic_lbl = zh ? "正在搜索" : "Searching";
    else if (g_strcmp0 (phase, "executing") == 0)
      semantic_lbl = zh ? "正在执行" : "Executing";
    else if (g_strcmp0 (phase, "clarifying") == 0)
      semantic_lbl = zh ? "需要补充信息" : "Clarifying";
    else if (g_strcmp0 (phase, "confirming") == 0)
      semantic_lbl = zh ? "需要确认" : "Confirming";
    if (semantic_lbl != NULL && g_strcmp0 (gtk_label_get_text (overlay->voice_phase_label), semantic_lbl) != 0)
      gtk_label_set_text (overlay->voice_phase_label, semantic_lbl);
  }
  sync_ui_card_voice_bar (overlay);
}

void
ha_layer_overlay_set_voice_transcript_state (HaLayerOverlay *overlay,
                                             gboolean        has_transcript,
                                             gboolean        is_final)
{
  gboolean zh = ha_i18n_language_is_zh ();
  g_return_if_fail (overlay != NULL);
  if (overlay->voice_summary == NULL)
    return;
  has_transcript = !!has_transcript;
  is_final = !!is_final;

  if (overlay->voice_phase_label != NULL) {
    const char *want = NULL;
    if (has_transcript && !is_final && overlay->voice_profile == HA_VOICE_MOTION_LISTENING)
      want = zh ? "实时转写" : "Live ASR";
    else if (has_transcript && is_final && overlay->voice_profile == HA_VOICE_MOTION_STT)
      want = zh ? "已识别" : "Recognized";
    if (want != NULL && g_strcmp0 (gtk_label_get_text (overlay->voice_phase_label), want) != 0)
      gtk_label_set_text (overlay->voice_phase_label, want);
  }

  if (overlay->voice_live_synced &&
      overlay->voice_live_has_transcript == has_transcript &&
      overlay->voice_live_is_final == is_final)
    return;
  overlay->voice_live_synced = TRUE;
  overlay->voice_live_has_transcript = has_transcript;
  overlay->voice_live_is_final = is_final;

  gtk_widget_remove_css_class (GTK_WIDGET (overlay->voice_summary), "hv-voice-live-partial");
  gtk_widget_remove_css_class (GTK_WIDGET (overlay->voice_summary), "hv-voice-live-final");
  if (has_transcript)
    gtk_widget_add_css_class (GTK_WIDGET (overlay->voice_summary),
                              is_final ? "hv-voice-live-final" : "hv-voice-live-partial");
}

static void
set_widget_active_class (GtkWidget *w, gboolean active)
{
  if (w == NULL)
    return;
  if (active)
    gtk_widget_add_css_class (w, "active");
  else
    gtk_widget_remove_css_class (w, "active");
}

void
ha_layer_overlay_update_status (HaLayerOverlay *overlay, const HaStatusModel *model)
{
  if (overlay == NULL)
    return;
  if (overlay->settings_view != NULL)
    ha_settings_view_update_status (overlay->settings_view, model);
  if (model != NULL) {
    const char *va_sum = model->voice_audio.summary != NULL ? model->voice_audio.summary : "";
    const char *va_det = model->voice_audio.detail != NULL ? model->voice_audio.detail : "";
    gboolean muted = (strstr (va_sum, "静音") != NULL || strstr (va_sum, "Muted") != NULL ||
                      strstr (va_sum, "Mute") != NULL || strstr (va_det, "静音") != NULL);
    gboolean night = (strstr (va_sum, "夜间") != NULL || strstr (va_sum, "Night") != NULL ||
                      strstr (va_det, "夜间") != NULL || strstr (va_det, "Night") != NULL);
    set_widget_active_class (overlay->voice_mute_btn, muted);
    set_widget_active_class (overlay->voice_night_btn, night);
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
  set_metric_label (overlay->brightness_value, label, 64, 2400);
  overlay->updating_slider = FALSE;
  ha_settings_view_sync_brightness (overlay->settings_view, brightness);
}

GtkWidget *ha_layer_overlay_get_sheet_widget (HaLayerOverlay *overlay) { return overlay->backdrop; }
