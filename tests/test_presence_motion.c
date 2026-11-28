#include "ha-presence-motion.h"

#include <glib/gstdio.h>
#include <math.h>

static void
test_wake_and_sleep_choreography (void)
{
  HaPresenceVeilState s;
  HaPresenceVeilFrame prev_f;
  double t_s = 0.0;
  gboolean prev_wake = FALSE;
  int steps = 0;

  /* 1. Wake from settled StandBy (1.0 -> 0.0) */
  ha_presence_veil_init (&s, 1.0, FALSE);
  ha_presence_veil_start_exit (&s);
  g_assert_true (ha_presence_veil_is_active (&s));
  prev_f = ha_presence_veil_eval (&s);
  g_assert_cmpfloat (prev_f.bg_opacity, ==, 1.0);
  g_assert_cmpfloat (prev_f.content_opacity, ==, 1.0);

  while (ha_presence_veil_step (&s, 1.0 / 60.0) && steps < 300) {
    HaPresenceVeilFrame f = ha_presence_veil_eval (&s);
    t_s += 1.0 / 60.0;
    steps++;
    g_assert_cmpfloat (f.bg_opacity, <=, prev_f.bg_opacity + 1e-9);
    g_assert_cmpfloat (f.content_opacity, <=, prev_f.content_opacity + 1e-9);
    g_assert_cmpfloat (f.content_scale, >=, 1.0);
    /* Front-loaded typography exit: digits vanish well before bg veil reaches 0.25 */
    if (f.bg_opacity <= 0.35 && f.bg_opacity > 0.10) {
      g_assert_cmpfloat (f.content_opacity, <, f.bg_opacity);
      prev_wake = TRUE;
    }
    prev_f = f;
  }
  g_assert_true (prev_wake);
  g_assert_false (ha_presence_veil_is_active (&s));
  g_assert_cmpfloat (t_s, >=, 0.20);
  g_assert_cmpfloat (t_s, <=, 0.90);
  g_assert_cmpfloat (s.veil.value, ==, 0.0);

  /* 2. Sleep transition (0.0 -> 1.0): unhurried + staggered arrival */
  t_s = 0.0;
  steps = 0;
  ha_presence_veil_start_enter (&s);
  prev_f = ha_presence_veil_eval (&s);
  while (ha_presence_veil_step (&s, 1.0 / 60.0) && steps < 400) {
    HaPresenceVeilFrame f = ha_presence_veil_eval (&s);
    t_s += 1.0 / 60.0;
    steps++;
    g_assert_cmpfloat (f.bg_opacity, >=, prev_f.bg_opacity - 1e-9);
    g_assert_cmpfloat (f.content_opacity, >=, prev_f.content_opacity - 1e-9);
    g_assert_cmpfloat (f.content_opacity, <=, f.bg_opacity + 1e-9);
    prev_f = f;
  }
  g_assert_false (ha_presence_veil_is_active (&s));
  g_assert_cmpfloat (t_s, >=, 0.45);
  g_assert_cmpfloat (t_s, <=, 1.50);
  g_assert_cmpfloat (s.veil.value, ==, 1.0);
}

static void
test_midflight_reversal_and_far_pulse (void)
{
  HaPresenceVeilState s;
  double max_halo = 0.0;
  int steps = 0;

  /* Start exit from 1.0, reverse mid-flight toward 1.0 */
  ha_presence_veil_init (&s, 1.0, FALSE);
  ha_presence_veil_start_exit (&s);
  for (int i = 0; i < 12; i++)
    ha_presence_veil_step (&s, 1.0 / 60.0);
  double mid_v = s.veil.value;
  g_assert_cmpfloat (mid_v, >, 0.05);
  g_assert_cmpfloat (mid_v, <, 0.95);

  ha_presence_veil_start_enter (&s);
  g_assert_cmpfloat (fabs (s.veil.value - mid_v), <, 1e-9);
  while (ha_presence_veil_step (&s, 1.0 / 60.0) && steps < 300)
    steps++;
  g_assert_cmpfloat (s.veil.value, ==, 1.0);

  /* Bounded 1.1s FAR recognition pulse auto-terminates without permanent animation */
  ha_presence_veil_set_zone (&s, HA_PRESENCE_ZONE_FAR, TRUE);
  g_assert_true (ha_presence_veil_is_active (&s));
  steps = 0;
  while (ha_presence_veil_step (&s, 1.0 / 60.0) && steps < 200) {
    HaPresenceVeilFrame f = ha_presence_veil_eval (&s);
    if (f.halo_alpha > max_halo)
      max_halo = f.halo_alpha;
    steps++;
  }
  g_assert_cmpfloat (max_halo, >, 0.20);
  g_assert_cmpfloat (max_halo, <=, 0.29);
  g_assert_false (ha_presence_veil_is_active (&s));
  g_assert_cmpfloat (ha_presence_veil_eval (&s).halo_alpha, ==, 0.0);
}

static void
test_reduced_motion (void)
{
  HaPresenceVeilState s;
  int steps = 0;

  ha_presence_veil_init (&s, 1.0, TRUE);
  ha_presence_veil_set_zone (&s, HA_PRESENCE_ZONE_FAR, TRUE);
  g_assert_false (ha_presence_veil_is_active (&s));

  ha_presence_veil_start_exit (&s);
  while (ha_presence_veil_step (&s, 1.0 / 60.0) && steps < 120) {
    HaPresenceVeilFrame f = ha_presence_veil_eval (&s);
    g_assert_cmpfloat (f.content_scale, ==, 1.0);
    g_assert_cmpfloat (f.content_offset_y, ==, 0.0);
    g_assert_cmpfloat (f.halo_alpha, ==, 0.0);
    g_assert_cmpfloat (fabs (f.bg_opacity - f.content_opacity), <, 1e-9);
    steps++;
  }
  g_assert_cmpint (steps, <, 40);
  g_assert_cmpfloat (s.veil.value, ==, 0.0);
}

static int source_notify_count = 0;
static HaPresenceZone source_last_zone = HA_PRESENCE_ZONE_UNKNOWN;

static void
on_test_presence_changed (const HaPresenceSnapshot *snap, gpointer user_data)
{
  (void) user_data;
  source_notify_count++;
  source_last_zone = snap->zone;
}

static void
test_json_parsing_and_debounce (void)
{
  HaPresenceSnapshot snap;
  g_autofree char *tmp_path = g_build_filename (g_get_tmp_dir (), "ha-shell-test-vp6-sensors.json", NULL);

  g_assert_true (ha_presence_parse_json_str (
    "{\"presence\":true,\"proximity_zone\":\"far\",\"person_prob\":0.64,\"motion_mad\":2.1,\"als_lux\":18.0}",
    &snap));
  g_assert_true (snap.valid);
  g_assert_true (snap.presence);
  g_assert_cmpint (snap.zone, ==, HA_PRESENCE_ZONE_FAR);
  g_assert_cmpfloat (fabs (snap.person_prob - 0.64), <, 1e-6);

  g_assert_false (ha_presence_parse_json_str ("not json", &snap));
  g_assert_false (ha_presence_parse_json_str ("{\"foo\":1}", &snap));

  g_file_set_contents (tmp_path,
                       "{\"presence\":false,\"proximity_zone\":\"empty\",\"person_prob\":0.1,\"motion_mad\":0.4}",
                       -1,
                       NULL);
  g_autoptr (HaPresenceSource) src = ha_presence_source_new_for_path (tmp_path, on_test_presence_changed, NULL);
  g_assert_nonnull (src);
  g_assert_true (ha_presence_source_get_snapshot (src)->valid);
  g_assert_cmpint (ha_presence_source_get_snapshot (src)->zone, ==, HA_PRESENCE_ZONE_EMPTY);
  g_remove (tmp_path);
}

static void
test_perf_ring_and_math_budget (void)
{
  HaPresenceVeilState s;
  HaVeilPerfRing r;
  g_autofree char *tmp_perf = g_build_filename (g_get_tmp_dir (), "ha-shell-test-veil-perf.json", NULL);
  volatile double sink = 0.0;
  gint64 t0, dt_us;
  double fps = 0.0, p50 = 0.0, p95 = 0.0, p99 = 0.0, max_ms = 0.0, paint_avg = 0.0;
  guint64 total = 0, jank = 0;

  ha_presence_veil_init (&s, 1.0, FALSE);
  t0 = g_get_monotonic_time ();
  for (int i = 0; i < 100000; i++) {
    if ((i & 63) == 0)
      ha_presence_veil_start_exit (&s);
    else if ((i & 63) == 32)
      ha_presence_veil_start_enter (&s);
    ha_presence_veil_step (&s, 1.0 / 60.0);
    sink += ha_presence_veil_eval (&s).bg_opacity;
  }
  dt_us = g_get_monotonic_time () - t0;
  (void) sink;
  /* 100k step+eval calls should stay well under 500 ms (5 us/frame) */
  g_assert_cmpint (dt_us, <, 500000);

  ha_veil_perf_ring_reset (&r);
  for (int i = 0; i < 60; i++)
    ha_veil_perf_ring_record (&r, 16.67, 0.8, 420.0);
  ha_veil_perf_ring_stats (&r, &fps, &p50, &p95, &p99, &max_ms, &paint_avg, &total, &jank);
  g_assert_cmpfloat (fps, >, 59.0);
  g_assert_cmpfloat (p95, <, 17.0);
  g_assert_cmpuint (total, ==, 60);
  g_assert_cmpuint (jank, ==, 0);
  g_assert_true (ha_veil_perf_ring_write_json (&r, "GskGLRenderer", tmp_perf));
  g_assert_true (g_file_test (tmp_perf, G_FILE_TEST_EXISTS));
  g_remove (tmp_perf);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/presence-motion/wake-and-sleep", test_wake_and_sleep_choreography);
  g_test_add_func ("/presence-motion/reversal-and-far-pulse", test_midflight_reversal_and_far_pulse);
  g_test_add_func ("/presence-motion/reduced-motion", test_reduced_motion);
  g_test_add_func ("/presence-motion/json-and-source", test_json_parsing_and_debounce);
  g_test_add_func ("/presence-motion/perf-ring-and-budget", test_perf_ring_and_math_budget);
  return g_test_run ();
}
