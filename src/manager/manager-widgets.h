#pragma once

#include <adwaita.h>
#include <json-glib/json-glib.h>

G_BEGIN_DECLS

/* A row to choose one of several identifiers, each shown by a name. "chosen" is emitted when the user changes it. */
#define MANAGER_TYPE_CHOICE_ROW (manager_choice_row_get_type ())
G_DECLARE_FINAL_TYPE (ManagerChoiceRow, manager_choice_row, MANAGER, CHOICE_ROW, AdwComboRow)

GtkWidget *manager_choice_row_new (const char *title);
/* Replaces the choices: begin, add each, then end with the selected one. A selected identifier that is not among them
 * is added as unavailable, so that nothing changes behind the user's back. */
void manager_choice_row_begin (ManagerChoiceRow *self);
void manager_choice_row_add (ManagerChoiceRow *self, const char *id, const char *name);
void manager_choice_row_end (ManagerChoiceRow *self, const char *selected);
const char *manager_choice_row_get_id (ManagerChoiceRow *self);
void manager_choice_row_choose (ManagerChoiceRow *self, const char *id);

/* A row for the source of a file: an HTTPS address, or a local file chosen in a dialog when the service runs on this
 * computer. */
#define MANAGER_TYPE_SOURCE_ROW (manager_source_row_get_type ())
G_DECLARE_FINAL_TYPE (ManagerSourceRow, manager_source_row, MANAGER, SOURCE_ROW, AdwEntryRow)

GtkWidget *manager_source_row_new (const char *title, gboolean local);
/* The address of the source, or NULL when the row is empty. */
char *manager_source_row_get_source (ManagerSourceRow *self);
gboolean manager_source_row_is_valid (ManagerSourceRow *self);

/* Shows whether what a row holds is accepted. */
void manager_mark_row (GtkWidget *row, gboolean valid);
GtkWidget *manager_group_new (const char *title, const char *description);
GtkWidget *manager_page_new (const char *title, const char *tag, GtkWidget *child);

G_END_DECLS
