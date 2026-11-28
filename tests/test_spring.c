#include "ha-spring.h"

#include <glib.h>
#include <math.h>

static void
test_spring_regimes_converge (void)
{
  const HaSpringParams regimes[] = {
    { 0.35, 0.72 }, /* underdamped */
    { 0.35, 1.00 }, /* critically damped */
    { 0.35, 1.45 }, /* overdamped */
  };

  for (guint r = 0; r < G_N_ELEMENTS (regimes); r++) {
    HaSpringState s;
    gboolean active = TRUE;

    ha_spring_init (&s, 0.0, regimes[r]);
    ha_spring_set_target (&s, 640.0);
    g_assert_true (s.active);

    for (int f = 0; f < 300 && active; f++)
      active = ha_spring_step (&s, 1.0 / 60.0);

    g_assert_false (active);
    g_assert_cmpfloat_with_epsilon (s.value, 640.0, 1e-6);
    g_assert_cmpfloat_with_epsilon (s.velocity, 0.0, 1e-6);
  }
}

static void
test_spring_velocity_and_retarget (void)
{
  HaSpringState s;
  double mid_v;

  ha_spring_init (&s, 0.0, HA_SPRING_FACE_SWIPE);
  s.velocity = 1400.0;
  ha_spring_set_target (&s, 1280.0);

  g_assert_true (ha_spring_step (&s, 1.0 / 60.0));
  g_assert_cmpfloat (s.value, >, 15.0);

  mid_v = s.velocity;
  g_assert_cmpfloat (mid_v, >, 0.0);

  /* Reverse target mid-flight and verify velocity was preserved */
  ha_spring_set_target (&s, 0.0);
  g_assert_cmpfloat_with_epsilon (s.velocity, mid_v, 1e-9);
  for (int f = 0; f < 240 && s.active; f++)
    ha_spring_step (&s, 1.0 / 60.0);
  g_assert_false (s.active);
  g_assert_cmpfloat_with_epsilon (s.value, 0.0, 1e-6);
}

static void
test_rubber_band_bounds (void)
{
  double prev = 0.0;
  for (int x = 20; x <= 400; x += 40) {
    double r = ha_rubber_band ((double) x, 400.0, 0.55);
    g_assert_cmpfloat (r, >, prev);
    g_assert_cmpfloat (r, <, (double) x);
    g_assert_cmpfloat (r, <, 400.0);
    prev = r;
  }
  g_assert_cmpfloat_with_epsilon (ha_rubber_band (-120.0, 400.0, 0.55),
                                  -ha_rubber_band (120.0, 400.0, 0.55),
                                  1e-6);
}

static void
test_velocity_tracker (void)
{
  HaVelocityTracker vt;
  double vx = 0.0, vy = 0.0;

  ha_velocity_tracker_reset (&vt);
  for (int i = 0; i < 10; i++)
    ha_velocity_tracker_add (&vt, (gint64) i * 16000, (double) i * 20.0, (double) i * -10.0);

  ha_velocity_tracker_get (&vt, &vx, &vy);
  g_assert_cmpfloat_with_epsilon (vx, 1250.0, 15.0);
  g_assert_cmpfloat_with_epsilon (vy, -625.0, 15.0);
}

static void
test_spring_and_velocity_edge_cases (void)
{
  HaSpringState s;
  HaVelocityTracker vt;
  double vx = 99.0, vy = 99.0;

  /* NaN / Inf & degenerate params must never propagate NaN */
  ha_spring_init (&s, NAN, (HaSpringParams) { 0.0, -5.0 });
  g_assert_true (isfinite (s.value));
  g_assert_cmpfloat (s.params.response, >=, 0.04);
  g_assert_cmpfloat (s.params.damping_ratio, >=, 0.2);

  ha_spring_set_target (&s, INFINITY);
  g_assert_true (isfinite (s.target));
  ha_spring_set_target (&s, 500.0);
  g_assert_true (ha_spring_step (&s, 0.0));
  g_assert_true (ha_spring_step (&s, -1.0));
  g_assert_true (isfinite (s.value));

  /* Large suspend/resume dt is safely clamped and converges cleanly */
  for (int i = 0; i < 60 && s.active; i++)
    ha_spring_step (&s, 10.0);
  g_assert_false (s.active);
  g_assert_cmpfloat_with_epsilon (s.value, 500.0, 1e-6);
  g_assert_cmpfloat_with_epsilon (ha_rubber_band (NAN, 0.0, 0.0), 0.0, 1e-9);

  /* Velocity tracker corner cases: 0/1 sample, identical timestamps, stale gap */
  ha_velocity_tracker_reset (&vt);
  ha_velocity_tracker_get (&vt, &vx, &vy);
  g_assert_cmpfloat_with_epsilon (vx, 0.0, 1e-9);
  g_assert_cmpfloat_with_epsilon (vy, 0.0, 1e-9);

  ha_velocity_tracker_add (&vt, 100000, 10.0, 10.0);
  ha_velocity_tracker_get (&vt, &vx, &vy);
  g_assert_cmpfloat_with_epsilon (vx, 0.0, 1e-9);

  ha_velocity_tracker_add (&vt, 100000, 30.0, 30.0);
  ha_velocity_tracker_get (&vt, &vx, &vy);
  g_assert_cmpfloat_with_epsilon (vx, 0.0, 1e-9);

  /* Stale pause (>250ms) resets previous history so velocity stays 0 */
  ha_velocity_tracker_add (&vt, 450000, 200.0, 0.0);
  ha_velocity_tracker_get (&vt, &vx, &vy);
  g_assert_cmpfloat_with_epsilon (vx, 0.0, 1e-9);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/spring/regimes-converge", test_spring_regimes_converge);
  g_test_add_func ("/spring/velocity-and-retarget", test_spring_velocity_and_retarget);
  g_test_add_func ("/spring/rubber-band-bounds", test_rubber_band_bounds);
  g_test_add_func ("/spring/velocity-tracker", test_velocity_tracker);
  g_test_add_func ("/spring/edge-cases", test_spring_and_velocity_edge_cases);
  return g_test_run ();
}
