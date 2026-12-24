#include "manager-client.h"
#include "manager-file-server.h"
#include "manager-json.h"
#include "manager-rules.h"

#include <libsoup/soup.h>

#define PROTOCOL_VERSION 3
#define DEFAULT_PORT 9384
#define CONNECT_TIMEOUT_MS 10000
#define RETRY_MS 5000
#define MAXIMUM_MESSAGE_BYTES (64 * 1024 * 1024)

struct _ManagerClient
{
  GObject parent_instance;

  char *host;
  char *token;
  guint16 port;
  guint retry_ms;

  SoupSession *session;
  SoupWebsocketConnection *socket;
  GCancellable *connecting; /* Set while a connection is being opened. */
  guint timeout_source;
  guint retry_source;

  ManagerState state;
  char *problem;
  gboolean supports_routing;
  JsonObject *models; /* The last "models.list.result". */
  JsonObject *routing;
  ManagerInstall install;
  ManagerFileServer *files;
};

G_DEFINE_FINAL_TYPE (ManagerClient, manager_client, G_TYPE_OBJECT)

enum
{
  STATE_CHANGED,
  MODELS_CHANGED,
  ROUTING_CHANGED,
  INSTALL_CHANGED,
  ROUTING_CONFIGURED,
  ROUTING_FAILED,
  MODEL_CONFIGURED,
  MODEL_DELETED,
  COMPANION_DELETED,
  OPERATION_FAILED,
  N_SIGNALS
};
static guint signals[N_SIGNALS];

static void schedule_retry (ManagerClient *self);

static gboolean
send_message (ManagerClient *self, JsonObject *message)
{
  if (self->socket == NULL || soup_websocket_connection_get_state (self->socket) != SOUP_WEBSOCKET_STATE_OPEN)
    return FALSE;
  g_autofree char *text = manager_json_print (message);
  soup_websocket_connection_send_text (self->socket, text);
  return TRUE;
}

/* Sends {"type": type, "id": id}; the identifier is optional. */
static gboolean
send_request (ManagerClient *self, const char *type, const char *id)
{
  g_autoptr (JsonObject) message = json_object_new ();
  json_object_set_string_member (message, "type", type);
  if (id != NULL)
    json_object_set_string_member (message, "id", id);
  return send_message (self, message);
}

static void
set_state (ManagerClient *self, ManagerState state, const char *problem)
{
  if (self->state == state && g_str_equal (self->problem, problem))
    return;
  self->state = state;
  g_set_str (&self->problem, problem);
  g_signal_emit (self, signals[STATE_CHANGED], 0);
}

static gboolean
install_is_active (ManagerClient *self)
{
  return self->install.state == MANAGER_INSTALL_REQUESTED || self->install.state == MANAGER_INSTALL_DOWNLOADING
         || self->install.state == MANAGER_INSTALL_FINISHING;
}

static void
clear_install (ManagerClient *self)
{
  g_clear_pointer (&self->install.id, g_free);
  g_clear_pointer (&self->install.role, g_free);
  g_clear_pointer (&self->install.message, g_free);
  g_clear_pointer (&self->install.model_id, g_free);
  self->install.state = MANAGER_INSTALL_NONE;
  self->install.bytes = 0;
  self->install.total = -1;
}

static void
end_install (ManagerClient *self, ManagerInstallState state, const char *message)
{
  if (!install_is_active (self))
    return;
  self->install.state = state;
  g_set_str (&self->install.message, message);
  g_signal_emit (self, signals[INSTALL_CHANGED], 0);
}

/* Drops the connection, without a word about it. */
static void
drop_connection (ManagerClient *self)
{
  g_clear_handle_id (&self->timeout_source, g_source_remove);
  g_clear_handle_id (&self->retry_source, g_source_remove);
  if (self->connecting != NULL)
    g_cancellable_cancel (self->connecting);
  g_clear_object (&self->connecting);
  if (self->socket != NULL)
    {
      g_signal_handlers_disconnect_by_data (self->socket, self);
      if (soup_websocket_connection_get_state (self->socket) == SOUP_WEBSOCKET_STATE_OPEN)
        soup_websocket_connection_close (self->socket, SOUP_WEBSOCKET_CLOSE_NORMAL, NULL);
    }
  g_clear_object (&self->socket);
}

/* The connection is gone: nothing that came from it can be trusted any more. */
static void
connection_lost (ManagerClient *self, ManagerState state, const char *problem)
{
  g_autoptr (ManagerClient) alive = g_object_ref (self);
  drop_connection (self);
  gboolean had_models = self->models != NULL;
  gboolean had_routing = self->routing != NULL;
  g_clear_pointer (&self->models, json_object_unref);
  g_clear_pointer (&self->routing, json_object_unref);
  self->supports_routing = FALSE;
  schedule_retry (self);
  set_state (self, state, problem);
  end_install (self, MANAGER_INSTALL_FAILED, "The connection to the service was lost.");
  if (had_models)
    g_signal_emit (self, signals[MODELS_CHANGED], 0);
  if (had_routing)
    g_signal_emit (self, signals[ROUTING_CHANGED], 0);
}

static void
receive_install (ManagerClient *self, const char *type, JsonObject *message)
{
  if (!install_is_active (self) || g_strcmp0 (manager_json_text (message, "installId"), self->install.id) != 0)
    return;
  if (g_str_equal (type, "models.install.progress"))
    {
      const char *state = manager_json_text (message, "state");
      self->install.state = g_str_equal (state, "queued") ? MANAGER_INSTALL_REQUESTED
                            : g_str_equal (state, "verifying") ? MANAGER_INSTALL_FINISHING
                                                               : MANAGER_INSTALL_DOWNLOADING;
      g_set_str (&self->install.role, manager_json_text (message, "fileRole"));
      self->install.bytes = (gint64) manager_json_number (message, "bytesDownloaded", 0);
      self->install.total = (gint64) manager_json_number (message, "totalBytes", -1);
      g_signal_emit (self, signals[INSTALL_CHANGED], 0);
    }
  else if (g_str_equal (type, "models.install.completed"))
    {
      g_set_str (&self->install.model_id, manager_json_text (manager_json_object (message, "model"), "id"));
      send_request (self, "models.list", NULL);
      end_install (self, MANAGER_INSTALL_COMPLETED, "");
    }
  else if (g_str_equal (type, "models.install.canceled"))
    end_install (self, MANAGER_INSTALL_CANCELED, "");
}

static void
receive_error (ManagerClient *self, JsonObject *message)
{
  const char *text = manager_json_text (message, "message");
  const char *install_id = manager_json_text (message, "installId");
  const char *operation = manager_json_text (message, "operation");
  if (g_str_has_prefix (operation, "model-routing."))
    {
      if (g_str_equal (operation, "model-routing.get") && self->routing != NULL)
        {
          g_clear_pointer (&self->routing, json_object_unref);
          g_signal_emit (self, signals[ROUTING_CHANGED], 0);
        }
      g_signal_emit (self, signals[ROUTING_FAILED], 0, text);
    }
  else if (*install_id != '\0')
    {
      if (g_strcmp0 (install_id, self->install.id) == 0)
        end_install (self, MANAGER_INSTALL_FAILED, text);
    }
  else if (self->state != MANAGER_STATE_CONNECTED)
    connection_lost (self, MANAGER_STATE_REFUSED, *text != '\0' ? text : "The service refused the connection.");
  else
    {
      /* An error about nothing in particular may be the answer to the installation request. */
      if (*manager_json_text (message, "id") == '\0')
        end_install (self, MANAGER_INSTALL_FAILED, text);
      g_signal_emit (self, signals[OPERATION_FAILED], 0, manager_json_text (message, "id"), text);
    }
}

static void
receive (ManagerClient *self, JsonObject *message)
{
  const char *type = manager_json_text (message, "type");
  const char *id = manager_json_text (message, "id");
  if (g_str_equal (type, "authenticated"))
    {
      g_clear_handle_id (&self->timeout_source, g_source_remove);
      send_request (self, "models.list", NULL);
      set_state (self, MANAGER_STATE_CONNECTED, "");
    }
  else if (g_str_equal (type, "capabilities"))
    {
      self->supports_routing = manager_json_array_has (manager_json_array (message, "operations"), "model-routing");
      if (self->supports_routing)
        send_request (self, "model-routing.get", NULL);
    }
  else if (g_str_equal (type, "models.list.result"))
    {
      g_clear_pointer (&self->models, json_object_unref);
      self->models = json_object_ref (message);
      g_signal_emit (self, signals[MODELS_CHANGED], 0);
    }
  else if (g_str_equal (type, "models.changed") || g_str_equal (type, "models.styles.changed"))
    send_request (self, "models.list", NULL);
  else if (g_str_equal (type, "model-routing.changed"))
    send_request (self, "model-routing.get", NULL);
  else if (g_str_equal (type, "model-routing.get.completed") || g_str_equal (type, "model-routing.configure.completed"))
    {
      JsonObject *routing = manager_json_object (message, "routing");
      g_clear_pointer (&self->routing, json_object_unref);
      self->routing = routing != NULL ? json_object_ref (routing) : NULL;
      g_signal_emit (self, signals[ROUTING_CHANGED], 0);
      if (g_str_equal (type, "model-routing.configure.completed"))
        g_signal_emit (self, signals[ROUTING_CONFIGURED], 0);
    }
  else if (g_str_equal (type, "models.configure.completed"))
    {
      send_request (self, "models.list", NULL);
      g_signal_emit (self, signals[MODEL_CONFIGURED], 0, id);
    }
  else if (g_str_equal (type, "models.delete.completed"))
    {
      send_request (self, "models.list", NULL);
      g_signal_emit (self, signals[MODEL_DELETED], 0, id);
    }
  else if (g_str_equal (type, "models.companion.delete.completed"))
    {
      send_request (self, "models.list", NULL);
      g_signal_emit (self, signals[COMPANION_DELETED], 0, id, manager_json_text (message, "role"));
    }
  else if (g_str_has_prefix (type, "models.install."))
    receive_install (self, type, message);
  else if (g_str_equal (type, "error"))
    receive_error (self, message);
}

static void
socket_message (SoupWebsocketConnection *socket, int type, GBytes *bytes, gpointer data)
{
  gsize size = 0;
  const char *text = g_bytes_get_data (bytes, &size);
  if (type != SOUP_WEBSOCKET_DATA_TEXT)
    return;
  g_autoptr (JsonObject) message = manager_json_parse (text, (gssize) size);
  g_autoptr (ManagerClient) self = g_object_ref (data);
  if (message != NULL)
    receive (self, message);
}

static void
socket_closed (SoupWebsocketConnection *socket, gpointer data)
{
  connection_lost (data, MANAGER_STATE_OFFLINE, "The connection to the service was lost.");
}

static void
socket_connected (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (SoupWebsocketConnection) socket = soup_session_websocket_connect_finish (SOUP_SESSION (source), result, &error);
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return; /* The client may be gone. */
  ManagerClient *self = data;
  g_clear_object (&self->connecting);
  if (socket == NULL)
    {
      g_autofree char *problem = g_strdup_printf ("Nukleus cannot be reached at %s.", self->host);
      g_debug ("%s", error->message);
      connection_lost (self, MANAGER_STATE_OFFLINE, problem);
      return;
    }
  self->socket = g_steal_pointer (&socket);
  soup_websocket_connection_set_max_incoming_payload_size (self->socket, MAXIMUM_MESSAGE_BYTES);
  g_signal_connect (self->socket, "message", G_CALLBACK (socket_message), self);
  g_signal_connect (self->socket, "closed", G_CALLBACK (socket_closed), self);
  g_autoptr (JsonObject) message = json_object_new ();
  json_object_set_string_member (message, "type", "authenticate");
  json_object_set_int_member (message, "version", PROTOCOL_VERSION);
  json_object_set_string_member (message, "token", self->token);
  send_message (self, message);
}

static void
connection_timed_out (gpointer data)
{
  ManagerClient *self = data;
  self->timeout_source = 0;
  g_autofree char *problem = g_strdup_printf ("Nukleus does not answer at %s.", self->host);
  connection_lost (self, MANAGER_STATE_OFFLINE, problem);
}

void
manager_client_connect (ManagerClient *self)
{
  drop_connection (self);
  /* After a failure, the reason stays visible while it tries again. */
  if (self->state == MANAGER_STATE_CONNECTED || *self->problem == '\0')
    set_state (self, MANAGER_STATE_CONNECTING, "");
  g_autofree char *uri = g_strdup_printf ("ws://%s:%u/", self->host, self->port);
  g_autoptr (SoupMessage) message = soup_message_new (SOUP_METHOD_GET, uri);
  self->connecting = g_cancellable_new ();
  self->timeout_source = g_timeout_add_once (CONNECT_TIMEOUT_MS, connection_timed_out, self);
  soup_session_websocket_connect_async (self->session, message, NULL, NULL, G_PRIORITY_DEFAULT, self->connecting, socket_connected, self);
}

static void
retry (gpointer data)
{
  ManagerClient *self = data;
  self->retry_source = 0;
  manager_client_connect (self);
}

static void
schedule_retry (ManagerClient *self)
{
  g_clear_handle_id (&self->retry_source, g_source_remove);
  self->retry_source = g_timeout_add_once (self->retry_ms, retry, self);
}

void
manager_client_disconnect (ManagerClient *self)
{
  connection_lost (self, MANAGER_STATE_OFFLINE, "");
  g_clear_handle_id (&self->retry_source, g_source_remove);
}

void
manager_client_set_port (ManagerClient *self, guint16 port, guint retry_ms)
{
  self->port = port;
  self->retry_ms = retry_ms;
}

gboolean
manager_client_set_connection (ManagerClient *self, const char *host, const char *token)
{
  g_autofree char *trimmed = g_strstrip (g_strdup (host));
  if (!manager_is_host (trimmed))
    return FALSE;
  g_set_str (&self->host, trimmed);
  g_set_str (&self->token, token);
  return TRUE;
}

const char *manager_client_get_host (ManagerClient *self) { return self->host; }

gboolean
manager_client_is_local (ManagerClient *self)
{
  return g_str_has_prefix (self->host, "127.") || g_str_equal (self->host, "localhost");
}

const char *manager_client_get_token (ManagerClient *self) { return self->token; }
ManagerState manager_client_get_state (ManagerClient *self) { return self->state; }
gboolean manager_client_is_connected (ManagerClient *self) { return self->state == MANAGER_STATE_CONNECTED; }
const char *manager_client_get_problem (ManagerClient *self) { return self->problem; }
gboolean manager_client_has_models (ManagerClient *self) { return self->models != NULL; }
JsonObject *manager_client_get_routing (ManagerClient *self) { return self->routing; }
const ManagerInstall *manager_client_get_install (ManagerClient *self) { return &self->install; }

JsonArray *
manager_client_get_models (ManagerClient *self, const char *category)
{
  JsonArray *categories = manager_json_array (self->models, "categories");
  for (guint i = 0; categories != NULL && i < json_array_get_length (categories); i++)
    {
      JsonObject *entry = json_array_get_object_element (categories, i);
      if (g_str_equal (manager_json_text (entry, "category"), category))
        return manager_json_array (entry, "models");
    }
  return NULL;
}

JsonObject *
manager_client_find_model (ManagerClient *self, const char *id)
{
  const char *separator = strchr (id, ':');
  if (separator == NULL)
    return NULL;
  g_autofree char *category = g_strndup (id, (gsize) (separator - id));
  JsonArray *models = manager_client_get_models (self, category);
  for (guint i = 0; models != NULL && i < json_array_get_length (models); i++)
    if (g_str_equal (manager_json_text (json_array_get_object_element (models, i), "id"), id))
      return json_array_get_object_element (models, i);
  return NULL;
}

gboolean
manager_client_configure_model (ManagerClient *self, const char *id, JsonObject *settings)
{
  g_autoptr (JsonObject) message = manager_json_copy (settings);
  json_object_set_string_member (message, "type", "models.configure");
  json_object_set_string_member (message, "id", id);
  return manager_client_is_connected (self) && send_message (self, message);
}

gboolean
manager_client_delete_model (ManagerClient *self, const char *id)
{
  return manager_client_is_connected (self) && send_request (self, "models.delete", id);
}

gboolean
manager_client_delete_companion (ManagerClient *self, const char *id, const char *role)
{
  g_autoptr (JsonObject) message = json_object_new ();
  json_object_set_string_member (message, "type", "models.companion.delete");
  json_object_set_string_member (message, "id", id);
  json_object_set_string_member (message, "role", role);
  return manager_client_is_connected (self) && send_message (self, message);
}

gboolean
manager_client_configure_routing (ManagerClient *self, JsonObject *routing)
{
  g_autoptr (JsonObject) message = json_object_new ();
  json_object_set_string_member (message, "type", "model-routing.configure");
  json_object_set_object_member (message, "routing", manager_json_copy (routing));
  return manager_client_is_connected (self) && self->supports_routing && send_message (self, message);
}

/* Replaces a "file:" address by one the service can download. FALSE when the file cannot be read. */
static gboolean
serve_local_file (ManagerClient *self, JsonObject *object, const char *key)
{
  const char *source = manager_json_text (object, key);
  if (!g_str_has_prefix (source, "file:"))
    return TRUE;
  g_autofree char *served = manager_file_server_add (self->files, source);
  if (served != NULL)
    json_object_set_string_member (object, key, served);
  return served != NULL;
}

gboolean
manager_client_install (ManagerClient *self, JsonObject *request)
{
  if (!manager_client_is_connected (self) || install_is_active (self))
    return FALSE;
  g_autoptr (JsonObject) message = manager_json_copy (request);
  if (!serve_local_file (self, message, "url") || !serve_local_file (self, message, "companionUrl"))
    return FALSE;
  JsonObject *companions = manager_json_object (message, "companionUrls");
  g_autoptr (GList) roles = companions != NULL ? json_object_get_members (companions) : NULL;
  for (GList *role = roles; role != NULL; role = role->next)
    if (!serve_local_file (self, companions, role->data))
      return FALSE;
  clear_install (self);
  self->install.id = g_uuid_string_random ();
  json_object_set_string_member (message, "type", "models.install");
  json_object_set_string_member (message, "installId", self->install.id);
  if (!send_message (self, message))
    return FALSE;
  self->install.state = MANAGER_INSTALL_REQUESTED;
  g_signal_emit (self, signals[INSTALL_CHANGED], 0);
  return TRUE;
}

gboolean
manager_client_cancel_install (ManagerClient *self)
{
  if (!install_is_active (self))
    return FALSE;
  g_autoptr (JsonObject) message = json_object_new ();
  json_object_set_string_member (message, "type", "models.install.cancel");
  json_object_set_string_member (message, "installId", self->install.id);
  return send_message (self, message);
}

static void
manager_client_dispose (GObject *object)
{
  ManagerClient *self = MANAGER_CLIENT (object);
  drop_connection (self);
  g_clear_object (&self->session);
  g_clear_object (&self->files);
  G_OBJECT_CLASS (manager_client_parent_class)->dispose (object);
}

static void
manager_client_finalize (GObject *object)
{
  ManagerClient *self = MANAGER_CLIENT (object);
  clear_install (self);
  g_free (self->host);
  g_free (self->token);
  g_free (self->problem);
  g_clear_pointer (&self->models, json_object_unref);
  g_clear_pointer (&self->routing, json_object_unref);
  G_OBJECT_CLASS (manager_client_parent_class)->finalize (object);
}

static void
manager_client_class_init (ManagerClientClass *class)
{
  GObjectClass *object_class = G_OBJECT_CLASS (class);
  object_class->dispose = manager_client_dispose;
  object_class->finalize = manager_client_finalize;
  const char *const plain[] = { "state-changed", "models-changed", "routing-changed", "install-changed", "routing-configured" };
  for (guint i = 0; i < G_N_ELEMENTS (plain); i++)
    signals[STATE_CHANGED + i] = g_signal_new (plain[i], MANAGER_TYPE_CLIENT, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
  const char *const with_text[] = { "routing-failed", "model-configured", "model-deleted" };
  for (guint i = 0; i < G_N_ELEMENTS (with_text); i++)
    signals[ROUTING_FAILED + i]
        = g_signal_new (with_text[i], MANAGER_TYPE_CLIENT, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
  const char *const with_two[] = { "companion-deleted", "operation-failed" };
  for (guint i = 0; i < G_N_ELEMENTS (with_two); i++)
    signals[COMPANION_DELETED + i] = g_signal_new (with_two[i], MANAGER_TYPE_CLIENT, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 2,
                                                   G_TYPE_STRING, G_TYPE_STRING);
}

static void
manager_client_init (ManagerClient *self)
{
  self->host = g_strdup ("127.0.0.1");
  self->token = g_strdup ("");
  self->problem = g_strdup ("");
  self->port = DEFAULT_PORT;
  self->retry_ms = RETRY_MS;
  self->install.total = -1;
  self->files = manager_file_server_new ();
  /* The service is this computer or on its network: no proxy is ever between them. */
  self->session = soup_session_new_with_options ("proxy-resolver", NULL, "user-agent", "Nukleus-Manager", NULL);
}

ManagerClient *
manager_client_new (void)
{
  return g_object_new (MANAGER_TYPE_CLIENT, NULL);
}
