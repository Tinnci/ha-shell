#include "ha-log.h"

#include <json-glib/json-glib.h>
#include <string.h>

static void
assert_json_line (const char *json_str,
                  const char *expected_lvl,
                  const char *expected_domain,
                  const char *expected_event,
                  const char *expected_corr_id,
                  gint64      expected_suppressed)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_autoptr (GError) err = NULL;
  JsonObject *obj;

  g_assert_true (json_parser_load_from_data (parser, json_str, -1, &err));
  g_assert_no_error (err);

  obj = json_node_get_object (json_parser_get_root (parser));
  g_assert_cmpstr (json_object_get_string_member (obj, "svc"), ==, "ha-shell");
  g_assert_cmpstr (json_object_get_string_member (obj, "lvl"), ==, expected_lvl);
  g_assert_cmpstr (json_object_get_string_member (obj, "domain"), ==, expected_domain);
  g_assert_cmpstr (json_object_get_string_member (obj, "event"), ==, expected_event);

  if (expected_corr_id != NULL)
    g_assert_cmpstr (json_object_get_string_member (obj, "corr_id"), ==, expected_corr_id);
  else
    g_assert_false (json_object_has_member (obj, "corr_id"));

  if (expected_suppressed > 0) {
    JsonObject *fields = json_object_get_object_member (obj, "fields");
    g_assert_nonnull (fields);
    g_assert_cmpint (json_object_get_int_member (fields, "suppressed"), ==, expected_suppressed);
  } else {
    g_assert_false (json_object_has_member (obj, "fields"));
  }
}

int
main (void)
{
  g_autofree char *err_line = ha_log_format_json ("ha-shell", G_LOG_LEVEL_ERROR, "ha-glass", "gl_fail", "a1b2c3d4", "shader err", 0, TRUE);
  g_autofree char *warn_line = ha_log_format_json ("ha-shell", G_LOG_LEVEL_WARNING, "Gtk", "log", NULL, "snapshot warn", 3, TRUE);
  g_autofree char *info_line = ha_log_format_json ("ha-shell", G_LOG_LEVEL_INFO, "ha-shell", "startup", NULL, "boot ok", 0, TRUE);
  g_autofree char *dbg_line = ha_log_format_json ("ha-shell", G_LOG_LEVEL_DEBUG, "dbus", "call", NULL, "dbg msg", 0, TRUE);
  g_autofree char *tty_line = ha_log_format_json ("ha-shell", G_LOG_LEVEL_INFO, "ha-shell", "tty", NULL, "human", 0, FALSE);
  const char *space;
  guint sup = 99;

  g_assert_true (g_str_has_prefix (err_line, "<3>{"));
  assert_json_line (err_line + 3, "ERROR", "ha-glass", "gl_fail", "a1b2c3d4", 0);

  g_assert_true (g_str_has_prefix (warn_line, "<4>{"));
  assert_json_line (warn_line + 3, "WARNING", "Gtk", "log", NULL, 3);

  g_assert_true (g_str_has_prefix (info_line, "<6>{"));
  assert_json_line (info_line + 3, "INFO", "ha-shell", "startup", NULL, 0);

  g_assert_true (g_str_has_prefix (dbg_line, "<7>{"));
  assert_json_line (dbg_line + 3, "DEBUG", "dbus", "call", NULL, 0);

  g_assert_false (tty_line[0] == '<');
  space = strchr (tty_line, ' ');
  g_assert_nonnull (space);
  assert_json_line (space + 1, "INFO", "ha-shell", "tty", NULL, 0);

  ha_log_dedup_reset ();
  g_assert_true (ha_log_dedup_check ("Gtk", G_LOG_LEVEL_WARNING, "repeat msg", 1000000, &sup));
  g_assert_cmpuint (sup, ==, 0);
  g_assert_false (ha_log_dedup_check ("Gtk", G_LOG_LEVEL_WARNING, "repeat msg", 2000000, &sup));
  g_assert_false (ha_log_dedup_check ("Gtk", G_LOG_LEVEL_WARNING, "repeat msg", 5000000, &sup));
  g_assert_true (ha_log_dedup_check ("Gtk", G_LOG_LEVEL_WARNING, "repeat msg", 12000000, &sup));
  g_assert_cmpuint (sup, ==, 2);

  /* Errors always bypass dedup */
  g_assert_true (ha_log_dedup_check ("ha-glass", G_LOG_LEVEL_CRITICAL, "fatal", 1000000, &sup));
  g_assert_true (ha_log_dedup_check ("ha-glass", G_LOG_LEVEL_CRITICAL, "fatal", 1000001, &sup));

  /* Level toggling */
  ha_log_init ("ha-shell");
  ha_log_set_min_level (G_LOG_LEVEL_INFO);
  g_assert_false (ha_log_is_debug_enabled ());
  g_assert_cmpstr (ha_log_get_level_name (), ==, "INFO");
  ha_log_toggle_debug ();
  g_assert_true (ha_log_is_debug_enabled ());
  g_assert_cmpstr (ha_log_get_level_name (), ==, "DEBUG");
  ha_log_toggle_debug ();
  g_assert_false (ha_log_is_debug_enabled ());
  g_assert_cmpstr (ha_log_get_level_name (), ==, "INFO");

  /* Named level parsing */
  g_assert_true (ha_log_set_level_from_name ("debug"));
  g_assert_true (ha_log_is_debug_enabled ());
  g_assert_cmpstr (ha_log_get_level_name (), ==, "DEBUG");
  g_assert_true (ha_log_set_level_from_name ("warn"));
  g_assert_cmpstr (ha_log_get_level_name (), ==, "WARNING");
  g_assert_true (ha_log_set_level_from_name ("WARNING"));
  g_assert_cmpstr (ha_log_get_level_name (), ==, "WARNING");
  g_assert_true (ha_log_set_level_from_name ("error"));
  g_assert_cmpstr (ha_log_get_level_name (), ==, "ERROR");
  g_assert_true (ha_log_set_level_from_name ("INFO"));
  g_assert_cmpstr (ha_log_get_level_name (), ==, "INFO");
  g_assert_true (ha_log_set_level_from_name ("toggle"));
  g_assert_true (ha_log_is_debug_enabled ());
  g_assert_false (ha_log_set_level_from_name ("verbose"));
  g_assert_false (ha_log_set_level_from_name (""));
  g_assert_false (ha_log_set_level_from_name (NULL));
  g_assert_true (ha_log_is_debug_enabled ());
  ha_log_set_level_from_name ("info");

  g_print ("ha-log tests ok\n");
  return 0;
}
