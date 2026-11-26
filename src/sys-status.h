#ifndef HA_SYS_STATUS_H
#define HA_SYS_STATUS_H

#include <glib.h>

G_BEGIN_DECLS

typedef struct {
  int battery_percent;   /* 0..100, or -1 if unknown */
  gboolean has_battery;
  gboolean charging;
  gboolean wifi_connected;
  int wifi_percent;      /* 0..100, or -1 if disconnected/unknown */
  char *wifi_iface;
} HaSysStatus;

void ha_sys_status_clear (HaSysStatus *status);
void ha_sys_status_read_from (HaSysStatus *out,
                              const char *power_supply_dir,
                              const char *net_dir,
                              const char *proc_wireless_path);
void ha_sys_status_read (HaSysStatus *out);

const char *ha_sys_status_battery_icon (const HaSysStatus *status);
const char *ha_sys_status_wifi_icon (const HaSysStatus *status);

G_END_DECLS

#endif
