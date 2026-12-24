#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

/* Where the keys of the services are kept. The manager uses the user's keyring; the tests use memory. */
#define MANAGER_TYPE_KEYS (manager_keys_get_type ())
G_DECLARE_DERIVABLE_TYPE (ManagerKeys, manager_keys, MANAGER, KEYS, GObject)

struct _ManagerKeysClass
{
  GObjectClass parent_class;
  /* Each completes the task: with the key, or NULL when there is none; and with TRUE. */
  void (*lookup) (ManagerKeys *self, const char *host, GTask *task);
  void (*store) (ManagerKeys *self, const char *host, const char *key, GTask *task);
};

void manager_keys_lookup_async (ManagerKeys *self, const char *host, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data);
char *manager_keys_lookup_finish (ManagerKeys *self, GAsyncResult *result, GError **error);
void manager_keys_store_async (ManagerKeys *self, const char *host, const char *key, GCancellable *cancellable, GAsyncReadyCallback callback,
                               gpointer data);
gboolean manager_keys_store_finish (ManagerKeys *self, GAsyncResult *result, GError **error);

/* The Secret Service, which GNOME's keyring provides. */
ManagerKeys *manager_keyring_new (void);

G_END_DECLS
