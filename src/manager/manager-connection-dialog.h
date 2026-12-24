#pragma once

#include "manager-connection.h"

#include <adwaita.h>

G_BEGIN_DECLS

/* Asks for the address and the key of a service. Nothing is remembered until the service accepts them. */
#define MANAGER_TYPE_CONNECTION_DIALOG (manager_connection_dialog_get_type ())
G_DECLARE_FINAL_TYPE (ManagerConnectionDialog, manager_connection_dialog, MANAGER, CONNECTION_DIALOG, AdwDialog)

AdwDialog *manager_connection_dialog_new (ManagerConnection *connection, const char *host, const char *problem);

G_END_DECLS
