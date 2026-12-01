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
      .primary   = { 0.000, 0.671, 0.663 }, /* Metro Teal #00ABA9 */
      .secondary = { 0.106, 0.631, 0.886 }, /* Metro Cyan #1BA1E2 */
      .tertiary  = { 0.000, 0.471, 0.843 }, /* Metro Cobalt #0078D7 */
    };
  case HA_VOICE_MOTION_STT:
    return (VoicePalette) {
      .primary   = { 0.000, 0.471, 0.843 }, /* Metro Cobalt #0078D7 */
      .secondary = { 0.106, 0.631, 0.886 }, /* Metro Cyan #1BA1E2 */
      .tertiary  = { 0.000, 0.671, 0.663 }, /* Metro Teal #00ABA9 */
    };
  case HA_VOICE_MOTION_THINKING:
    return (VoicePalette) {
      .primary   = { 0.549, 0.000, 0.584 }, /* Metro Purple #8C0095 */
      .secondary = { 0.847, 0.000, 0.451 }, /* Metro Magenta #D80073 */
      .tertiary  = { 0.106, 0.631, 0.886 }, /* Metro Cyan #1BA1E2 */
    };
  case HA_VOICE_MOTION_SPEAKING:
    return (VoicePalette) {
      .primary   = { 0.000, 0.639, 0.000 }, /* Metro Emerald #00A300 */
      .secondary = { 0.000, 0.671, 0.663 }, /* Metro Teal #00ABA9 */
      .tertiary  = { 0.106, 0.631, 0.886 }, /* Metro Cyan #1BA1E2 */
    };
  case HA_VOICE_MOTION_PAUSED:
    return (VoicePalette) {
      .primary   = { 0.941, 0.588, 0.035 }, /* Metro Amber #F09609 */
      .secondary = { 0.824, 0.278, 0.149 }, /* Metro Orange #D24726 */
      .tertiary  = { 0.120, 0.120, 0.145 },
    };
  case HA_VOICE_MOTION_RESUME:
    return (VoicePalette) {
      .primary   = { 0.000, 0.671, 0.663 }, /* Metro Teal #00ABA9 */
      .secondary = { 0.106, 0.631, 0.886 }, /* Metro Cyan #1BA1E2 */
      .tertiary  = { 0.000, 0.639, 0.000 },
    };
  case HA_VOICE_MOTION_ERROR:
    return (VoicePalette) {
      .primary   = { 0.898, 0.078, 0.000 }, /* Metro Crimson #E51400 */
      .secondary = { 0.824, 0.278, 0.149 }, /* Metro Orange #D24726 */
      .tertiary  = { 0.160, 0.060, 0.060 },
    };
  case HA_VOICE_MOTION_IDLE:
  default:
    return (VoicePalette) {
      .primary   = { 0.106, 0.631, 0.886 }, /* Metro Cyan #1BA1E2 */
      .secondary = { 0.000, 0.471, 0.843 }, /* Metro Cobalt #0078D7 */
      .tertiary  = { 0.075, 0.165, 0.255 }, /* Deep Metro Slate Blue */
    };
  }
}

static double
read_phase_audio_level (HaVoiceMotionProfile profile, gint64 now_us, double t)
{
  static char *capture_path = NULL;
  static char *playback_path = NULL;
  static gint64 last_ts_us[8] = { 0 };
  static double smoothed[8] = { 0.0 };
  const char *path = NULL;
  int idx = CLAMP ((int) profile, 0, 7);
  double target = -1.0;

  if (profile == HA_VOICE_MOTION_LISTENING || profile == HA_VOICE_MOTION_RESUME) {
    if (g_once_init_enter (&capture_path)) {
      char *built = g_build_filename (g_get_user_runtime_dir (), "kukui-capture-level", NULL);
      g_once_init_leave (&capture_path, built);
    }
    path = capture_path;
  } else if (profile == HA_VOICE_MOTION_SPEAKING) {
    if (g_once_init_enter (&playback_path)) {
      char *built = g_build_filename (g_get_user_runtime_dir (), "kukui-playback-level", NULL);
      g_once_init_leave (&playback_path, built);
    }
    path = playback_path;
  }

  if (path != NULL) {
    double rms = ha_voice_motion_read_level (path, now_us);
    if (rms > 0.0)
      target = CLAMP ((20.0 * log10 (rms) + 56.0) / 46.0, 0.12, 1.0);
  }

  if (target < 0.0) {
    if (profile == HA_VOICE_MOTION_SPEAKING)
      target = 0.34 + 0.16 * fabs (sin (t * 2.4));
    else if (profile == HA_VOICE_MOTION_LISTENING || profile == HA_VOICE_MOTION_RESUME)
      target = 0.26 + 0.10 * sin (t * 1.9) * sin (t * 1.1 + 0.6);
    else
      target = 0.22;
  }

  if (last_ts_us[idx] > 0 && now_us > last_ts_us[idx] && (now_us - last_ts_us[idx]) < 250000) {
    double dt_s = (double) (now_us - last_ts_us[idx]) / 1000000.0;
    double alpha = 1.0 - exp (-dt_s / 0.075);
    smoothed[idx] += (target - smoothed[idx]) * alpha;
  } else {
    smoothed[idx] = target;
  }
  last_ts_us[idx] = now_us;
  return smoothed[idx];
}

static double
metro_dot_x_fraction (double u)
{
  if (u < 0.26) {
    double p = u / 0.26;
    double inv = 1.0 - p;
    return -0.04 + 0.39 * (1.0 - inv * inv * inv);
  }
  if (u < 0.74) {
    double p = (u - 0.26) / 0.48;
    return 0.35 + 0.30 * p;
  }
  {
    double p = (u - 0.74) / 0.26;
    return 0.65 + 0.39 * (p * p * p);
  }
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
ha_voice_motion_render_metro_dots_scaled (cairo_t              *cr,
                                          int                   width,
                                          int                   height,
                                          HaVoiceMotionProfile  profile,
                                          gint64                now_us,
                                          double                anim_time_s)
{
  VoicePalette pal = palette_for_profile (profile);
  double t = (isfinite (anim_time_s) && anim_time_s >= 0.0)
    ? anim_time_s
    : ((double) MAX (0, now_us) / 1000000.0);

  if (cr == NULL || width < 4 || height < 2)
    return;

  if (profile == HA_VOICE_MOTION_STT || profile == HA_VOICE_MOTION_THINKING) {
    double dot_sz = CLAMP ((double) height, 4.0, 6.0);
    double y = ((double) height - dot_sz) * 0.5;
    double period = 3.8;
    double base_u = fmod (t / period, 1.0);
    const MotionRGB *dot_rgb = &pal.secondary;

    /* Baseline Metro track ensures pixels stay non-zero across all phases */
    cairo_set_source_rgba (cr, pal.primary.red, pal.primary.green, pal.primary.blue, 0.22);
    cairo_rectangle (cr, 0.0, 0.0, (double) width, MIN (2.0, (double) height));
    cairo_fill (cr);

    for (int i = 0; i < 5; i++) {
      double u = base_u - (double) i * 0.058;
      if (u < 0.0)
        u += 1.0;
      double frac = metro_dot_x_fraction (u);
      double x = frac * (double) width - dot_sz * 0.5;
      double edge_alpha = 1.0;
      if (u < 0.06)
        edge_alpha = u / 0.06;
      else if (u > 0.94)
        edge_alpha = (1.0 - u) / 0.06;
      cairo_set_source_rgba (cr, dot_rgb->red, dot_rgb->green, dot_rgb->blue,
                             CLAMP (edge_alpha, 0.0, 1.0));
      cairo_rectangle (cr, x, y, dot_sz, dot_sz);
      cairo_fill (cr);
    }
    return;
  }

  if (profile == HA_VOICE_MOTION_LISTENING ||
      profile == HA_VOICE_MOTION_RESUME ||
      profile == HA_VOICE_MOTION_SPEAKING) {
    double level = read_phase_audio_level (profile, now_us, t);
    double bar_h = CLAMP ((double) height * 0.72, 2.0, 5.0);
    double y = ((double) height - bar_h) * 0.5;
    double span = CLAMP (0.18 + level * 0.82, 0.18, 1.0) * (double) width;
    double cx = (double) width * 0.5;

    cairo_set_source_rgba (cr, pal.primary.red, pal.primary.green, pal.primary.blue, 0.26);
    cairo_rectangle (cr, 0.0, y, (double) width, bar_h);
    cairo_fill (cr);

    cairo_set_source_rgba (cr, pal.secondary.red, pal.secondary.green, pal.secondary.blue, 0.95);
    cairo_rectangle (cr, cx - span * 0.5, y, span, bar_h);
    cairo_fill (cr);
    return;
  }

  if (profile == HA_VOICE_MOTION_PAUSED || profile == HA_VOICE_MOTION_ERROR) {
    double bar_h = CLAMP ((double) height * 0.72, 2.0, 4.0);
    cairo_set_source_rgba (cr, pal.primary.red, pal.primary.green, pal.primary.blue, 0.96);
    cairo_rectangle (cr, 0.0, 0.0, (double) width, bar_h);
    cairo_fill (cr);
    return;
  }

  /* HA_VOICE_MOTION_IDLE */
  cairo_set_source_rgba (cr, pal.primary.red, pal.primary.green, pal.primary.blue, 0.34);
  cairo_rectangle (cr, 0.0, 0.0, (double) width, MIN (2.0, (double) height));
  cairo_fill (cr);
}

static void
draw_tile_corner_accent (cairo_t *cr, double x, double y, double size, double alpha)
{
  cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, alpha);
  cairo_rectangle (cr, x, y, size, size);
  cairo_fill (cr);
}

static void
render_metro_idle (cairo_t *cr, double cx, double cy, double side, const VoicePalette *pal)
{
  double gap = floor (side * 0.042);
  double cell = floor ((side - 2.0 * gap) / 3.0);
  double grid = 3.0 * cell + 2.0 * gap;
  double ox = floor (cx - grid * 0.5);
  double oy = floor (cy - grid * 0.5);

  for (int r = 0; r < 3; r++) {
    for (int c = 0; c < 3; c++) {
      double tx = ox + (double) c * (cell + gap);
      double ty = oy + (double) r * (cell + gap);
      if (r == 1 && c == 1) {
        /* Hero center Metro Live Tile with sharp white geometric mic */
        double mcx = tx + cell * 0.5;
        double mcy = ty + cell * 0.44;
        double cap_w = MAX (8.0, floor (cell * 0.20));
        double cap_h = MAX (14.0, floor (cell * 0.34));
        double cradle_w = cap_w + 10.0;
        double base_y = mcy + cap_h * 0.5 + 10.0;

        cairo_set_source_rgba (cr, pal->primary.red, pal->primary.green, pal->primary.blue, 1.0);
        cairo_rectangle (cr, tx, ty, cell, cell);
        cairo_fill (cr);

        cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.98);
        cairo_rectangle (cr, floor (mcx - cap_w * 0.5), floor (mcy - cap_h * 0.5), cap_w, cap_h);
        cairo_fill (cr);

        cairo_set_line_width (cr, 2.5);
        cairo_set_line_cap (cr, CAIRO_LINE_CAP_SQUARE);
        cairo_set_line_join (cr, CAIRO_LINE_JOIN_MITER);
        cairo_move_to (cr, mcx - cradle_w * 0.5, mcy);
        cairo_line_to (cr, mcx - cradle_w * 0.5, mcy + cap_h * 0.5 + 4.0);
        cairo_line_to (cr, mcx + cradle_w * 0.5, mcy + cap_h * 0.5 + 4.0);
        cairo_line_to (cr, mcx + cradle_w * 0.5, mcy);
        cairo_move_to (cr, mcx, mcy + cap_h * 0.5 + 4.0);
        cairo_line_to (cr, mcx, base_y);
        cairo_move_to (cr, mcx - cradle_w * 0.36, base_y);
        cairo_line_to (cr, mcx + cradle_w * 0.36, base_y);
        cairo_stroke (cr);
      } else {
        double shade = 0.08 + 0.03 * (double) ((r * 3 + c) % 3);
        cairo_set_source_rgba (cr,
                               pal->secondary.red * 0.24 + shade * 0.4,
                               pal->secondary.green * 0.34 + shade * 0.7,
                               pal->secondary.blue * 0.42 + shade,
                               0.96);
        cairo_rectangle (cr, tx, ty, cell, cell);
        cairo_fill (cr);
        if ((r == 0 && c == 2) || (r == 2 && c == 0))
          draw_tile_corner_accent (cr, tx + 6.0, ty + cell - 10.0, 4.0, 0.32);
      }
    }
  }
}

static void
render_metro_listening (cairo_t              *cr,
                        double                cx,
                        double                cy,
                        double                side,
                        double                t,
                        double                level,
                        const VoicePalette   *pal)
{
  enum { BARS = 9 };
  double frame_span = side * 0.92;
  double bar_area_w = side * 0.84;
  double gap = 6.0;
  double bar_w = floor ((bar_area_w - gap * (BARS - 1)) / BARS);
  double total_w = BARS * bar_w + (BARS - 1) * gap;
  double start_x = floor (cx - total_w * 0.5);
  double baseline_y = floor (cy + side * 0.34);
  double max_h = side * 0.64;

  /* 2 expanding crisp square geometric Metro pulse frames */
  for (int p = 0; p < 2; p++) {
    double phase = fmod (t * 0.28 + (double) p * 0.5, 1.0);
    double s = frame_span * (0.76 + phase * 0.28 + level * 0.06);
    double alpha = (1.0 - phase) * (0.28 + level * 0.22);
    cairo_set_source_rgba (cr, pal->primary.red, pal->primary.green, pal->primary.blue, alpha);
    cairo_set_line_width (cr, 1.5);
    cairo_rectangle (cr, cx - s * 0.5, cy - s * 0.5, s, s);
    cairo_stroke (cr);
  }

  /* Crisp white/teal Metro equalizer baseline rule */
  cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.72);
  cairo_rectangle (cr, start_x, baseline_y + 4.0, total_w, 2.0);
  cairo_fill (cr);

  for (int i = 0; i < BARS; i++) {
    double norm = fabs ((double) i - 4.0) / 4.0;
    double center_weight = 1.0 - 0.52 * norm;
    double wave = 0.45 + 0.55 * sin (t * 3.2 + (double) i * 0.78);
    double h = MAX (10.0, floor ((0.18 + level * 0.82 * center_weight * (0.55 + 0.45 * wave)) * max_h));
    double bx = start_x + (double) i * (bar_w + gap);
    double by = baseline_y - h;
    const MotionRGB *rgb = (i % 2 == 0) ? &pal->primary : &pal->secondary;

    cairo_set_source_rgba (cr, rgb->red, rgb->green, rgb->blue, 0.96);
    cairo_rectangle (cr, bx, by, bar_w, h);
    cairo_fill (cr);

    /* Crisp 3px Metro white peak cap */
    cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.92);
    cairo_rectangle (cr, bx, by - 5.0, bar_w, 3.0);
    cairo_fill (cr);
  }
}

static void
render_metro_flip_tiles (cairo_t              *cr,
                         double                cx,
                         double                cy,
                         double                side,
                         double                t,
                         const VoicePalette   *pal)
{
  double gap = floor (side * 0.042);
  double cell = floor ((side - 2.0 * gap) / 3.0);
  double grid = 3.0 * cell + 2.0 * gap;
  double ox = floor (cx - grid * 0.5);
  double oy = floor (cy - grid * 0.5);
  double period = 4.8;

  for (int r = 0; r < 3; r++) {
    for (int c = 0; c < 3; c++) {
      double tx = ox + (double) c * (cell + gap);
      double ty = oy + (double) r * (cell + gap);
      double offset = (double) r * 0.13 + (double) c * 0.16;
      double cyc = fmod (t / period + offset, 1.0);
      double flip_u = (cyc < 0.36) ? (cyc / 0.36) : 0.0;
      double smooth = flip_u * flip_u * (3.0 - 2.0 * flip_u);
      double cos_a = cos (smooth * HA_PI);
      double sx = MAX (0.06, fabs (cos_a));
      double shade = 0.62 + 0.38 * fabs (cos_a);
      const MotionRGB *rgb = (cos_a >= 0.0) ? &pal->primary : &pal->secondary;
      double tcx = tx + cell * 0.5;
      double w_scaled = cell * sx;

      cairo_set_source_rgba (cr,
                             rgb->red * shade,
                             rgb->green * shade,
                             rgb->blue * shade,
                             0.98);
      cairo_rectangle (cr, tcx - w_scaled * 0.5, ty, w_scaled, cell);
      cairo_fill (cr);

      if (sx > 0.35) {
        if (cos_a >= 0.0 && ((r + c) % 2 == 0)) {
          cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.85 * sx);
          cairo_rectangle (cr, tcx - w_scaled * 0.28, ty + cell - 10.0, w_scaled * 0.56, 4.0);
          cairo_fill (cr);
        } else if (cos_a < 0.0) {
          draw_tile_corner_accent (cr, tcx - w_scaled * 0.36, ty + 6.0, 5.0 * sx, 0.90);
        }
      }
    }
  }
}

static void
render_metro_speaking (cairo_t              *cr,
                       double                cx,
                       double                cy,
                       double                side,
                       double                t,
                       double                level,
                       const VoicePalette   *pal)
{
  enum { BARS = 11 };
  double area_w = side * 0.92;
  double gap = 5.0;
  double bar_w = floor ((area_w - gap * (BARS - 1)) / BARS);
  double total_w = BARS * bar_w + (BARS - 1) * gap;
  double start_x = floor (cx - total_w * 0.5);
  double max_half = side * 0.44;

  /* Sharp central Metro horizontal horizon bar */
  cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.78);
  cairo_rectangle (cr, start_x - 4.0, cy - 1.0, total_w + 8.0, 2.0);
  cairo_fill (cr);

  for (int i = 0; i < BARS; i++) {
    double dist = fabs ((double) i - 5.0) / 5.0;
    double env = 1.0 - 0.55 * dist;
    double mod = 0.50 + 0.50 * sin (t * 4.0 + (double) i * 0.68);
    double half_h = MAX (6.0, floor ((0.18 + level * 0.82 * env * mod) * max_half));
    double bx = start_x + (double) i * (bar_w + gap);
    const MotionRGB *rgb = (dist < 0.3) ? &pal->tertiary : ((dist < 0.65) ? &pal->secondary : &pal->primary);

    cairo_set_source_rgba (cr, rgb->red, rgb->green, rgb->blue, 0.98);
    cairo_rectangle (cr, bx, cy - half_h, bar_w, half_h * 2.0);
    cairo_fill (cr);

    cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.92);
    cairo_rectangle (cr, bx, cy - half_h - 4.0, bar_w, 2.5);
    cairo_rectangle (cr, bx, cy + half_h + 1.5, bar_w, 2.5);
    cairo_fill (cr);
  }
}

static void
render_metro_status_tile (cairo_t              *cr,
                          double                cx,
                          double                cy,
                          double                side,
                          HaVoiceMotionProfile  profile,
                          double                t,
                          const VoicePalette   *pal)
{
  double tile_s = floor (side * 0.58);
  double wing_w = floor (side * 0.14);
  double gap = 8.0;
  double jitter_x = 0.0;

  if (profile == HA_VOICE_MOTION_ERROR) {
    double cyc = fmod (t, 2.4);
    if (cyc < 0.55)
      jitter_x = sin (cyc * 20.0) * 5.0 * (1.0 - cyc / 0.55);
  }

  double tx = floor (cx - tile_s * 0.5 + jitter_x);
  double ty = floor (cy - tile_s * 0.5);

  /* Side accent flank tiles */
  cairo_set_source_rgba (cr, pal->tertiary.red, pal->tertiary.green, pal->tertiary.blue, 0.92);
  cairo_rectangle (cr, tx - gap - wing_w, ty + tile_s * 0.18, wing_w, tile_s * 0.64);
  cairo_rectangle (cr, tx + tile_s + gap, ty + tile_s * 0.18, wing_w, tile_s * 0.64);
  cairo_fill (cr);

  /* Hero flat 0px status tile */
  cairo_set_source_rgba (cr, pal->primary.red, pal->primary.green, pal->primary.blue, 1.0);
  cairo_rectangle (cr, tx, ty, tile_s, tile_s);
  cairo_fill (cr);

  cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.98);
  if (profile == HA_VOICE_MOTION_PAUSED) {
    double bar_w = MAX (8.0, floor (tile_s * 0.14));
    double bar_h = floor (tile_s * 0.44);
    double sep = MAX (8.0, floor (tile_s * 0.14));
    double by = ty + (tile_s - bar_h) * 0.5;
    cairo_rectangle (cr, tx + tile_s * 0.5 - sep * 0.5 - bar_w, by, bar_w, bar_h);
    cairo_rectangle (cr, tx + tile_s * 0.5 + sep * 0.5, by, bar_w, bar_h);
    cairo_fill (cr);
  } else {
    /* HA_VOICE_MOTION_ERROR */
    double mark_w = MAX (8.0, floor (tile_s * 0.14));
    double bar_h = floor (tile_s * 0.34);
    double mx = floor (tx + tile_s * 0.5 - mark_w * 0.5);
    double my = floor (ty + tile_s * 0.24);
    cairo_rectangle (cr, mx, my, mark_w, bar_h);
    cairo_rectangle (cr, mx, my + bar_h + MAX (6.0, floor (tile_s * 0.08)), mark_w, mark_w);
    cairo_fill (cr);
  }
}

void
ha_voice_motion_render_metro_dots (cairo_t              *cr,
                                   int                   width,
                                   int                   height,
                                   HaVoiceMotionProfile  profile,
                                   gint64                now_us)
{
  ha_voice_motion_render_metro_dots_scaled (cr, width, height, profile, now_us,
                                            (double) MAX (0, now_us) / 1000000.0);
}

void
ha_voice_motion_render_scaled (cairo_t              *cr,
                               int                   width,
                               int                   height,
                               HaVoiceMotionProfile  profile,
                               gint64                now_us,
                               double                anim_time_s)
{
  double cx = (double) width * 0.5;
  double cy = (double) height * 0.5;
  double side = MIN ((double) width, (double) height) * 0.84;
  double t = (isfinite (anim_time_s) && anim_time_s >= 0.0)
    ? anim_time_s
    : ((double) MAX (0, now_us) / 1000000.0);
  VoicePalette pal = palette_for_profile (profile);
  double level;

  if (cr == NULL || width < 4 || height < 4)
    return;

  level = read_phase_audio_level (profile, now_us, t);

  switch (profile) {
  case HA_VOICE_MOTION_LISTENING:
  case HA_VOICE_MOTION_RESUME:
    render_metro_listening (cr, cx, cy, side, t, level, &pal);
    break;
  case HA_VOICE_MOTION_STT:
  case HA_VOICE_MOTION_THINKING:
    render_metro_flip_tiles (cr, cx, cy, side, t, &pal);
    break;
  case HA_VOICE_MOTION_SPEAKING:
    render_metro_speaking (cr, cx, cy, side, t, level, &pal);
    break;
  case HA_VOICE_MOTION_PAUSED:
  case HA_VOICE_MOTION_ERROR:
    render_metro_status_tile (cr, cx, cy, side, profile, t, &pal);
    break;
  case HA_VOICE_MOTION_IDLE:
  default:
    render_metro_idle (cr, cx, cy, side, &pal);
    break;
  }
}

void
ha_voice_motion_render (cairo_t              *cr,
                        int                   width,
                        int                   height,
                        HaVoiceMotionProfile  profile,
                        gint64                now_us)
{
  ha_voice_motion_render_scaled (cr, width, height, profile, now_us,
                                 (double) MAX (0, now_us) / 1000000.0);
}
