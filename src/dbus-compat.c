#include "dbus-compat.h"

#include <glib/gstdio.h>
#include <glob.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static const char screensaver_introspection_xml[] =
  "<node>"
  "  <interface name='org.gnome.ScreenSaver'>"
  "    <method name='GetActive'>"
  "      <arg type='b' name='active' direction='out'/>"
  "    </method>"
  "    <method name='SetActive'>"
  "      <arg type='b' name='value' direction='in'/>"
  "    </method>"
  "    <method name='Lock'/>"
  "    <method name='GetActiveTime'>"
  "      <arg type='u' name='seconds' direction='out'/>"
  "    </method>"
  "    <signal name='ActiveChanged'>"
  "      <arg type='b' name='status'/>"
  "    </signal>"
  "  </interface>"
  "</node>";

static const char power_introspection_xml[] =
  "<node>"
  "  <interface name='org.gnome.SettingsDaemon.Power.Screen'>"
  "    <property name='Brightness' type='i' access='readwrite'/>"
  "    <method name='StepUp'>"
  "      <arg type='i' name='new_percentage' direction='out'/>"
  "    </method>"
  "    <method name='StepDown'>"
  "      <arg type='i' name='new_percentage' direction='out'/>"
  "    </method>"
  "  </interface>"
  "</node>";

struct _HaDbusCompat {
  GDBusConnection *connection;
  GDBusNodeInfo *ss_node;
  GDBusNodeInfo *power_node;
  guint ss_owner_id;
  guint power_owner_id;
  guint ss_reg_id;
  guint power_reg_id;
  gboolean screensaver_active;
  gint64 screensaver_changed_us;
  int brightness;
  char *backlight_dir;
  char *backlight_name;
  int max_raw_brightness;
  gboolean started;
  GDBusConnection *system_bus;
  char *logind_session_path;
  GCancellable *logind_cancellable;
  guint ramp_source_id;
  int ramp_start_pct;
  int ramp_target_pct;
  gint64 ramp_start_us;
  int ramp_duration_ms;
  int last_sent_raw;
  HaDbusScreenSaverCallback ss_cb;
  gpointer ss_cb_data;
  HaDbusBrightnessCallback bright_cb;
  gpointer bright_cb_data;
};

#define BRIGHTNESS_GAMMA      2.2
#define BRIGHTNESS_LINEAR_TOE 0.10

int
ha_dbus_compat_brightness_pct_to_raw (int brightness_pct, int max_raw)
{
  int clamped = CLAMP (brightness_pct, 0, 100);
  double x;
  double y;

  if (max_raw <= 0 || clamped <= 0)
    return 0;
  if (clamped >= 100)
    return max_raw;

  x = (double) clamped / 100.0;
  y = BRIGHTNESS_LINEAR_TOE * x + (1.0 - BRIGHTNESS_LINEAR_TOE) * pow (x, BRIGHTNESS_GAMMA);
  return CLAMP ((int) llround ((double) max_raw * y), 1, max_raw);
}

int
ha_dbus_compat_brightness_raw_to_pct (int raw, int max_raw)
{
  double target_y;
  double lo = 0.0;
  double hi = 1.0;

  if (max_raw <= 0 || raw <= 0)
    return 0;
  if (raw >= max_raw)
    return 100;

  target_y = (double) raw / (double) max_raw;
  for (int i = 0; i < 24; i++) {
    double mid = 0.5 * (lo + hi);
    double y = BRIGHTNESS_LINEAR_TOE * mid + (1.0 - BRIGHTNESS_LINEAR_TOE) * pow (mid, BRIGHTNESS_GAMMA);
    if (y < target_y)
      lo = mid;
    else
      hi = mid;
  }

  return CLAMP ((int) llround (100.0 * 0.5 * (lo + hi)), 1, 100);
}

static void
detect_backlight (HaDbusCompat *compat)
{
  glob_t matches = {0};

  if (glob ("/sys/class/backlight/*", 0, NULL, &matches) != 0) {
    globfree (&matches);
    return;
  }

  for (size_t i = 0; i < matches.gl_pathc; i++) {
    g_autofree char *max_path = g_build_filename (matches.gl_pathv[i], "max_brightness", NULL);
    g_autofree char *actual_path = g_build_filename (matches.gl_pathv[i], "actual_brightness", NULL);
    g_autofree char *max_str = NULL;
    g_autofree char *actual_str = NULL;

    if (g_file_get_contents (max_path, &max_str, NULL, NULL)) {
      int max_val = atoi (max_str);
      if (max_val > 0) {
        compat->backlight_dir = g_strdup (matches.gl_pathv[i]);
        compat->backlight_name = g_path_get_basename (matches.gl_pathv[i]);
        compat->max_raw_brightness = max_val;
        if (g_file_get_contents (actual_path, &actual_str, NULL, NULL)) {
          int raw = atoi (actual_str);
          compat->brightness = ha_dbus_compat_brightness_raw_to_pct (raw, max_val);
        }
        break;
      }
    }
  }
  globfree (&matches);
}

static const char *
ensure_logind_session_path (HaDbusCompat *compat)
{
  g_autoptr (GError) err = NULL;
  g_autoptr (GVariant) reply = NULL;
  g_autoptr (GVariant) sessions = NULL;
  GVariantIter iter;
  const char *sid = NULL;
  guint32 uid = 0;
  const char *user = NULL;
  const char *seat = NULL;
  const char *path = NULL;
  g_autofree char *fallback_path = NULL;
  guint32 self_uid = (guint32) getuid ();

  if (compat->system_bus == NULL) {
    compat->system_bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, &err);
    if (compat->system_bus == NULL) {
      g_debug ("System bus unavailable for backlight control: %s", err ? err->message : "unknown");
      return NULL;
    }
  }

  if (compat->logind_session_path != NULL)
    return compat->logind_session_path;

  reply = g_dbus_connection_call_sync (compat->system_bus,
                                       "org.freedesktop.login1",
                                       "/org/freedesktop/login1",
                                       "org.freedesktop.login1.Manager",
                                       "ListSessions",
                                       NULL,
                                       G_VARIANT_TYPE ("(a(susso))"),
                                       G_DBUS_CALL_FLAGS_NONE,
                                       1000,
                                       NULL,
                                       &err);
  if (reply == NULL) {
    g_debug ("logind ListSessions failed: %s", err ? err->message : "unknown");
    compat->logind_session_path = g_strdup ("/org/freedesktop/login1/session/auto");
    return compat->logind_session_path;
  }

  sessions = g_variant_get_child_value (reply, 0);
  g_variant_iter_init (&iter, sessions);
  while (g_variant_iter_next (&iter, "(&su&s&s&o)", &sid, &uid, &user, &seat, &path)) {
    if (uid != self_uid)
      continue;
    if (seat != NULL && seat[0] != '\0') {
      if (g_strcmp0 (seat, "seat0") == 0) {
        compat->logind_session_path = g_strdup (path);
        break;
      }
      if (fallback_path == NULL)
        fallback_path = g_strdup (path);
    } else if (fallback_path == NULL) {
      fallback_path = g_strdup (path);
    }
  }

  if (compat->logind_session_path == NULL) {
    compat->logind_session_path = fallback_path != NULL
      ? g_steal_pointer (&fallback_path)
      : g_strdup ("/org/freedesktop/login1/session/auto");
  }

  return compat->logind_session_path;
}

static void
on_logind_brightness_done (GObject      *source_object,
                           GAsyncResult *res,
                           gpointer      user_data)
{
  g_autoptr (GError) err = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source_object), res, &err);

  if (reply == NULL) {
    if (!g_error_matches (err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
      HaDbusCompat *compat = user_data;
      g_debug ("logind SetBrightness failed: %s", err ? err->message : "unknown");
      g_clear_pointer (&compat->logind_session_path, g_free);
    }
  }
}

static void
apply_backlight_brightness_raw (HaDbusCompat *compat, int raw)
{
  g_autofree char *bl_path = NULL;
  const char *session_path;

  if (!compat->started || compat->backlight_dir == NULL || compat->max_raw_brightness <= 0)
    return;

  raw = CLAMP (raw, 0, compat->max_raw_brightness);
  compat->last_sent_raw = raw;
  bl_path = g_build_filename (compat->backlight_dir, "brightness", NULL);
  if (g_access (bl_path, W_OK) == 0) {
    g_autofree char *val_str = g_strdup_printf ("%d\n", raw);
    g_file_set_contents (bl_path, val_str, -1, NULL);
    return;
  }

  if (compat->backlight_name == NULL)
    return;

  session_path = ensure_logind_session_path (compat);
  if (session_path == NULL || compat->system_bus == NULL)
    return;

  g_dbus_connection_call (compat->system_bus,
                          "org.freedesktop.login1",
                          session_path,
                          "org.freedesktop.login1.Session",
                          "SetBrightness",
                          g_variant_new ("(ssu)", "backlight", compat->backlight_name, (guint32) raw),
                          NULL,
                          G_DBUS_CALL_FLAGS_NONE,
                          1500,
                          compat->logind_cancellable,
                          on_logind_brightness_done,
                          compat);
}

static void
apply_backlight_brightness (HaDbusCompat *compat, int brightness)
{
  if (!compat->started || compat->backlight_dir == NULL || compat->max_raw_brightness <= 0)
    return;
  apply_backlight_brightness_raw (compat,
                                  ha_dbus_compat_brightness_pct_to_raw (brightness, compat->max_raw_brightness));
}

static void
emit_screensaver_changed (HaDbusCompat *compat)
{
  if (compat->connection == NULL)
    return;

  g_dbus_connection_emit_signal (compat->connection,
                                 NULL,
                                 "/org/gnome/ScreenSaver",
                                 "org.gnome.ScreenSaver",
                                 "ActiveChanged",
                                 g_variant_new ("(b)", compat->screensaver_active),
                                 NULL);
}

static void
emit_brightness_changed (HaDbusCompat *compat)
{
  GVariantBuilder builder;

  if (compat->connection == NULL)
    return;

  g_variant_builder_init (&builder, G_VARIANT_TYPE ("a{sv}"));
  g_variant_builder_add (&builder, "{sv}", "Brightness", g_variant_new_int32 (compat->brightness));

  g_dbus_connection_emit_signal (compat->connection,
                                 NULL,
                                 "/org/gnome/SettingsDaemon/Power",
                                 "org.freedesktop.DBus.Properties",
                                 "PropertiesChanged",
                                 g_variant_new ("(s@a{sv}as)",
                                                "org.gnome.SettingsDaemon.Power.Screen",
                                                g_variant_builder_end (&builder),
                                                NULL),
                                 NULL);
}

static void
handle_ss_method (GDBusConnection       *conn,
                  const char            *sender,
                  const char            *object_path,
                  const char            *interface_name,
                  const char            *method_name,
                  GVariant              *parameters,
                  GDBusMethodInvocation *invocation,
                  gpointer               user_data)
{
  HaDbusCompat *compat = user_data;
  (void) conn;
  (void) sender;
  (void) object_path;
  (void) interface_name;

  if (g_strcmp0 (method_name, "GetActive") == 0) {
    g_dbus_method_invocation_return_value (invocation, g_variant_new ("(b)", compat->screensaver_active));
    return;
  }
  if (g_strcmp0 (method_name, "SetActive") == 0) {
    gboolean value = FALSE;
    g_variant_get (parameters, "(b)", &value);
    ha_dbus_compat_set_screensaver_active (compat, value);
    g_dbus_method_invocation_return_value (invocation, NULL);
    return;
  }
  if (g_strcmp0 (method_name, "Lock") == 0) {
    ha_dbus_compat_lock (compat);
    g_dbus_method_invocation_return_value (invocation, NULL);
    return;
  }
  if (g_strcmp0 (method_name, "GetActiveTime") == 0) {
    guint32 secs = 0;
    if (compat->screensaver_active) {
      gint64 delta = g_get_monotonic_time () - compat->screensaver_changed_us;
      secs = delta > 0 ? (guint32) (delta / G_USEC_PER_SEC) : 0;
    }
    g_dbus_method_invocation_return_value (invocation, g_variant_new ("(u)", secs));
    return;
  }

  g_dbus_method_invocation_return_dbus_error (invocation,
                                            "org.freedesktop.DBus.Error.UnknownMethod",
                                            "Unknown method");
}

static void
handle_power_method (GDBusConnection       *conn,
                     const char            *sender,
                     const char            *object_path,
                     const char            *interface_name,
                     const char            *method_name,
                     GVariant              *parameters,
                     GDBusMethodInvocation *invocation,
                     gpointer               user_data)
{
  HaDbusCompat *compat = user_data;
  (void) conn;
  (void) sender;
  (void) object_path;
  (void) interface_name;
  (void) parameters;

  if (g_strcmp0 (method_name, "StepUp") == 0) {
    ha_dbus_compat_set_brightness (compat, compat->brightness + 10);
    g_dbus_method_invocation_return_value (invocation, g_variant_new ("(i)", compat->brightness));
    return;
  }
  if (g_strcmp0 (method_name, "StepDown") == 0) {
    ha_dbus_compat_set_brightness (compat, compat->brightness - 10);
    g_dbus_method_invocation_return_value (invocation, g_variant_new ("(i)", compat->brightness));
    return;
  }

  g_dbus_method_invocation_return_dbus_error (invocation,
                                            "org.freedesktop.DBus.Error.UnknownMethod",
                                            "Unknown method");
}

static GVariant *
handle_power_get_prop (GDBusConnection  *conn,
                       const char       *sender,
                       const char       *object_path,
                       const char       *interface_name,
                       const char       *property_name,
                       GError          **error,
                       gpointer          user_data)
{
  HaDbusCompat *compat = user_data;
  (void) conn;
  (void) sender;
  (void) object_path;
  (void) interface_name;
  (void) error;

  if (g_strcmp0 (property_name, "Brightness") == 0)
    return g_variant_new_int32 (compat->brightness);

  return NULL;
}

static gboolean
handle_power_set_prop (GDBusConnection  *conn,
                       const char       *sender,
                       const char       *object_path,
                       const char       *interface_name,
                       const char       *property_name,
                       GVariant         *value,
                       GError          **error,
                       gpointer          user_data)
{
  HaDbusCompat *compat = user_data;
  (void) conn;
  (void) sender;
  (void) object_path;
  (void) interface_name;

  if (g_strcmp0 (property_name, "Brightness") == 0 && g_variant_is_of_type (value, G_VARIANT_TYPE_INT32)) {
    ha_dbus_compat_set_brightness (compat, g_variant_get_int32 (value));
    return TRUE;
  }

  g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "Invalid property or type");
  return FALSE;
}

static const GDBusInterfaceVTable ss_vtable = {
  .method_call = handle_ss_method,
  .get_property = NULL,
  .set_property = NULL,
};

static const GDBusInterfaceVTable power_vtable = {
  .method_call = handle_power_method,
  .get_property = handle_power_get_prop,
  .set_property = handle_power_set_prop,
};

static void
on_bus_acquired (GDBusConnection *connection,
                 const char      *name,
                 gpointer         user_data)
{
  HaDbusCompat *compat = user_data;
  g_autoptr (GError) error = NULL;

  compat->connection = g_object_ref (connection);

  if (g_strcmp0 (name, "org.gnome.ScreenSaver") == 0 && compat->ss_reg_id == 0) {
    compat->ss_reg_id = g_dbus_connection_register_object (
      connection,
      "/org/gnome/ScreenSaver",
      compat->ss_node->interfaces[0],
      &ss_vtable,
      compat,
      NULL,
      &error);
    if (compat->ss_reg_id == 0 && error != NULL)
      g_warning ("Failed to register org.gnome.ScreenSaver object: %s", error->message);
  } else if (g_strcmp0 (name, "org.gnome.SettingsDaemon.Power") == 0 && compat->power_reg_id == 0) {
    compat->power_reg_id = g_dbus_connection_register_object (
      connection,
      "/org/gnome/SettingsDaemon/Power",
      compat->power_node->interfaces[0],
      &power_vtable,
      compat,
      NULL,
      &error);
    if (compat->power_reg_id == 0 && error != NULL)
      g_warning ("Failed to register org.gnome.SettingsDaemon.Power object: %s", error->message);
  }
}

HaDbusCompat *
ha_dbus_compat_new (void)
{
  HaDbusCompat *compat = g_new0 (HaDbusCompat, 1);

  compat->ss_node = g_dbus_node_info_new_for_xml (screensaver_introspection_xml, NULL);
  compat->power_node = g_dbus_node_info_new_for_xml (power_introspection_xml, NULL);
  compat->screensaver_active = FALSE;
  compat->screensaver_changed_us = g_get_monotonic_time ();
  compat->brightness = 75;
  compat->last_sent_raw = -1;
  compat->logind_cancellable = g_cancellable_new ();
  detect_backlight (compat);

  return compat;
}

void
ha_dbus_compat_start (HaDbusCompat *compat)
{
  g_return_if_fail (compat != NULL);
  compat->started = TRUE;

  if (compat->ss_owner_id == 0) {
    compat->ss_owner_id = g_bus_own_name (G_BUS_TYPE_SESSION,
                                          "org.gnome.ScreenSaver",
                                          G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT | G_BUS_NAME_OWNER_FLAGS_REPLACE,
                                          on_bus_acquired,
                                          NULL,
                                          NULL,
                                          compat,
                                          NULL);
  }

  if (compat->power_owner_id == 0) {
    compat->power_owner_id = g_bus_own_name (G_BUS_TYPE_SESSION,
                                             "org.gnome.SettingsDaemon.Power",
                                             G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT | G_BUS_NAME_OWNER_FLAGS_REPLACE,
                                             on_bus_acquired,
                                             NULL,
                                             NULL,
                                             compat,
                                             NULL);
  }
}

void
ha_dbus_compat_free (HaDbusCompat *compat)
{
  if (compat == NULL)
    return;

  g_clear_handle_id (&compat->ramp_source_id, g_source_remove);
  if (compat->logind_cancellable != NULL)
    g_cancellable_cancel (compat->logind_cancellable);

  if (compat->connection != NULL) {
    if (compat->ss_reg_id != 0)
      g_dbus_connection_unregister_object (compat->connection, compat->ss_reg_id);
    if (compat->power_reg_id != 0)
      g_dbus_connection_unregister_object (compat->connection, compat->power_reg_id);
  }
  if (compat->ss_owner_id != 0)
    g_bus_unown_name (compat->ss_owner_id);
  if (compat->power_owner_id != 0)
    g_bus_unown_name (compat->power_owner_id);

  g_clear_object (&compat->logind_cancellable);
  g_clear_object (&compat->system_bus);
  g_clear_object (&compat->connection);
  g_clear_pointer (&compat->ss_node, g_dbus_node_info_unref);
  g_clear_pointer (&compat->power_node, g_dbus_node_info_unref);
  g_clear_pointer (&compat->backlight_dir, g_free);
  g_clear_pointer (&compat->backlight_name, g_free);
  g_clear_pointer (&compat->logind_session_path, g_free);
  g_free (compat);
}

gboolean
ha_dbus_compat_get_screensaver_active (const HaDbusCompat *compat)
{
  g_return_val_if_fail (compat != NULL, FALSE);
  return compat->screensaver_active;
}

gboolean
ha_dbus_compat_set_screensaver_active (HaDbusCompat *compat, gboolean active)
{
  g_return_val_if_fail (compat != NULL, FALSE);

  active = !!active;
  if (compat->screensaver_active == active)
    return FALSE;

  compat->screensaver_active = active;
  compat->screensaver_changed_us = g_get_monotonic_time ();
  emit_screensaver_changed (compat);
  if (compat->ss_cb != NULL)
    compat->ss_cb (active, compat->ss_cb_data);
  return TRUE;
}

void
ha_dbus_compat_lock (HaDbusCompat *compat)
{
  g_return_if_fail (compat != NULL);
  ha_dbus_compat_set_screensaver_active (compat, TRUE);
}

int
ha_dbus_compat_get_brightness (const HaDbusCompat *compat)
{
  g_return_val_if_fail (compat != NULL, 0);
  return compat->brightness;
}

static gboolean
on_brightness_ramp_tick (gpointer user_data)
{
  HaDbusCompat *compat = user_data;
  gint64 now_us = g_get_monotonic_time ();
  double elapsed_ms = (double) (now_us - compat->ramp_start_us) / 1000.0;
  double t = compat->ramp_duration_ms > 0
    ? CLAMP (elapsed_ms / (double) compat->ramp_duration_ms, 0.0, 1.0)
    : 1.0;
  double eased = t * t * (3.0 - 2.0 * t);
  int cur_pct = CLAMP ((int) llround ((double) compat->ramp_start_pct +
                                      (double) (compat->ramp_target_pct - compat->ramp_start_pct) * eased),
                       0, 100);
  int raw = compat->max_raw_brightness > 0
    ? ha_dbus_compat_brightness_pct_to_raw (cur_pct, compat->max_raw_brightness)
    : cur_pct;

  if (raw != compat->last_sent_raw)
    apply_backlight_brightness_raw (compat, raw);

  if (compat->brightness != cur_pct) {
    compat->brightness = cur_pct;
    emit_brightness_changed (compat);
    if (compat->bright_cb != NULL)
      compat->bright_cb (cur_pct, compat->bright_cb_data);
  }

  if (t >= 1.0) {
    compat->ramp_source_id = 0;
    return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}

gboolean
ha_dbus_compat_set_brightness (HaDbusCompat *compat, int brightness)
{
  int clamped = CLAMP (brightness, 0, 100);
  g_return_val_if_fail (compat != NULL, FALSE);

  g_clear_handle_id (&compat->ramp_source_id, g_source_remove);
  if (compat->brightness == clamped)
    return FALSE;

  compat->brightness = clamped;
  apply_backlight_brightness (compat, clamped);
  emit_brightness_changed (compat);
  if (compat->bright_cb != NULL)
    compat->bright_cb (clamped, compat->bright_cb_data);
  return TRUE;
}

gboolean
ha_dbus_compat_ramp_brightness (HaDbusCompat *compat, int target_brightness, int duration_ms)
{
  int clamped = CLAMP (target_brightness, 0, 100);
  g_return_val_if_fail (compat != NULL, FALSE);

  g_clear_handle_id (&compat->ramp_source_id, g_source_remove);

  if (!compat->started || duration_ms <= 0)
    return ha_dbus_compat_set_brightness (compat, clamped);

  if (compat->brightness == clamped) {
    apply_backlight_brightness (compat, clamped);
    return FALSE;
  }

  compat->ramp_start_pct = compat->brightness;
  compat->ramp_target_pct = clamped;
  compat->ramp_start_us = g_get_monotonic_time ();
  compat->ramp_duration_ms = duration_ms;
  compat->last_sent_raw = compat->max_raw_brightness > 0
    ? ha_dbus_compat_brightness_pct_to_raw (compat->brightness, compat->max_raw_brightness)
    : -1;
  compat->ramp_source_id = g_timeout_add (40, on_brightness_ramp_tick, compat);
  return TRUE;
}

void
ha_dbus_compat_set_screensaver_callback (HaDbusCompat              *compat,
                                         HaDbusScreenSaverCallback  callback,
                                         gpointer                   user_data)
{
  g_return_if_fail (compat != NULL);
  compat->ss_cb = callback;
  compat->ss_cb_data = user_data;
}

void
ha_dbus_compat_set_brightness_callback (HaDbusCompat             *compat,
                                        HaDbusBrightnessCallback  callback,
                                        gpointer                  user_data)
{
  g_return_if_fail (compat != NULL);
  compat->bright_cb = callback;
  compat->bright_cb_data = user_data;
}

const char *
ha_dbus_compat_screensaver_xml (void)
{
  return screensaver_introspection_xml;
}

const char *
ha_dbus_compat_power_xml (void)
{
  return power_introspection_xml;
}
