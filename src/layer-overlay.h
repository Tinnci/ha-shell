#pragma once

#include "dbus-compat.h"
#include "ha-voice-motion.h"

#include <gtk/gtk.h>

typedef enum {
  HA_OVERLAY_MODE_NONE = 0,
  HA_OVERLAY_MODE_CONTROLS,
  HA_OVERLAY_MODE_VOICE,
  HA_OVERLAY_MODE_APPS,
} HaOverlayMode;

typedef struct _HaLayerOverlay HaLayerOverlay;

HaLayerOverlay *ha_layer_overlay_new (GtkApplication *app,
                                      gboolean        windowed,
                                      HaDbusCompat   *dbus_compat);

void ha_layer_overlay_free (HaLayerOverlay *overlay);

void ha_layer_overlay_show_mode (HaLayerOverlay *overlay, HaOverlayMode mode);
void ha_layer_overlay_hide (HaLayerOverlay *overlay);
HaOverlayMode ha_layer_overlay_get_mode (const HaLayerOverlay *overlay);

void ha_layer_overlay_update_voice (HaLayerOverlay       *overlay,
                                    HaVoiceMotionProfile  profile,
                                    const char           *summary,
                                    const char           *detail,
                                    gboolean              active);

void ha_layer_overlay_sync_brightness (HaLayerOverlay *overlay, int brightness);

GtkWidget *ha_layer_overlay_get_sheet_widget (HaLayerOverlay *overlay);
