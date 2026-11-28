#include "perf-monitor.h"

#include "glass-card.h"

#include <json-glib/json-glib.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PERF_HISTORY 180

struct _HaPerfMonitor {
  GtkWidget *target_widget;
  GdkFrameClock *clock;
  gulong realize_id;
  gulong before_paint_id;
  gulong after_paint_id;
  guint flush_source_id;

  GtkWidget *hud_pill;
  GtkLabel *hud_label;
  gboolean hud_visible;

  gint64 before_paint_us;
  gint64 prev_frame_us;
  gint64 motion_prev_frame_us;
  gboolean motion_active;
  gint64 interaction_us;
  double last_interaction_latency_ms;
  double refresh_hz;

  double intervals_ms[PERF_HISTORY];
  double paints_ms[PERF_HISTORY];
  int hist_count;
  int hist_head;

  double motion_intervals_ms[PERF_HISTORY];
  double motion_paints_ms[PERF_HISTORY];
  int motion_hist_count;
  int motion_hist_head;

  guint64 total_frames;
  guint64 jank_frames;
  guint64 motion_total_frames;
  guint64 motion_jank_frames;
  char *renderer_name;
  char *json_path;
};

static int
cmp_double (const void *a, const void *b)
{
  double da = *(const double *) a;
  double db = *(const double *) b;
  if (da < db)
    return -1;
  if (da > db)
    return 1;
  return 0;
}

static void
compute_ring_stats (const double *intervals,
                    const double *paints,
                    int           n,
                    double       *fps_out,
                    double       *p50_out,
                    double       *p95_out,
                    double       *p99_out,
                    double       *cpu_avg_out)
{
  double sorted[PERF_HISTORY];
  double sum_ms = 0.0;
  double sum_cpu = 0.0;

  if (n <= 0) {
    *fps_out = 0.0;
    *p50_out = 0.0;
    *p95_out = 0.0;
    *p99_out = 0.0;
    *cpu_avg_out = 0.0;
    return;
  }

  for (int i = 0; i < n; i++) {
    sorted[i] = intervals[i];
    sum_ms += intervals[i];
    sum_cpu += paints[i];
  }
  qsort (sorted, (size_t) n, sizeof (double), cmp_double);

  double avg_ms = sum_ms / (double) n;
  *fps_out = avg_ms > 0.1 ? MIN (120.0, 1000.0 / avg_ms) : 0.0;
  *p50_out = sorted[MIN (n - 1, (int) ((n - 1) * 0.50))];
  *p95_out = sorted[MIN (n - 1, (int) ((n - 1) * 0.95))];
  *p99_out = sorted[MIN (n - 1, (int) ((n - 1) * 0.99))];
  *cpu_avg_out = sum_cpu / (double) n;
}

static void
detect_renderer (HaPerfMonitor *mon)
{
  GtkNative *native;
  GskRenderer *renderer;

  if (mon->target_widget == NULL)
    return;
  native = gtk_widget_get_native (mon->target_widget);
  if (native == NULL)
    return;
  renderer = gtk_native_get_renderer (native);
  if (renderer == NULL)
    return;

  g_free (mon->renderer_name);
  mon->renderer_name = g_strdup (G_OBJECT_TYPE_NAME (renderer));
}

static void
update_hud_and_json (HaPerfMonitor *mon)
{
  double fps, p50, p95, p99, cpu_avg;
  double m_fps, m_p50, m_p95, m_p99, m_cpu_avg;
  guint64 total_bakes, gl_bakes;

  if (mon->renderer_name == NULL)
    detect_renderer (mon);

  compute_ring_stats (mon->intervals_ms, mon->paints_ms, mon->hist_count,
                      &fps, &p50, &p95, &p99, &cpu_avg);
  compute_ring_stats (mon->motion_intervals_ms, mon->motion_paints_ms, mon->motion_hist_count,
                      &m_fps, &m_p50, &m_p95, &m_p99, &m_cpu_avg);
  total_bakes = ha_glass_surface_get_total_bakes ();
  gl_bakes = ha_glass_surface_get_gl_bakes ();

  if (mon->hud_visible && mon->hud_label != NULL) {
    const char *rshort = mon->renderer_name != NULL ? mon->renderer_name : "GSK";
    double show_fps = mon->motion_total_frames > 0 ? m_fps : fps;
    double show_p95 = mon->motion_total_frames > 0 ? m_p95 : p95;
    double show_cpu = mon->motion_total_frames > 0 ? m_cpu_avg : cpu_avg;
    guint64 show_jank = mon->motion_total_frames > 0 ? mon->motion_jank_frames : mon->jank_frames;
    g_autofree char *txt = g_strdup_printf ("%s · %.1f fps · p95 %.1fms · cpu %.1fms · jank %llu",
                                            rshort,
                                            show_fps,
                                            show_p95,
                                            show_cpu,
                                            (unsigned long long) show_jank);
    gtk_label_set_text (mon->hud_label, txt);
  }

  if (mon->json_path != NULL) {
    g_autoptr (JsonBuilder) b = json_builder_new ();
    g_autoptr (JsonNode) root = NULL;
    g_autofree char *json = NULL;

    json_builder_begin_object (b);
    json_builder_set_member_name (b, "renderer");
    json_builder_add_string_value (b, mon->renderer_name != NULL ? mon->renderer_name : "unknown");
    json_builder_set_member_name (b, "refresh_hz");
    json_builder_add_double_value (b, mon->refresh_hz);
    json_builder_set_member_name (b, "fps");
    json_builder_add_double_value (b, fps);
    json_builder_set_member_name (b, "p50_ms");
    json_builder_add_double_value (b, p50);
    json_builder_set_member_name (b, "p95_ms");
    json_builder_add_double_value (b, p95);
    json_builder_set_member_name (b, "p99_ms");
    json_builder_add_double_value (b, p99);
    json_builder_set_member_name (b, "paint_cpu_avg_ms");
    json_builder_add_double_value (b, cpu_avg);
    json_builder_set_member_name (b, "last_interaction_latency_ms");
    json_builder_add_double_value (b, mon->last_interaction_latency_ms);
    json_builder_set_member_name (b, "total_frames");
    json_builder_add_int_value (b, (gint64) mon->total_frames);
    json_builder_set_member_name (b, "jank_frames");
    json_builder_add_int_value (b, (gint64) mon->jank_frames);

    json_builder_set_member_name (b, "motion_fps");
    json_builder_add_double_value (b, m_fps);
    json_builder_set_member_name (b, "motion_p50_ms");
    json_builder_add_double_value (b, m_p50);
    json_builder_set_member_name (b, "motion_p95_ms");
    json_builder_add_double_value (b, m_p95);
    json_builder_set_member_name (b, "motion_p99_ms");
    json_builder_add_double_value (b, m_p99);
    json_builder_set_member_name (b, "motion_paint_avg_ms");
    json_builder_add_double_value (b, m_cpu_avg);
    json_builder_set_member_name (b, "motion_total_frames");
    json_builder_add_int_value (b, (gint64) mon->motion_total_frames);
    json_builder_set_member_name (b, "motion_jank_frames");
    json_builder_add_int_value (b, (gint64) mon->motion_jank_frames);
    json_builder_set_member_name (b, "glass_total_bakes");
    json_builder_add_int_value (b, (gint64) total_bakes);
    json_builder_set_member_name (b, "glass_gl_bakes");
    json_builder_add_int_value (b, (gint64) gl_bakes);
    json_builder_end_object (b);

    root = json_builder_get_root (b);
    json = json_to_string (root, TRUE);
    g_file_set_contents (mon->json_path, json, -1, NULL);
  }
}

static void
on_before_paint (GdkFrameClock *clock, HaPerfMonitor *mon)
{
  (void) clock;
  mon->before_paint_us = g_get_monotonic_time ();
}

static void
on_after_paint (GdkFrameClock *clock, HaPerfMonitor *mon)
{
  gint64 now_us = g_get_monotonic_time ();
  gint64 frame_us = gdk_frame_clock_get_frame_time (clock);
  gint64 prev_cnt = gdk_frame_clock_get_frame_counter (clock) - 1;
  GdkFrameTimings *prev = prev_cnt >= 0 ? gdk_frame_clock_get_timings (clock, prev_cnt) : NULL;
  double paint_ms = (mon->before_paint_us > 0)
    ? (double) (now_us - mon->before_paint_us) / 1000.0
    : 0.0;
  double interval_ms = 0.0;

  if (prev != NULL) {
    gint64 ri = gdk_frame_timings_get_refresh_interval (prev);
    if (ri > 1000 && ri < 100000)
      mon->refresh_hz = (double) G_USEC_PER_SEC / (double) ri;
  }

  if (mon->interaction_us > 0) {
    mon->last_interaction_latency_ms = CLAMP ((double) (now_us - mon->interaction_us) / 1000.0, 0.0, 1000.0);
    mon->interaction_us = 0;
  }

  if (frame_us > 0 && mon->prev_frame_us > 0) {
    double dt_ms = (double) (frame_us - mon->prev_frame_us) / 1000.0;
    /* Ignore long idle pauses (> 250 ms) so rolling FPS measures active motion cadence */
    if (dt_ms >= 2.0 && dt_ms <= 250.0) {
      interval_ms = dt_ms;
      mon->intervals_ms[mon->hist_head] = dt_ms;
      mon->paints_ms[mon->hist_head] = paint_ms;
      mon->hist_head = (mon->hist_head + 1) % PERF_HISTORY;
      if (mon->hist_count < PERF_HISTORY)
        mon->hist_count++;
      if (dt_ms > 18.5)
        mon->jank_frames++;
    }
  }
  if (frame_us > 0)
    mon->prev_frame_us = frame_us;

  if (mon->motion_active && frame_us > 0) {
    if (mon->motion_prev_frame_us > 0) {
      double m_dt_ms = (double) (frame_us - mon->motion_prev_frame_us) / 1000.0;
      if (m_dt_ms >= 2.0 && m_dt_ms <= 250.0) {
        mon->motion_intervals_ms[mon->motion_hist_head] = m_dt_ms;
        mon->motion_paints_ms[mon->motion_hist_head] = paint_ms;
        mon->motion_hist_head = (mon->motion_hist_head + 1) % PERF_HISTORY;
        if (mon->motion_hist_count < PERF_HISTORY)
          mon->motion_hist_count++;
        if (m_dt_ms > 18.5)
          mon->motion_jank_frames++;
        mon->motion_total_frames++;
      }
    }
    mon->motion_prev_frame_us = frame_us;
  }

  mon->total_frames++;
  if (mon->renderer_name == NULL)
    detect_renderer (mon);

  if (mon->hud_visible && interval_ms > 0.0 && (mon->total_frames % 4) == 0)
    update_hud_and_json (mon);
}

static gboolean
on_flush_tick (gpointer user_data)
{
  HaPerfMonitor *mon = user_data;
  update_hud_and_json (mon);
  return G_SOURCE_CONTINUE;
}

static void
attach_frame_clock (HaPerfMonitor *mon)
{
  GdkFrameClock *clock;

  if (mon->target_widget == NULL || mon->clock != NULL)
    return;
  clock = gtk_widget_get_frame_clock (mon->target_widget);
  if (clock == NULL)
    return;

  mon->clock = g_object_ref (clock);
  mon->before_paint_id = g_signal_connect (clock, "before-paint", G_CALLBACK (on_before_paint), mon);
  mon->after_paint_id = g_signal_connect (clock, "after-paint", G_CALLBACK (on_after_paint), mon);
  detect_renderer (mon);
  update_hud_and_json (mon);
}

static void
on_target_realize (GtkWidget *widget, HaPerfMonitor *mon)
{
  (void) widget;
  attach_frame_clock (mon);
}

HaPerfMonitor *
ha_perf_monitor_new (GtkWidget *target_widget)
{
  HaPerfMonitor *mon = g_new0 (HaPerfMonitor, 1);
  const char *env = g_getenv ("HA_SHELL_PERF_HUD");

  mon->target_widget = target_widget;
  mon->refresh_hz = 60.0;
  mon->hud_visible = (g_strcmp0 (env, "1") == 0);
  mon->json_path = g_build_filename (g_get_user_runtime_dir (), "ha-shell-perf.json", NULL);

  mon->hud_pill = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_add_css_class (mon->hud_pill, "hv-perf-hud");
  gtk_widget_set_can_target (mon->hud_pill, FALSE);
  gtk_widget_set_halign (mon->hud_pill, GTK_ALIGN_START);
  gtk_widget_set_valign (mon->hud_pill, GTK_ALIGN_START);
  gtk_widget_set_margin_start (mon->hud_pill, 14);
  gtk_widget_set_margin_top (mon->hud_pill, 10);
  mon->hud_label = GTK_LABEL (gtk_label_new ("GSK · -- fps"));
  gtk_box_append (GTK_BOX (mon->hud_pill), GTK_WIDGET (mon->hud_label));
  gtk_widget_set_visible (mon->hud_pill, mon->hud_visible);

  if (target_widget != NULL) {
    if (gtk_widget_get_realized (target_widget))
      attach_frame_clock (mon);
    else
      mon->realize_id = g_signal_connect (target_widget, "realize", G_CALLBACK (on_target_realize), mon);
  }

  mon->flush_source_id = g_timeout_add_seconds (2, on_flush_tick, mon);
  return mon;
}

void
ha_perf_monitor_free (HaPerfMonitor *mon)
{
  if (mon == NULL)
    return;
  g_clear_handle_id (&mon->flush_source_id, g_source_remove);
  if (mon->clock != NULL) {
    if (mon->before_paint_id != 0)
      g_signal_handler_disconnect (mon->clock, mon->before_paint_id);
    if (mon->after_paint_id != 0)
      g_signal_handler_disconnect (mon->clock, mon->after_paint_id);
    g_clear_object (&mon->clock);
  }
  if (mon->target_widget != NULL && mon->realize_id != 0) {
    g_signal_handler_disconnect (mon->target_widget, mon->realize_id);
    mon->realize_id = 0;
  }
  g_free (mon->renderer_name);
  g_free (mon->json_path);
  g_free (mon);
}

GtkWidget *
ha_perf_monitor_get_hud_widget (HaPerfMonitor *mon)
{
  return mon != NULL ? mon->hud_pill : NULL;
}

void
ha_perf_monitor_set_hud_visible (HaPerfMonitor *mon, gboolean visible)
{
  g_return_if_fail (mon != NULL);
  mon->hud_visible = !!visible;
  if (mon->hud_pill != NULL)
    gtk_widget_set_visible (mon->hud_pill, mon->hud_visible);
  if (mon->hud_visible)
    update_hud_and_json (mon);
}

gboolean
ha_perf_monitor_get_hud_visible (const HaPerfMonitor *mon)
{
  return mon != NULL && mon->hud_visible;
}

void
ha_perf_monitor_mark_interaction (HaPerfMonitor *mon)
{
  if (mon != NULL && mon->interaction_us == 0)
    mon->interaction_us = g_get_monotonic_time ();
}

void
ha_perf_monitor_set_motion_active (HaPerfMonitor *mon, gboolean active)
{
  if (mon == NULL)
    return;
  active = !!active;
  if (mon->motion_active == active)
    return;
  mon->motion_active = active;
  mon->motion_prev_frame_us = 0;
}
