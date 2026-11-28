#include "ha-spring.h"

#include <math.h>
#include <string.h>

#define SPRING_PI 3.14159265358979323846

static inline double
safe_finite (double x, double fallback)
{
  return isfinite (x) ? x : fallback;
}

void
ha_spring_init (HaSpringState  *s,
                double          initial_value,
                HaSpringParams  params)
{
  g_return_if_fail (s != NULL);
  initial_value = safe_finite (initial_value, 0.0);
  s->value = initial_value;
  s->target = initial_value;
  s->velocity = 0.0;
  s->settle_eps = 0.25;
  s->vel_eps = 2.5;
  s->params.response = MAX (0.04, safe_finite (params.response, 0.35));
  s->params.damping_ratio = CLAMP (safe_finite (params.damping_ratio, 1.0), 0.2, 2.5);
  s->active = FALSE;
}

void
ha_spring_set_target (HaSpringState *s, double target)
{
  g_return_if_fail (s != NULL);
  target = safe_finite (target, s->value);
  s->value = safe_finite (s->value, 0.0);
  s->velocity = safe_finite (s->velocity, 0.0);
  s->target = target;
  if (fabs (s->value - target) <= s->settle_eps && fabs (s->velocity) <= s->vel_eps) {
    s->value = target;
    s->velocity = 0.0;
    s->active = FALSE;
  } else {
    s->active = TRUE;
  }
}

void
ha_spring_set_immediate (HaSpringState *s, double value)
{
  g_return_if_fail (s != NULL);
  value = safe_finite (value, 0.0);
  s->value = value;
  s->target = value;
  s->velocity = 0.0;
  s->active = FALSE;
}

gboolean
ha_spring_step (HaSpringState *s, double dt_sec)
{
  double response, zeta, omega0, y0, v0, dt;
  double y_new = 0.0, v_new = 0.0;

  g_return_val_if_fail (s != NULL, FALSE);
  if (!s->active)
    return FALSE;
  if (!isfinite (dt_sec))
    return TRUE;
  if (!isfinite (s->value) || !isfinite (s->target) || !isfinite (s->velocity)) {
    ha_spring_set_immediate (s, safe_finite (s->target, 0.0));
    return FALSE;
  }

  dt = CLAMP (dt_sec, 0.0, 0.05);
  if (dt <= 1e-6)
    return TRUE;

  response = MAX (0.04, s->params.response);
  zeta = CLAMP (s->params.damping_ratio, 0.2, 2.5);
  omega0 = (2.0 * SPRING_PI) / response;
  y0 = s->value - s->target;
  v0 = s->velocity;

  if (zeta < 1.0 - 1e-4) {
    /* Underdamped closed-form solution */
    double omega_d = omega0 * sqrt (1.0 - zeta * zeta);
    double decay = exp (-zeta * omega0 * dt);
    double c1 = y0;
    double c2 = (v0 + zeta * omega0 * y0) / omega_d;
    double cos_t = cos (omega_d * dt);
    double sin_t = sin (omega_d * dt);

    y_new = decay * (c1 * cos_t + c2 * sin_t);
    v_new = decay * ((c2 * omega_d - c1 * zeta * omega0) * cos_t -
                     (c1 * omega_d + c2 * zeta * omega0) * sin_t);
  } else if (zeta > 1.0 + 1e-4) {
    /* Overdamped closed-form solution */
    double root = omega0 * sqrt (zeta * zeta - 1.0);
    double r1 = -zeta * omega0 + root;
    double r2 = -zeta * omega0 - root;
    double c2 = (v0 - r1 * y0) / (r2 - r1);
    double c1 = y0 - c2;
    double e1 = exp (r1 * dt);
    double e2 = exp (r2 * dt);

    y_new = c1 * e1 + c2 * e2;
    v_new = c1 * r1 * e1 + c2 * r2 * e2;
  } else {
    /* Critically damped closed-form solution */
    double decay = exp (-omega0 * dt);
    double c1 = y0;
    double c2 = v0 + omega0 * y0;

    y_new = decay * (c1 + c2 * dt);
    v_new = decay * (c2 - omega0 * (c1 + c2 * dt));
  }

  s->value = s->target + y_new;
  s->velocity = v_new;

  if (fabs (s->value - s->target) <= s->settle_eps &&
      fabs (s->velocity) <= s->vel_eps) {
    s->value = s->target;
    s->velocity = 0.0;
    s->active = FALSE;
    return FALSE;
  }
  return TRUE;
}

double
ha_rubber_band (double offset, double dimension, double coeff)
{
  if (!isfinite (offset))
    return 0.0;
  double a = fabs (offset);
  double d = MAX (1.0, fabs (safe_finite (dimension, 1.0)));
  double c = MAX (0.05, safe_finite (coeff, 0.55));
  double res = (a * c * d) / (d + c * a);
  return offset < 0.0 ? -res : res;
}

void
ha_velocity_tracker_reset (HaVelocityTracker *vt)
{
  g_return_if_fail (vt != NULL);
  memset (vt, 0, sizeof (*vt));
}

void
ha_velocity_tracker_add (HaVelocityTracker *vt,
                         gint64             time_us,
                         double             x,
                         double             y)
{
  g_return_if_fail (vt != NULL);
  if (!isfinite (x) || !isfinite (y))
    return;
  if (vt->count > 0) {
    int prev = (vt->head - 1 + HA_VELOCITY_SAMPLES) % HA_VELOCITY_SAMPLES;
    if (time_us < vt->samples[prev].time_us) {
      ha_velocity_tracker_reset (vt);
    } else if (time_us - vt->samples[prev].time_us > 250000) {
      /* Reset stale pause history cleanly while keeping current touch point */
      ha_velocity_tracker_reset (vt);
    }
  }
  vt->samples[vt->head].time_us = time_us;
  vt->samples[vt->head].x = x;
  vt->samples[vt->head].y = y;
  vt->head = (vt->head + 1) % HA_VELOCITY_SAMPLES;
  if (vt->count < HA_VELOCITY_SAMPLES)
    vt->count++;
}

void
ha_velocity_tracker_get (const HaVelocityTracker *vt,
                         double                  *vx_out,
                         double                  *vy_out)
{
  int latest_idx, oldest_idx, i;
  gint64 t_latest, t_best = 0;
  double x_latest, y_latest, x_best = 0.0, y_best = 0.0;
  gboolean found = FALSE;

  if (vx_out != NULL)
    *vx_out = 0.0;
  if (vy_out != NULL)
    *vy_out = 0.0;
  if (vt == NULL || vt->count < 2)
    return;

  latest_idx = (vt->head - 1 + HA_VELOCITY_SAMPLES) % HA_VELOCITY_SAMPLES;
  t_latest = vt->samples[latest_idx].time_us;
  x_latest = vt->samples[latest_idx].x;
  y_latest = vt->samples[latest_idx].y;

  oldest_idx = (vt->head - vt->count + HA_VELOCITY_SAMPLES) % HA_VELOCITY_SAMPLES;
  for (i = 0; i < vt->count - 1; i++) {
    int idx = (oldest_idx + i) % HA_VELOCITY_SAMPLES;
    gint64 dt = t_latest - vt->samples[idx].time_us;
    if (dt >= 8000 && dt <= 140000) {
      t_best = vt->samples[idx].time_us;
      x_best = vt->samples[idx].x;
      y_best = vt->samples[idx].y;
      found = TRUE;
      break;
    }
  }

  if (!found) {
    int prev_idx = (latest_idx - 1 + HA_VELOCITY_SAMPLES) % HA_VELOCITY_SAMPLES;
    gint64 dt = t_latest - vt->samples[prev_idx].time_us;
    if (dt >= 2000 && dt <= 250000) {
      t_best = vt->samples[prev_idx].time_us;
      x_best = vt->samples[prev_idx].x;
      y_best = vt->samples[prev_idx].y;
      found = TRUE;
    }
  }

  if (found && t_latest > t_best) {
    double dt_sec = (double) (t_latest - t_best) / (double) G_USEC_PER_SEC;
    if (vx_out != NULL)
      *vx_out = (x_latest - x_best) / dt_sec;
    if (vy_out != NULL)
      *vy_out = (y_latest - y_best) / dt_sec;
  }
}
