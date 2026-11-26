#include "ha-voice-motion.h"

#include <math.h>

#define HA_PI 3.14159265358979323846

typedef struct {
  double red;
  double green;
  double blue;
  double alpha;
} MotionColor;

static double
phase_ms (gint64 now_ms,
          gint64 duration_ms)
{
  if (duration_ms <= 0)
    return 0.0;
  return (double) (now_ms % duration_ms) / (double) duration_ms;
}

static double
triangle_wave (double phase)
{
  while (phase < 0.0)
    phase += 1.0;
  while (phase >= 1.0)
    phase -= 1.0;
  return phase < 0.5 ? phase * 2.0 : (1.0 - phase) * 2.0;
}

static void
set_source_color (cairo_t           *cr,
                  const MotionColor *color)
{
  cairo_set_source_rgba (cr, color->red, color->green, color->blue, color->alpha);
}

static void
rounded_rect (cairo_t *cr,
              double   x,
              double   y,
              double   width,
              double   height,
              double   radius)
{
  double right = x + width;
  double bottom = y + height;

  if (width <= 0 || height <= 0)
    return;

  radius = MIN (radius, MIN (width, height) / 2.0);
  cairo_new_sub_path (cr);
  cairo_arc (cr, right - radius, y + radius, radius, -HA_PI / 2.0, 0);
  cairo_arc (cr, right - radius, bottom - radius, radius, 0, HA_PI / 2.0);
  cairo_arc (cr, x + radius, bottom - radius, radius, HA_PI / 2.0, HA_PI);
  cairo_arc (cr, x + radius, y + radius, radius, HA_PI, HA_PI * 1.5);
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
  if (g_strcmp0 (phase, "thinking") == 0)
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
  double cx = width / 2.0, cy = height / 2.0;
  double radius = MIN (160.0, MIN (width * 0.28, height * 0.32));
  double phase = phase_ms (now_us / 1000, 2200);
  double pulse = triangle_wave (phase);
  MotionColor color = {0.28, 0.85, 0.85, 1.0};
  gboolean measured_phase = profile == HA_VOICE_MOTION_LISTENING || profile == HA_VOICE_MOTION_SPEAKING;

  if (cr == NULL || width < 1 || height < 1)
    return;

  if (profile == HA_VOICE_MOTION_THINKING || profile == HA_VOICE_MOTION_STT)
    color = (MotionColor) {0.62, 0.56, 1.0, 1.0};
  else if (profile == HA_VOICE_MOTION_ERROR || profile == HA_VOICE_MOTION_PAUSED)
    color = (MotionColor) {1.0, 0.64, 0.38, 1.0};
  else if (profile == HA_VOICE_MOTION_SPEAKING)
    color = (MotionColor) {0.40, 0.85, 0.62, 1.0};

  cairo_pattern_t *glow = cairo_pattern_create_radial (cx, cy, 0, cx, cy, radius * 1.75);
  cairo_pattern_add_color_stop_rgba (glow, 0.0, color.red, color.green, color.blue, 0.14 + pulse * 0.06);
  cairo_pattern_add_color_stop_rgba (glow, 1.0, color.red, color.green, color.blue, 0.0);
  cairo_set_source (cr, glow);
  cairo_arc (cr, cx, cy, radius * 1.75, 0, HA_PI * 2);
  cairo_fill (cr);
  cairo_pattern_destroy (glow);

  for (guint ring = 0; ring < 3; ring++) {
    cairo_arc (cr, cx, cy, radius * (0.86 + ring * 0.19 + pulse * 0.04), 0, HA_PI * 2);
    cairo_set_source_rgba (cr, color.red, color.green, color.blue, 0.36 / (ring + 1));
    cairo_set_line_width (cr, ring == 0 ? 2.0 : 1.0);
    cairo_stroke (cr);
  }

  if (measured_phase) {
    const char *filename = profile == HA_VOICE_MOTION_LISTENING ? "kukui-capture-level" : "kukui-playback-level";
    g_autofree char *path = g_build_filename (g_get_user_runtime_dir (), filename, NULL);
    double rms = ha_voice_motion_read_level (path, now_us);
    double level = rms > 0 ? CLAMP ((20 * log10 (rms) + 58) / 48, 0.0, 1.0) : 0.0;
    double stride = MIN (12.0, radius * 1.6 / 21);
    for (int i = 0; i < 21; i++) {
      double envelope = sin (HA_PI * (i + 1) / 22.0);
      double bar_height = 4 + radius * 1.2 * level * envelope * envelope;
      rounded_rect (cr, cx + (i - 10) * stride - 2.5, cy - bar_height / 2, 5, bar_height, 2.5);
      set_source_color (cr, &color);
      cairo_fill (cr);
    }
  } else if (profile == HA_VOICE_MOTION_THINKING || profile == HA_VOICE_MOTION_STT) {
    for (guint dot = 0; dot < 3; dot++) {
      double angle = (phase + dot / 3.0) * HA_PI * 2;
      cairo_arc (cr, cx + cos (angle) * radius * 0.42, cy + sin (angle) * radius * 0.42, 7, 0, HA_PI * 2);
      set_source_color (cr, &color);
      cairo_fill (cr);
    }
  } else if (profile == HA_VOICE_MOTION_IDLE || profile == HA_VOICE_MOTION_RESUME) {
    cairo_arc (cr, cx, cy, 8, 0, HA_PI * 2);
    set_source_color (cr, &color);
    cairo_fill (cr);
  } else {
    cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width (cr, 6);
    cairo_move_to (cr, cx, cy - 20);
    cairo_line_to (cr, cx, cy + 8);
    set_source_color (cr, &color);
    cairo_stroke (cr);
    cairo_arc (cr, cx, cy + 24, 3, 0, HA_PI * 2);
    cairo_fill (cr);
  }
}
