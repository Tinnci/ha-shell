#pragma once

#include <json-glib/json-glib.h>

typedef struct { JsonNode *root; } HaDashboardModel;
HaDashboardModel *ha_dashboard_model_parse (const char *data, GError **error);
void ha_dashboard_model_free (HaDashboardModel *model);
const char *ha_dashboard_string (JsonObject *object, const char *key);
gboolean ha_dashboard_bool (JsonObject *object, const char *key);
JsonArray *ha_dashboard_array (JsonObject *object, const char *key);
JsonObject *ha_dashboard_object (JsonObject *object, const char *key);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (HaDashboardModel, ha_dashboard_model_free)
