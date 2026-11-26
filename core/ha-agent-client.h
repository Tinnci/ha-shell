#pragma once

#include <gio/gio.h>

char *ha_agent_client_build_post_request (const char *path);
char *ha_agent_client_build_json_request (const char *path, const char *json);
gboolean ha_agent_client_response_succeeded (const char *line);
void ha_agent_client_post_json_async (GObject *source_object, const char *path,
                                     const char *json, GCancellable *cancellable,
                                     GAsyncReadyCallback callback, gpointer user_data);

void ha_agent_client_post_path_async (GObject             *source_object,
                                      const char          *path,
                                      GCancellable        *cancellable,
                                      GAsyncReadyCallback  callback,
                                      gpointer             user_data);

gboolean ha_agent_client_post_path_finish (GObject       *source_object,
                                           GAsyncResult  *result,
                                           GError       **error);
