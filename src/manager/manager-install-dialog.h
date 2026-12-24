#pragma once

#include "manager-client.h"

#include <adwaita.h>

G_BEGIN_DECLS

/* Adds a model, or manages the optional files of an installed one. The progress stays in the dialog; closing it
 * cancels the installation. "installed" (id) is emitted when the model is ready. */
#define MANAGER_TYPE_INSTALL_DIALOG (manager_install_dialog_get_type ())
G_DECLARE_FINAL_TYPE (ManagerInstallDialog, manager_install_dialog, MANAGER, INSTALL_DIALOG, AdwDialog)

AdwDialog *manager_add_dialog_new (ManagerClient *client, const char *category);
AdwDialog *manager_files_dialog_new (ManagerClient *client, const char *model_id);

G_END_DECLS
