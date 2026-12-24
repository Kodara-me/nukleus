#include "manager-connection-dialog.h"
#include "manager-rules.h"
#include "manager-widgets.h"

struct _ManagerConnectionDialog
{
  AdwDialog parent_instance;
  ManagerConnection *connection;
  GtkWidget *host;
  GtkWidget *key;
  GtkWidget *group;
  GtkWidget *connect;
  GtkWidget *banner;
  gboolean trying;
};

G_DEFINE_FINAL_TYPE (ManagerConnectionDialog, manager_connection_dialog, ADW_TYPE_DIALOG)

static void
update (ManagerConnectionDialog *self)
{
  g_autofree char *host = g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (self->host))));
  gboolean valid = manager_is_host (host);
  manager_mark_row (self->host, valid || *host == '\0');
  gtk_widget_set_sensitive (self->connect, valid && !self->trying);
  gtk_button_set_label (GTK_BUTTON (self->connect), self->trying ? "Connecting…" : "Connect");
  gtk_widget_set_sensitive (self->group, !self->trying);
}

static void
show_problem (ManagerConnectionDialog *self, const char *problem)
{
  adw_banner_set_title (ADW_BANNER (self->banner), problem);
  adw_banner_set_revealed (ADW_BANNER (self->banner), *problem != '\0');
}

static void
try_connection (ManagerConnectionDialog *self)
{
  if (!gtk_widget_get_sensitive (self->connect))
    return;
  show_problem (self, "");
  self->trying = manager_connection_try (self->connection, gtk_editable_get_text (GTK_EDITABLE (self->host)),
                                         gtk_editable_get_text (GTK_EDITABLE (self->key)));
  update (self);
}

static void
established (ManagerConnectionDialog *self)
{
  if (self->trying)
    adw_dialog_force_close (ADW_DIALOG (self));
}

static void
trial_failed (ManagerConnection *connection, const char *problem, ManagerConnectionDialog *self)
{
  self->trying = FALSE;
  show_problem (self, problem);
  update (self);
}

static void
closed (ManagerConnectionDialog *self)
{
  /* Does nothing after a success. */
  manager_connection_give_up (self->connection);
}

static void
manager_connection_dialog_dispose (GObject *object)
{
  g_clear_object (&MANAGER_CONNECTION_DIALOG (object)->connection);
  G_OBJECT_CLASS (manager_connection_dialog_parent_class)->dispose (object);
}

static void
manager_connection_dialog_class_init (ManagerConnectionDialogClass *class)
{
  G_OBJECT_CLASS (class)->dispose = manager_connection_dialog_dispose;
}

static void
manager_connection_dialog_init (ManagerConnectionDialog *self)
{
  GtkWidget *view = adw_toolbar_view_new ();
  adw_toolbar_view_add_top_bar (ADW_TOOLBAR_VIEW (view), adw_header_bar_new ());
  self->banner = adw_banner_new ("");
  adw_banner_set_use_markup (ADW_BANNER (self->banner), FALSE);
  adw_toolbar_view_add_top_bar (ADW_TOOLBAR_VIEW (view), self->banner);

  GtkWidget *page = adw_preferences_page_new ();
  self->group = manager_group_new ("", "The IPv4 address of the computer that runs Nukleus, or localhost. The key is needed for another computer only.");
  self->host = adw_entry_row_new ();
  gtk_widget_set_name (self->host, "host");
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (self->host), "Address");
  g_signal_connect_object (self->host, "changed", G_CALLBACK (update), self, G_CONNECT_SWAPPED);
  g_signal_connect_object (self->host, "entry-activated", G_CALLBACK (try_connection), self, G_CONNECT_SWAPPED);
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (self->group), self->host);
  self->key = adw_password_entry_row_new ();
  gtk_widget_set_name (self->key, "key");
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (self->key), "Key");
  g_signal_connect_object (self->key, "entry-activated", G_CALLBACK (try_connection), self, G_CONNECT_SWAPPED);
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (self->group), self->key);
  adw_preferences_page_add (ADW_PREFERENCES_PAGE (page), ADW_PREFERENCES_GROUP (self->group));

  GtkWidget *actions = adw_preferences_group_new ();
  self->connect = gtk_button_new_with_label ("Connect");
  gtk_widget_set_name (self->connect, "connect");
  gtk_widget_add_css_class (self->connect, "suggested-action");
  gtk_widget_add_css_class (self->connect, "pill");
  gtk_widget_set_halign (self->connect, GTK_ALIGN_CENTER);
  g_signal_connect_object (self->connect, "clicked", G_CALLBACK (try_connection), self, G_CONNECT_SWAPPED);
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (actions), self->connect);
  adw_preferences_page_add (ADW_PREFERENCES_PAGE (page), ADW_PREFERENCES_GROUP (actions));
  adw_toolbar_view_set_content (ADW_TOOLBAR_VIEW (view), page);
  adw_dialog_set_child (ADW_DIALOG (self), view);
  adw_dialog_set_title (ADW_DIALOG (self), "Connection");
  adw_dialog_set_content_width (ADW_DIALOG (self), 440);
  g_signal_connect (self, "closed", G_CALLBACK (closed), NULL);
}

AdwDialog *
manager_connection_dialog_new (ManagerConnection *connection, const char *host, const char *problem)
{
  ManagerConnectionDialog *self = g_object_new (MANAGER_TYPE_CONNECTION_DIALOG, NULL);
  self->connection = g_object_ref (connection);
  g_signal_connect_object (connection, "established", G_CALLBACK (established), self, G_CONNECT_SWAPPED);
  g_signal_connect_object (connection, "trial-failed", G_CALLBACK (trial_failed), self, 0);
  gtk_editable_set_text (GTK_EDITABLE (self->host), host);
  show_problem (self, problem);
  update (self);
  manager_connection_pause (connection);
  return ADW_DIALOG (self);
}
