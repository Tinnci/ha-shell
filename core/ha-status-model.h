#pragma once

#include <glib.h>

typedef struct {
  const char *status_service;
  const char *service_disconnected;
  const char *agent_missing;
  const char *wait_docker;
  const char *ha_wait;
  const char *rest_not_connected;
  const char *wait_voice;
  const char *voice_detail;
  const char *wait_environment;
  const char *environment_detail;
  const char *not_updated;
  const char *unavailable;
  const char *unknown;
} HaStatusFallbacks;

typedef struct {
  char *status;
  char *summary;
  char *detail;
} HaStatusRow;

typedef struct {
  char *action_id;
  char *label;
  char *endpoint;
  char *icon_name;
} HaStatusAction;

typedef struct {
  char *block_id;
  HaStatusRow row;
  gint priority;
} HaStatusBlock;

typedef struct {
  gboolean specified;
  char *profile;
  char *css_class;
  gboolean animated;
} HaStatusVoiceMotion;

typedef struct {
  gboolean loaded;
  HaStatusRow system;
  HaStatusRow docker;
  HaStatusRow homeassistant;
  HaStatusRow voice;
  HaStatusRow voice_audio;
  HaStatusRow environment;
  HaStatusRow voice_event;
  char *voice_event_phase;
  char *voice_event_source;
  char *voice_event_transcript;
  char *voice_event_response;
  char *voice_event_corr_id;
  gboolean voice_event_is_final;
  gboolean voice_event_active;
  gint64 voice_event_expires_ms;
  HaStatusVoiceMotion voice_motion;
  char *focused_block_id;
  char *ambient_palette;
  char *ambient_period;
  GPtrArray *actions;
  GPtrArray *blocks;
  char *updated;
} HaStatusModel;

HaStatusModel *ha_status_model_new_from_file (const char              *path,
                                              const HaStatusFallbacks *fallbacks);

gboolean ha_status_model_apply_voice_activity_json (HaStatusModel *model,
                                                    const char    *json_str,
                                                    gint64         current_ms);

HaStatusModel *ha_status_model_new_from_file_at_time (const char              *path,
                                                      const HaStatusFallbacks *fallbacks,
                                                      gint64                   current_ms);

HaStatusModel *ha_status_model_new_from_paths_at_time (const char              *model_path,
                                                       const char              *status_path,
                                                       const HaStatusFallbacks *fallbacks,
                                                       gint64                   current_ms);

HaStatusModel *ha_status_model_new_from_paths (const char              *model_path,
                                               const char              *status_path,
                                               const HaStatusFallbacks *fallbacks);

const HaStatusAction *ha_status_model_find_action (const HaStatusModel *model,
                                                   const char          *action_id);

const HaStatusBlock *ha_status_model_find_block (const HaStatusModel *model,
                                                 const char          *block_id);

const HaStatusBlock *ha_status_model_block_at (const HaStatusModel *model,
                                               guint                index);

guint ha_status_model_blocks_len (const HaStatusModel *model);

void ha_status_model_free (HaStatusModel *model);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (HaStatusModel, ha_status_model_free)
