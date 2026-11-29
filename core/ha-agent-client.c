#include "ha-agent-client.h"

#include <gio/gunixsocketaddress.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  char *path;
  char *json;
} AgentRequest;

static gboolean
has_explicit_tcp_env (void)
{
  const char *v;
  v = g_getenv ("KUKUI_AGENT_URL");
  if (v != NULL && *v != '\0')
    return TRUE;
  v = g_getenv ("KUKUI_AGENT_HOST");
  if (v != NULL && *v != '\0')
    return TRUE;
  v = g_getenv ("KUKUI_AGENT_PORT");
  return (v != NULL && *v != '\0');
}

char *
ha_agent_client_resolve_unix_socket (void)
{
  const char *env_sock = g_getenv ("KUKUI_AGENT_SOCKET");
  const char *runtime_dir;
  g_autofree char *candidate = NULL;

  if (env_sock != NULL) {
    if (*env_sock == '\0' ||
        g_ascii_strcasecmp (env_sock, "none") == 0 ||
        g_ascii_strcasecmp (env_sock, "off") == 0 ||
        g_strcmp0 (env_sock, "0") == 0)
      return NULL;
    return g_strdup (env_sock);
  }

  if (has_explicit_tcp_env ())
    return NULL;

  runtime_dir = g_get_user_runtime_dir ();
  if (runtime_dir == NULL || *runtime_dir == '\0')
    return NULL;

  candidate = g_build_filename (runtime_dir, "kukui-display", "agent.sock", NULL);
  if (g_file_test (candidate, G_FILE_TEST_EXISTS))
    return g_steal_pointer (&candidate);

  return NULL;
}

static void
resolve_agent_endpoint (char **host_out, guint16 *port_out)
{
  const char *url = g_getenv ("KUKUI_AGENT_URL");
  const char *env_host = g_getenv ("KUKUI_AGENT_HOST");
  const char *env_port = g_getenv ("KUKUI_AGENT_PORT");
  const char *host = (env_host != NULL && *env_host != '\0') ? env_host : "127.0.0.1";
  guint16 port = 10710;

  if (env_port != NULL && *env_port != '\0') {
    long p = strtol (env_port, NULL, 10);
    if (p > 0 && p <= 65535)
      port = (guint16) p;
  }

  if (url != NULL && *url != '\0') {
    g_autoptr (GUri) uri = g_uri_parse (url, G_URI_FLAGS_NONE, NULL);
    if (uri != NULL && g_uri_get_host (uri) != NULL && *g_uri_get_host (uri) != '\0') {
      *host_out = g_strdup (g_uri_get_host (uri));
      int up = g_uri_get_port (uri);
      *port_out = (up > 0 && up <= 65535) ? (guint16) up : port;
      return;
    }
  }

  *host_out = g_strdup (host);
  *port_out = port;
}

void
ha_agent_client_resolve_endpoint (char **host_out, guint16 *port_out)
{
  resolve_agent_endpoint (host_out, port_out);
}

GSocketConnection *
ha_agent_client_connect_sync (guint          timeout_s,
                              GCancellable  *cancellable,
                              char         **host_header_out,
                              GError       **error)
{
  g_autoptr (GSocketClient) client = g_socket_client_new ();
  g_autofree char *sock_path = ha_agent_client_resolve_unix_socket ();
  g_autofree char *host = NULL;
  guint16 port = 10710;
  GSocketConnection *conn = NULL;

  g_socket_client_set_timeout (client, timeout_s);

  if (sock_path != NULL) {
    g_autoptr (GSocketAddress) addr = g_unix_socket_address_new (sock_path);
    g_autoptr (GError) uds_err = NULL;
    conn = g_socket_client_connect (client, G_SOCKET_CONNECTABLE (addr), cancellable, &uds_err);
    if (conn != NULL) {
      GSocket *sock = g_socket_connection_get_socket (conn);
      if (sock != NULL && timeout_s > 0)
        g_socket_set_timeout (sock, timeout_s);
      if (host_header_out != NULL)
        *host_header_out = g_strdup ("localhost");
      return conn;
    }
    if (g_cancellable_is_cancelled (cancellable)) {
      if (error != NULL)
        *error = g_steal_pointer (&uds_err);
      return NULL;
    }
  }

  resolve_agent_endpoint (&host, &port);
  conn = g_socket_client_connect_to_host (client, host, port, cancellable, error);
  if (conn != NULL && host_header_out != NULL)
    *host_header_out = g_strdup_printf ("%s:%u", host, (guint) port);
  return conn;
}

char *
ha_agent_client_build_json_request (const char *path, const char *json)
{
  return g_strdup_printf ("POST %s HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                          "Accept: application/json\r\n"
                          "X-Kukui-Client: ha-shell\r\n"
                          "Content-Type: application/json\r\nContent-Length: %zu\r\n"
                          "Connection: close\r\n\r\n%s", path, strlen (json), json);
}

gboolean
ha_agent_client_response_succeeded (const char *line)
{
  if (line == NULL)
    return FALSE;
  if (!g_str_has_prefix (line, "HTTP/1.1 ") && !g_str_has_prefix (line, "HTTP/1.0 "))
    return FALSE;
  return line[9] == '2' &&
         g_ascii_isdigit (line[10]) &&
         g_ascii_isdigit (line[11]) &&
         (line[12] == ' ' || line[12] == '\r' || line[12] == '\n' || line[12] == '\0');
}

char *
ha_agent_client_build_post_request (const char *path)
{
  return g_strdup_printf ("POST %s HTTP/1.1\r\n"
                          "Host: 127.0.0.1\r\n"
                          "Accept: application/json\r\n"
                          "X-Kukui-Client: ha-shell\r\n"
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
  g_autoptr (GSocketConnection) connection = NULL;
  g_autoptr (GError) error = NULL;
  g_autofree char *host_hdr = NULL;
  g_autofree char *payload = NULL;
  GOutputStream *stream;
  g_autoptr (GDataInputStream) input = NULL;
  g_autofree char *response = NULL;

  (void) source_object;

  connection = ha_agent_client_connect_sync (5, cancellable, &host_hdr, &error);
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
