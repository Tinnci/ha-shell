#pragma once

#include "ha-spring.h"

#include <gio/gio.h>

typedef enum {
  HA_PRESENCE_ZONE_UNKNOWN = 0,
  HA_PRESENCE_ZONE_EMPTY,
  HA_PRESENCE_ZONE_FAR,
  HA_PRESENCE_ZONE_NEAR,
} HaPresenceZone;

typedef struct {
  gboolean valid;
  gboolean presence;
  HaPresenceZone zone;
  double person_prob;
  double motion_mad;
  double als_lux;
  double updated_ts;
} HaPresenceSnapshot;

typedef struct {
  double bg_opacity;
  double content_opacity;
  double content_scale;
  double content_offset_y;
  double halo_alpha;
} HaPresenceVeilFrame;

typedef struct {
  HaSpringState veil;
  HaSpringState lift;
  gboolean entering;
  gboolean reduced_motion;
  gboolean ack_active;
  double ack_elapsed_s;
} HaPresenceVeilState;

#define HA_VEIL_PERF_HISTORY 180

typedef struct {
  double intervals_ms[HA_VEIL_PERF_HISTORY];
  double paints_ms[HA_VEIL_PERF_HISTORY];
  int count;
  int head;
  guint64 total_frames;
  guint64 jank_frames;
  double last_duration_ms;
} HaVeilPerfRing;

typedef struct _HaPresenceSource HaPresenceSource;
typedef void (*HaPresenceChangedFunc) (const HaPresenceSnapshot *snapshot, gpointer user_data);

void ha_presence_veil_init (HaPresenceVeilState *s,
                            double               initial_veil,
                            gboolean             reduced_motion);
void ha_presence_veil_set_reduced_motion (HaPresenceVeilState *s,
                                          gboolean             reduced_motion);
void ha_presence_veil_start_enter (HaPresenceVeilState *s);
void ha_presence_veil_start_exit (HaPresenceVeilState *s);
void ha_presence_veil_snap (HaPresenceVeilState *s, double v);
void ha_presence_veil_set_zone (HaPresenceVeilState *s,
                                HaPresenceZone       zone,
                                gboolean             trigger_ack_pulse);
gboolean ha_presence_veil_step (HaPresenceVeilState *s, double dt_sec);
gboolean ha_presence_veil_is_active (const HaPresenceVeilState *s);
HaPresenceVeilFrame ha_presence_veil_eval (const HaPresenceVeilState *s);

const char *ha_presence_zone_to_string (HaPresenceZone zone);
HaPresenceZone ha_presence_zone_from_string (const char *str);
gboolean ha_presence_parse_json_str (const char *json_str, HaPresenceSnapshot *out);
gboolean ha_presence_load_file (const char *path, HaPresenceSnapshot *out);
char *ha_presence_default_path (void);

HaPresenceSource *ha_presence_source_new (HaPresenceChangedFunc callback,
                                          gpointer              user_data);
HaPresenceSource *ha_presence_source_new_for_path (const char            *path,
                                                   HaPresenceChangedFunc  callback,
                                                   gpointer               user_data);
void ha_presence_source_free (HaPresenceSource *source);
const HaPresenceSnapshot *ha_presence_source_get_snapshot (const HaPresenceSource *source);

void ha_veil_perf_ring_reset (HaVeilPerfRing *r);
void ha_veil_perf_ring_record (HaVeilPerfRing *r,
                               double          interval_ms,
                               double          paint_ms,
                               double          duration_ms);
void ha_veil_perf_ring_stats (const HaVeilPerfRing *r,
                              double               *fps_out,
                              double               *p50_out,
                              double               *p95_out,
                              double               *p99_out,
                              double               *max_out,
                              double               *paint_avg_out,
                              guint64              *total_out,
                              guint64              *jank_out);
gboolean ha_veil_perf_ring_write_json (const HaVeilPerfRing *r,
                                       const char           *renderer_name,
                                       const char           *path_override);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (HaPresenceSource, ha_presence_source_free)
