#pragma once

#include "ha-status-model.h"

#include <glib.h>

typedef struct {
  const char *fallback_agent_missing;
  const char *fallback_status_service;
  const char *label_docker;
  const char *label_environment;
  const char *label_homeassistant;
  const char *label_voice_event;
  const char *label_voice;
} HaTickerModelLabels;

typedef struct {
  const char *title;
  const char *status;
  const char *summary;
  const char *detail;
} HaTickerSlide;

#define HA_TICKER_MODEL_MAX_SLIDES 4

guint ha_ticker_model_build_slides (const HaStatusModel        *model,
                                    const HaTickerModelLabels  *labels,
                                    HaTickerSlide              *slides,
                                    guint                       max_slides);

guint ha_ticker_model_select_slide (const HaTickerSlide *slides,
                                    guint                n_slides,
                                    guint                index);
