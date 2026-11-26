#include "toplevel-manager.h"

typedef struct {
  int change_count;
} Harness;

static void
on_changed (HaToplevelManager *mgr, gpointer user_data)
{
  Harness *h = user_data;
  (void) mgr;
  h->change_count++;
}

static void
test_toplevel_manager_mock_lifecycle (void)
{
  Harness h = { 0 };
  HaToplevelManager *mgr = ha_toplevel_manager_new (on_changed, &h);
  guint id_term, id_web, id_self;

  g_assert_nonnull (mgr);
  g_assert_cmpuint (ha_toplevel_manager_get_count (mgr), ==, 0);

  id_term = ha_toplevel_manager_add_mock (mgr, "Console", "org.gnome.Console", TRUE);
  id_web = ha_toplevel_manager_add_mock (mgr, "Chromium", "chromium", FALSE);
  id_self = ha_toplevel_manager_add_mock (mgr, "ha-shell", "io.github.tinnci.HaShell", FALSE);
  (void) id_self;

  /* Self windows must never appear in running apps list */
  g_assert_cmpuint (ha_toplevel_manager_get_count (mgr), ==, 2);
  g_assert_cmpuint (ha_toplevel_manager_list (mgr)->len, ==, 2);
  g_assert_cmpint (h.change_count, ==, 3);

  const HaToplevelInfo *first = ha_toplevel_manager_get_nth (mgr, 0);
  const HaToplevelInfo *second = ha_toplevel_manager_get_nth (mgr, 1);
  g_assert_cmpstr (first->title, ==, "Console");
  g_assert_true (first->activated);
  g_assert_cmpstr (second->app_id, ==, "chromium");
  g_assert_false (second->activated);

  /* Minimize all clears activation */
  ha_toplevel_manager_minimize_all (mgr);
  g_assert_true (first->minimized);
  g_assert_true (second->minimized);
  g_assert_false (first->activated);
  g_assert_cmpint (h.change_count, ==, 4);

  /* Activate restores second and unminimizes it */
  ha_toplevel_manager_activate (mgr, id_web);
  g_assert_false (second->minimized);
  g_assert_true (second->activated);
  g_assert_cmpint (h.change_count, ==, 5);

  /* Close removes first */
  ha_toplevel_manager_close (mgr, id_term);
  g_assert_cmpuint (ha_toplevel_manager_get_count (mgr), ==, 1);
  g_assert_cmpstr (ha_toplevel_manager_get_nth (mgr, 0)->app_id, ==, "chromium");
  g_assert_cmpint (h.change_count, ==, 6);

  /* Passing NULL GdkDisplay safely returns FALSE */
  g_assert_false (ha_toplevel_manager_start_gdk (mgr, NULL));

  ha_toplevel_manager_free (mgr);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/toplevel_manager/mock_lifecycle", test_toplevel_manager_mock_lifecycle);
  return g_test_run ();
}
