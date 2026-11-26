#include "sys-status.h"

#include <glib/gstdio.h>

static void
write_text (const char *base, const char *sub, const char *file, const char *text)
{
  g_autofree char *dir = sub ? g_build_filename (base, sub, NULL) : g_strdup (base);
  g_autofree char *path = g_build_filename (dir, file, NULL);
  g_assert_cmpint (g_mkdir_with_parents (dir, 0755), ==, 0);
  g_assert_true (g_file_set_contents (path, text, -1, NULL));
}

static void
test_sys_status_parses_battery_skipping_hid_and_reads_wifi (void)
{
  g_autofree char *root = g_dir_make_tmp ("ha-sys-XXXXXX", NULL);
  g_autofree char *ps = g_build_filename (root, "power_supply", NULL);
  g_autofree char *net = g_build_filename (root, "net", NULL);
  g_autofree char *proc = g_build_filename (root, "wireless", NULL);
  HaSysStatus st = { 0 };

  /* Phantom stylus battery should be ignored */
  write_text (ps, "hid-001122-battery", "type", "Battery\n");
  write_text (ps, "hid-001122-battery", "capacity", "12\n");
  write_text (ps, "hid-001122-battery", "status", "Discharging\n");

  /* Real Kukui SBS battery */
  write_text (ps, "sbs-9-000b", "type", "Battery\n");
  write_text (ps, "sbs-9-000b", "capacity", "84\n");
  write_text (ps, "sbs-9-000b", "status", "Discharging\n");

  /* Online USB PD charger */
  write_text (ps, "CROS_USBPD_CHARGER0", "type", "USB\n");
  write_text (ps, "CROS_USBPD_CHARGER0", "online", "0\n");

  /* Wi-Fi interface + wireless dir + operstate + /proc/net/wireless */
  write_text (net, "wlan0/wireless", ".keep", "");
  write_text (net, "wlan0", "operstate", "up\n");
  g_assert_true (g_file_set_contents (
      proc,
      "Inter-| sta-|   Quality        |   Discarded packets               | Missed | WE\n"
      " face | tus | link level noise |  nwid  crypt   frag  retry   misc | beacon | 22\n"
      " wlan0: 0000   56.  -54.  -95.        0      0      0      0      0        0\n",
      -1,
      NULL));

  ha_sys_status_read_from (&st, ps, net, proc);
  g_assert_true (st.has_battery);
  g_assert_cmpint (st.battery_percent, ==, 84);
  g_assert_false (st.charging);
  g_assert_true (st.wifi_connected);
  g_assert_cmpint (st.wifi_percent, ==, 80);
  g_assert_cmpstr (st.wifi_iface, ==, "wlan0");
  g_assert_cmpstr (ha_sys_status_battery_icon (&st), ==, "battery-full-symbolic");
  g_assert_cmpstr (ha_sys_status_wifi_icon (&st), ==, "network-wireless-signal-excellent-symbolic");

  /* Flip battery to Charging + USBPD online=1 and low percentage */
  write_text (ps, "sbs-9-000b", "capacity", "18\n");
  write_text (ps, "sbs-9-000b", "status", "Charging\n");
  write_text (ps, "CROS_USBPD_CHARGER0", "online", "1\n");
  write_text (net, "wlan0", "operstate", "down\n");

  ha_sys_status_read_from (&st, ps, net, proc);
  g_assert_cmpint (st.battery_percent, ==, 18);
  g_assert_true (st.charging);
  g_assert_false (st.wifi_connected);
  g_assert_cmpint (st.wifi_percent, ==, -1);
  g_assert_cmpstr (ha_sys_status_battery_icon (&st), ==, "battery-caution-charging-symbolic");
  g_assert_cmpstr (ha_sys_status_wifi_icon (&st), ==, "network-wireless-offline-symbolic");

  ha_sys_status_clear (&st);
  (void) g_unlink (proc);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/sys_status/parse_battery_and_wifi",
                   test_sys_status_parses_battery_skipping_hid_and_reads_wifi);
  return g_test_run ();
}
