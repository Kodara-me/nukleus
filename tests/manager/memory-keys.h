#pragma once

#include "manager-keys.h"

G_BEGIN_DECLS

/* Keys kept in memory, in place of the user's keyring. */
#define TEST_TYPE_MEMORY_KEYS (memory_keys_get_type ())
G_DECLARE_FINAL_TYPE (MemoryKeys, memory_keys, TEST, MEMORY_KEYS, ManagerKeys)

MemoryKeys *memory_keys_new (void);
/* NULL when there is none. */
const char *memory_keys_get (MemoryKeys *self, const char *host);
void memory_keys_set (MemoryKeys *self, const char *host, const char *key);
/* A locked keyring refuses everything. */
void memory_keys_set_locked (MemoryKeys *self, gboolean locked);

G_END_DECLS
