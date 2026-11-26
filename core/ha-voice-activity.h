#pragma once

#include "ha-status-model.h"
#include "ha-voice-motion.h"

HaVoiceMotionProfile ha_voice_activity_motion_profile_for_model (const HaStatusModel *model);

const char *ha_voice_activity_motion_profile_name_for_model (const HaStatusModel *model);
