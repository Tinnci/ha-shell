#include "ha-voice-motion.h"

#include <math.h>

#define HA_PI 3.14159265358979323846

typedef struct {
  double red;
  double green;
  double blue;
} MotionRGB;

typedef struct {
  MotionRGB primary;
  MotionRGB secondary;
  MotionRGB tertiary;
} VoicePalette;

static VoicePalette
palette_for_profile (HaVoiceMotionProfile profile)
{
  switch (profile) {
  case HA_VOICE_MOTION_LISTENING:
    return (VoicePalette) {
      .primary   = { 0.20, 0.88, 1.00 },
      .secondary = { 0.24, 0.95, 0.74 },
      .tertiary  = { 0.34, 0.62, 1.00 },
    };
  case HA_VOICE_MOTION_STT:
    return (VoicePalette) {
      .primary   = { 0.44, 0.52, 1.00 },
      .secondary = { 0.66, 0.44, 1.00 },
      .tertiary  = { 0.28, 0.82, 0.98 },
    };
  case HA_VOICE_MOTION_THINKING:
    return (VoicePalette) {
      .primary   = { 0.62, 0.42, 1.00 },
      .secondary = { 0.98, 0.40, 0.72 },
      .tertiary  = { 0.32, 0.68, 1.00 },
    };
  case HA_VOICE_MOTION_SPEAKING:
    return (VoicePalette) {
      .primary   = { 0.32, 0.84, 1.00 },
      .secondary = { 0.64, 0.44, 1.00 },
      .tertiary  = { 1.00, 0.46, 0.72 },
    };
  case HA_VOICE_MOTION_PAUSED:
    return (VoicePalette) {
      .primary   = { 1.00, 0.72, 0.30 },
      .secondary = { 1.00, 0.54, 0.36 },
      .tertiary  = { 1.00, 0.86, 0.56 },
    };
  case HA_VOICE_MOTION_RESUME:
    return (VoicePalette) {
      .primary   = { 0.28, 0.88, 0.78 },
      .secondary = { 0.38, 0.76, 1.00 },
      .tertiary  = { 0.56, 0.96, 0.84 },
    };
  case HA_VOICE_MOTION_ERROR:
    return (VoicePalette) {
      .primary   = { 1.00, 0.36, 0.44 },
      .secondary = { 1.00, 0.52, 0.36 },
      .tertiary  = { 0.96, 0.32, 0.62 },
    };
  case HA_VOICE_MOTION_IDLE:
  default:
    return (VoicePalette) {
      .primary   = { 0.36, 0.72, 1.00 },
      .secondary = { 0.54, 0.46, 0.98 },
      .tertiary  = { 0.30, 0.88, 0.92 },
    };
  }
}

static void
paint_plasma_petal (cairo_t         *cr,
                    double           px,
                    double           py,
                    double           pr,
                    const MotionRGB *rgb,
                    double           alpha)
{
  cairo_pattern_t *pat = cairo_pattern_create_radial (px, py, 0.0, px, py, pr);
  cairo_pattern_add_color_stop_rgba (pat, 0.0, rgb->red, rgb->green, rgb->blue, alpha);
  cairo_pattern_add_color_stop_rgba (pat, 0.55, rgb->red, rgb->green, rgb->blue, alpha * 0.42);
  cairo_pattern_add_color_stop_rgba (pat, 1.0, rgb->red, rgb->green, rgb->blue, 0.0);
  cairo_set_source (cr, pat);
  cairo_arc (cr, px, py, pr, 0.0, 2.0 * HA_PI);
  cairo_fill (cr);
  cairo_pattern_destroy (pat);
}

static void
draw_wave_ribbon (cairo_t         *cr,
                  double           cx,
                  double           cy,
                  double           r_orb,
                  double           t,
                  double           level,
                  double           freq,
                  double           speed,
                  double           amp_scale,
                  const MotionRGB *rgb,
                  double           alpha,
                  double           line_width)
{
  enum { STEPS = 24 };
  double span = r_orb * 0.88;
  double amp = r_orb * (0.10 + level * 0.36) * amp_scale;
  double pts_x[STEPS + 1];
  double pts_y[STEPS + 1];

  for (int i = 0; i <= STEPS; i++) {
    double u = (double) i / (double) STEPS;
    double x = (cx - span) + u * (span * 2.0);
    double env = sin (HA_PI * u);
    double hann = env * env;
    double y = cy + sin (u * freq * HA_PI + t * speed) * amp * hann;
    pts_x[i] = x;
    pts_y[i] = y;
  }

  cairo_new_sub_path (cr);
  cairo_move_to (cr, pts_x[0], pts_y[0]);
  for (int i = 0; i < STEPS; i++) {
    double mx = (pts_x[i] + pts_x[i + 1]) * 0.5;
    double my = (pts_y[i] + pts_y[i + 1]) * 0.5;
    cairo_curve_to (cr,
                    (pts_x[i] + mx) * 0.5, (pts_y[i] + my) * 0.5,
                    (mx + pts_x[i + 1]) * 0.5, (my + pts_y[i + 1]) * 0.5,
                    pts_x[i + 1], pts_y[i + 1]);
  }

  cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join (cr, CAIRO_LINE_JOIN_ROUND);
  cairo_set_source_rgba (cr, rgb->red, rgb->green, rgb->blue, alpha * 0.34);
  cairo_set_line_width (cr, line_width + 4.5);
  cairo_stroke_preserve (cr);

  cairo_set_source_rgba (cr,
                         MIN (1.0, rgb->red + 0.32),
                         MIN (1.0, rgb->green + 0.32),
                         MIN (1.0, rgb->blue + 0.32),
                         alpha);
  cairo_set_line_width (cr, line_width);
  cairo_stroke (cr);
}

static void
draw_starlight_core (cairo_t *cr, double cx, double cy, double r_core)
{
  double pinch = r_core * 0.24;
  cairo_new_sub_path (cr);
  cairo_move_to (cr, cx, cy - r_core);
  cairo_curve_to (cr, cx + pinch, cy - pinch, cx + pinch, cy - pinch, cx + r_core, cy);
  cairo_curve_to (cr, cx + pinch, cy + pinch, cx + pinch, cy + pinch, cx, cy + r_core);
  cairo_curve_to (cr, cx - pinch, cy + pinch, cx - pinch, cy + pinch, cx - r_core, cy);
  cairo_curve_to (cr, cx - pinch, cy - pinch, cx - pinch, cy - pinch, cx, cy - r_core);
  cairo_close_path (cr);
}

HaVoiceMotionProfile
ha_voice_motion_profile_for_state (const char *phase,
                                   const char *status,
                                   gboolean    active)
{
  if (!active)
    return HA_VOICE_MOTION_IDLE;
  if (g_strcmp0 (status, "error") == 0 || g_strcmp0 (phase, "error") == 0)
    return HA_VOICE_MOTION_ERROR;
  if (g_strcmp0 (phase, "stt") == 0)
    return HA_VOICE_MOTION_STT;
  if (g_strcmp0 (phase, "thinking") == 0 ||
      g_strcmp0 (phase, "searching") == 0 ||
      g_strcmp0 (phase, "executing") == 0 ||
      g_strcmp0 (phase, "clarifying") == 0 ||
      g_strcmp0 (phase, "confirming") == 0)
    return HA_VOICE_MOTION_THINKING;
  if (g_strcmp0 (phase, "speaking") == 0)
    return HA_VOICE_MOTION_SPEAKING;
  if (g_strcmp0 (phase, "idle") == 0 || g_strcmp0 (phase, "no_input") == 0 ||
      g_strcmp0 (phase, "playback_finished") == 0 || g_strcmp0 (phase, "interrupted") == 0 ||
      g_strcmp0 (phase, "cancelled") == 0)
    return HA_VOICE_MOTION_IDLE;
  if (g_strcmp0 (phase, "paused") == 0 || g_strcmp0 (phase, "uncertain") == 0)
    return HA_VOICE_MOTION_PAUSED;
  if (g_strcmp0 (phase, "resume") == 0)
    return HA_VOICE_MOTION_RESUME;
  return g_strcmp0 (phase, "listening") == 0 ? HA_VOICE_MOTION_LISTENING : HA_VOICE_MOTION_IDLE;
}

HaVoiceMotionProfile
ha_voice_motion_profile_from_name (const char *profile_name)
{
  if (g_strcmp0 (profile_name, "listening") == 0)
    return HA_VOICE_MOTION_LISTENING;
  if (g_strcmp0 (profile_name, "stt") == 0)
    return HA_VOICE_MOTION_STT;
  if (g_strcmp0 (profile_name, "thinking") == 0)
    return HA_VOICE_MOTION_THINKING;
  if (g_strcmp0 (profile_name, "speaking") == 0)
    return HA_VOICE_MOTION_SPEAKING;
  if (g_strcmp0 (profile_name, "paused") == 0)
    return HA_VOICE_MOTION_PAUSED;
  if (g_strcmp0 (profile_name, "resume") == 0)
    return HA_VOICE_MOTION_RESUME;
  if (g_strcmp0 (profile_name, "error") == 0)
    return HA_VOICE_MOTION_ERROR;
  return HA_VOICE_MOTION_IDLE;
}

const char *
ha_voice_motion_profile_name (HaVoiceMotionProfile profile)
{
  switch (profile) {
  case HA_VOICE_MOTION_IDLE:
    return "idle";
  case HA_VOICE_MOTION_LISTENING:
    return "listening";
  case HA_VOICE_MOTION_STT:
    return "stt";
  case HA_VOICE_MOTION_THINKING:
    return "thinking";
  case HA_VOICE_MOTION_SPEAKING:
    return "speaking";
  case HA_VOICE_MOTION_PAUSED:
    return "paused";
  case HA_VOICE_MOTION_RESUME:
    return "resume";
  case HA_VOICE_MOTION_ERROR:
    return "error";
  default:
    return "idle";
  }
}

const char *
ha_voice_motion_profile_class (HaVoiceMotionProfile profile)
{
  switch (profile) {
  case HA_VOICE_MOTION_IDLE:
    return "voice-idle";
  case HA_VOICE_MOTION_LISTENING:
    return "voice-listening";
  case HA_VOICE_MOTION_STT:
    return "voice-stt";
  case HA_VOICE_MOTION_THINKING:
    return "voice-thinking";
  case HA_VOICE_MOTION_SPEAKING:
    return "voice-speaking";
  case HA_VOICE_MOTION_PAUSED:
    return "voice-paused";
  case HA_VOICE_MOTION_RESUME:
    return "voice-resume";
  case HA_VOICE_MOTION_ERROR:
    return "voice-error";
  default:
    return "voice-idle";
  }
}

const char *
ha_voice_motion_css_class_for_state (const char *phase,
                                     const char *status,
                                     gboolean    active)
{
  return ha_voice_motion_profile_class (ha_voice_motion_profile_for_state (phase, status, active));
}

gboolean
ha_voice_motion_profile_animates (HaVoiceMotionProfile profile)
{
  return profile == HA_VOICE_MOTION_LISTENING ||
         profile == HA_VOICE_MOTION_STT ||
         profile == HA_VOICE_MOTION_THINKING ||
         profile == HA_VOICE_MOTION_SPEAKING ||
         profile == HA_VOICE_MOTION_RESUME ||
         profile == HA_VOICE_MOTION_ERROR;
}

double
ha_voice_motion_read_level (const char *path, gint64 now_us)
{
  g_autofree char *content = NULL;
  char *end;
  gint64 observed;
  double rms;

  if (!g_file_get_contents (path, &content, NULL, NULL))
    return -1.0;
  observed = g_ascii_strtoll (content, &end, 10);
  if (end == content || observed > now_us || now_us - observed > 400000)
    return -1.0;
  char *start = end;
  rms = g_ascii_strtod (start, &end);
  if (end == start || !isfinite (rms) || rms < 0 || rms > 1)
    return -1.0;
  return rms;
}

void
ha_voice_motion_render (cairo_t              *cr,
                        int                   width,
                        int                   height,
                        HaVoiceMotionProfile  profile,
                        gint64                now_us)
{
  double cx = width * 0.5;
  double cy = height * 0.5;
  double t = (double) MAX (0, now_us) / 1000000.0;
  VoicePalette pal = palette_for_profile (profile);
  gboolean measured_phase = profile == HA_VOICE_MOTION_LISTENING ||
                            profile == HA_VOICE_MOTION_SPEAKING;
  gboolean anim = ha_voice_motion_profile_animates (profile);
  double breath = anim ? 0.5 + 0.5 * sin (t * 2.4) : 0.35;
  double level = 0.0;
  double base_r, r_orb;

  if (cr == NULL || width < 4 || height < 4)
    return;

  if (measured_phase) {
    static char *capture_path = NULL;
    static char *playback_path = NULL;
    const char *path;

    if (profile == HA_VOICE_MOTION_LISTENING) {
      if (g_once_init_enter (&capture_path)) {
        char *built = g_build_filename (g_get_user_runtime_dir (), "kukui-capture-level", NULL);
        g_once_init_leave (&capture_path, built);
      }
      path = capture_path;
    } else {
      if (g_once_init_enter (&playback_path)) {
        char *built = g_build_filename (g_get_user_runtime_dir (), "kukui-playback-level", NULL);
        g_once_init_leave (&playback_path, built);
      }
      path = playback_path;
    }
    double rms = ha_voice_motion_read_level (path, now_us);
    if (rms > 0.0)
      level = CLAMP ((20.0 * log10 (rms) + 56.0) / 46.0, 0.08, 1.0);
    else
      level = 0.24 + 0.14 * sin (t * 3.4) * sin (t * 1.7 + 0.8);
  } else if (profile == HA_VOICE_MOTION_RESUME) {
    level = 0.28 + 0.12 * sin (t * 3.0);
  } else if (profile == HA_VOICE_MOTION_THINKING || profile == HA_VOICE_MOTION_STT) {
    level = 0.32 + 0.16 * breath;
  }

  base_r = MIN (width, height) * 0.30;
  r_orb = base_r * (1.0 + breath * 0.035 + level * 0.065);

  /* 1. Ambient backlight bloom (clamped strictly inside canvas so halo fades to 0 before bounds) */
  {
    double halo_r = MIN (r_orb * 1.95, MIN (width, height) * 0.485);
    cairo_pattern_t *halo = cairo_pattern_create_radial (cx, cy, r_orb * 0.25, cx, cy, halo_r);
    cairo_pattern_add_color_stop_rgba (halo, 0.0,
                                       pal.primary.red, pal.primary.green, pal.primary.blue,
                                       0.34 + level * 0.16);
    cairo_pattern_add_color_stop_rgba (halo, 0.45,
                                       pal.secondary.red, pal.secondary.green, pal.secondary.blue,
                                       0.16 + level * 0.08);
    cairo_pattern_add_color_stop_rgba (halo, 1.0,
                                       pal.secondary.red, pal.secondary.green, pal.secondary.blue,
                                       0.0);
    cairo_set_source (cr, halo);
    cairo_arc (cr, cx, cy, halo_r, 0.0, 2.0 * HA_PI);
    cairo_fill (cr);
    cairo_pattern_destroy (halo);
  }

  /* 2. Outer concentric meniscus echo ring */
  {
    double echo_r = r_orb * (1.16 + breath * 0.04 + level * 0.12);
    cairo_arc (cr, cx, cy, echo_r, 0.0, 2.0 * HA_PI);
    cairo_set_source_rgba (cr, pal.primary.red, pal.primary.green, pal.primary.blue,
                           0.14 + level * 0.18);
    cairo_set_line_width (cr, 1.25);
    cairo_stroke (cr);
  }

  /* 3. Liquid Glass Orb Interior (clipped to sphere) */
  cairo_save (cr);
  cairo_arc (cr, cx, cy, r_orb, 0.0, 2.0 * HA_PI);
  cairo_clip (cr);

  {
    cairo_pattern_t *base = cairo_pattern_create_radial (
      cx - r_orb * 0.24, cy - r_orb * 0.28, r_orb * 0.08,
      cx, cy, r_orb);
    cairo_pattern_add_color_stop_rgba (base, 0.0, 0.11, 0.14, 0.24, 0.78);
    cairo_pattern_add_color_stop_rgba (base, 0.68, 0.06, 0.08, 0.16, 0.88);
    cairo_pattern_add_color_stop_rgba (base, 1.0,
                                       pal.primary.red * 0.45 + 0.05,
                                       pal.primary.green * 0.45 + 0.06,
                                       pal.primary.blue * 0.55 + 0.12,
                                       0.92);
    cairo_set_source (cr, base);
    cairo_paint (cr);
    cairo_pattern_destroy (base);
  }

  cairo_save (cr);
  cairo_set_operator (cr, CAIRO_OPERATOR_ADD);
  {
    double orbit = r_orb * (0.28 + level * 0.10);
    double spin = anim ? t * 1.45 : 0.42;
    paint_plasma_petal (cr,
                        cx + cos (spin) * orbit,
                        cy + sin (spin * 0.9) * orbit,
                        r_orb * 0.74, &pal.primary, 0.46 + level * 0.14);
    paint_plasma_petal (cr,
                        cx + cos (spin + 2.15) * orbit * 1.05,
                        cy + sin (spin * 1.1 + 2.15) * orbit,
                        r_orb * 0.72, &pal.secondary, 0.42 + level * 0.12);
    paint_plasma_petal (cr,
                        cx + cos (-spin * 0.8 + 4.2) * orbit * 0.92,
                        cy + sin (-spin * 0.8 + 4.2) * orbit,
                        r_orb * 0.66, &pal.tertiary, 0.34 + level * 0.10);
  }
  cairo_restore (cr);

  /* Inner phase-specific geometry */
  if (profile == HA_VOICE_MOTION_LISTENING ||
      profile == HA_VOICE_MOTION_SPEAKING ||
      profile == HA_VOICE_MOTION_RESUME) {
    draw_wave_ribbon (cr, cx, cy, r_orb, t, level, 3.0, 5.4, 1.00, &pal.primary, 0.92, 2.6);
    draw_wave_ribbon (cr, cx, cy, r_orb, t + 0.7, level, 4.2, -4.1, 0.76, &pal.secondary, 0.74, 2.0);
    draw_wave_ribbon (cr, cx, cy, r_orb, t + 1.4, level, 2.2, 3.1, 0.54, &pal.tertiary, 0.56, 1.5);
  } else if (profile == HA_VOICE_MOTION_THINKING || profile == HA_VOICE_MOTION_STT) {
    for (int arm = 0; arm < 2; arm++) {
      double angle = t * (arm == 0 ? 2.1 : -1.55) + arm * HA_PI * 0.5;
      double seg_r = r_orb * (arm == 0 ? 0.62 : 0.48);
      const MotionRGB *rgb = arm == 0 ? &pal.primary : &pal.secondary;

      cairo_save (cr);
      cairo_translate (cr, cx, cy);
      cairo_rotate (cr, angle);
      cairo_scale (cr, 1.0, arm == 0 ? 0.62 : 0.74);
      cairo_new_sub_path (cr);
      cairo_arc (cr, 0.0, 0.0, seg_r, 0.0, HA_PI * 1.35);
      cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
      cairo_set_source_rgba (cr, rgb->red, rgb->green, rgb->blue, 0.32);
      cairo_set_line_width (cr, 6.5);
      cairo_stroke_preserve (cr);
      cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.88);
      cairo_set_line_width (cr, 2.2);
      cairo_stroke (cr);
      cairo_restore (cr);
    }
    paint_plasma_petal (cr, cx, cy, r_orb * 0.34, &pal.secondary, 0.62 + breath * 0.22);
    cairo_arc (cr, cx, cy, r_orb * (0.10 + breath * 0.03), 0.0, 2.0 * HA_PI);
    cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.92);
    cairo_fill (cr);
  } else if (profile == HA_VOICE_MOTION_IDLE) {
    cairo_arc (cr, cx, cy, r_orb * 0.56, 0.0, 2.0 * HA_PI);
    cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.16);
    cairo_set_line_width (cr, 1.2);
    cairo_stroke (cr);

    paint_plasma_petal (cr, cx, cy, r_orb * 0.44, &pal.primary, 0.38);
    draw_starlight_core (cr, cx, cy, r_orb * 0.25);
    cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.90);
    cairo_fill (cr);
  } else if (profile == HA_VOICE_MOTION_PAUSED) {
    paint_plasma_petal (cr, cx, cy, r_orb * 0.42, &pal.primary, 0.34);
    cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width (cr, 5.0);
    cairo_set_source_rgba (cr, 1.0, 0.96, 0.88, 0.92);
    cairo_move_to (cr, cx - r_orb * 0.13, cy - r_orb * 0.18);
    cairo_line_to (cr, cx - r_orb * 0.13, cy + r_orb * 0.18);
    cairo_move_to (cr, cx + r_orb * 0.13, cy - r_orb * 0.18);
    cairo_line_to (cr, cx + r_orb * 0.13, cy + r_orb * 0.18);
    cairo_stroke (cr);
  } else {
    /* HA_VOICE_MOTION_ERROR */
    paint_plasma_petal (cr, cx, cy, r_orb * 0.44, &pal.primary, 0.40);
    cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width (cr, 5.0);
    cairo_set_source_rgba (cr, 1.0, 0.94, 0.95, 0.94);
    cairo_move_to (cr, cx, cy - r_orb * 0.22);
    cairo_line_to (cr, cx, cy + r_orb * 0.08);
    cairo_stroke (cr);
    cairo_arc (cr, cx, cy + r_orb * 0.22, 2.8, 0.0, 2.0 * HA_PI);
    cairo_fill (cr);
  }

  /* 4. Top-left specular glass meniscus crescent */
  {
    cairo_pattern_t *spec = cairo_pattern_create_linear (
      cx - r_orb * 0.65, cy - r_orb * 0.95,
      cx + r_orb * 0.20, cy + r_orb * 0.10);
    cairo_pattern_add_color_stop_rgba (spec, 0.0, 1.0, 1.0, 1.0, 0.40);
    cairo_pattern_add_color_stop_rgba (spec, 0.35, 1.0, 1.0, 1.0, 0.10);
    cairo_pattern_add_color_stop_rgba (spec, 1.0, 1.0, 1.0, 1.0, 0.0);
    cairo_set_source (cr, spec);
    cairo_arc (cr, cx - r_orb * 0.08, cy - r_orb * 0.16, r_orb * 0.86, 0.0, 2.0 * HA_PI);
    cairo_fill (cr);
    cairo_pattern_destroy (spec);
  }

  cairo_restore (cr);

  /* 5. Crisp Fresnel glass shell rim */
  {
    cairo_pattern_t *rim = cairo_pattern_create_linear (
      cx - r_orb, cy - r_orb, cx + r_orb, cy + r_orb);
    cairo_pattern_add_color_stop_rgba (rim, 0.0, 1.0, 1.0, 1.0, 0.56);
    cairo_pattern_add_color_stop_rgba (rim, 0.45, pal.primary.red, pal.primary.green, pal.primary.blue, 0.26);
    cairo_pattern_add_color_stop_rgba (rim, 1.0, 1.0, 1.0, 1.0, 0.30);
    cairo_arc (cr, cx, cy, r_orb - 0.75, 0.0, 2.0 * HA_PI);
    cairo_set_source (cr, rim);
    cairo_set_line_width (cr, 1.5);
    cairo_stroke (cr);
    cairo_pattern_destroy (rim);
  }
}
