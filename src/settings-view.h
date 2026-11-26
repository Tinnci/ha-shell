#pragma once

#include "dbus-compat.h"
#include "ha-status-model.h"
#include "wallpaper.h"

#include <adwaita.h>

typedef struct _HaSettingsView HaSettingsView;

typedef void (*HaSettingsActionFunc) (gpointer user_data);

HaSettingsView *ha_settings_view_new (HaWallpaper          *wallpaper,
                                      HaDbusCompat         *dbus_compat,
                                      HaSettingsActionFunc  on_close,
                                      HaSettingsActionFunc  on_preview_standby,
                                      HaSettingsActionFunc  on_open_voice,
                                      HaSettingsActionFunc  on_open_apps,
                                      gpointer              user_data);

void ha_settings_view_free (HaSettingsView *settings);

GtkWidget *ha_settings_view_get_widget (HaSettingsView *settings);
void ha_settings_view_select_page (HaSettingsView *settings, const char *page_name);
void ha_settings_view_sync_brightness (HaSettingsView *settings, int brightness);
void ha_settings_view_update_status (HaSettingsView *settings, const HaStatusModel *model);
