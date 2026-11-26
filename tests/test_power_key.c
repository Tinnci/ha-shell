#include "power-key.h"

typedef struct {
  int single_count;
  int double_count;
  GMainLoop *loop;
} Harness;

static void
on_key_event (HaPowerKeyEvent event, gpointer user_data)
{
  Harness *h = user_data;
  if (event == HA_POWER_KEY_EVENT_SINGLE)
    h->single_count++;
  else if (event == HA_POWER_KEY_EVENT_DOUBLE)
    h->double_count++;
  if (h->loop != NULL)
    g_main_loop_quit (h->loop);
}

static gboolean
on_safety_timeout (gpointer user_data)
{
  GMainLoop *loop = user_data;
  g_main_loop_quit (loop);
  return G_SOURCE_REMOVE;
}

static void
test_power_key_single_vs_double (void)
{
  Harness h = { 0 };
  HaPowerKey *pk = ha_power_key_new (60, on_key_event, &h);
  guint safety;

  /* 1. Single press fires after timeout */
  h.loop = g_main_loop_new (NULL, FALSE);
  safety = g_timeout_add (400, on_safety_timeout, h.loop);
  ha_power_key_feed_press (pk);
  g_main_loop_run (h.loop);
  g_source_remove (safety);
  g_clear_pointer (&h.loop, g_main_loop_unref);
  g_assert_cmpint (h.single_count, ==, 1);
  g_assert_cmpint (h.double_count, ==, 0);

  /* 2. Double press fires immediately without firing a trailing single */
  h.loop = g_main_loop_new (NULL, FALSE);
  ha_power_key_feed_press (pk);
  ha_power_key_feed_press (pk);
  g_assert_cmpint (h.double_count, ==, 1);
  g_assert_cmpint (h.single_count, ==, 1);
  /* Wait past single window to ensure no extra single event fires */
  safety = g_timeout_add (100, on_safety_timeout, h.loop);
  g_main_loop_run (h.loop);
  (void) safety;
  g_clear_pointer (&h.loop, g_main_loop_unref);
  g_assert_cmpint (h.single_count, ==, 1);
  g_assert_cmpint (h.double_count, ==, 1);

  /* Missing evdev dir degrades gracefully */
  g_assert_false (ha_power_key_start_evdev_dir (pk, "/nonexistent-ha-input-dir"));

  ha_power_key_free (pk);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/power_key/single_vs_double", test_power_key_single_vs_double);
  return g_test_run ();
}
