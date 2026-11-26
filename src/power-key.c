#include "power-key.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#ifdef __linux__
#include <glib-unix.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#endif

struct _HaPowerKey {
  guint double_press_ms;
  HaPowerKeyCallback callback;
  gpointer user_data;
  guint timer_id;
  int evdev_fd;
  guint evdev_watch_id;
};

static gboolean
on_single_timeout (gpointer user_data)
{
  HaPowerKey *pk = user_data;
  pk->timer_id = 0;
  if (pk->callback != NULL)
    pk->callback (HA_POWER_KEY_EVENT_SINGLE, pk->user_data);
  return G_SOURCE_REMOVE;
}

HaPowerKey *
ha_power_key_new (guint double_press_ms,
                  HaPowerKeyCallback callback,
                  gpointer user_data)
{
  HaPowerKey *pk = g_new0 (HaPowerKey, 1);
  pk->double_press_ms = double_press_ms > 0 ? double_press_ms : 450;
  pk->callback = callback;
  pk->user_data = user_data;
  pk->evdev_fd = -1;
  return pk;
}

void
ha_power_key_free (HaPowerKey *pk)
{
  if (pk == NULL)
    return;
  if (pk->timer_id > 0) {
    g_source_remove (pk->timer_id);
    pk->timer_id = 0;
  }
  if (pk->evdev_watch_id > 0) {
    g_source_remove (pk->evdev_watch_id);
    pk->evdev_watch_id = 0;
  }
  if (pk->evdev_fd >= 0) {
    close (pk->evdev_fd);
    pk->evdev_fd = -1;
  }
  g_free (pk);
}

void
ha_power_key_feed_press (HaPowerKey *pk)
{
  if (pk == NULL)
    return;

  if (pk->timer_id == 0) {
    pk->timer_id = g_timeout_add (pk->double_press_ms, on_single_timeout, pk);
    return;
  }

  g_source_remove (pk->timer_id);
  pk->timer_id = 0;
  if (pk->callback != NULL)
    pk->callback (HA_POWER_KEY_EVENT_DOUBLE, pk->user_data);
}

#ifdef __linux__
static gboolean
on_evdev_io (gint fd, GIOCondition condition, gpointer user_data)
{
  HaPowerKey *pk = user_data;
  struct input_event ev;

  if ((condition & G_IO_IN) != 0) {
    for (;;) {
      ssize_t n = read (fd, &ev, sizeof (ev));
      if (n == (ssize_t) sizeof (ev)) {
        if (ev.type == EV_KEY && ev.code == KEY_POWER && ev.value == 1)
          ha_power_key_feed_press (pk);
      } else {
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
          break;
        break;
      }
    }
  }

  if ((condition & (G_IO_ERR | G_IO_HUP | G_IO_NVAL)) != 0) {
    pk->evdev_watch_id = 0;
    if (pk->evdev_fd >= 0) {
      close (pk->evdev_fd);
      pk->evdev_fd = -1;
    }
    return G_SOURCE_REMOVE;
  }

  return G_SOURCE_CONTINUE;
}
#endif

gboolean
ha_power_key_start_evdev_dir (HaPowerKey *pk, const char *input_dir)
{
#ifdef __linux__
  g_autoptr (GDir) dir = NULL;
  const char *name;

  if (pk == NULL || input_dir == NULL)
    return FALSE;
  if (pk->evdev_fd >= 0)
    return TRUE;

  dir = g_dir_open (input_dir, 0, NULL);
  if (dir == NULL)
    return FALSE;

  while ((name = g_dir_read_name (dir)) != NULL) {
    g_autofree char *path = NULL;
    char dev_name[128] = { 0 };
    int fd;

    if (!g_str_has_prefix (name, "event"))
      continue;

    path = g_build_filename (input_dir, name, NULL);
    fd = open (path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
      continue;

    if (ioctl (fd, EVIOCGNAME (sizeof (dev_name) - 1), dev_name) >= 0 &&
        strstr (dev_name, "cros_ec_buttons") != NULL) {
      pk->evdev_fd = fd;
      pk->evdev_watch_id = g_unix_fd_add (fd,
                                          G_IO_IN | G_IO_ERR | G_IO_HUP,
                                          on_evdev_io,
                                          pk);
      g_message ("ha-power-key: watching %s (%s)", path, dev_name);
      return TRUE;
    }
    close (fd);
  }
  return FALSE;
#else
  (void) pk;
  (void) input_dir;
  return FALSE;
#endif
}

gboolean
ha_power_key_start_evdev (HaPowerKey *pk)
{
  return ha_power_key_start_evdev_dir (pk, "/dev/input");
}
