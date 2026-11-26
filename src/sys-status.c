#include "sys-status.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static char *
read_trimmed_file (const char *dir, const char *subdir, const char *file)
{
  g_autofree char *path = g_build_filename (dir, subdir, file, NULL);
  g_autofree char *raw = NULL;
  if (!g_file_get_contents (path, &raw, NULL, NULL) || raw == NULL)
    return NULL;
  return g_strstrip (g_strdup (raw));
}

static gboolean
parse_int_file (const char *dir, const char *subdir, const char *file, int *out)
{
  g_autofree char *txt = read_trimmed_file (dir, subdir, file);
  char *end = NULL;
  long val;

  if (txt == NULL || txt[0] == '\0')
    return FALSE;
  val = strtol (txt, &end, 10);
  if (end == txt || *end != '\0')
    return FALSE;
  *out = (int) val;
  return TRUE;
}

static void
read_power_supply (HaSysStatus *out, const char *power_supply_dir)
{
  g_autoptr (GDir) dir = NULL;
  const char *name;
  gboolean have_batt = FALSE;
  gboolean batt_is_sbs = FALSE;
  gboolean external_online = FALSE;
  gboolean explicit_discharging = FALSE;
  gboolean explicit_charging = FALSE;
  int best_capacity = -1;

  if (power_supply_dir == NULL)
    return;

  dir = g_dir_open (power_supply_dir, 0, NULL);
  if (dir == NULL)
    return;

  while ((name = g_dir_read_name (dir)) != NULL) {
    g_autofree char *type = NULL;

    /* Skip phantom HID stylus / peripheral batteries */
    if (g_str_has_prefix (name, "hid-"))
      continue;

    type = read_trimmed_file (power_supply_dir, name, "type");
    if (type == NULL)
      continue;

    if (g_ascii_strcasecmp (type, "Battery") == 0) {
      int cap = -1;
      gboolean is_sbs = g_str_has_prefix (name, "sbs-");
      if (!parse_int_file (power_supply_dir, name, "capacity", &cap))
        continue;
      cap = CLAMP (cap, 0, 100);

      if (!have_batt || (is_sbs && !batt_is_sbs)) {
        g_autofree char *st = read_trimmed_file (power_supply_dir, name, "status");
        have_batt = TRUE;
        batt_is_sbs = is_sbs;
        best_capacity = cap;
        explicit_charging = (st != NULL && g_ascii_strcasecmp (st, "Charging") == 0);
        explicit_discharging = (st != NULL && g_ascii_strcasecmp (st, "Discharging") == 0);
      }
    } else if (g_ascii_strcasecmp (type, "Mains") == 0 ||
               g_ascii_strncasecmp (type, "USB", 3) == 0) {
      int online = 0;
      if (parse_int_file (power_supply_dir, name, "online", &online) && online > 0)
        external_online = TRUE;
    }
  }

  out->has_battery = have_batt;
  out->battery_percent = best_capacity;
  out->charging = have_batt && (explicit_charging || (external_online && !explicit_discharging));
}

static char *
find_wifi_iface (const char *net_dir)
{
  g_autofree char *wlan0_wireless = NULL;
  g_autoptr (GDir) dir = NULL;
  const char *name;

  if (net_dir == NULL)
    return NULL;

  wlan0_wireless = g_build_filename (net_dir, "wlan0", "wireless", NULL);
  if (g_file_test (wlan0_wireless, G_FILE_TEST_IS_DIR))
    return g_strdup ("wlan0");

  dir = g_dir_open (net_dir, 0, NULL);
  if (dir == NULL)
    return NULL;

  while ((name = g_dir_read_name (dir)) != NULL) {
    g_autofree char *wdir = g_build_filename (net_dir, name, "wireless", NULL);
    if (g_file_test (wdir, G_FILE_TEST_IS_DIR))
      return g_strdup (name);
  }
  return NULL;
}

static int
parse_wireless_link_pct (const char *proc_wireless_path, const char *iface)
{
  g_autofree char *contents = NULL;
  g_auto (GStrv) lines = NULL;

  if (proc_wireless_path == NULL || iface == NULL)
    return -1;

  if (!g_file_get_contents (proc_wireless_path, &contents, NULL, NULL) || contents == NULL)
    return -1;

  lines = g_strsplit (contents, "\n", -1);
  for (guint i = 2; lines != NULL && lines[i] != NULL; i++) {
    const char *colon = strchr (lines[i], ':');
    g_autofree char *name = NULL;
    const char *rest;
    g_auto (GStrv) cols = NULL;
    guint n_cols = 0;
    double link_val;

    if (colon == NULL)
      continue;
    name = g_strstrip (g_strndup (lines[i], (gsize) (colon - lines[i])));
    if (g_strcmp0 (name, iface) != 0)
      continue;

    rest = g_strchug ((char *) (colon + 1));
    cols = g_strsplit_set (rest, " \t", -1);
    /* cols skipping empty tokens: [0]=status, [1]=link */
    {
      const char *link_tok = NULL;
      for (guint c = 0; cols != NULL && cols[c] != NULL; c++) {
        if (cols[c][0] == '\0')
          continue;
        if (n_cols == 1) {
          link_tok = cols[c];
          break;
        }
        n_cols++;
      }
      if (link_tok == NULL)
        return -1;
      link_val = g_ascii_strtod (link_tok, NULL);
      if (link_val <= 0.0)
        return 0;
      return CLAMP ((int) llround ((link_val * 100.0) / 70.0), 0, 100);
    }
  }
  return -1;
}

static void
read_wifi (HaSysStatus *out, const char *net_dir, const char *proc_wireless_path)
{
  g_autofree char *iface = find_wifi_iface (net_dir);
  g_autofree char *operstate = NULL;

  if (iface == NULL)
    return;

  out->wifi_iface = g_steal_pointer (&iface);
  operstate = read_trimmed_file (net_dir, out->wifi_iface, "operstate");
  out->wifi_connected = (operstate != NULL && g_ascii_strcasecmp (operstate, "up") == 0);
  if (out->wifi_connected)
    out->wifi_percent = parse_wireless_link_pct (proc_wireless_path, out->wifi_iface);
  else
    out->wifi_percent = -1;
}

void
ha_sys_status_clear (HaSysStatus *status)
{
  if (status == NULL)
    return;
  g_clear_pointer (&status->wifi_iface, g_free);
  memset (status, 0, sizeof (*status));
  status->battery_percent = -1;
  status->wifi_percent = -1;
}

void
ha_sys_status_read_from (HaSysStatus *out,
                         const char *power_supply_dir,
                         const char *net_dir,
                         const char *proc_wireless_path)
{
  if (out == NULL)
    return;
  ha_sys_status_clear (out);
  read_power_supply (out, power_supply_dir);
  read_wifi (out, net_dir, proc_wireless_path);
}

void
ha_sys_status_read (HaSysStatus *out)
{
  ha_sys_status_read_from (out,
                           "/sys/class/power_supply",
                           "/sys/class/net",
                           "/proc/net/wireless");
}

const char *
ha_sys_status_battery_icon (const HaSysStatus *status)
{
  int pct;
  gboolean chg;

  if (status == NULL || !status->has_battery)
    return "battery-missing-symbolic";

  pct = status->battery_percent;
  chg = status->charging;

  if (pct >= 80)
    return chg ? "battery-full-charging-symbolic" : "battery-full-symbolic";
  if (pct >= 45)
    return chg ? "battery-good-charging-symbolic" : "battery-good-symbolic";
  if (pct >= 20)
    return chg ? "battery-low-charging-symbolic" : "battery-low-symbolic";
  return chg ? "battery-caution-charging-symbolic" : "battery-caution-symbolic";
}

const char *
ha_sys_status_wifi_icon (const HaSysStatus *status)
{
  if (status == NULL || !status->wifi_connected)
    return "network-wireless-offline-symbolic";
  if (status->wifi_percent < 0)
    return "network-wireless-connected-symbolic";
  if (status->wifi_percent >= 75)
    return "network-wireless-signal-excellent-symbolic";
  if (status->wifi_percent >= 50)
    return "network-wireless-signal-good-symbolic";
  if (status->wifi_percent >= 25)
    return "network-wireless-signal-ok-symbolic";
  return "network-wireless-signal-weak-symbolic";
}
