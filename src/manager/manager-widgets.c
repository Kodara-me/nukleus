#include "manager-widgets.h"
#include "manager-rules.h"

struct _ManagerChoiceRow
{
  AdwComboRow parent_instance;
  GtkStringList *ids;
  GtkStringList *names;
  gboolean filling;
};

G_DEFINE_FINAL_TYPE (ManagerChoiceRow, manager_choice_row, ADW_TYPE_COMBO_ROW)

static guint chosen_signal;

static void
selection_changed (ManagerChoiceRow *self)
{
  if (!self->filling && self->ids != NULL)
    g_signal_emit (self, chosen_signal, 0);
}

void
manager_choice_row_begin (ManagerChoiceRow *self)
{
  self->filling = TRUE;
  g_clear_object (&self->ids);
  g_clear_object (&self->names);
  self->ids = gtk_string_list_new (NULL);
  self->names = gtk_string_list_new (NULL);
}

void
manager_choice_row_add (ManagerChoiceRow *self, const char *id, const char *name)
{
  gtk_string_list_append (self->ids, id);
  gtk_string_list_append (self->names, name);
}

void
manager_choice_row_end (ManagerChoiceRow *self, const char *selected)
{
  g_autofree char *id = g_strdup (selected);
  guint position = gtk_string_list_find (self->ids, id);
  if (position == GTK_INVALID_LIST_POSITION)
    {
      g_autofree char *name = *id != '\0' ? g_strdup_printf ("Unavailable: %s", id) : g_strdup ("None");
      position = g_list_model_get_n_items (G_LIST_MODEL (self->ids));
      manager_choice_row_add (self, id, name);
    }
  adw_combo_row_set_model (ADW_COMBO_ROW (self), G_LIST_MODEL (self->names));
  adw_combo_row_set_selected (ADW_COMBO_ROW (self), position);
  self->filling = FALSE;
}

const char *
manager_choice_row_get_id (ManagerChoiceRow *self)
{
  const char *id = gtk_string_list_get_string (self->ids, adw_combo_row_get_selected (ADW_COMBO_ROW (self)));
  return id != NULL ? id : "";
}

void
manager_choice_row_choose (ManagerChoiceRow *self, const char *id)
{
  guint position = gtk_string_list_find (self->ids, id);
  if (position != GTK_INVALID_LIST_POSITION)
    adw_combo_row_set_selected (ADW_COMBO_ROW (self), position);
}

static void
manager_choice_row_dispose (GObject *object)
{
  ManagerChoiceRow *self = MANAGER_CHOICE_ROW (object);
  g_clear_object (&self->ids);
  g_clear_object (&self->names);
  G_OBJECT_CLASS (manager_choice_row_parent_class)->dispose (object);
}

static void
manager_choice_row_class_init (ManagerChoiceRowClass *class)
{
  G_OBJECT_CLASS (class)->dispose = manager_choice_row_dispose;
  chosen_signal = g_signal_new ("chosen", MANAGER_TYPE_CHOICE_ROW, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
manager_choice_row_init (ManagerChoiceRow *self)
{
  g_signal_connect (self, "notify::selected", G_CALLBACK (selection_changed), NULL);
}

GtkWidget *
manager_choice_row_new (const char *title)
{
  return g_object_new (MANAGER_TYPE_CHOICE_ROW, "title", title, NULL);
}

struct _ManagerSourceRow
{
  AdwEntryRow parent_instance;
  gboolean local;
  GCancellable *cancellable;
};

G_DEFINE_FINAL_TYPE (ManagerSourceRow, manager_source_row, ADW_TYPE_ENTRY_ROW)

char *
manager_source_row_get_source (ManagerSourceRow *self)
{
  g_autofree char *text = g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (self))));
  if (*text == '\0')
    return NULL;
  return g_path_is_absolute (text) ? g_filename_to_uri (text, NULL, NULL) : g_steal_pointer (&text);
}

gboolean
manager_source_row_is_valid (ManagerSourceRow *self)
{
  g_autofree char *source = manager_source_row_get_source (self);
  return source == NULL || (manager_is_source (source) && (self->local || !g_str_has_prefix (source, "file:")));
}

static void
source_changed (ManagerSourceRow *self)
{
  manager_mark_row (GTK_WIDGET (self), manager_source_row_is_valid (self));
}

static void
file_chosen (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (ManagerSourceRow) self = data;
  g_autoptr (GFile) file = gtk_file_dialog_open_finish (GTK_FILE_DIALOG (source), result, NULL);
  if (file == NULL)
    return;
  g_autofree char *uri = g_file_get_uri (file);
  gtk_editable_set_text (GTK_EDITABLE (self), uri);
}

static void
browse (GtkButton *button, ManagerSourceRow *self)
{
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (self));
  gtk_file_dialog_set_title (dialog, adw_preferences_row_get_title (ADW_PREFERENCES_ROW (self)));
  gtk_file_dialog_open (dialog, GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL, self->cancellable, file_chosen, g_object_ref (self));
}

static void
manager_source_row_dispose (GObject *object)
{
  ManagerSourceRow *self = MANAGER_SOURCE_ROW (object);
  if (self->cancellable != NULL)
    g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  G_OBJECT_CLASS (manager_source_row_parent_class)->dispose (object);
}

static void
manager_source_row_class_init (ManagerSourceRowClass *class)
{
  G_OBJECT_CLASS (class)->dispose = manager_source_row_dispose;
}

static void
manager_source_row_init (ManagerSourceRow *self)
{
  self->cancellable = g_cancellable_new ();
  g_signal_connect (self, "changed", G_CALLBACK (source_changed), NULL);
}

GtkWidget *
manager_source_row_new (const char *title, gboolean local)
{
  ManagerSourceRow *self = g_object_new (MANAGER_TYPE_SOURCE_ROW, "title", title, NULL);
  self->local = local;
  if (local)
    {
      GtkWidget *button = gtk_button_new_from_icon_name ("document-open-symbolic");
      gtk_widget_set_tooltip_text (button, "Browse…");
      gtk_widget_set_valign (button, GTK_ALIGN_CENTER);
      gtk_widget_add_css_class (button, "flat");
      g_signal_connect (button, "clicked", G_CALLBACK (browse), self);
      adw_entry_row_add_suffix (ADW_ENTRY_ROW (self), button);
    }
  else
    gtk_widget_set_tooltip_text (GTK_WIDGET (self), "Only an HTTPS address: the service runs on another computer.");
  return GTK_WIDGET (self);
}

void
manager_mark_row (GtkWidget *row, gboolean valid)
{
  if (valid)
    gtk_widget_remove_css_class (row, "error");
  else
    gtk_widget_add_css_class (row, "error");
}

GtkWidget *
manager_group_new (const char *title, const char *description)
{
  GtkWidget *group = adw_preferences_group_new ();
  adw_preferences_group_set_title (ADW_PREFERENCES_GROUP (group), title);
  adw_preferences_group_set_description (ADW_PREFERENCES_GROUP (group), description);
  return group;
}

GtkWidget *
manager_page_new (const char *title, const char *tag, GtkWidget *child)
{
  AdwNavigationPage *page = adw_navigation_page_new (child, title);
  adw_navigation_page_set_tag (page, tag);
  return GTK_WIDGET (page);
}
