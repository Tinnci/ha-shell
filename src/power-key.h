#ifndef HA_POWER_KEY_H
#define HA_POWER_KEY_H

#include <glib.h>

G_BEGIN_DECLS

typedef enum {
  HA_POWER_KEY_EVENT_SINGLE = 0,
  HA_POWER_KEY_EVENT_DOUBLE = 1
} HaPowerKeyEvent;

typedef void (*HaPowerKeyCallback) (HaPowerKeyEvent event, gpointer user_data);

typedef struct _HaPowerKey HaPowerKey;

HaPowerKey *ha_power_key_new (guint double_press_ms,
                              HaPowerKeyCallback callback,
                              gpointer user_data);
void ha_power_key_free (HaPowerKey *pk);

gboolean ha_power_key_start_evdev (HaPowerKey *pk);
gboolean ha_power_key_start_evdev_dir (HaPowerKey *pk, const char *input_dir);

void ha_power_key_feed_press (HaPowerKey *pk);

G_END_DECLS

#endif
