#pragma once

#include "manager-client.h"
#include "manager-connection.h"

#include <adwaita.h>

G_BEGIN_DECLS

#define MANAGER_TYPE_WINDOW (manager_window_get_type ())
G_DECLARE_FINAL_TYPE (ManagerWindow, manager_window, MANAGER, WINDOW, AdwApplicationWindow)

GtkWindow *manager_window_new (GtkApplication *application, ManagerClient *client, ManagerConnection *connection, ManagerSettings *settings);

G_END_DECLS
