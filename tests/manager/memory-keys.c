#include "memory-keys.h"

struct _MemoryKeys
{
  ManagerKeys parent_instance;
  GHashTable *keys;
  gboolean locked;
};

G_DEFINE_FINAL_TYPE (MemoryKeys, memory_keys, MANAGER_TYPE_KEYS)

static void
memory_keys_lookup (ManagerKeys *keys, const char *host, GTask *task)
{
  MemoryKeys *self = TEST_MEMORY_KEYS (keys);
  g_autoptr (GTask) owned = task;
  if (self->locked)
    g_task_return_new_error_literal (owned, G_IO_ERROR, G_IO_ERROR_FAILED, "locked");
  else
    g_task_return_pointer (owned, g_strdup (g_hash_table_lookup (self->keys, host)), g_free);
}

static void
memory_keys_store (ManagerKeys *keys, const char *host, const char *key, GTask *task)
{
  MemoryKeys *self = TEST_MEMORY_KEYS (keys);
  g_autoptr (GTask) owned = task;
  if (self->locked)
    {
      g_task_return_new_error_literal (owned, G_IO_ERROR, G_IO_ERROR_FAILED, "locked");
      return;
    }
  memory_keys_set (self, host, key);
  g_task_return_boolean (owned, TRUE);
}

static void
memory_keys_finalize (GObject *object)
{
  g_hash_table_unref (TEST_MEMORY_KEYS (object)->keys);
  G_OBJECT_CLASS (memory_keys_parent_class)->finalize (object);
}

static void
memory_keys_class_init (MemoryKeysClass *class)
{
  G_OBJECT_CLASS (class)->finalize = memory_keys_finalize;
  MANAGER_KEYS_CLASS (class)->lookup = memory_keys_lookup;
  MANAGER_KEYS_CLASS (class)->store = memory_keys_store;
}

static void
memory_keys_init (MemoryKeys *self)
{
  self->keys = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
}

MemoryKeys *
memory_keys_new (void)
{
  return g_object_new (TEST_TYPE_MEMORY_KEYS, NULL);
}

const char *
memory_keys_get (MemoryKeys *self, const char *host)
{
  return g_hash_table_lookup (self->keys, host);
}

void
memory_keys_set (MemoryKeys *self, const char *host, const char *key)
{
  g_hash_table_insert (self->keys, g_strdup (host), g_strdup (key));
}

void
memory_keys_set_locked (MemoryKeys *self, gboolean locked)
{
  self->locked = locked;
}
