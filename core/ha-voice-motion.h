#pragma once

#include <cairo.h>
#include <glib.h>

typedef enum {
  HA_VOICE_MOTION_IDLE,
  HA_VOICE_MOTION_LISTENING,
  HA_VOICE_MOTION_STT,
  HA_VOICE_MOTION_THINKING,
  HA_VOICE_MOTION_SPEAKING,
  HA_VOICE_MOTION_PAUSED,
  HA_VOICE_MOTION_RESUME,
  HA_VOICE_MOTION_ERROR,
} HaVoiceMotionProfile;

#define HA_VOICE_MOTION_SURFACE_HEIGHT 240
#define HA_VOICE_MOTION_REDRAW_MS 40

HaVoiceMotionProfile ha_voice_motion_profile_for_state (const char *phase,
                                                        const char *status,
                                                        gboolean    active);

HaVoiceMotionProfile ha_voice_motion_profile_from_name (const char *profile_name);

const char *ha_voice_motion_profile_name (HaVoiceMotionProfile profile);

const char *ha_voice_motion_profile_class (HaVoiceMotionProfile profile);

const char *ha_voice_motion_css_class_for_state (const char *phase,
                                                 const char *status,
                                                 gboolean    active);

gboolean ha_voice_motion_profile_animates (HaVoiceMotionProfile profile);

double ha_voice_motion_read_level (const char *path, gint64 now_us);

void ha_voice_motion_render (cairo_t              *cr,
                             int                   width,
                             int                   height,
                             HaVoiceMotionProfile  profile,
                             gint64                now_us);

void ha_voice_motion_render_scaled (cairo_t              *cr,
                                    int                   width,
                                    int                   height,
                                    HaVoiceMotionProfile  profile,
                                    gint64                now_us,
                                    double                anim_time_s);

void ha_voice_motion_render_metro_dots (cairo_t              *cr,
                                        int                   width,
                                        int                   height,
                                        HaVoiceMotionProfile  profile,
                                        gint64                now_us);

void ha_voice_motion_render_metro_dots_scaled (cairo_t              *cr,
                                               int                   width,
                                               int                   height,
                                               HaVoiceMotionProfile  profile,
                                               gint64                now_us,
                                               double                anim_time_s);
