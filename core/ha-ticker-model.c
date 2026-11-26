#include "ha-ticker-model.h"

#include <string.h>

static void
append_slide (HaTickerSlide    *slides,
              guint             max_slides,
              guint            *n_slides,
              const char       *title,
              const HaStatusRow *row)
{
  if (*n_slides >= max_slides)
    return;

  slides[*n_slides] = (HaTickerSlide) {
    title,
    row->status,
    row->summary,
    row->detail,
  };
  (*n_slides)++;
}

static const char *
title_for_block_id (const HaTickerModelLabels *labels,
                    const char                *block_id)
{
  if (g_strcmp0 (block_id, "docker") == 0)
    return labels->label_docker;
  if (g_strcmp0 (block_id, "homeassistant") == 0)
    return labels->label_homeassistant;
  if (g_strcmp0 (block_id, "voice") == 0)
    return labels->label_voice;
  if (g_strcmp0 (block_id, "environment") == 0)
    return labels->label_environment;
  return block_id;
}

static void
append_block_slide (HaTickerSlide              *slides,
                    guint                       max_slides,
                    guint                      *n_slides,
                    const HaStatusBlock        *block,
                    const HaTickerModelLabels  *labels)
{
  if (block == NULL)
    return;

  append_slide (slides, max_slides, n_slides, title_for_block_id (labels, block->block_id), &block->row);
}

static gboolean
append_focused_block_slide (HaTickerSlide              *slides,
                            guint                       max_slides,
                            guint                      *n_slides,
                            const HaStatusModel        *model,
                            const HaTickerModelLabels  *labels)
{
  const HaStatusBlock *block;

  if (model->focused_block_id == NULL || *model->focused_block_id == '\0')
    return FALSE;

  block = ha_status_model_find_block (model, model->focused_block_id);
  if (block == NULL)
    return FALSE;

  append_block_slide (slides, max_slides, n_slides, block, labels);
  return *n_slides > 0;
}

guint
ha_ticker_model_build_slides (const HaStatusModel       *model,
                              const HaTickerModelLabels *labels,
                              HaTickerSlide             *slides,
                              guint                      max_slides)
{
  guint n_slides = 0;

  if (max_slides == 0)
    return 0;

  if (!model->loaded) {
    slides[0] = (HaTickerSlide) {
      labels->fallback_status_service,
      model->system.status,
      model->system.summary,
      labels->fallback_agent_missing,
    };
    return 1;
  }

  if (model->voice_event_active) {
    append_slide (slides, max_slides, &n_slides, labels->label_voice_event, &model->voice_event);
    return n_slides;
  }

  if (append_focused_block_slide (slides, max_slides, &n_slides, model, labels))
    return n_slides;

  if (ha_status_model_blocks_len (model) > 0) {
    for (guint i = 0; i < ha_status_model_blocks_len (model); i++)
      append_block_slide (slides, max_slides, &n_slides, ha_status_model_block_at (model, i), labels);
    return n_slides;
  }

  append_slide (slides, max_slides, &n_slides, labels->label_docker, &model->docker);
  append_slide (slides, max_slides, &n_slides, labels->label_homeassistant, &model->homeassistant);
  append_slide (slides, max_slides, &n_slides, labels->label_voice, &model->voice);
  append_slide (slides, max_slides, &n_slides, labels->label_environment, &model->environment);
  return n_slides;
}

static gboolean
slide_has_status (const HaTickerSlide *slides,
                  guint                n_slides,
                  const char          *status)
{
  for (guint i = 0; i < n_slides; i++) {
    if (g_strcmp0 (slides[i].status, status) == 0)
      return TRUE;
  }

  return FALSE;
}

guint
ha_ticker_model_select_slide (const HaTickerSlide *slides,
                              guint                n_slides,
                              guint                index)
{
  const char *priority = NULL;
  guint matches = 0;
  guint match_index;

  if (n_slides == 0)
    return 0;

  if (slide_has_status (slides, n_slides, "error"))
    priority = "error";
  else if (slide_has_status (slides, n_slides, "warning"))
    priority = "warning";

  if (priority == NULL)
    return index % n_slides;

  for (guint i = 0; i < n_slides; i++) {
    if (g_strcmp0 (slides[i].status, priority) == 0)
      matches++;
  }

  match_index = index % matches;
  for (guint i = 0; i < n_slides; i++) {
    if (g_strcmp0 (slides[i].status, priority) != 0)
      continue;
    if (match_index == 0)
      return i;
    match_index--;
  }

  for (guint i = 0; i < n_slides; i++) {
    if (g_strcmp0 (slides[i].status, priority) == 0)
      return i;
  }

  return 0;
}
