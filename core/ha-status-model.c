#include "ha-status-model.h"

#include <json-glib/json-glib.h>

static void
status_row_clear (HaStatusRow *row)
{
  g_clear_pointer (&row->status, g_free);
  g_clear_pointer (&row->summary, g_free);
  g_clear_pointer (&row->detail, g_free);
}

static void
status_row_set (HaStatusRow *row,
                const char  *status,
                const char  *summary,
                const char  *detail)
{
  row->status = g_strdup (status);
  row->summary = g_strdup (summary);
  row->detail = g_strdup (detail);
}

static void
status_row_copy (HaStatusRow       *row,
                 const HaStatusRow *source)
{
  status_row_set (row, source->status, source->summary, source->detail);
}

static void
status_voice_motion_clear (HaStatusVoiceMotion *motion)
{
  motion->specified = FALSE;
  g_clear_pointer (&motion->profile, g_free);
  g_clear_pointer (&motion->css_class, g_free);
  motion->animated = FALSE;
}

static void
status_voice_motion_set_missing (HaStatusVoiceMotion *motion)
{
  status_voice_motion_clear (motion);
  motion->profile = g_strdup ("idle");
  motion->css_class = g_strdup ("voice-idle");
}

static void
status_action_free (HaStatusAction *action)
{
  if (action == NULL)
    return;

  g_clear_pointer (&action->action_id, g_free);
  g_clear_pointer (&action->label, g_free);
  g_clear_pointer (&action->endpoint, g_free);
  g_clear_pointer (&action->icon_name, g_free);
  g_free (action);
}

static GPtrArray *
status_action_array_new (void)
{
  return g_ptr_array_new_with_free_func ((GDestroyNotify) status_action_free);
}

static void
status_block_free (HaStatusBlock *block)
{
  if (block == NULL)
    return;

  g_clear_pointer (&block->block_id, g_free);
  status_row_clear (&block->row);
  g_free (block);
}

static GPtrArray *
status_block_array_new (void)
{
  return g_ptr_array_new_with_free_func ((GDestroyNotify) status_block_free);
}

static gboolean
json_node_is_string (JsonNode *node)
{
  return node != NULL &&
         JSON_NODE_HOLDS_VALUE (node) &&
         json_node_get_value_type (node) == G_TYPE_STRING;
}

static char *
json_object_dup_string_member_or (JsonObject *object,
                                  const char *member,
                                  const char *fallback)
{
  JsonNode *node;

  if (object == NULL || !json_object_has_member (object, member))
    return g_strdup (fallback);

  node = json_object_get_member (object, member);
  if (!json_node_is_string (node))
    return g_strdup (fallback);

  return json_node_dup_string (node);
}

static gint64
json_object_get_int64_member_or (JsonObject *object,
                                 const char *member,
                                 gint64      fallback)
{
  JsonNode *node;
  const char *value;
  char *endptr = NULL;
  gint64 parsed;

  if (object == NULL || !json_object_has_member (object, member))
    return fallback;

  node = json_object_get_member (object, member);
  if (node != NULL && JSON_NODE_HOLDS_VALUE (node)) {
    GType value_type = json_node_get_value_type (node);

    if (value_type == G_TYPE_INT64 || value_type == G_TYPE_INT || value_type == G_TYPE_DOUBLE)
      return json_node_get_int (node);
  }
  if (!json_node_is_string (node))
    return fallback;

  value = json_node_get_string (node);
  if (value == NULL || *value == '\0')
    return fallback;

  parsed = g_ascii_strtoll (value, &endptr, 10);
  if (endptr == value)
    return fallback;
  return parsed;
}

static gboolean
json_object_get_boolean_member_or (JsonObject *object,
                                   const char *member,
                                   gboolean    fallback)
{
  JsonNode *node;

  if (object == NULL || !json_object_has_member (object, member))
    return fallback;

  node = json_object_get_member (object, member);
  if (node == NULL || !JSON_NODE_HOLDS_VALUE (node))
    return fallback;
  if (json_node_get_value_type (node) != G_TYPE_BOOLEAN)
    return fallback;
  return json_node_get_boolean (node);
}

static JsonObject *
json_object_get_object_member_or_null (JsonObject *object,
                                       const char *member)
{
  JsonNode *node;

  if (object == NULL || !json_object_has_member (object, member))
    return NULL;

  node = json_object_get_member (object, member);
  if (node == NULL || !JSON_NODE_HOLDS_OBJECT (node))
    return NULL;

  return json_node_get_object (node);
}

static JsonArray *
json_object_get_array_member_or_null (JsonObject *object,
                                      const char *member)
{
  JsonNode *node;

  if (object == NULL || !json_object_has_member (object, member))
    return NULL;

  node = json_object_get_member (object, member);
  if (node == NULL || !JSON_NODE_HOLDS_ARRAY (node))
    return NULL;

  return json_node_get_array (node);
}

static JsonObject *
find_block_object (JsonObject *root,
                   const char *block_id)
{
  JsonArray *blocks = json_object_get_array_member_or_null (root, "blocks");
  guint index;

  if (blocks == NULL)
    return NULL;

  for (index = 0; index < json_array_get_length (blocks); index++) {
    JsonNode *node = json_array_get_element (blocks, index);
    JsonObject *block;
    g_autofree char *id = NULL;

    if (node == NULL || !JSON_NODE_HOLDS_OBJECT (node))
      continue;
    block = json_node_get_object (node);
    id = json_object_dup_string_member_or (block, "id", "");
    if (g_strcmp0 (id, block_id) == 0)
      return block;
  }

  return NULL;
}

static JsonObject *
json_model_row_object (JsonObject *root,
                       const char *row_id)
{
  JsonObject *rows = json_object_get_object_member_or_null (root, "rows");
  JsonObject *row = json_object_get_object_member_or_null (rows, row_id);

  if (row != NULL)
    return row;
  return find_block_object (root, row_id);
}

static void
load_json_row (HaStatusRow          *row,
               JsonObject           *object,
               const char           *default_status,
               const char           *default_summary)
{
  row->status = json_object_dup_string_member_or (object, "status", default_status);
  row->summary = json_object_dup_string_member_or (object, "summary", default_summary);
  row->detail = json_object_dup_string_member_or (object, "detail", "");
}

static HaStatusBlock *
status_block_new_from_json (JsonObject *object)
{
  HaStatusBlock *block;
  g_autofree char *block_id = NULL;

  if (object == NULL)
    return NULL;

  block_id = json_object_dup_string_member_or (object, "id", "");
  if (block_id == NULL || *block_id == '\0')
    return NULL;

  block = g_new0 (HaStatusBlock, 1);
  block->block_id = g_steal_pointer (&block_id);
  load_json_row (&block->row, object, "error", "");
  block->priority = (gint) json_object_get_int64_member_or (object, "priority", 0);
  return block;
}

static HaStatusBlock *
status_block_new_from_row (const char        *block_id,
                           const HaStatusRow *row,
                           gint               priority)
{
  HaStatusBlock *block = g_new0 (HaStatusBlock, 1);

  block->block_id = g_strdup (block_id);
  status_row_copy (&block->row, row);
  block->priority = priority;
  return block;
}

static gint
priority_for_status (const char *status)
{
  if (g_strcmp0 (status, "error") == 0)
    return 300;
  if (g_strcmp0 (status, "warning") == 0)
    return 200;
  return 100;
}

static void
load_fixed_blocks (HaStatusModel *model)
{
  g_clear_pointer (&model->blocks, g_ptr_array_unref);
  model->blocks = status_block_array_new ();
  g_ptr_array_add (model->blocks,
                   status_block_new_from_row ("docker", &model->docker, priority_for_status (model->docker.status)));
  g_ptr_array_add (model->blocks,
                   status_block_new_from_row ("homeassistant",
                                              &model->homeassistant,
                                              priority_for_status (model->homeassistant.status)));
  g_ptr_array_add (model->blocks,
                   status_block_new_from_row ("voice", &model->voice, priority_for_status (model->voice.status)));
  g_ptr_array_add (model->blocks,
                   status_block_new_from_row ("environment",
                                              &model->environment,
                                              priority_for_status (model->environment.status)));
}

static gboolean
json_model_has_required_rows (JsonObject *root)
{
  return json_model_row_object (root, "docker") != NULL &&
         json_model_row_object (root, "homeassistant") != NULL &&
         json_model_row_object (root, "voice") != NULL &&
         json_model_row_object (root, "environment") != NULL;
}

static void
load_json_blocks (HaStatusModel *model,
                  JsonObject    *root)
{
  JsonArray *blocks = json_object_get_array_member_or_null (root, "blocks");
  guint index;

  g_clear_pointer (&model->blocks, g_ptr_array_unref);
  model->blocks = status_block_array_new ();
  if (blocks == NULL) {
    load_fixed_blocks (model);
    return;
  }

  for (index = 0; index < json_array_get_length (blocks); index++) {
    JsonNode *node = json_array_get_element (blocks, index);
    HaStatusBlock *block;

    if (node == NULL || !JSON_NODE_HOLDS_OBJECT (node))
      continue;

    block = status_block_new_from_json (json_node_get_object (node));
    if (block != NULL)
      g_ptr_array_add (model->blocks, block);
  }

  if (model->blocks->len == 0)
    load_fixed_blocks (model);
}

static void
load_json_actions (HaStatusModel *model,
                   JsonObject    *root)
{
  JsonArray *actions = json_object_get_array_member_or_null (root, "actions");
  guint index;

  model->actions = status_action_array_new ();
  if (actions == NULL)
    return;

  for (index = 0; index < json_array_get_length (actions); index++) {
    JsonNode *node = json_array_get_element (actions, index);
    JsonObject *object;
    HaStatusAction *action;

    if (node == NULL || !JSON_NODE_HOLDS_OBJECT (node))
      continue;

    object = json_node_get_object (node);
    action = g_new0 (HaStatusAction, 1);
    action->action_id = json_object_dup_string_member_or (object, "id", "");
    action->label = json_object_dup_string_member_or (object, "label", "");
    action->endpoint = json_object_dup_string_member_or (object, "endpoint", "");
    action->icon_name = json_object_dup_string_member_or (object, "icon_name", "");

    if (action->action_id == NULL || *action->action_id == '\0' ||
        action->endpoint == NULL || *action->endpoint == '\0') {
      status_action_free (action);
      continue;
    }

    g_ptr_array_add (model->actions, action);
  }
}

static void
load_json_voice_motion (HaStatusModel *model,
                        JsonObject    *voice_activity)
{
  JsonObject *motion = json_object_get_object_member_or_null (voice_activity, "motion");
  g_autofree char *profile = NULL;

  status_voice_motion_set_missing (&model->voice_motion);
  if (motion == NULL)
    return;

  profile = json_object_dup_string_member_or (motion, "profile", "");
  if (profile == NULL || *profile == '\0')
    return;

  status_voice_motion_clear (&model->voice_motion);
  model->voice_motion.specified = TRUE;
  model->voice_motion.profile = g_steal_pointer (&profile);
  model->voice_motion.css_class = json_object_dup_string_member_or (motion, "css_class", "");
  model->voice_motion.animated = json_object_get_boolean_member_or (motion, "animated", FALSE);
}

static char *
read_key (GKeyFile   *file,
          const char *group,
          const char *key,
          const char *fallback)
{
  g_autoptr (GError) error = NULL;
  char *value = g_key_file_get_string (file, group, key, &error);

  if (value != NULL)
    return value;
  return g_strdup (fallback);
}

static gint64
read_int64_key (GKeyFile   *file,
                const char *group,
                const char *key,
                gint64      fallback)
{
  g_autofree char *value = read_key (file, group, key, "");
  char *endptr = NULL;
  gint64 parsed;

  if (value == NULL || *value == '\0')
    return fallback;

  parsed = g_ascii_strtoll (value, &endptr, 10);
  if (endptr == value)
    return fallback;
  return parsed;
}

static void
load_missing_status (HaStatusModel          *model,
                     const HaStatusFallbacks *fallbacks)
{
  model->loaded = FALSE;
  status_row_set (&model->system, "error", fallbacks->service_disconnected, "");
  status_row_set (&model->docker, "error", fallbacks->wait_docker, fallbacks->agent_missing);
  status_row_set (&model->homeassistant, "error", fallbacks->ha_wait, fallbacks->rest_not_connected);
  status_row_set (&model->voice, "warning", fallbacks->wait_voice, fallbacks->voice_detail);
  status_row_set (&model->voice_audio, "warning", fallbacks->unavailable, "");
  status_row_set (&model->environment, "warning", fallbacks->wait_environment, fallbacks->environment_detail);
  status_row_set (&model->voice_event, "warning", "", "");
  model->voice_event_phase = g_strdup ("idle");
  model->voice_event_active = FALSE;
  status_voice_motion_set_missing (&model->voice_motion);
  model->focused_block_id = NULL;
  model->actions = status_action_array_new ();
  model->blocks = status_block_array_new ();
  model->updated = g_strdup (fallbacks->not_updated);
  load_fixed_blocks (model);
}

static void
load_file_status (HaStatusModel          *model,
                  GKeyFile               *file,
                  const HaStatusFallbacks *fallbacks,
                  gint64                  current_ms)
{
  gint64 voice_event_expires_ms;

  model->loaded = TRUE;
  model->system.status = read_key (file, "system", "status", "error");
  model->system.summary = read_key (file, "system", "summary", fallbacks->unavailable);
  model->system.detail = g_strdup ("");
  model->docker.status = read_key (file, "docker", "status", "error");
  model->docker.summary = read_key (file, "docker", "summary", fallbacks->unavailable);
  model->docker.detail = read_key (file, "docker", "detail", "");
  model->homeassistant.status = read_key (file, "homeassistant", "status", "error");
  model->homeassistant.summary = read_key (file, "homeassistant", "summary", fallbacks->unavailable);
  model->homeassistant.detail = read_key (file, "homeassistant", "detail", "");
  model->voice.status = read_key (file, "voice", "status", "error");
  model->voice.summary = read_key (file, "voice", "summary", fallbacks->unavailable);
  model->voice.detail = read_key (file, "voice", "detail", "");
  model->voice_audio.status = read_key (file, "voice_audio", "status", "warning");
  model->voice_audio.summary = read_key (file, "voice_audio", "summary", fallbacks->unavailable);
  model->voice_audio.detail = read_key (file, "voice_audio", "detail", "");
  model->voice_event.status = read_key (file, "voice_event", "status", "ok");
  model->voice_event.summary = read_key (file, "voice_event", "summary", "");
  model->voice_event.detail = read_key (file, "voice_event", "detail", "");
  model->voice_event_phase = read_key (file, "voice_event", "phase", "idle");
  model->voice_event_source = read_key (file, "voice_event", "source", "");
  model->voice_event_transcript = read_key (file, "voice_event", "transcript", "");
  model->voice_event_response = read_key (file, "voice_event", "response", "");
  model->voice_event_corr_id = read_key (file, "voice_event", "corr_id", "");
  {
    g_autofree char *is_final_str = read_key (file, "voice_event", "is_final", "false");
    model->voice_event_is_final = g_ascii_strcasecmp (is_final_str, "true") == 0 ||
                                  g_strcmp0 (is_final_str, "1") == 0;
  }
  voice_event_expires_ms = read_int64_key (file, "voice_event", "expires_ms", 0);
  model->voice_event_expires_ms = voice_event_expires_ms;
  model->voice_event_active = voice_event_expires_ms > current_ms;
  status_voice_motion_set_missing (&model->voice_motion);
  model->focused_block_id = NULL;
  model->actions = status_action_array_new ();
  model->environment.status = read_key (file, "environment", "status", "warning");
  model->environment.summary = read_key (file, "environment", "summary", fallbacks->unavailable);
  model->environment.detail = read_key (file, "environment", "detail", "");
  model->updated = read_key (file, "system", "updated", fallbacks->unknown);
  load_fixed_blocks (model);
}

static void
apply_voice_activity_object (HaStatusModel *model,
                             JsonObject    *voice_activity,
                             gint64         current_ms)
{
  gint64 voice_event_expires_ms = 0;

  status_row_clear (&model->voice_event);
  g_clear_pointer (&model->voice_event_phase, g_free);
  g_clear_pointer (&model->voice_event_source, g_free);
  g_clear_pointer (&model->voice_event_transcript, g_free);
  g_clear_pointer (&model->voice_event_response, g_free);
  g_clear_pointer (&model->voice_event_corr_id, g_free);

  load_json_row (&model->voice_event, voice_activity, "ok", "");
  model->voice_event_phase = json_object_dup_string_member_or (voice_activity, "phase", "idle");
  model->voice_event_source = json_object_dup_string_member_or (voice_activity, "source", "");
  model->voice_event_transcript = json_object_dup_string_member_or (voice_activity, "transcript", "");
  model->voice_event_response = json_object_dup_string_member_or (voice_activity, "response", "");
  model->voice_event_corr_id = json_object_dup_string_member_or (voice_activity, "corr_id", "");
  model->voice_event_is_final = json_object_get_boolean_member_or (voice_activity, "is_final", FALSE);
  voice_event_expires_ms = json_object_get_int64_member_or (voice_activity, "expires_ms", 0);
  model->voice_event_expires_ms = voice_event_expires_ms;
  model->voice_event_active = voice_event_expires_ms > current_ms;
  load_json_voice_motion (model, voice_activity);
}

static gboolean
load_json_status (HaStatusModel          *model,
                  const char             *path,
                  const HaStatusFallbacks *fallbacks,
                  gint64                  current_ms)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_autoptr (GError) error = NULL;
  JsonNode *root_node;
  JsonObject *root;
  JsonObject *system;
  JsonObject *voice_activity;
  JsonObject *ambient;

  if (path == NULL || *path == '\0')
    return FALSE;

  if (!json_parser_load_from_file (parser, path, &error))
    return FALSE;

  root_node = json_parser_get_root (parser);
  if (root_node == NULL || !JSON_NODE_HOLDS_OBJECT (root_node))
    return FALSE;

  root = json_node_get_object (root_node);
  if (!json_model_has_required_rows (root))
    return FALSE;

  model->loaded = TRUE;
  system = json_object_get_object_member_or_null (root, "system");
  load_json_row (&model->system, system, "error", fallbacks->unavailable);
  model->updated = json_object_dup_string_member_or (system, "updated", fallbacks->unknown);
  load_json_row (&model->docker,
                 json_model_row_object (root, "docker"),
                 "error",
                 fallbacks->unavailable);
  load_json_row (&model->homeassistant,
                 json_model_row_object (root, "homeassistant"),
                 "error",
                 fallbacks->unavailable);
  load_json_row (&model->voice,
                 json_model_row_object (root, "voice"),
                 "error",
                 fallbacks->unavailable);
  load_json_row (&model->environment,
                 json_model_row_object (root, "environment"),
                 "warning",
                 fallbacks->unavailable);

  voice_activity = json_object_get_object_member_or_null (root, "voice_activity");
  load_json_row (&model->voice_audio,
                 json_object_get_object_member_or_null (json_object_get_object_member_or_null (root, "optional_rows"), "voice_audio"),
                 "warning", fallbacks->unavailable);
  apply_voice_activity_object (model, voice_activity, current_ms);
  model->focused_block_id = json_object_dup_string_member_or (root, "focused_block_id", "");
  if (model->focused_block_id != NULL && *model->focused_block_id == '\0')
    g_clear_pointer (&model->focused_block_id, g_free);
  ambient = json_object_get_object_member_or_null (root, "ambient");
  model->ambient_palette = json_object_dup_string_member_or (ambient, "palette", "neutral");
  model->ambient_period = json_object_dup_string_member_or (ambient, "period", "day");
  load_json_actions (model, root);
  load_json_blocks (model, root);

  return TRUE;
}

gboolean
ha_status_model_apply_voice_activity_json (HaStatusModel *model,
                                           const char    *json_str,
                                           gint64         current_ms)
{
  g_autoptr (JsonParser) parser = NULL;
  JsonNode *root_node;
  JsonObject *root;
  JsonObject *va_obj;

  if (model == NULL || json_str == NULL || *json_str == '\0')
    return FALSE;

  parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, json_str, -1, NULL))
    return FALSE;

  root_node = json_parser_get_root (parser);
  if (root_node == NULL || !JSON_NODE_HOLDS_OBJECT (root_node))
    return FALSE;

  root = json_node_get_object (root_node);
  if (json_object_has_member (root, "voice_activity"))
    va_obj = json_object_get_object_member_or_null (root, "voice_activity");
  else
    va_obj = root;

  apply_voice_activity_object (model, va_obj, current_ms > 0 ? current_ms : g_get_real_time () / 1000);
  g_clear_pointer (&model->focused_block_id, g_free);
  if (model->voice_event_active) {
    model->focused_block_id = g_strdup ("voice_activity");
  } else if (model->blocks != NULL) {
    const HaStatusBlock *best = NULL;
    for (guint i = 0; i < model->blocks->len; i++) {
      const HaStatusBlock *b = g_ptr_array_index (model->blocks, i);
      if (g_strcmp0 (b->row.status, "ok") != 0 && (best == NULL || b->priority > best->priority))
        best = b;
    }
    model->focused_block_id = g_strdup (best != NULL ? best->block_id : "environment");
  }
  return TRUE;
}

HaStatusModel *
ha_status_model_new_from_file_at_time (const char              *path,
                                       const HaStatusFallbacks *fallbacks,
                                       gint64                   current_ms)
{
  g_autoptr (GKeyFile) file = g_key_file_new ();
  g_autoptr (GError) error = NULL;
  HaStatusModel *model = g_new0 (HaStatusModel, 1);

  if (path == NULL || *path == '\0' || !g_key_file_load_from_file (file, path, G_KEY_FILE_NONE, &error))
    load_missing_status (model, fallbacks);
  else
    load_file_status (model, file, fallbacks, current_ms);

  return model;
}

HaStatusModel *
ha_status_model_new_from_paths_at_time (const char              *model_path,
                                        const char              *status_path,
                                        const HaStatusFallbacks *fallbacks,
                                        gint64                   current_ms)
{
  HaStatusModel *model = g_new0 (HaStatusModel, 1);

  if (load_json_status (model, model_path, fallbacks, current_ms))
    return model;

  ha_status_model_free (model);
  return ha_status_model_new_from_file_at_time (status_path, fallbacks, current_ms);
}

HaStatusModel *
ha_status_model_new_from_paths (const char              *model_path,
                                const char              *status_path,
                                const HaStatusFallbacks *fallbacks)
{
  return ha_status_model_new_from_paths_at_time (model_path, status_path, fallbacks, g_get_real_time () / 1000);
}

HaStatusModel *
ha_status_model_new_from_file (const char              *path,
                               const HaStatusFallbacks *fallbacks)
{
  return ha_status_model_new_from_file_at_time (path, fallbacks, g_get_real_time () / 1000);
}

const HaStatusAction *
ha_status_model_find_action (const HaStatusModel *model,
                             const char          *action_id)
{
  guint index;

  if (model == NULL || model->actions == NULL || action_id == NULL)
    return NULL;

  for (index = 0; index < model->actions->len; index++) {
    HaStatusAction *action = g_ptr_array_index (model->actions, index);

    if (g_strcmp0 (action->action_id, action_id) == 0)
      return action;
  }

  return NULL;
}

const HaStatusBlock *
ha_status_model_find_block (const HaStatusModel *model,
                            const char          *block_id)
{
  guint index;

  if (model == NULL || model->blocks == NULL || block_id == NULL)
    return NULL;

  for (index = 0; index < model->blocks->len; index++) {
    HaStatusBlock *block = g_ptr_array_index (model->blocks, index);

    if (g_strcmp0 (block->block_id, block_id) == 0)
      return block;
  }

  return NULL;
}

const HaStatusBlock *
ha_status_model_block_at (const HaStatusModel *model,
                          guint                index)
{
  if (model == NULL || model->blocks == NULL || index >= model->blocks->len)
    return NULL;

  return g_ptr_array_index (model->blocks, index);
}

guint
ha_status_model_blocks_len (const HaStatusModel *model)
{
  if (model == NULL || model->blocks == NULL)
    return 0;

  return model->blocks->len;
}

void
ha_status_model_free (HaStatusModel *model)
{
  if (model == NULL)
    return;

  status_row_clear (&model->system);
  status_row_clear (&model->docker);
  status_row_clear (&model->homeassistant);
  status_row_clear (&model->voice);
  status_row_clear (&model->voice_audio);
  status_row_clear (&model->environment);
  status_row_clear (&model->voice_event);
  g_clear_pointer (&model->voice_event_phase, g_free);
  g_clear_pointer (&model->voice_event_source, g_free);
  g_clear_pointer (&model->voice_event_transcript, g_free);
  g_clear_pointer (&model->voice_event_response, g_free);
  g_clear_pointer (&model->voice_event_corr_id, g_free);
  status_voice_motion_clear (&model->voice_motion);
  g_clear_pointer (&model->focused_block_id, g_free);
  g_clear_pointer (&model->ambient_palette, g_free);
  g_clear_pointer (&model->ambient_period, g_free);
  g_clear_pointer (&model->actions, g_ptr_array_unref);
  g_clear_pointer (&model->blocks, g_ptr_array_unref);
  g_clear_pointer (&model->updated, g_free);
  g_free (model);
}
