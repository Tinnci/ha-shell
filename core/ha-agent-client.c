#include "ha-agent-client.h"

#include <string.h>

typedef struct {
  char *path;
  char *json;
} AgentRequest;

char *
ha_agent_client_build_json_request (const char *path, const char *json)
{
  return g_strdup_printf ("POST %s HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                          "Content-Type: application/json\r\nContent-Length: %zu\r\n"
                          "Connection: close\r\n\r\n%s", path, strlen (json), json);
}

gboolean
ha_agent_client_response_succeeded (const char *line)
{
  return line != NULL && (g_str_has_prefix (line, "HTTP/1.1 200 ") ||
                          g_str_has_prefix (line, "HTTP/1.0 200 "));
}

char *
ha_agent_client_build_post_request (const char *path)
{
  return g_strdup_printf ("POST %s HTTP/1.1\r\n"
                          "Host: 127.0.0.1\r\n"
                          "Content-Length: 0\r\n"
                          "Connection: close\r\n\r\n",
                          path);
}

static void
agent_request_free (AgentRequest *request)
{
  g_clear_pointer (&request->path, g_free);
  g_clear_pointer (&request->json, g_free);
  g_free (request);
}

static void
agent_request_thread (GTask        *task,
                      gpointer      source_object,
                      gpointer      task_data,
                      GCancellable *cancellable)
{
  AgentRequest *request = task_data;
  g_autoptr (GSocketClient) client = NULL;
  g_autoptr (GSocketConnection) connection = NULL;
  g_autoptr (GError) error = NULL;
  g_autofree char *payload = NULL;
  GOutputStream *stream;
  g_autoptr (GDataInputStream) input = NULL;
  g_autofree char *response = NULL;

  (void) source_object;

  client = g_socket_client_new ();
  g_socket_client_set_timeout (client, 25);
  connection = g_socket_client_connect_to_host (client, "127.0.0.1", 10710, cancellable, &error);
  if (connection == NULL) {
    g_task_return_error (task, g_steal_pointer (&error));
    return;
  }

  payload = request->json != NULL ? ha_agent_client_build_json_request (request->path, request->json)
                                  : ha_agent_client_build_post_request (request->path);
  stream = g_io_stream_get_output_stream (G_IO_STREAM (connection));
  if (!g_output_stream_write_all (stream, payload, strlen (payload), NULL, cancellable, &error)) {
    g_task_return_error (task, g_steal_pointer (&error));
    return;
  }

  input = g_data_input_stream_new (g_io_stream_get_input_stream (G_IO_STREAM (connection)));
  response = g_data_input_stream_read_line (input, NULL, cancellable, &error);
  if (error != NULL) {
    g_task_return_error (task, g_steal_pointer (&error));
    return;
  }
  if (!ha_agent_client_response_succeeded (response)) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED, "Display agent rejected request");
    return;
  }
  g_task_return_boolean (task, TRUE); /* Agent dispatch result, not device application. */
}

void
ha_agent_client_post_path_async (GObject             *source_object,
                                 const char          *path,
                                 GCancellable        *cancellable,
                                 GAsyncReadyCallback  callback,
                                 gpointer             user_data)
{
  ha_agent_client_post_json_async (source_object, path, NULL, cancellable, callback, user_data);
}

void
ha_agent_client_post_json_async (GObject *source_object, const char *path, const char *json,
                                GCancellable *cancellable, GAsyncReadyCallback callback,
                                gpointer user_data)
{
  g_autoptr (GTask) task = NULL;
  AgentRequest *request = g_new0 (AgentRequest, 1);

  request->path = g_strdup (path);
  request->json = g_strdup (json);
  task = g_task_new (source_object, cancellable, callback, user_data);
  g_task_set_task_data (task, request, (GDestroyNotify) agent_request_free);
  g_task_run_in_thread (task, agent_request_thread);
}

gboolean
ha_agent_client_post_path_finish (GObject       *source_object,
                                  GAsyncResult  *result,
                                  GError       **error)
{
  (void) source_object;

  return g_task_propagate_boolean (G_TASK (result), error);
}
