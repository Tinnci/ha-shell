#include "ha-dashboard-model.h"
#include <gio/gio.h>
#include <string.h>

const char *
ha_dashboard_string (JsonObject *object, const char *key)
{
  JsonNode *node = object != NULL ? json_object_get_member (object, key) : NULL;
  return node != NULL && JSON_NODE_HOLDS_VALUE (node) && json_node_get_value_type (node) == G_TYPE_STRING
          ? json_node_get_string (node) : "";
}

gboolean
ha_dashboard_bool (JsonObject *object, const char *key)
{
  JsonNode *node = object != NULL ? json_object_get_member (object, key) : NULL;
  return node != NULL && JSON_NODE_HOLDS_VALUE (node) && json_node_get_value_type (node) == G_TYPE_BOOLEAN
          && json_node_get_boolean (node);
}

JsonArray *
ha_dashboard_array (JsonObject *object, const char *key)
{
  JsonNode *node = object != NULL ? json_object_get_member (object, key) : NULL;
  return node != NULL && JSON_NODE_HOLDS_ARRAY (node) ? json_node_get_array (node) : NULL;
}

JsonObject *
ha_dashboard_object (JsonObject *object, const char *key)
{
  JsonNode *node = object != NULL ? json_object_get_member (object, key) : NULL;
  return node != NULL && JSON_NODE_HOLDS_OBJECT (node) ? json_node_get_object (node) : NULL;
}

static gboolean
valid_id (const char *id)
{
  if (*id == '\0' || strlen (id) > 64)
    return FALSE;
  for (const char *p = id; *p != '\0'; p++)
    if (!g_ascii_isalnum (*p) && *p != '-' && *p != '_')
      return FALSE;
  return TRUE;
}

HaDashboardModel *
ha_dashboard_model_parse (const char *data, GError **error)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_autoptr (GHashTable) ids = g_hash_table_new (g_str_hash, g_str_equal);
  g_autoptr (GHashTable) page_ids = g_hash_table_new (g_str_hash, g_str_equal);
  JsonNode *root;
  JsonObject *object;
  JsonArray *pages;
  HaDashboardModel *model;

  if (!json_parser_load_from_data (parser, data, -1, error))
    return NULL;
  root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    goto invalid;
  object = json_node_get_object (root);
  if (g_strcmp0 (ha_dashboard_string (object, "schema"), "kukui.dashboard/1") != 0)
    goto invalid;
  pages = ha_dashboard_array (object, "pages");
  if (pages == NULL || json_array_get_length (pages) == 0)
    goto invalid;
  for (guint p = 0; p < json_array_get_length (pages); p++) {
    JsonNode *page_node = json_array_get_element (pages, p);
    JsonObject *page;
    JsonArray *cards;
    if (page_node == NULL || !JSON_NODE_HOLDS_OBJECT (page_node))
      goto invalid;
    page = json_node_get_object (page_node);
    cards = ha_dashboard_array (page, "cards");
    const char *page_id = ha_dashboard_string (page, "id");
    if (!valid_id (page_id) || g_hash_table_contains (page_ids, page_id) || cards == NULL || json_array_get_length (cards) > 12)
      goto invalid;
    g_hash_table_add (page_ids, (gpointer) page_id);
    for (guint c = 0; c < json_array_get_length (cards); c++) {
      JsonNode *card_node = json_array_get_element (cards, c);
      JsonObject *card;
      const char *id;
      JsonArray *actions;
      if (card_node == NULL || !JSON_NODE_HOLDS_OBJECT (card_node))
        goto invalid;
      card = json_node_get_object (card_node);
      id = ha_dashboard_string (card, "id");
      if (!valid_id (id) || g_strcmp0 (id, "system") == 0 || g_hash_table_contains (ids, id))
        goto invalid;
      g_hash_table_add (ids, (gpointer) id);
      actions = ha_dashboard_array (card, "actions");
      if (actions == NULL || json_array_get_length (actions) > 8)
        goto invalid;
      for (guint a = 0; a < json_array_get_length (actions); a++) {
        JsonNode *action = json_array_get_element (actions, a);
        if (action == NULL || !JSON_NODE_HOLDS_OBJECT (action) ||
            !valid_id (ha_dashboard_string (json_node_get_object (action), "id")))
          goto invalid;
      }
    }
  }
  model = g_new0 (HaDashboardModel, 1);
  model->root = json_node_copy (root);
  return model;
invalid:
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Invalid dashboard document");
  return NULL;
}

void
ha_dashboard_model_free (HaDashboardModel *model)
{
  if (model == NULL)
    return;
  json_node_free (model->root);
  g_free (model);
}
