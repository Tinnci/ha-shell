#include "toplevel-manager.h"

#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"

#include <stdint.h>
#include <string.h>
#include <wayland-client.h>

#ifdef GDK_WINDOWING_WAYLAND
#include <gdk/wayland/gdkwayland.h>
#endif

typedef struct {
  HaToplevelInfo info;
  struct zwlr_foreign_toplevel_handle_v1 *handle;
  gboolean is_ha_shell;
  gboolean ready;
} ToplevelItem;

struct _HaToplevelManager {
  HaToplevelChangedCallback cb;
  gpointer user_data;
  GPtrArray *all_items;     /* owns ToplevelItem* */
  GPtrArray *visible_items; /* non-owning HaToplevelInfo* */
  guint next_id;

  struct wl_display *wl_display;
  struct wl_registry *registry;
  struct wl_seat *seat;
  struct zwlr_foreign_toplevel_manager_v1 *manager;
};

static void
free_toplevel_item (gpointer data)
{
  ToplevelItem *item = data;
  if (item == NULL)
    return;
  if (item->handle != NULL) {
    zwlr_foreign_toplevel_handle_v1_destroy (item->handle);
    item->handle = NULL;
  }
  g_free (item->info.title);
  g_free (item->info.app_id);
  g_free (item);
}

static gboolean
app_id_is_self (const char *app_id)
{
  g_autofree char *low = NULL;
  if (app_id == NULL || *app_id == '\0')
    return FALSE;
  low = g_ascii_strdown (app_id, -1);
  return strcmp (low, "io.github.tinnci.hashell") == 0 ||
         strstr (low, "ha-shell") != NULL;
}

static void
rebuild_visible_list (HaToplevelManager *mgr)
{
  g_ptr_array_set_size (mgr->visible_items, 0);
  for (guint i = 0; i < mgr->all_items->len; i++) {
    ToplevelItem *item = g_ptr_array_index (mgr->all_items, i);
    if (!item->ready || item->is_ha_shell)
      continue;
    g_ptr_array_add (mgr->visible_items, &item->info);
  }
}

static void
emit_changed (HaToplevelManager *mgr)
{
  rebuild_visible_list (mgr);
  if (mgr->cb != NULL)
    mgr->cb (mgr, mgr->user_data);
}

static ToplevelItem *
find_item_by_id (const HaToplevelManager *mgr, guint id)
{
  for (guint i = 0; i < mgr->all_items->len; i++) {
    ToplevelItem *item = g_ptr_array_index (mgr->all_items, i);
    if (item->info.id == id)
      return item;
  }
  return NULL;
}

typedef struct {
  HaToplevelManager *mgr;
  guint item_id;
} HandleHook;

static void
on_handle_title (void *data,
                 struct zwlr_foreign_toplevel_handle_v1 *handle,
                 const char *title)
{
  HandleHook *hook = data;
  ToplevelItem *item;
  (void) handle;
  if (hook == NULL || hook->mgr == NULL)
    return;
  item = find_item_by_id (hook->mgr, hook->item_id);
  if (item == NULL)
    return;
  g_free (item->info.title);
  item->info.title = g_strdup (title != NULL ? title : "");
}

static void
on_handle_app_id (void *data,
                  struct zwlr_foreign_toplevel_handle_v1 *handle,
                  const char *app_id)
{
  HandleHook *hook = data;
  ToplevelItem *item;
  (void) handle;
  if (hook == NULL || hook->mgr == NULL)
    return;
  item = find_item_by_id (hook->mgr, hook->item_id);
  if (item == NULL)
    return;
  g_free (item->info.app_id);
  item->info.app_id = g_strdup (app_id != NULL ? app_id : "");
  item->is_ha_shell = app_id_is_self (item->info.app_id);
}

static void
on_handle_output_enter (void *data,
                        struct zwlr_foreign_toplevel_handle_v1 *handle,
                        struct wl_output *output)
{
  (void) data;
  (void) handle;
  (void) output;
}

static void
on_handle_output_leave (void *data,
                        struct zwlr_foreign_toplevel_handle_v1 *handle,
                        struct wl_output *output)
{
  (void) data;
  (void) handle;
  (void) output;
}

static void
on_handle_state (void *data,
                 struct zwlr_foreign_toplevel_handle_v1 *handle,
                 struct wl_array *state)
{
  HandleHook *hook = data;
  ToplevelItem *item;
  uint32_t *entry;
  gboolean activated = FALSE;
  gboolean minimized = FALSE;

  (void) handle;
  if (hook == NULL || hook->mgr == NULL || state == NULL)
    return;
  item = find_item_by_id (hook->mgr, hook->item_id);
  if (item == NULL)
    return;

  wl_array_for_each (entry, state) {
    if (*entry == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED)
      activated = TRUE;
    else if (*entry == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED)
      minimized = TRUE;
  }

  item->info.activated = activated;
  item->info.minimized = minimized;
}

static void
on_handle_done (void *data, struct zwlr_foreign_toplevel_handle_v1 *handle)
{
  HandleHook *hook = data;
  ToplevelItem *item;
  (void) handle;
  if (hook == NULL || hook->mgr == NULL)
    return;
  item = find_item_by_id (hook->mgr, hook->item_id);
  if (item != NULL)
    item->ready = TRUE;
  emit_changed (hook->mgr);
}

static void
on_handle_closed (void *data, struct zwlr_foreign_toplevel_handle_v1 *handle)
{
  HandleHook *hook = data;
  HaToplevelManager *mgr;
  guint id;
  (void) handle;
  if (hook == NULL)
    return;
  mgr = hook->mgr;
  id = hook->item_id;
  g_free (hook);

  if (mgr != NULL) {
    for (guint i = 0; i < mgr->all_items->len; i++) {
      ToplevelItem *item = g_ptr_array_index (mgr->all_items, i);
      if (item->info.id == id) {
        g_ptr_array_remove_index (mgr->all_items, i);
        break;
      }
    }
    emit_changed (mgr);
  }
}

static void
on_handle_parent (void *data,
                  struct zwlr_foreign_toplevel_handle_v1 *handle,
                  struct zwlr_foreign_toplevel_handle_v1 *parent)
{
  (void) data;
  (void) handle;
  (void) parent;
}

static const struct zwlr_foreign_toplevel_handle_v1_listener toplevel_handle_listener = {
  .title = on_handle_title,
  .app_id = on_handle_app_id,
  .output_enter = on_handle_output_enter,
  .output_leave = on_handle_output_leave,
  .state = on_handle_state,
  .done = on_handle_done,
  .closed = on_handle_closed,
  .parent = on_handle_parent,
};

static void
on_manager_toplevel (void *data,
                     struct zwlr_foreign_toplevel_manager_v1 *manager,
                     struct zwlr_foreign_toplevel_handle_v1 *handle)
{
  HaToplevelManager *mgr = data;
  ToplevelItem *item;
  HandleHook *hook;
  (void) manager;

  if (mgr == NULL || handle == NULL)
    return;

  item = g_new0 (ToplevelItem, 1);
  item->info.id = mgr->next_id++;
  item->info.title = g_strdup ("");
  item->info.app_id = g_strdup ("");
  item->handle = handle;
  g_ptr_array_add (mgr->all_items, item);

  hook = g_new0 (HandleHook, 1);
  hook->mgr = mgr;
  hook->item_id = item->info.id;
  zwlr_foreign_toplevel_handle_v1_set_user_data (handle, hook);
  zwlr_foreign_toplevel_handle_v1_add_listener (handle, &toplevel_handle_listener, hook);
}

static void
on_manager_finished (void *data, struct zwlr_foreign_toplevel_manager_v1 *manager)
{
  HaToplevelManager *mgr = data;
  (void) manager;
  if (mgr == NULL)
    return;
  if (mgr->manager != NULL) {
    zwlr_foreign_toplevel_manager_v1_destroy (mgr->manager);
    mgr->manager = NULL;
  }
  for (guint i = 0; i < mgr->all_items->len; i++) {
    ToplevelItem *item = g_ptr_array_index (mgr->all_items, i);
    if (item->handle != NULL)
      g_free (zwlr_foreign_toplevel_handle_v1_get_user_data (item->handle));
  }
  g_ptr_array_set_size (mgr->all_items, 0);
  emit_changed (mgr);
}

static const struct zwlr_foreign_toplevel_manager_v1_listener toplevel_manager_listener = {
  .toplevel = on_manager_toplevel,
  .finished = on_manager_finished,
};

static void
on_registry_global (void *data,
                    struct wl_registry *registry,
                    uint32_t name,
                    const char *interface,
                    uint32_t version)
{
  HaToplevelManager *mgr = data;
  if (mgr == NULL || interface == NULL)
    return;

  if (strcmp (interface, wl_seat_interface.name) == 0 && mgr->seat == NULL) {
    mgr->seat = wl_registry_bind (registry, name, &wl_seat_interface, 1);
  } else if (strcmp (interface, zwlr_foreign_toplevel_manager_v1_interface.name) == 0 &&
             mgr->manager == NULL) {
    uint32_t bind_ver = version < 3 ? version : 3;
    mgr->manager = wl_registry_bind (registry,
                                     name,
                                     &zwlr_foreign_toplevel_manager_v1_interface,
                                     bind_ver);
    zwlr_foreign_toplevel_manager_v1_add_listener (mgr->manager,
                                                   &toplevel_manager_listener,
                                                   mgr);
  }
}

static void
on_registry_global_remove (void *data, struct wl_registry *registry, uint32_t name)
{
  (void) data;
  (void) registry;
  (void) name;
}

static const struct wl_registry_listener registry_listener = {
  .global = on_registry_global,
  .global_remove = on_registry_global_remove,
};

HaToplevelManager *
ha_toplevel_manager_new (HaToplevelChangedCallback cb, gpointer user_data)
{
  HaToplevelManager *mgr = g_new0 (HaToplevelManager, 1);
  mgr->cb = cb;
  mgr->user_data = user_data;
  mgr->all_items = g_ptr_array_new_with_free_func (free_toplevel_item);
  mgr->visible_items = g_ptr_array_new ();
  mgr->next_id = 1;
  return mgr;
}

void
ha_toplevel_manager_free (HaToplevelManager *mgr)
{
  if (mgr == NULL)
    return;

  if (mgr->all_items != NULL) {
    for (guint i = 0; i < mgr->all_items->len; i++) {
      ToplevelItem *item = g_ptr_array_index (mgr->all_items, i);
      if (item->handle != NULL)
        g_free (zwlr_foreign_toplevel_handle_v1_get_user_data (item->handle));
    }
    g_clear_pointer (&mgr->all_items, g_ptr_array_unref);
  }
  g_clear_pointer (&mgr->visible_items, g_ptr_array_unref);

  if (mgr->manager != NULL) {
    zwlr_foreign_toplevel_manager_v1_stop (mgr->manager);
    zwlr_foreign_toplevel_manager_v1_destroy (mgr->manager);
    mgr->manager = NULL;
  }
  if (mgr->seat != NULL) {
    wl_seat_destroy (mgr->seat);
    mgr->seat = NULL;
  }
  if (mgr->registry != NULL) {
    wl_registry_destroy (mgr->registry);
    mgr->registry = NULL;
  }
  if (mgr->wl_display != NULL)
    wl_display_flush (mgr->wl_display);
  g_free (mgr);
}

gboolean
ha_toplevel_manager_start_gdk (HaToplevelManager *mgr, GdkDisplay *display)
{
#ifdef GDK_WINDOWING_WAYLAND
  g_return_val_if_fail (mgr != NULL, FALSE);
  if (mgr->manager != NULL)
    return TRUE;
  if (display == NULL || !GDK_IS_WAYLAND_DISPLAY (display))
    return FALSE;

  mgr->wl_display = gdk_wayland_display_get_wl_display (display);
  if (mgr->wl_display == NULL)
    return FALSE;

  mgr->registry = wl_display_get_registry (mgr->wl_display);
  if (mgr->registry == NULL)
    return FALSE;

  wl_registry_add_listener (mgr->registry, &registry_listener, mgr);
  wl_display_roundtrip (mgr->wl_display);
  wl_display_roundtrip (mgr->wl_display);
  return mgr->manager != NULL;
#else
  (void) mgr;
  (void) display;
  return FALSE;
#endif
}

GPtrArray *
ha_toplevel_manager_list (const HaToplevelManager *mgr)
{
  g_return_val_if_fail (mgr != NULL, NULL);
  return mgr->visible_items;
}

guint
ha_toplevel_manager_get_count (const HaToplevelManager *mgr)
{
  if (mgr == NULL || mgr->visible_items == NULL)
    return 0;
  return mgr->visible_items->len;
}

const HaToplevelInfo *
ha_toplevel_manager_get_nth (const HaToplevelManager *mgr, guint idx)
{
  if (mgr == NULL || mgr->visible_items == NULL || idx >= mgr->visible_items->len)
    return NULL;
  return g_ptr_array_index (mgr->visible_items, idx);
}

void
ha_toplevel_manager_activate (HaToplevelManager *mgr, guint id)
{
  ToplevelItem *item;
  g_return_if_fail (mgr != NULL);

  item = find_item_by_id (mgr, id);
  if (item == NULL)
    return;

  if (item->handle != NULL) {
    if (item->info.minimized)
      zwlr_foreign_toplevel_handle_v1_unset_minimized (item->handle);
    if (mgr->seat != NULL)
      zwlr_foreign_toplevel_handle_v1_activate (item->handle, mgr->seat);
    if (mgr->wl_display != NULL)
      wl_display_flush (mgr->wl_display);
    return;
  }

  for (guint i = 0; i < mgr->all_items->len; i++) {
    ToplevelItem *it = g_ptr_array_index (mgr->all_items, i);
    it->info.activated = (it->info.id == id);
    if (it->info.id == id)
      it->info.minimized = FALSE;
  }
  emit_changed (mgr);
}

void
ha_toplevel_manager_close (HaToplevelManager *mgr, guint id)
{
  ToplevelItem *item;
  g_return_if_fail (mgr != NULL);

  item = find_item_by_id (mgr, id);
  if (item == NULL)
    return;

  if (item->handle != NULL) {
    zwlr_foreign_toplevel_handle_v1_close (item->handle);
    if (mgr->wl_display != NULL)
      wl_display_flush (mgr->wl_display);
    return;
  }

  for (guint i = 0; i < mgr->all_items->len; i++) {
    if (g_ptr_array_index (mgr->all_items, i) == item) {
      g_ptr_array_remove_index (mgr->all_items, i);
      break;
    }
  }
  emit_changed (mgr);
}

void
ha_toplevel_manager_minimize_all (HaToplevelManager *mgr)
{
  gboolean had_wayland = FALSE;
  gboolean changed_mock = FALSE;

  g_return_if_fail (mgr != NULL);

  for (guint i = 0; i < mgr->all_items->len; i++) {
    ToplevelItem *item = g_ptr_array_index (mgr->all_items, i);
    if (item->is_ha_shell)
      continue;
    if (item->handle != NULL) {
      had_wayland = TRUE;
      if (!item->info.minimized)
        zwlr_foreign_toplevel_handle_v1_set_minimized (item->handle);
    } else {
      if (!item->info.minimized || item->info.activated) {
        item->info.minimized = TRUE;
        item->info.activated = FALSE;
        changed_mock = TRUE;
      }
    }
  }

  if (had_wayland && mgr->wl_display != NULL)
    wl_display_flush (mgr->wl_display);
  if (changed_mock)
    emit_changed (mgr);
}

guint
ha_toplevel_manager_add_mock (HaToplevelManager *mgr,
                              const char        *title,
                              const char        *app_id,
                              gboolean           activated)
{
  ToplevelItem *item;
  g_return_val_if_fail (mgr != NULL, 0);

  item = g_new0 (ToplevelItem, 1);
  item->info.id = mgr->next_id++;
  item->info.title = g_strdup (title != NULL ? title : "");
  item->info.app_id = g_strdup (app_id != NULL ? app_id : "");
  item->info.activated = activated;
  item->is_ha_shell = app_id_is_self (item->info.app_id);
  item->ready = TRUE;
  g_ptr_array_add (mgr->all_items, item);
  emit_changed (mgr);
  return item->info.id;
}
