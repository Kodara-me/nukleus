#pragma once

#include "manager-client.h"

#include <adwaita.h>

G_BEGIN_DECLS

/* The identifier of a companion that the add form still has to install. */
#define MANAGER_NEW_COMPANION "new"

/* The name, the classification and the recommended options of one model, in the groups of a preferences page.
 * "changed" is emitted when the user changes a value. */
#define MANAGER_TYPE_MODEL_FORM (manager_model_form_get_type ())
G_DECLARE_FINAL_TYPE (ManagerModelForm, manager_model_form, MANAGER, MODEL_FORM, GObject)

/* Without a model, the form is the one of a model to add. */
ManagerModelForm *manager_model_form_new (ManagerClient *client, const char *category, JsonObject *model);
/* Adds the groups of the form to a page. */
void manager_model_form_fill (ManagerModelForm *self, AdwPreferencesPage *page);

/* What "models.configure" and "models.install" take: displayName, recommendedOptions, and explicitContent and
 * mmprojModelId for the categories that have them. */
JsonObject *manager_model_form_get_settings (ManagerModelForm *self);
gboolean manager_model_form_is_dirty (ManagerModelForm *self);
/* Whether the service has no options for this model yet: the suggested ones can then be saved as they are. */
gboolean manager_model_form_is_new (ManagerModelForm *self);
void manager_model_form_mark_saved (ManagerModelForm *self);
/* Whether the model, as the service describes it now, is what the form started from. */
gboolean manager_model_form_matches (ManagerModelForm *self, JsonObject *model);
/* On failure, sets what the user has to change. */
gboolean manager_model_form_check (ManagerModelForm *self, char **problem);

/* The source of the companion an option asks to install, or NULL. */
char *manager_model_form_get_new_source (ManagerModelForm *self, const char *key);
/* Refers to the companion once it is installed, and forgets its source. */
void manager_model_form_companion_installed (ManagerModelForm *self, const char *key, const char *id);

G_END_DECLS
