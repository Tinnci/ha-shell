#include "ha-presence-motion.h"

#include "ha-status-source.h"

#include <json-glib/json-glib.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define HA_SPRING_VEIL_WAKE    ((HaSpringParams) { .response = 0.29, .damping_ratio = 0.96 })
#define HA_SPRING_VEIL_SLEEP   ((HaSpringParams) { .response = 0.54, .damping_ratio = 1.00 })
#define HA_SPRING_VEIL_REDUCED ((HaSpringParams) { .response = 0.16, .damping_ratio = 1.00 })
#define HA_SPRING_PRESENCE_LIFT ((HaSpringParams) { .response = 0.52, .damping_ratio = 0.96 })

#define HA_ACK_PULSE_DURATION_S 1.10
#define HA_MOTION_BURST_MAD     7.5

struct _HaPresenceSource {
  char *path;
  GFileMonitor *monitor;
  HaPresenceChangedFunc callback;
  gpointer user_data;
  HaPresenceSnapshot current;
  gboolean prev_burst;
};

static double
smoothstep_range (double edge0, double edge1, double x)
{
  double t;
  if (edge1 <= edge0)
    return x >= edge1 ? 1.0 : 0.0;
  t = CLAMP ((x - edge0) / (edge1 - edge0), 0.0, 1.0);
  return t * t * (3.0 - 2.0 * t);
}

void
ha_presence_veil_init (HaPresenceVeilState *s,
                       double               initial_veil,
                       gboolean             reduced_motion)
{
  double v = CLAMP (initial_veil, 0.0, 1.0);
  g_return_if_fail (s != NULL);

  memset (s, 0, sizeof (*s));
  s->reduced_motion = !!reduced_motion;
  s->entering = v >= 0.5;
  ha_spring_init (&s->veil, v,
                  s->reduced_motion ? HA_SPRING_VEIL_REDUCED
                                    : (s->entering ? HA_SPRING_VEIL_SLEEP : HA_SPRING_VEIL_WAKE));
  s->veil.settle_eps = 0.004;
  s->veil.vel_eps = 0.008;
  ha_spring_init (&s->lift, 0.0, HA_SPRING_PRESENCE_LIFT);
  s->lift.settle_eps = 0.004;
  s->lift.vel_eps = 0.008;
}

void
ha_presence_veil_set_reduced_motion (HaPresenceVeilState *s,
                                     gboolean             reduced_motion)
{
  g_return_if_fail (s != NULL);
  s->reduced_motion = !!reduced_motion;
  s->veil.params = s->reduced_motion
    ? HA_SPRING_VEIL_REDUCED
    : (s->entering ? HA_SPRING_VEIL_SLEEP : HA_SPRING_VEIL_WAKE);
  if (s->reduced_motion) {
    ha_spring_set_immediate (&s->lift, 0.0);
    s->ack_active = FALSE;
    s->ack_elapsed_s = 0.0;
  }
}

void
ha_presence_veil_start_enter (HaPresenceVeilState *s)
{
  g_return_if_fail (s != NULL);
  s->entering = TRUE;
  s->veil.params = s->reduced_motion ? HA_SPRING_VEIL_REDUCED : HA_SPRING_VEIL_SLEEP;
  ha_spring_set_target (&s->veil, 1.0);
}

void
ha_presence_veil_start_exit (HaPresenceVeilState *s)
{
  g_return_if_fail (s != NULL);
  s->entering = FALSE;
  s->ack_active = FALSE;
  s->ack_elapsed_s = 0.0;
  s->veil.params = s->reduced_motion ? HA_SPRING_VEIL_REDUCED : HA_SPRING_VEIL_WAKE;
  ha_spring_set_target (&s->veil, 0.0);
}

void
ha_presence_veil_snap (HaPresenceVeilState *s, double v)
{
  double clamped = CLAMP (v, 0.0, 1.0);
  g_return_if_fail (s != NULL);
  s->entering = clamped >= 0.5;
  ha_spring_set_immediate (&s->veil, clamped);
  if (clamped < 0.01) {
    ha_spring_set_immediate (&s->lift, 0.0);
    s->ack_active = FALSE;
    s->ack_elapsed_s = 0.0;
  }
}

void
ha_presence_veil_set_zone (HaPresenceVeilState *s,
                           HaPresenceZone       zone,
                           gboolean             trigger_ack_pulse)
{
  g_return_if_fail (s != NULL);

  if (s->reduced_motion) {
    ha_spring_set_immediate (&s->lift, 0.0);
    s->ack_active = FALSE;
    s->ack_elapsed_s = 0.0;
    return;
  }

  if (zone == HA_PRESENCE_ZONE_FAR) {
    ha_spring_set_target (&s->lift, 1.0);
    if (trigger_ack_pulse) {
      s->ack_active = TRUE;
      s->ack_elapsed_s = 0.0;
    }
  } else {
    ha_spring_set_target (&s->lift, 0.0);
    if (zone == HA_PRESENCE_ZONE_EMPTY || zone == HA_PRESENCE_ZONE_NEAR) {
      s->ack_active = FALSE;
      s->ack_elapsed_s = 0.0;
    }
  }
}

gboolean
ha_presence_veil_step (HaPresenceVeilState *s, double dt_sec)
{
  double dt;
  gboolean veil_running = FALSE;
  gboolean lift_running = FALSE;

  g_return_val_if_fail (s != NULL, FALSE);
  dt = CLAMP (dt_sec, 0.001, 0.05);

  if (s->veil.active)
    veil_running = ha_spring_step (&s->veil, dt);
  if (s->lift.active)
    lift_running = ha_spring_step (&s->lift, dt);

  if (s->ack_active) {
    s->ack_elapsed_s += dt;
    if (s->ack_elapsed_s >= HA_ACK_PULSE_DURATION_S) {
      s->ack_active = FALSE;
      s->ack_elapsed_s = 0.0;
    }
  }

  return veil_running || lift_running || s->ack_active;
}

gboolean
ha_presence_veil_is_active (const HaPresenceVeilState *s)
{
  if (s == NULL)
    return FALSE;
  return s->veil.active || s->lift.active || s->ack_active;
}

HaPresenceVeilFrame
ha_presence_veil_eval (const HaPresenceVeilState *s)
{
  HaPresenceVeilFrame f = { 0.0, 0.0, 1.0, 0.0, 0.0 };
  double v, l;

  if (s == NULL)
    return f;

  v = CLAMP (s->veil.value, 0.0, 1.0);
  if (s->reduced_motion) {
    f.bg_opacity = v;
    f.content_opacity = v;
    f.content_scale = 1.0;
    f.content_offset_y = 0.0;
    f.halo_alpha = 0.0;
    return f;
  }

  l = CLAMP (s->lift.value, 0.0, 1.0);
  if (!s->entering) {
    double ct = CLAMP ((v - 0.28) / 0.72, 0.0, 1.0);
    f.bg_opacity = 1.0 - pow (1.0 - v, 1.15);
    f.content_opacity = pow (ct, 1.35);
    f.content_scale = 1.0 + 0.02 * l + 0.045 * (1.0 - v);
    f.content_offset_y = -4.0 * l - 18.0 * (1.0 - v);
  } else {
    double ct = smoothstep_range (0.32, 1.0, v);
    f.bg_opacity = smoothstep_range (0.0, 1.0, v);
    f.content_opacity = ct;
    f.content_scale = (0.96 + 0.04 * ct) + 0.02 * l;
    f.content_offset_y = 14.0 * (1.0 - ct) - 4.0 * l;
  }

  if (s->ack_active && v > 0.25) {
    double t = CLAMP (s->ack_elapsed_s / HA_ACK_PULSE_DURATION_S, 0.0, 1.0);
    f.halo_alpha = 0.28 * sin (G_PI * t) * v;
  }

  return f;
}

const char *
ha_presence_zone_to_string (HaPresenceZone zone)
{
  switch (zone) {
  case HA_PRESENCE_ZONE_EMPTY:
    return "empty";
  case HA_PRESENCE_ZONE_FAR:
    return "far";
  case HA_PRESENCE_ZONE_NEAR:
    return "near";
  case HA_PRESENCE_ZONE_UNKNOWN:
  default:
    return "unknown";
  }
}

HaPresenceZone
ha_presence_zone_from_string (const char *str)
{
  if (str == NULL)
    return HA_PRESENCE_ZONE_UNKNOWN;
  if (g_strcmp0 (str, "empty") == 0)
    return HA_PRESENCE_ZONE_EMPTY;
  if (g_strcmp0 (str, "far") == 0 || g_strcmp0 (str, "mid") == 0)
    return HA_PRESENCE_ZONE_FAR;
  if (g_strcmp0 (str, "near") == 0)
    return HA_PRESENCE_ZONE_NEAR;
  return HA_PRESENCE_ZONE_UNKNOWN;
}

static double
read_json_double (JsonObject *obj, const char *member, double fallback)
{
  JsonNode *node;
  if (!json_object_has_member (obj, member))
    return fallback;
  node = json_object_get_member (obj, member);
  if (node == NULL || JSON_NODE_HOLDS_NULL (node))
    return fallback;
  return json_node_get_double (node);
}

gboolean
ha_presence_parse_json_str (const char *json_str, HaPresenceSnapshot *out)
{
  g_autoptr (JsonParser) parser = NULL;
  g_autoptr (GError) err = NULL;
  JsonNode *root;
  JsonObject *obj;

  g_return_val_if_fail (out != NULL, FALSE);
  memset (out, 0, sizeof (*out));

  if (json_str == NULL || *json_str == '\0')
    return FALSE;

  parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, json_str, -1, &err))
    return FALSE;

  root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    return FALSE;

  obj = json_node_get_object (root);
  if (!json_object_has_member (obj, "proximity_zone") &&
      !json_object_has_member (obj, "presence"))
    return FALSE;

  out->valid = TRUE;
  if (json_object_has_member (obj, "presence")) {
    JsonNode *pnode = json_object_get_member (obj, "presence");
    if (pnode != NULL && !JSON_NODE_HOLDS_NULL (pnode))
      out->presence = json_node_get_boolean (pnode);
  }
  if (json_object_has_member (obj, "proximity_zone")) {
    const char *z = json_object_get_string_member (obj, "proximity_zone");
    out->zone = ha_presence_zone_from_string (z);
  }
  out->person_prob = read_json_double (obj, "person_prob", 0.0);
  out->motion_mad = read_json_double (obj, "motion_mad", 0.0);
  out->als_lux = read_json_double (obj, "als_lux", -1.0);
  out->updated_ts = read_json_double (obj, "updated_ts", 0.0);
  return TRUE;
}

gboolean
ha_presence_load_file (const char *path, HaPresenceSnapshot *out)
{
  g_autofree char *contents = NULL;
  g_return_val_if_fail (out != NULL, FALSE);

  if (path == NULL || !g_file_get_contents (path, &contents, NULL, NULL)) {
    memset (out, 0, sizeof (*out));
    return FALSE;
  }
  return ha_presence_parse_json_str (contents, out);
}

char *
ha_presence_default_path (void)
{
  const char *override = g_getenv ("KUKUI_VP6_SENSORS_FILE");
  if (override != NULL && *override != '\0')
    return g_strdup (override);
  return g_build_filename (g_get_user_runtime_dir (), "vp6-sensors.json", NULL);
}

static void
poll_snapshot_and_notify (HaPresenceSource *source, gboolean force_notify)
{
  HaPresenceSnapshot next = {0};
  gboolean burst;

  if (!ha_presence_load_file (source->path, &next))
    return;

  burst = next.motion_mad >= HA_MOTION_BURST_MAD;
  if (force_notify ||
      !source->current.valid ||
      next.zone != source->current.zone ||
      next.presence != source->current.presence ||
      burst != source->prev_burst) {
    source->current = next;
    source->prev_burst = burst;
    if (source->callback != NULL)
      source->callback (&source->current, source->user_data);
  } else {
    source->current = next;
  }
}

static void
on_presence_file_changed (GFileMonitor      *monitor,
                          GFile             *file,
                          GFile             *other_file,
                          GFileMonitorEvent  event_type,
                          HaPresenceSource  *source)
{
  (void) monitor;
  (void) file;
  (void) other_file;
  if (ha_status_source_monitor_event_should_refresh (event_type))
    poll_snapshot_and_notify (source, FALSE);
}

HaPresenceSource *
ha_presence_source_new_for_path (const char            *path,
                                 HaPresenceChangedFunc  callback,
                                 gpointer               user_data)
{
  HaPresenceSource *source = g_new0 (HaPresenceSource, 1);
  g_autoptr (GFile) file = NULL;
  g_autoptr (GError) err = NULL;

  source->path = g_strdup (path);
  source->callback = callback;
  source->user_data = user_data;

  file = g_file_new_for_path (source->path);
  source->monitor = g_file_monitor_file (file, G_FILE_MONITOR_NONE, NULL, &err);
  if (source->monitor == NULL && err != NULL)
    g_debug ("Unable to monitor presence file '%s': %s", source->path, err->message);
  else if (source->monitor != NULL)
    g_signal_connect (source->monitor, "changed", G_CALLBACK (on_presence_file_changed), source);

  ha_presence_load_file (source->path, &source->current);
  if (source->current.valid)
    source->prev_burst = source->current.motion_mad >= HA_MOTION_BURST_MAD;

  return source;
}

HaPresenceSource *
ha_presence_source_new (HaPresenceChangedFunc callback,
                        gpointer              user_data)
{
  g_autofree char *path = ha_presence_default_path ();
  return ha_presence_source_new_for_path (path, callback, user_data);
}

void
ha_presence_source_free (HaPresenceSource *source)
{
  if (source == NULL)
    return;
  if (source->monitor != NULL)
    g_file_monitor_cancel (source->monitor);
  g_clear_object (&source->monitor);
  g_free (source->path);
  g_free (source);
}

const HaPresenceSnapshot *
ha_presence_source_get_snapshot (const HaPresenceSource *source)
{
  g_return_val_if_fail (source != NULL, NULL);
  return &source->current;
}

void
ha_veil_perf_ring_reset (HaVeilPerfRing *r)
{
  if (r == NULL)
    return;
  memset (r, 0, sizeof (*r));
}

void
ha_veil_perf_ring_record (HaVeilPerfRing *r,
                          double          interval_ms,
                          double          paint_ms,
                          double          duration_ms)
{
  if (r == NULL)
    return;

  if (duration_ms >= 0.0)
    r->last_duration_ms = duration_ms;

  if (interval_ms >= 2.0 && interval_ms <= 250.0) {
    r->intervals_ms[r->head] = interval_ms;
    r->paints_ms[r->head] = MAX (0.0, paint_ms);
    r->head = (r->head + 1) % HA_VEIL_PERF_HISTORY;
    if (r->count < HA_VEIL_PERF_HISTORY)
      r->count++;
    if (interval_ms > 18.5)
      r->jank_frames++;
    r->total_frames++;
  }
}

static int
cmp_dbl (const void *a, const void *b)
{
  double da = *(const double *) a;
  double db = *(const double *) b;
  if (da < db)
    return -1;
  if (da > db)
    return 1;
  return 0;
}

void
ha_veil_perf_ring_stats (const HaVeilPerfRing *r,
                         double               *fps_out,
                         double               *p50_out,
                         double               *p95_out,
                         double               *p99_out,
                         double               *max_out,
                         double               *paint_avg_out,
                         guint64              *total_out,
                         guint64              *jank_out)
{
  double sorted[HA_VEIL_PERF_HISTORY];
  double sum_ms = 0.0;
  double sum_paint = 0.0;
  int n;

  if (r == NULL || r->count <= 0) {
    if (fps_out) *fps_out = 0.0;
    if (p50_out) *p50_out = 0.0;
    if (p95_out) *p95_out = 0.0;
    if (p99_out) *p99_out = 0.0;
    if (max_out) *max_out = 0.0;
    if (paint_avg_out) *paint_avg_out = 0.0;
    if (total_out) *total_out = r ? r->total_frames : 0;
    if (jank_out) *jank_out = r ? r->jank_frames : 0;
    return;
  }

  n = r->count;
  for (int i = 0; i < n; i++) {
    sorted[i] = r->intervals_ms[i];
    sum_ms += r->intervals_ms[i];
    sum_paint += r->paints_ms[i];
  }
  qsort (sorted, (size_t) n, sizeof (double), cmp_dbl);

  if (fps_out) {
    double avg_ms = sum_ms / (double) n;
    *fps_out = avg_ms > 0.1 ? MIN (120.0, 1000.0 / avg_ms) : 0.0;
  }
  if (p50_out) *p50_out = sorted[MIN (n - 1, (int) ((n - 1) * 0.50))];
  if (p95_out) *p95_out = sorted[MIN (n - 1, (int) ((n - 1) * 0.95))];
  if (p99_out) *p99_out = sorted[MIN (n - 1, (int) ((n - 1) * 0.99))];
  if (max_out) *max_out = sorted[n - 1];
  if (paint_avg_out) *paint_avg_out = sum_paint / (double) n;
  if (total_out) *total_out = r->total_frames;
  if (jank_out) *jank_out = r->jank_frames;
}

gboolean
ha_veil_perf_ring_write_json (const HaVeilPerfRing *r,
                              const char           *renderer_name,
                              const char           *path_override)
{
  g_autoptr (JsonBuilder) b = NULL;
  g_autoptr (JsonNode) root = NULL;
  g_autofree char *json = NULL;
  g_autofree char *default_path = NULL;
  const char *out_path = path_override;
  double fps = 0.0, p50 = 0.0, p95 = 0.0, p99 = 0.0, max_ms = 0.0, paint_avg = 0.0;
  guint64 total = 0, jank = 0;

  if (r == NULL)
    return FALSE;

  if (out_path == NULL || *out_path == '\0') {
    default_path = g_build_filename (g_get_user_runtime_dir (), "ha-shell-veil-perf.json", NULL);
    out_path = default_path;
  }

  ha_veil_perf_ring_stats (r, &fps, &p50, &p95, &p99, &max_ms, &paint_avg, &total, &jank);

  b = json_builder_new ();
  json_builder_begin_object (b);
  json_builder_set_member_name (b, "renderer");
  json_builder_add_string_value (b, renderer_name != NULL ? renderer_name : "unknown");
  json_builder_set_member_name (b, "fps");
  json_builder_add_double_value (b, fps);
  json_builder_set_member_name (b, "p50_ms");
  json_builder_add_double_value (b, p50);
  json_builder_set_member_name (b, "p95_ms");
  json_builder_add_double_value (b, p95);
  json_builder_set_member_name (b, "p99_ms");
  json_builder_add_double_value (b, p99);
  json_builder_set_member_name (b, "max_ms");
  json_builder_add_double_value (b, max_ms);
  json_builder_set_member_name (b, "paint_avg_ms");
  json_builder_add_double_value (b, paint_avg);
  json_builder_set_member_name (b, "total_frames");
  json_builder_add_int_value (b, (gint64) total);
  json_builder_set_member_name (b, "jank_frames");
  json_builder_add_int_value (b, (gint64) jank);
  json_builder_set_member_name (b, "last_duration_ms");
  json_builder_add_double_value (b, r->last_duration_ms);
  json_builder_end_object (b);

  root = json_builder_get_root (b);
  json = json_to_string (root, TRUE);
  return g_file_set_contents (out_path, json, -1, NULL);
}
