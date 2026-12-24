#pragma once

#include "manager-client.h"
#include "manager-keys.h"
#include "manager-settings.h"

G_BEGIN_DECLS

/* Chooses which service the client talks to: the last one that worked, or the one the user enters. A connection is
 * remembered once the service accepted it, its key in the keyring only.
 *
 * Signals: "established", when a service accepted a connection; "trial-failed" (message), when it did not accept the
 * one the user entered; "notice" (message), for something the user should know about the keyring. */
#define MANAGER_TYPE_CONNECTION (manager_connection_get_type ())
G_DECLARE_FINAL_TYPE (ManagerConnection, manager_connection, MANAGER, CONNECTION, GObject)

ManagerConnection *manager_connection_new (ManagerClient *client, ManagerSettings *settings, ManagerKeys *keys);
/* Connects to the last service that worked. */
void manager_connection_start (ManagerConnection *self);

/* Stops new attempts while the user enters a connection. */
void manager_connection_pause (ManagerConnection *self);
/* Tries what the user entered, once. FALSE when the host is not valid. */
gboolean manager_connection_try (ManagerConnection *self, const char *host, const char *key);
/* Goes back to the connection there was before pause. */
void manager_connection_give_up (ManagerConnection *self);

G_END_DECLS
