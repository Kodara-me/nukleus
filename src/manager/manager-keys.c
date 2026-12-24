#include "manager-keys.h"

#include <libsecret/secret.h>

G_DEFINE_ABSTRACT_TYPE (ManagerKeys, manager_keys, G_TYPE_OBJECT)

void
manager_keys_lookup_async (ManagerKeys *self, const char *host, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
  MANAGER_KEYS_GET_CLASS (self)->lookup (self, host, g_task_new (self, cancellable, callback, data));
}

char *
manager_keys_lookup_finish (ManagerKeys *self, GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}

void
manager_keys_store_async (ManagerKeys *self, const char *host, const char *key, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
  MANAGER_KEYS_GET_CLASS (self)->store (self, host, key, g_task_new (self, cancellable, callback, data));
}

gboolean
manager_keys_store_finish (ManagerKeys *self, GAsyncResult *result, GError **error)
{
  return g_task_propagate_boolean (G_TASK (result), error);
}

static void
manager_keys_class_init (ManagerKeysClass *class)
{
}

static void
manager_keys_init (ManagerKeys *self)
{
}

#define MANAGER_TYPE_KEYRING (manager_keyring_get_type ())
G_DECLARE_FINAL_TYPE (ManagerKeyring, manager_keyring, MANAGER, KEYRING, ManagerKeys)

struct _ManagerKeyring
{
  ManagerKeys parent_instance;
};

G_DEFINE_FINAL_TYPE (ManagerKeyring, manager_keyring, MANAGER_TYPE_KEYS)

static const SecretSchema schema = {
  "me.kodara.NukleusManager", SECRET_SCHEMA_NONE, { { "host", SECRET_SCHEMA_ATTRIBUTE_STRING }, { NULL, 0 } }, 0, 0, 0, 0, 0, 0, 0, 0
};

static void
looked_up (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GTask) task = data;
  GError *error = NULL;
  char *key = secret_password_lookup_finish (result, &error);
  if (error != NULL)
    g_task_return_error (task, error);
  else
    g_task_return_pointer (task, key, g_free);
}

static void
stored (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GTask) task = data;
  GError *error = NULL;
  if (secret_password_store_finish (result, &error))
    g_task_return_boolean (task, TRUE);
  else
    g_task_return_error (task, error != NULL ? error : g_error_new_literal (G_IO_ERROR, G_IO_ERROR_FAILED, "The keyring is locked"));
}

static void
manager_keyring_lookup (ManagerKeys *self, const char *host, GTask *task)
{
  secret_password_lookup (&schema, g_task_get_cancellable (task), looked_up, task, "host", host, NULL);
}

static void
manager_keyring_store (ManagerKeys *self, const char *host, const char *key, GTask *task)
{
  g_autofree char *label = g_strdup_printf ("Nukleus service at %s", host);
  secret_password_store (&schema, SECRET_COLLECTION_DEFAULT, label, key, g_task_get_cancellable (task), stored, task, "host", host, NULL);
}

static void
manager_keyring_class_init (ManagerKeyringClass *class)
{
  MANAGER_KEYS_CLASS (class)->lookup = manager_keyring_lookup;
  MANAGER_KEYS_CLASS (class)->store = manager_keyring_store;
}

static void
manager_keyring_init (ManagerKeyring *self)
{
}

ManagerKeys *
manager_keyring_new (void)
{
  return g_object_new (MANAGER_TYPE_KEYRING, NULL);
}
