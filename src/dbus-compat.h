#pragma once

#include <gio/gio.h>

typedef void (*HaDbusScreenSaverCallback) (gboolean active, gpointer user_data);
typedef void (*HaDbusBrightnessCallback) (int brightness, gpointer user_data);

typedef struct _HaDbusCompat HaDbusCompat;

HaDbusCompat *ha_dbus_compat_new (void);
void ha_dbus_compat_free (HaDbusCompat *compat);

void ha_dbus_compat_start (HaDbusCompat *compat);

gboolean ha_dbus_compat_get_screensaver_active (const HaDbusCompat *compat);
gboolean ha_dbus_compat_set_screensaver_active (HaDbusCompat *compat, gboolean active);
void ha_dbus_compat_lock (HaDbusCompat *compat);

int ha_dbus_compat_brightness_pct_to_raw (int brightness_pct, int max_raw);
int ha_dbus_compat_brightness_raw_to_pct (int raw, int max_raw);

int ha_dbus_compat_get_brightness (const HaDbusCompat *compat);
gboolean ha_dbus_compat_set_brightness (HaDbusCompat *compat, int brightness);
gboolean ha_dbus_compat_ramp_brightness (HaDbusCompat *compat, int target_brightness, int duration_ms);

void ha_dbus_compat_set_screensaver_callback (HaDbusCompat              *compat,
                                              HaDbusScreenSaverCallback  callback,
                                              gpointer                   user_data);

void ha_dbus_compat_set_brightness_callback (HaDbusCompat             *compat,
                                             HaDbusBrightnessCallback  callback,
                                             gpointer                  user_data);

const char *ha_dbus_compat_screensaver_xml (void);
const char *ha_dbus_compat_power_xml (void);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (HaDbusCompat, ha_dbus_compat_free)
