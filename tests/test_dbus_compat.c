#include "dbus-compat.h"

static int ss_callback_count = 0;
static gboolean ss_last_active = FALSE;
static int bright_callback_count = 0;
static int bright_last_value = -1;

static void
on_ss_changed (gboolean active, gpointer user_data)
{
  (void) user_data;
  ss_callback_count++;
  ss_last_active = active;
}

static void
on_bright_changed (int brightness, gpointer user_data)
{
  (void) user_data;
  bright_callback_count++;
  bright_last_value = brightness;
}

static void
test_introspection_xml (void)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GDBusNodeInfo) ss = g_dbus_node_info_new_for_xml (ha_dbus_compat_screensaver_xml (), &error);
  g_autoptr (GDBusNodeInfo) pw = NULL;

  g_assert_no_error (error);
  g_assert_nonnull (ss);
  g_assert_nonnull (g_dbus_node_info_lookup_interface (ss, "org.gnome.ScreenSaver"));

  pw = g_dbus_node_info_new_for_xml (ha_dbus_compat_power_xml (), &error);
  g_assert_no_error (error);
  g_assert_nonnull (pw);
  g_assert_nonnull (g_dbus_node_info_lookup_interface (pw, "org.gnome.SettingsDaemon.Power.Screen"));
}

static void
test_state_transitions (void)
{
  g_autoptr (HaDbusCompat) compat = ha_dbus_compat_new ();
  int initial;

  g_assert_nonnull (compat);
  ss_callback_count = 0;
  bright_callback_count = 0;
  ha_dbus_compat_set_screensaver_callback (compat, on_ss_changed, NULL);
  ha_dbus_compat_set_brightness_callback (compat, on_bright_changed, NULL);

  g_assert_false (ha_dbus_compat_get_screensaver_active (compat));
  g_assert_true (ha_dbus_compat_set_screensaver_active (compat, TRUE));
  g_assert_false (ha_dbus_compat_set_screensaver_active (compat, TRUE));
  g_assert_cmpint (ss_callback_count, ==, 1);
  g_assert_true (ss_last_active);

  g_assert_true (ha_dbus_compat_set_screensaver_active (compat, FALSE));
  g_assert_cmpint (ss_callback_count, ==, 2);
  g_assert_false (ss_last_active);

  ha_dbus_compat_lock (compat);
  g_assert_true (ha_dbus_compat_get_screensaver_active (compat));

  initial = ha_dbus_compat_get_brightness (compat);
  g_assert_cmpint (initial, >=, 0);
  g_assert_cmpint (initial, <=, 100);

  ha_dbus_compat_set_brightness (compat, 150);
  g_assert_cmpint (ha_dbus_compat_get_brightness (compat), ==, 100);
  ha_dbus_compat_set_brightness (compat, -10);
  g_assert_cmpint (ha_dbus_compat_get_brightness (compat), ==, 0);
  g_assert_cmpint (bright_last_value, ==, 0);

  /* Ramping in unstarted/instant mode snaps cleanly and cancels cleanly on set_brightness */
  g_assert_true (ha_dbus_compat_ramp_brightness (compat, 64, 500));
  g_assert_cmpint (ha_dbus_compat_get_brightness (compat), ==, 64);
  g_assert_false (ha_dbus_compat_ramp_brightness (compat, 64, 500));
  g_assert_true (ha_dbus_compat_ramp_brightness (compat, 150, 0));
  g_assert_cmpint (ha_dbus_compat_get_brightness (compat), ==, 100);
}

static void
test_perceptual_curve (void)
{
  int prev = -1;

  g_assert_cmpint (ha_dbus_compat_brightness_pct_to_raw (0, 1023), ==, 0);
  g_assert_cmpint (ha_dbus_compat_brightness_pct_to_raw (1, 1023), ==, 1);
  g_assert_cmpint (ha_dbus_compat_brightness_pct_to_raw (3, 1023), ==, 3);
  g_assert_cmpint (ha_dbus_compat_brightness_pct_to_raw (5, 1023), ==, 6);
  g_assert_cmpint (ha_dbus_compat_brightness_pct_to_raw (50, 1023), ==, 252);
  g_assert_cmpint (ha_dbus_compat_brightness_pct_to_raw (100, 1023), ==, 1023);

  g_assert_cmpint (ha_dbus_compat_brightness_pct_to_raw (-5, 1023), ==, 0);
  g_assert_cmpint (ha_dbus_compat_brightness_pct_to_raw (150, 1023), ==, 1023);
  g_assert_cmpint (ha_dbus_compat_brightness_pct_to_raw (50, 0), ==, 0);
  g_assert_cmpint (ha_dbus_compat_brightness_raw_to_pct (0, 1023), ==, 0);
  g_assert_cmpint (ha_dbus_compat_brightness_raw_to_pct (1023, 1023), ==, 100);
  g_assert_cmpint (ha_dbus_compat_brightness_raw_to_pct (50, 0), ==, 0);

  for (int p = 0; p <= 100; p++) {
    int raw = ha_dbus_compat_brightness_pct_to_raw (p, 1023);
    g_assert_cmpint (raw, >, prev);
    g_assert_cmpint (ha_dbus_compat_brightness_raw_to_pct (raw, 1023), ==, p);
    prev = raw;
  }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/dbus-compat/introspection-xml", test_introspection_xml);
  g_test_add_func ("/dbus-compat/state-transitions", test_state_transitions);
  g_test_add_func ("/dbus-compat/perceptual-curve", test_perceptual_curve);
  return g_test_run ();
}
