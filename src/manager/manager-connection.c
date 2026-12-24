#include "manager-connection.h"

struct _ManagerConnection
{
  GObject parent_instance;
  ManagerClient *client;
  ManagerSettings *settings;
  ManagerKeys *keys;
  GCancellable *cancellable;
  gboolean paused;
  gboolean trying;
  char *previous_host; /* What the client used when the user started to enter something else. */
  char *previous_key;
};

G_DEFINE_FINAL_TYPE (ManagerConnection, manager_connection, G_TYPE_OBJECT)

enum
{
  ESTABLISHED,
  TRIAL_FAILED,
  NOTICE,
  N_SIGNALS
};
static guint signals[N_SIGNALS];

static void
notify_user (ManagerConnection *self, const char *message)
{
  g_signal_emit (self, signals[NOTICE], 0, message);
}

static void
key_stored (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  gboolean stored = manager_keys_store_finish (MANAGER_KEYS (source), result, &error);
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  ManagerConnection *self = data;
  if (stored)
    {
      manager_settings_set_connection (self->settings, manager_client_get_host (self->client), TRUE);
      manager_settings_forget_old_key (self->settings);
    }
  else
    notify_user (self, "The keyring is not available: the key is kept for this session only.");
}

static void
remember (ManagerConnection *self)
{
  const char *host = manager_client_get_host (self->client);
  const char *key = manager_client_get_token (self->client);
  if (*key == '\0')
    {
      manager_settings_set_connection (self->settings, host, FALSE);
      return;
    }
  /* A key the keyring gave is there already. */
  gboolean known = manager_settings_get_key_saved (self->settings) && g_str_equal (host, manager_settings_get_host (self->settings));
  if (known && !self->trying)
    return;
  manager_settings_set_connection (self->settings, host, FALSE);
  manager_keys_store_async (self->keys, host, key, self->cancellable, key_stored, self);
}

static void
state_changed (ManagerClient *client, ManagerConnection *self)
{
  switch (manager_client_get_state (client))
    {
    case MANAGER_STATE_CONNECTED:
      remember (self);
      self->trying = FALSE;
      self->paused = FALSE;
      g_signal_emit (self, signals[ESTABLISHED], 0);
      break;
    case MANAGER_STATE_OFFLINE:
    case MANAGER_STATE_REFUSED:
      if (self->trying)
        {
          g_autofree char *problem = g_strdup (manager_client_get_problem (client));
          self->trying = FALSE;
          manager_client_disconnect (client);
          g_signal_emit (self, signals[TRIAL_FAILED], 0, problem);
        }
      break;
    case MANAGER_STATE_CONNECTING:
    default:
      break;
    }
}

static void
connect_to (ManagerConnection *self, const char *key)
{
  manager_client_set_connection (self->client, manager_settings_get_host (self->settings), key);
  if (!self->paused)
    manager_client_connect (self->client);
}

static void
key_looked_up (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *key = manager_keys_lookup_finish (MANAGER_KEYS (source), result, &error);
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  ManagerConnection *self = data;
  if (key == NULL)
    notify_user (self, "The keyring did not give the key of the service. Enter it to connect.");
  /* Without its key, a service on the network refuses, and the window then asks for it. */
  connect_to (self, key != NULL ? key : "");
}

void
manager_connection_start (ManagerConnection *self)
{
  const char *old_key = manager_settings_get_old_key (self->settings);
  if (manager_settings_get_key_saved (self->settings))
    manager_keys_lookup_async (self->keys, manager_settings_get_host (self->settings), self->cancellable, key_looked_up, self);
  else
    connect_to (self, old_key != NULL ? old_key : "");
}

void
manager_connection_pause (ManagerConnection *self)
{
  self->paused = TRUE;
  g_set_str (&self->previous_host, manager_client_get_host (self->client));
  g_set_str (&self->previous_key, manager_client_get_token (self->client));
  if (!manager_client_is_connected (self->client))
    manager_client_disconnect (self->client);
}

gboolean
manager_connection_try (ManagerConnection *self, const char *host, const char *key)
{
  if (!manager_client_set_connection (self->client, host, key))
    return FALSE;
  manager_client_disconnect (self->client);
  self->trying = TRUE;
  manager_client_connect (self->client);
  return TRUE;
}

void
manager_connection_give_up (ManagerConnection *self)
{
  if (!self->paused)
    return;
  self->paused = FALSE;
  self->trying = FALSE;
  manager_client_set_connection (self->client, self->previous_host, self->previous_key);
  if (!manager_client_is_connected (self->client))
    manager_client_connect (self->client);
}

static void
manager_connection_dispose (GObject *object)
{
  ManagerConnection *self = MANAGER_CONNECTION (object);
  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  g_clear_object (&self->client);
  g_clear_object (&self->settings);
  g_clear_object (&self->keys);
  g_clear_pointer (&self->previous_host, g_free);
  g_clear_pointer (&self->previous_key, g_free);
  G_OBJECT_CLASS (manager_connection_parent_class)->dispose (object);
}

static void
manager_connection_class_init (ManagerConnectionClass *class)
{
  G_OBJECT_CLASS (class)->dispose = manager_connection_dispose;
  signals[ESTABLISHED] = g_signal_new ("established", MANAGER_TYPE_CONNECTION, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
  signals[TRIAL_FAILED]
      = g_signal_new ("trial-failed", MANAGER_TYPE_CONNECTION, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
  signals[NOTICE] = g_signal_new ("notice", MANAGER_TYPE_CONNECTION, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
}

static void
manager_connection_init (ManagerConnection *self)
{
  self->cancellable = g_cancellable_new ();
  self->previous_host = g_strdup ("127.0.0.1");
  self->previous_key = g_strdup ("");
}

ManagerConnection *
manager_connection_new (ManagerClient *client, ManagerSettings *settings, ManagerKeys *keys)
{
  ManagerConnection *self = g_object_new (MANAGER_TYPE_CONNECTION, NULL);
  self->client = g_object_ref (client);
  self->settings = g_object_ref (settings);
  self->keys = g_object_ref (keys);
  g_signal_connect_object (client, "state-changed", G_CALLBACK (state_changed), self, 0);
  return self;
}
