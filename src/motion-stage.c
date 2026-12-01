#include "motion-stage.h"

#include <math.h>

struct _HaMotionStage {
  GtkWidget parent_instance;
  GtkWidget *current_child;
  GtkWidget *neighbor_child;
  int neighbor_dir;
  double offset_x;
  double gap;
  HaSpringState spring;
  guint tick_id;
  gint64 last_tick_us;
  gboolean committing;
  gboolean animating;
  gboolean dragging;
  gboolean motion_active;
  gboolean edit_mode;
  gboolean holding;

  double zoom_scale;
  HaSpringState zoom_spring;
  double press_scale;
  HaSpringState press_spring;
  double animation_speed;

  int snap_w;
  int snap_h;

  HaMotionProgressCallback on_progress;
  HaMotionSettleCallback on_settled;
  gpointer cb_user_data;
  HaMotionActiveCallback on_motion_active;
  gpointer motion_cb_data;
};

G_DEFINE_TYPE (HaMotionStage, ha_motion_stage, GTK_TYPE_WIDGET)

static void
set_motion_active (HaMotionStage *self, gboolean active)
{
  active = !!active;
  if (self->motion_active == active)
    return;
  self->motion_active = active;
  if (self->on_motion_active != NULL)
    self->on_motion_active (active, self->motion_cb_data);
}

static GdkTexture *
get_child_snap (GtkWidget *child)
{
  if (child == NULL)
    return NULL;
  return g_object_get_data (G_OBJECT (child), "ha-stage-snap");
}

static void
set_child_snap (GtkWidget *child, GdkTexture *tex)
{
  if (child == NULL)
    return;
  if (tex != NULL)
    g_object_set_data_full (G_OBJECT (child), "ha-stage-snap", tex, g_object_unref);
  else
    g_object_set_data (G_OBJECT (child), "ha-stage-snap", NULL);
}

static GdkTexture *
render_child_snapshot (HaMotionStage *self, GtkWidget *child, int w, int h)
{
  GtkNative *native = gtk_widget_get_native (GTK_WIDGET (self));
  GskRenderer *renderer = native != NULL ? gtk_native_get_renderer (native) : NULL;

  if (renderer == NULL || child == NULL || w < 2 || h < 2)
    return NULL;
  if (!gtk_widget_get_mapped (child) ||
      gtk_widget_get_width (child) < 2 ||
      gtk_widget_get_height (child) < 2)
    return NULL;

  gtk_widget_set_child_visible (child, TRUE);
  GtkSnapshot *snap = gtk_snapshot_new ();
  gtk_widget_snapshot_child (GTK_WIDGET (self), child, snap);
  GskRenderNode *node = gtk_snapshot_free_to_node (snap);
  if (node == NULL)
    return NULL;

  graphene_rect_t vp = GRAPHENE_RECT_INIT (0.0f, 0.0f, (float) w, (float) h);
  GdkTexture *tex = gsk_renderer_render_texture (renderer, node, &vp);
  gsk_render_node_unref (node);
  return tex;
}

static gboolean on_stage_tick (GtkWidget *widget, GdkFrameClock *clock, gpointer user_data);

static void
ensure_stage_tick (HaMotionStage *self)
{
  if (self->tick_id == 0) {
    self->last_tick_us = 0;
    self->tick_id = gtk_widget_add_tick_callback (GTK_WIDGET (self), on_stage_tick, self, NULL);
  }
}

static void
stop_swipe_tick (HaMotionStage *self)
{
  self->animating = FALSE;
  self->spring.active = FALSE;
  if (self->tick_id != 0 && !self->zoom_spring.active && !self->press_spring.active) {
    gtk_widget_remove_tick_callback (GTK_WIDGET (self), self->tick_id);
    self->tick_id = 0;
    self->last_tick_us = 0;
  }
}

static void
stop_all_ticks (HaMotionStage *self)
{
  if (self->tick_id != 0) {
    gtk_widget_remove_tick_callback (GTK_WIDGET (self), self->tick_id);
    self->tick_id = 0;
  }
  self->last_tick_us = 0;
  self->animating = FALSE;
  self->spring.active = FALSE;
  self->zoom_spring.active = FALSE;
  self->press_spring.active = FALSE;
}

static void
notify_progress (HaMotionStage *self)
{
  if (self->on_progress != NULL) {
    int w = MAX (1, gtk_widget_get_width (GTK_WIDGET (self)));
    self->on_progress (self->offset_x, (double) w, self->neighbor_dir, self->cb_user_data);
  }
}

static gboolean
step_stage_spring_scaled (HaSpringState *s, double dt, double speed)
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
on_stage_tick (GtkWidget *widget, GdkFrameClock *clock, gpointer user_data)
{
  HaMotionStage *self = HA_MOTION_STAGE (user_data);
  gint64 now_us = gdk_frame_clock_get_frame_time (clock);
  double dt;
  double speed = CLAMP (self->animation_speed, 0.25, 2.50);
  gboolean was_animating = self->animating;
  gboolean any_running;

  (void) widget;
  if (now_us <= 0)
    now_us = g_get_monotonic_time ();

  dt = (self->last_tick_us > 0)
    ? (double) (now_us - self->last_tick_us) / (double) G_USEC_PER_SEC
    : (1.0 / 60.0);
  self->last_tick_us = now_us;

  if (self->zoom_spring.active) {
    step_stage_spring_scaled (&self->zoom_spring, dt, speed);
    self->zoom_scale = self->zoom_spring.value;
  }

  if (self->press_spring.active) {
    step_stage_spring_scaled (&self->press_spring, dt, speed);
    self->press_scale = self->press_spring.value;
  }

  if (self->animating) {
    if (!step_stage_spring_scaled (&self->spring, dt, speed))
      self->animating = FALSE;
    self->offset_x = self->spring.value;
    notify_progress (self);
  }

  gtk_widget_queue_draw (GTK_WIDGET (self));

  if (was_animating && !self->animating) {
    gboolean committed = self->committing;
    int dir = self->neighbor_dir;
    self->dragging = FALSE;
    self->committing = FALSE;
    if (!self->zoom_spring.active && !self->press_spring.active) {
      self->tick_id = 0;
      self->last_tick_us = 0;
      set_motion_active (self, FALSE);
    }
    if (self->on_settled != NULL)
      self->on_settled (committed, dir, self->cb_user_data);
    if (!self->animating && !self->zoom_spring.active && !self->press_spring.active)
      return G_SOURCE_REMOVE;
  }

  any_running = self->animating || self->zoom_spring.active || self->press_spring.active;
  if (any_running)
    return G_SOURCE_CONTINUE;

  self->tick_id = 0;
  self->last_tick_us = 0;
  set_motion_active (self, self->dragging);
  return G_SOURCE_REMOVE;
}

static void
start_spring_to (HaMotionStage *self,
                 double         target,
                 double         velocity,
                 HaSpringParams params,
                 gboolean       committing)
{
  stop_swipe_tick (self);
  ha_spring_init (&self->spring, self->offset_x, params);
  self->spring.velocity = CLAMP (velocity, -5000.0, 5000.0);
  self->committing = committing;
  ha_spring_set_target (&self->spring, target);

  if (!self->spring.active) {
    self->offset_x = target;
    self->dragging = FALSE;
    set_motion_active (self, self->zoom_spring.active || self->press_spring.active);
    notify_progress (self);
    gtk_widget_queue_draw (GTK_WIDGET (self));
    self->committing = FALSE;
    if (self->on_settled != NULL)
      self->on_settled (committing, self->neighbor_dir, self->cb_user_data);
    return;
  }

  self->dragging = FALSE;
  self->animating = TRUE;
  set_motion_active (self, TRUE);
  ensure_stage_tick (self);
}

static void
ha_motion_stage_measure (GtkWidget      *widget,
                         GtkOrientation  orientation,
                         int             for_size,
                         int            *minimum,
                         int            *natural,
                         int            *minimum_baseline,
                         int            *natural_baseline)
{
  HaMotionStage *self = HA_MOTION_STAGE (widget);
  int min_s = 0, nat_s = 0;

  if (self->current_child != NULL && gtk_widget_should_layout (self->current_child))
    gtk_widget_measure (self->current_child, orientation, for_size, &min_s, &nat_s, NULL, NULL);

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
ensure_stage_child (HaMotionStage *stage, GtkWidget *child)
{
  if (child != NULL && gtk_widget_get_parent (child) != GTK_WIDGET (stage)) {
    gtk_widget_set_parent (child, GTK_WIDGET (stage));
    gtk_widget_queue_allocate (GTK_WIDGET (stage));
  }
}

static void
ha_motion_stage_size_allocate (GtkWidget *widget,
                               int        width,
                               int        height,
                               int        baseline)
{
  HaMotionStage *self = HA_MOTION_STAGE (widget);
  GtkAllocation alloc = { 0, 0, width, height };
  (void) baseline;

  if (self->snap_w != width || self->snap_h != height) {
    ha_motion_stage_invalidate_all (self);
    self->snap_w = width;
    self->snap_h = height;
  }

  for (GtkWidget *c = gtk_widget_get_first_child (widget);
       c != NULL;
       c = gtk_widget_get_next_sibling (c)) {
    gtk_widget_size_allocate (c, &alloc, -1);
  }
}

static void
snapshot_transformed_child (GtkWidget   *stage_widget,
                            GtkWidget   *child,
                            GdkTexture  *snap_tex,
                            GtkSnapshot *snapshot,
                            double       tx,
                            double       ty,
                            double       scale,
                            double       edit_p,
                            double       w,
                            double       h)
{
  GskTransform *tf;
  graphene_rect_t r = GRAPHENE_RECT_INIT (0.0f, 0.0f, (float) w, (float) h);

  if (child == NULL && snap_tex == NULL)
    return;

  gtk_snapshot_save (snapshot);
  tf = gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT ((float) tx, (float) ty));
  if (fabs (scale - 1.0) > 1e-4 && w > 1.0 && h > 1.0) {
    tf = gsk_transform_translate (tf, &GRAPHENE_POINT_INIT ((float) (w * 0.5), (float) (h * 0.5)));
    tf = gsk_transform_scale (tf, (float) scale, (float) scale);
    tf = gsk_transform_translate (tf, &GRAPHENE_POINT_INIT ((float) (-w * 0.5), (float) (-h * 0.5)));
  }
  gtk_snapshot_transform (snapshot, tf);
  gsk_transform_unref (tf);

  if (edit_p > 0.01) {
    GskRoundedRect rr;
    float widths[4] = { 2.0f, 2.0f, 2.0f, 2.0f };
    GdkRGBA c = { 1.0f, 1.0f, 1.0f, (float) (0.46 * edit_p) };
    GdkRGBA colors[4] = { c, c, c, c };
    gsk_rounded_rect_init_from_rect (&rr, &r, 26.0f);
    gtk_snapshot_push_rounded_clip (snapshot, &rr);
    if (snap_tex != NULL)
      gtk_snapshot_append_texture (snapshot, snap_tex, &r);
    else if (child != NULL)
      gtk_widget_snapshot_child (stage_widget, child, snapshot);
    gtk_snapshot_pop (snapshot);
    gtk_snapshot_append_border (snapshot, &rr, widths, colors);
  } else {
    if (snap_tex != NULL)
      gtk_snapshot_append_texture (snapshot, snap_tex, &r);
    else if (child != NULL)
      gtk_widget_snapshot_child (stage_widget, child, snapshot);
  }
  gtk_snapshot_restore (snapshot);
}

static void
ha_motion_stage_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  HaMotionStage *self = HA_MOTION_STAGE (widget);
  int w = gtk_widget_get_width (widget);
  int h = gtk_widget_get_height (widget);
  double p, edit_p, stride, ty;
  double nx = 0.0;
  gboolean in_motion = self->dragging || self->animating;
  gboolean use_snap;
  gboolean cur_visible;
  gboolean nbr_visible = FALSE;
  GdkTexture *cur_tex = NULL;
  GdkTexture *nbr_tex = NULL;

  if (w < 2 || h < 2)
    return;

  edit_p = CLAMP ((1.0 - self->zoom_scale) / 0.26, 0.0, 1.0);
  use_snap = in_motion || self->edit_mode || self->zoom_scale < 0.995 || self->press_scale < 0.998;
  stride = ((double) w + self->gap) * (1.0 - 0.20 * edit_p);
  ty = -10.0 * edit_p;

  if (edit_p > 0.005) {
    GdkRGBA scrim = { 6.0f / 255.0f, 9.0f / 255.0f, 14.0f / 255.0f, (float) (0.44 * edit_p) };
    graphene_rect_t vp = GRAPHENE_RECT_INIT (0.0f, 0.0f, (float) w, (float) h);
    gtk_snapshot_append_color (snapshot, &scrim, &vp);
  }

  cur_visible = (self->current_child != NULL &&
                 self->offset_x + (double) w > 0.5 &&
                 self->offset_x < (double) w - 0.5);
  if (self->neighbor_child != NULL && self->neighbor_dir != 0) {
    nx = self->offset_x + (double) self->neighbor_dir * stride;
    nbr_visible = (nx + (double) w > 0.5 && nx < (double) w - 0.5);
  }

  if (use_snap) {
    if (cur_visible) {
      cur_tex = get_child_snap (self->current_child);
      if (cur_tex == NULL) {
        cur_tex = render_child_snapshot (self, self->current_child, w, h);
        if (cur_tex != NULL)
          set_child_snap (self->current_child, cur_tex);
      }
    }
    if (nbr_visible) {
      nbr_tex = get_child_snap (self->neighbor_child);
      if (nbr_tex == NULL) {
        nbr_tex = render_child_snapshot (self, self->neighbor_child, w, h);
        if (nbr_tex != NULL)
          set_child_snap (self->neighbor_child, nbr_tex);
      }
    }
  }

  p = CLAMP (fabs (self->offset_x) / MAX (1.0, stride), 0.0, 1.0);

  if (cur_visible) {
    snapshot_transformed_child (widget,
                                self->current_child,
                                use_snap ? cur_tex : NULL,
                                snapshot,
                                self->offset_x,
                                ty,
                                (1.0 - 0.022 * p) * self->zoom_scale * self->press_scale,
                                edit_p,
                                (double) w,
                                (double) h);
  }

  if (nbr_visible) {
    snapshot_transformed_child (widget,
                                self->neighbor_child,
                                use_snap ? nbr_tex : NULL,
                                snapshot,
                                nx,
                                ty,
                                (0.978 + 0.022 * p) * self->zoom_scale,
                                edit_p,
                                (double) w,
                                (double) h);
  }
}

static void
ha_motion_stage_dispose (GObject *obj)
{
  HaMotionStage *self = HA_MOTION_STAGE (obj);
  GtkWidget *child;
  stop_all_ticks (self);
  self->dragging = FALSE;
  self->edit_mode = FALSE;
  self->holding = FALSE;
  ha_motion_stage_invalidate_all (self);
  set_motion_active (self, FALSE);
  self->current_child = NULL;
  self->neighbor_child = NULL;
  while ((child = gtk_widget_get_first_child (GTK_WIDGET (self))) != NULL)
    gtk_widget_unparent (child);
  G_OBJECT_CLASS (ha_motion_stage_parent_class)->dispose (obj);
}

static void
ha_motion_stage_class_init (HaMotionStageClass *klass)
{
  GObjectClass *obj_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  obj_class->dispose = ha_motion_stage_dispose;
  widget_class->measure = ha_motion_stage_measure;
  widget_class->size_allocate = ha_motion_stage_size_allocate;
  widget_class->snapshot = ha_motion_stage_snapshot;
}

static void
ha_motion_stage_init (HaMotionStage *self)
{
  self->gap = 24.0;
  self->zoom_scale = 1.0;
  self->press_scale = 1.0;
  self->animation_speed = 1.0;
  ha_spring_init (&self->zoom_spring, 1.0, HA_SPRING_FACE_SWIPE);
  ha_spring_init (&self->press_spring, 1.0, HA_SPRING_SNAPPY);
  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (self), TRUE);
}

GtkWidget *
ha_motion_stage_new (void)
{
  return g_object_new (HA_TYPE_MOTION_STAGE, NULL);
}

void
ha_motion_stage_set_callbacks (HaMotionStage            *stage,
                               HaMotionProgressCallback  on_progress,
                               HaMotionSettleCallback    on_settled,
                               gpointer                  user_data)
{
  g_return_if_fail (HA_IS_MOTION_STAGE (stage));
  stage->on_progress = on_progress;
  stage->on_settled = on_settled;
  stage->cb_user_data = user_data;
}

void
ha_motion_stage_set_motion_callback (HaMotionStage          *stage,
                                     HaMotionActiveCallback  on_motion_active,
                                     gpointer                user_data)
{
  g_return_if_fail (HA_IS_MOTION_STAGE (stage));
  stage->on_motion_active = on_motion_active;
  stage->motion_cb_data = user_data;
}

void
ha_motion_stage_set_animation_speed (HaMotionStage *stage, double speed)
{
  g_return_if_fail (HA_IS_MOTION_STAGE (stage));
  stage->animation_speed = isfinite (speed) ? CLAMP (speed, 0.25, 2.50) : 1.0;
}

void
ha_motion_stage_set_current (HaMotionStage *stage, GtkWidget *child)
{
  g_return_if_fail (HA_IS_MOTION_STAGE (stage));
  stop_swipe_tick (stage);
  stage->dragging = FALSE;
  set_motion_active (stage, stage->zoom_spring.active || stage->press_spring.active);
  if (stage->current_child == child)
    return;
  if (stage->current_child != NULL)
    gtk_widget_set_child_visible (stage->current_child, FALSE);
  stage->current_child = child;
  stage->offset_x = 0.0;
  if (child != NULL) {
    gboolean is_new = (gtk_widget_get_parent (child) != GTK_WIDGET (stage));
    ensure_stage_child (stage, child);
    gtk_widget_set_child_visible (child, TRUE);
    if (is_new) {
      gtk_widget_queue_resize (GTK_WIDGET (stage));
      return;
    }
  }
  gtk_widget_queue_draw (GTK_WIDGET (stage));
}

GtkWidget *
ha_motion_stage_get_current (HaMotionStage *stage)
{
  g_return_val_if_fail (HA_IS_MOTION_STAGE (stage), NULL);
  return stage->current_child;
}

GtkWidget *
ha_motion_stage_get_neighbor (HaMotionStage *stage)
{
  g_return_val_if_fail (HA_IS_MOTION_STAGE (stage), NULL);
  return stage->neighbor_child;
}

void
ha_motion_stage_set_neighbor (HaMotionStage *stage, GtkWidget *child, int dir)
{
  g_return_if_fail (HA_IS_MOTION_STAGE (stage));
  if (stage->neighbor_child == child && stage->neighbor_dir == dir)
    return;
  if (stage->neighbor_child != NULL && stage->neighbor_child != stage->current_child)
    gtk_widget_set_child_visible (stage->neighbor_child, FALSE);
  stage->neighbor_child = child;
  stage->neighbor_dir = (dir >= 0) ? 1 : -1;
  if (child != NULL) {
    ensure_stage_child (stage, child);
    gtk_widget_set_child_visible (child, TRUE);
  }
  gtk_widget_queue_draw (GTK_WIDGET (stage));
}

void
ha_motion_stage_clear_neighbor (HaMotionStage *stage)
{
  g_return_if_fail (HA_IS_MOTION_STAGE (stage));
  stop_swipe_tick (stage);
  stage->dragging = FALSE;
  set_motion_active (stage, stage->zoom_spring.active || stage->press_spring.active);
  stage->offset_x = 0.0;
  stage->neighbor_dir = 0;
  if (stage->neighbor_child != NULL) {
    if (stage->neighbor_child != stage->current_child)
      gtk_widget_set_child_visible (stage->neighbor_child, FALSE);
    stage->neighbor_child = NULL;
  }
  notify_progress (stage);
  gtk_widget_queue_draw (GTK_WIDGET (stage));
}

void
ha_motion_stage_promote_neighbor (HaMotionStage *stage)
{
  g_return_if_fail (HA_IS_MOTION_STAGE (stage));
  stop_swipe_tick (stage);
  stage->dragging = FALSE;
  set_motion_active (stage, stage->zoom_spring.active || stage->press_spring.active);
  if (stage->neighbor_child == NULL) {
    stage->offset_x = 0.0;
    stage->neighbor_dir = 0;
    gtk_widget_queue_draw (GTK_WIDGET (stage));
    return;
  }
  if (stage->current_child != NULL && stage->current_child != stage->neighbor_child)
    gtk_widget_set_child_visible (stage->current_child, FALSE);
  stage->current_child = stage->neighbor_child;
  stage->neighbor_child = NULL;
  stage->neighbor_dir = 0;
  stage->offset_x = 0.0;
  gtk_widget_set_child_visible (stage->current_child, TRUE);
  notify_progress (stage);
  gtk_widget_queue_draw (GTK_WIDGET (stage));
}

double
ha_motion_stage_begin_drag (HaMotionStage *stage)
{
  g_return_val_if_fail (HA_IS_MOTION_STAGE (stage), 0.0);
  stop_swipe_tick (stage);
  stage->committing = FALSE;
  stage->dragging = TRUE;
  set_motion_active (stage, TRUE);
  return stage->offset_x;
}

void
ha_motion_stage_update_drag (HaMotionStage *stage, double offset_x)
{
  g_return_if_fail (HA_IS_MOTION_STAGE (stage));
  stage->dragging = TRUE;
  set_motion_active (stage, TRUE);
  stage->offset_x = offset_x;
  notify_progress (stage);
  gtk_widget_queue_draw (GTK_WIDGET (stage));
}

void
ha_motion_stage_release_drag (HaMotionStage *stage, double velocity_x)
{
  int w;
  double proj, stride, edit_p;
  gboolean commit = FALSE;
  double target = 0.0;

  g_return_if_fail (HA_IS_MOTION_STAGE (stage));
  w = MAX (200, gtk_widget_get_width (GTK_WIDGET (stage)));
  edit_p = stage->edit_mode ? 1.0 : 0.0;
  stride = ((double) w + stage->gap) * (1.0 - 0.20 * edit_p);
  proj = stage->offset_x + CLAMP (velocity_x, -4500.0, 4500.0) * 0.14;

  if (stage->neighbor_child != NULL && stage->neighbor_dir != 0) {
    if (stage->neighbor_dir > 0 && proj < -stride * 0.26)
      commit = TRUE;
    else if (stage->neighbor_dir < 0 && proj > stride * 0.26)
      commit = TRUE;
  }

  if (commit)
    target = -(double) stage->neighbor_dir * stride;

  start_spring_to (stage, target, velocity_x, HA_SPRING_FACE_SWIPE, commit);
}

void
ha_motion_stage_animate_to_neighbor (HaMotionStage *stage, GtkWidget *child, int dir)
{
  int w;
  double stride, target, edit_p;

  g_return_if_fail (HA_IS_MOTION_STAGE (stage) && child != NULL);
  ha_motion_stage_set_neighbor (stage, child, dir);
  w = MAX (200, gtk_widget_get_width (GTK_WIDGET (stage)));
  edit_p = stage->edit_mode ? 1.0 : 0.0;
  stride = ((double) w + stage->gap) * (1.0 - 0.20 * edit_p);
  target = -(double) stage->neighbor_dir * stride;
  start_spring_to (stage, target, 0.0, HA_SPRING_FACE_SWIPE, TRUE);
}

gboolean
ha_motion_stage_is_animating (const HaMotionStage *stage)
{
  return stage != NULL && stage->animating;
}

int
ha_motion_stage_get_neighbor_dir (const HaMotionStage *stage)
{
  return stage != NULL ? stage->neighbor_dir : 0;
}

void
ha_motion_stage_invalidate_child (HaMotionStage *stage, GtkWidget *child)
{
  (void) stage;
  if (child != NULL)
    set_child_snap (child, NULL);
}

void
ha_motion_stage_invalidate_all (HaMotionStage *stage)
{
  g_return_if_fail (HA_IS_MOTION_STAGE (stage));
  for (GtkWidget *c = gtk_widget_get_first_child (GTK_WIDGET (stage));
       c != NULL;
       c = gtk_widget_get_next_sibling (c)) {
    set_child_snap (c, NULL);
  }
}

void
ha_motion_stage_set_edit_mode (HaMotionStage *stage, gboolean edit_mode)
{
  g_return_if_fail (HA_IS_MOTION_STAGE (stage));
  edit_mode = !!edit_mode;
  if (stage->edit_mode == edit_mode)
    return;
  stage->edit_mode = edit_mode;
  stage->holding = FALSE;
  ha_spring_init (&stage->press_spring, stage->press_scale, HA_SPRING_SNAPPY);
  ha_spring_set_target (&stage->press_spring, 1.0);
  ha_spring_init (&stage->zoom_spring, stage->zoom_scale, HA_SPRING_FACE_SWIPE);
  ha_spring_set_target (&stage->zoom_spring, edit_mode ? 0.74 : 1.0);
  set_motion_active (stage, TRUE);
  ensure_stage_tick (stage);
  gtk_widget_queue_draw (GTK_WIDGET (stage));
}

gboolean
ha_motion_stage_get_edit_mode (const HaMotionStage *stage)
{
  return stage != NULL && stage->edit_mode;
}

void
ha_motion_stage_set_holding (HaMotionStage *stage, gboolean holding)
{
  g_return_if_fail (HA_IS_MOTION_STAGE (stage));
  holding = !!holding;
  if (stage->edit_mode && holding)
    return;
  if (stage->holding == holding)
    return;
  stage->holding = holding;
  ha_spring_init (&stage->press_spring, stage->press_scale, HA_SPRING_SNAPPY);
  ha_spring_set_target (&stage->press_spring, holding ? 0.975 : 1.0);
  set_motion_active (stage, TRUE);
  ensure_stage_tick (stage);
  gtk_widget_queue_draw (GTK_WIDGET (stage));
}
