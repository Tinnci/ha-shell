#pragma once

#include "dbus-compat.h"
#include "ha-presence-motion.h"
#include "ha-status-model.h"
#include "ha-voice-motion.h"
#include "sys-status.h"
#include "toplevel-manager.h"
#include "wallpaper.h"

#include <gtk/gtk.h>
#include <json-glib/json-glib.h>

typedef enum {
  HA_OVERLAY_MODE_NONE = 0,
  HA_OVERLAY_MODE_CONTROLS,
  HA_OVERLAY_MODE_VOICE,
  HA_OVERLAY_MODE_APPS,
  HA_OVERLAY_MODE_STANDBY,
  HA_OVERLAY_MODE_SETTINGS,
  HA_OVERLAY_MODE_DEVICE,
  HA_OVERLAY_MODE_LAYOUT_PICKER,
  HA_OVERLAY_MODE_DRAWER,
  HA_OVERLAY_MODE_UI_CARD,
} HaOverlayMode;

typedef struct _HaLayerOverlay HaLayerOverlay;
typedef void (*HaOverlayActionCallback) (gpointer user_data);

HaLayerOverlay *ha_layer_overlay_new (GtkApplication *app,
                                      gboolean        windowed,
                                      HaDbusCompat   *dbus_compat,
                                      HaWallpaper    *wallpaper);

void ha_layer_overlay_free (HaLayerOverlay *overlay);

void ha_layer_overlay_set_refresh_callback (HaLayerOverlay         *overlay,
                                            HaOverlayActionCallback callback,
                                            gpointer                user_data);
void ha_layer_overlay_set_toplevel_manager (HaLayerOverlay    *overlay,
                                            HaToplevelManager *toplevels);
void ha_layer_overlay_refresh_recents (HaLayerOverlay *overlay);

void ha_layer_overlay_show_mode (HaLayerOverlay *overlay, HaOverlayMode mode);
void ha_layer_overlay_show_drawer (HaLayerOverlay *overlay, const char *tab_name);
const char *ha_layer_overlay_get_drawer_tab (const HaLayerOverlay *overlay);
void ha_layer_overlay_show_settings_page (HaLayerOverlay *overlay, const char *page_name);
void ha_layer_overlay_show_device_card (HaLayerOverlay *overlay, JsonObject *card);
void ha_layer_overlay_refresh_device_card (HaLayerOverlay *overlay, JsonObject *card);
void ha_layer_overlay_show_ui_card (HaLayerOverlay *overlay, const char *card_json);
void ha_layer_overlay_dismiss_ui_card (HaLayerOverlay *overlay);
void ha_layer_overlay_update_dashboard (HaLayerOverlay *overlay, JsonObject *root);
const char *ha_layer_overlay_get_active_device_id (const HaLayerOverlay *overlay);
void ha_layer_overlay_hide (HaLayerOverlay *overlay);
HaOverlayMode ha_layer_overlay_get_mode (const HaLayerOverlay *overlay);

void ha_layer_overlay_update_clock (HaLayerOverlay *overlay,
                                    const char     *time_text,
                                    const char     *date_text);

void ha_layer_overlay_update_sys (HaLayerOverlay     *overlay,
                                  const HaSysStatus *sys);

void ha_layer_overlay_update_standby_info (HaLayerOverlay *overlay,
                                           const char     *weather_summary,
                                           const char     *room_summary,
                                           gboolean        ha_live);
void ha_layer_overlay_set_standby_bedside (HaLayerOverlay *overlay, gboolean bedside);
gboolean ha_layer_overlay_get_standby_bedside (const HaLayerOverlay *overlay);

void ha_layer_overlay_show_standby_animated (HaLayerOverlay *overlay);
void ha_layer_overlay_dismiss_standby_animated (HaLayerOverlay *overlay);
void ha_layer_overlay_dismiss_voice_animated (HaLayerOverlay *overlay);
void ha_layer_overlay_set_presence_zone (HaLayerOverlay *overlay, HaPresenceZone zone);
void ha_layer_overlay_set_reduced_motion (HaLayerOverlay *overlay, gboolean reduced_motion);
void ha_layer_overlay_set_animation_speed (HaLayerOverlay *overlay, double speed);
void ha_layer_overlay_set_motion_callback (HaLayerOverlay *overlay,
                                           void          (*callback) (gboolean active, gpointer user_data),
                                           gpointer        user_data);

void ha_layer_overlay_update_voice (HaLayerOverlay       *overlay,
                                    HaVoiceMotionProfile  profile,
                                    const char           *summary,
                                    const char           *detail,
                                    gboolean              active);

void ha_layer_overlay_set_voice_transcript_state (HaLayerOverlay *overlay,
                                                  gboolean        has_transcript,
                                                  gboolean        is_final);

void ha_layer_overlay_set_voice_turn_content (HaLayerOverlay *overlay,
                                              const char     *user_query,
                                              const char     *assistant_response,
                                              const char     *phase,
                                              gboolean        has_transcript,
                                              gboolean        is_final,
                                              gboolean        active,
                                              gint64          expires_ms);

void ha_layer_overlay_update_status (HaLayerOverlay *overlay, const HaStatusModel *model);
void ha_layer_overlay_sync_brightness (HaLayerOverlay *overlay, int brightness);
void ha_layer_overlay_set_perf_callback (HaLayerOverlay *overlay,
                                         void          (*callback) (gboolean enabled, gpointer user_data),
                                         gpointer        user_data);
void ha_layer_overlay_sync_perf_hud (HaLayerOverlay *overlay, gboolean enabled);

GtkWidget *ha_layer_overlay_get_sheet_widget (HaLayerOverlay *overlay);
