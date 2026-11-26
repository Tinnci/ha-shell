#include "ha-voice-activity.h"

HaVoiceMotionProfile
ha_voice_activity_motion_profile_for_model (const HaStatusModel *model)
{
  if (model == NULL || !model->loaded || !model->voice_event_active)
    return HA_VOICE_MOTION_IDLE;

  if (model->voice_motion.specified &&
      model->voice_motion.profile != NULL &&
      *model->voice_motion.profile != '\0')
    return ha_voice_motion_profile_from_name (model->voice_motion.profile);

  return ha_voice_motion_profile_for_state (model->voice_event_phase, model->voice_event.status, TRUE);
}

const char *
ha_voice_activity_motion_profile_name_for_model (const HaStatusModel *model)
{
  return ha_voice_motion_profile_name (ha_voice_activity_motion_profile_for_model (model));
}
