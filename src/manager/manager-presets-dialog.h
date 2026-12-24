#pragma once

#include "manager-client.h"

#include <adwaita.h>

G_BEGIN_DECLS

/* Edits the generation presets and the editing qualities. Nothing changes on the service before Save. */
#define MANAGER_TYPE_PRESETS_DIALOG (manager_presets_dialog_get_type ())
G_DECLARE_FINAL_TYPE (ManagerPresetsDialog, manager_presets_dialog, MANAGER, PRESETS_DIALOG, AdwDialog)

AdwDialog *manager_presets_dialog_new (ManagerClient *client);

G_END_DECLS
