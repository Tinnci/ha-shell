#pragma once

#include <gdk/gdk.h>
#include <glib.h>

G_BEGIN_DECLS

typedef struct {
  guint id;
  char *title;
  char *app_id;
  gboolean activated;
  gboolean minimized;
} HaToplevelInfo;

typedef struct _HaToplevelManager HaToplevelManager;

typedef void (*HaToplevelChangedCallback) (HaToplevelManager *mgr, gpointer user_data);

HaToplevelManager *ha_toplevel_manager_new (HaToplevelChangedCallback cb,
                                            gpointer                  user_data);
void ha_toplevel_manager_free (HaToplevelManager *mgr);

gboolean ha_toplevel_manager_start_gdk (HaToplevelManager *mgr, GdkDisplay *display);

GPtrArray *ha_toplevel_manager_list (const HaToplevelManager *mgr);
guint ha_toplevel_manager_get_count (const HaToplevelManager *mgr);
const HaToplevelInfo *ha_toplevel_manager_get_nth (const HaToplevelManager *mgr, guint idx);

void ha_toplevel_manager_activate (HaToplevelManager *mgr, guint id);
void ha_toplevel_manager_close (HaToplevelManager *mgr, guint id);
void ha_toplevel_manager_minimize_all (HaToplevelManager *mgr);

/* Mock helper for headless unit tests */
guint ha_toplevel_manager_add_mock (HaToplevelManager *mgr,
                                    const char        *title,
                                    const char        *app_id,
                                    gboolean           activated);

G_END_DECLS
