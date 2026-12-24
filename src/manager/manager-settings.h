#pragma once

#include <glib-object.h>

G_BEGIN_DECLS

/* What the manager remembers between two launches: the last connection that worked and the size of the window.
 * The key of the service is never here, only whether the keyring has one. */
#define MANAGER_TYPE_SETTINGS (manager_settings_get_type ())
G_DECLARE_FINAL_TYPE (ManagerSettings, manager_settings, MANAGER, SETTINGS, GObject)

/* The directory is the user's configuration directory. */
ManagerSettings *manager_settings_new (const char *config_dir);

const char *manager_settings_get_host (ManagerSettings *self);
gboolean manager_settings_get_key_saved (ManagerSettings *self);
void manager_settings_set_connection (ManagerSettings *self, const char *host, gboolean key_saved);

/* A key version 0.6.0 left in its own settings for the current host, or NULL. */
const char *manager_settings_get_old_key (ManagerSettings *self);
/* Removes it from those settings. Everything else they hold stays. */
void manager_settings_forget_old_key (ManagerSettings *self);

void manager_settings_get_window (ManagerSettings *self, int *width, int *height, gboolean *maximized);
void manager_settings_set_window (ManagerSettings *self, int width, int height, gboolean maximized);

G_END_DECLS
