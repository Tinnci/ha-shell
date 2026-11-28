#pragma once

#include <glib.h>

typedef struct {
  double response;
  double damping_ratio;
} HaSpringParams;

/* SwiftUI-calibrated spring presets */
#define HA_SPRING_INTERACTIVE ((HaSpringParams) { .response = 0.22, .damping_ratio = 0.88 })
#define HA_SPRING_FACE_SWIPE  ((HaSpringParams) { .response = 0.36, .damping_ratio = 0.86 })
#define HA_SPRING_SHEET       ((HaSpringParams) { .response = 0.40, .damping_ratio = 0.88 })
#define HA_SPRING_SNAPPY      ((HaSpringParams) { .response = 0.28, .damping_ratio = 0.90 })

typedef struct {
  double value;
  double target;
  double velocity;
  double settle_eps;
  double vel_eps;
  HaSpringParams params;
  gboolean active;
} HaSpringState;

void ha_spring_init (HaSpringState  *s,
                     double          initial_value,
                     HaSpringParams  params);

void ha_spring_set_target (HaSpringState *s, double target);
void ha_spring_set_immediate (HaSpringState *s, double value);

/* Advances the analytical damped harmonic oscillator by dt_sec.
 * Returns TRUE while still animating, FALSE once settled cleanly on target. */
gboolean ha_spring_step (HaSpringState *s, double dt_sec);

/* Apple UIScrollView rubber-band resistance: c = 0.55 typical */
double ha_rubber_band (double offset, double dimension, double coeff);

#define HA_VELOCITY_SAMPLES 8

typedef struct {
  struct {
    gint64 time_us;
    double x;
    double y;
  } samples[HA_VELOCITY_SAMPLES];
  int count;
  int head;
} HaVelocityTracker;

void ha_velocity_tracker_reset (HaVelocityTracker *vt);
void ha_velocity_tracker_add (HaVelocityTracker *vt,
                              gint64             time_us,
                              double             x,
                              double             y);
void ha_velocity_tracker_get (const HaVelocityTracker *vt,
                              double                  *vx_out,
                              double                  *vy_out);
