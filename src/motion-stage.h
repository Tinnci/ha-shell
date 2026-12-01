#pragma once

#include "ha-spring.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define HA_TYPE_MOTION_STAGE (ha_motion_stage_get_type ())
G_DECLARE_FINAL_TYPE (HaMotionStage, ha_motion_stage, HA, MOTION_STAGE, GtkWidget)

typedef void (*HaMotionSettleCallback) (gboolean committed, int dir, gpointer user_data);
typedef void (*HaMotionProgressCallback) (double offset_x, double width, int dir, gpointer user_data);
typedef void (*HaMotionActiveCallback) (gboolean active, gpointer user_data);

GtkWidget *ha_motion_stage_new (void);

void ha_motion_stage_set_callbacks (HaMotionStage            *stage,
                                    HaMotionProgressCallback  on_progress,
                                    HaMotionSettleCallback    on_settled,
                                    gpointer                  user_data);
void ha_motion_stage_set_motion_callback (HaMotionStage          *stage,
                                          HaMotionActiveCallback  on_motion_active,
                                          gpointer                user_data);

void ha_motion_stage_set_current (HaMotionStage *stage, GtkWidget *child);
GtkWidget *ha_motion_stage_get_current (HaMotionStage *stage);
GtkWidget *ha_motion_stage_get_neighbor (HaMotionStage *stage);

void ha_motion_stage_set_neighbor (HaMotionStage *stage, GtkWidget *child, int dir);
void ha_motion_stage_clear_neighbor (HaMotionStage *stage);
void ha_motion_stage_promote_neighbor (HaMotionStage *stage);

double ha_motion_stage_begin_drag (HaMotionStage *stage);
void ha_motion_stage_update_drag (HaMotionStage *stage, double offset_x);
void ha_motion_stage_release_drag (HaMotionStage *stage, double velocity_x);
void ha_motion_stage_animate_to_neighbor (HaMotionStage *stage, GtkWidget *child, int dir);

gboolean ha_motion_stage_is_animating (const HaMotionStage *stage);
int ha_motion_stage_get_neighbor_dir (const HaMotionStage *stage);

void ha_motion_stage_invalidate_child (HaMotionStage *stage, GtkWidget *child);
void ha_motion_stage_invalidate_all (HaMotionStage *stage);

void ha_motion_stage_set_edit_mode (HaMotionStage *stage, gboolean edit_mode);
gboolean ha_motion_stage_get_edit_mode (const HaMotionStage *stage);
void ha_motion_stage_set_holding (HaMotionStage *stage, gboolean holding);
void ha_motion_stage_set_animation_speed (HaMotionStage *stage, double speed);

G_END_DECLS
