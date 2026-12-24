#include "manager-window.h"

#include "config.h"

#include <stdlib.h>

static void
activate (GtkApplication *application, gpointer data)
{
  GtkWindow *window = gtk_application_get_active_window (application);
  if (window == NULL)
    {
      g_autoptr (ManagerClient) client = manager_client_new ();
      g_autoptr (ManagerSettings) settings = manager_settings_new (g_get_user_config_dir ());
      g_autoptr (ManagerKeys) keys = manager_keyring_new ();
      g_autoptr (ManagerConnection) connection = manager_connection_new (client, settings, keys);
      window = manager_window_new (application, client, connection, settings);
      manager_connection_start (connection);
    }
  gtk_window_present (window);
}

int
main (int argc, char **argv)
{
  /* Until version 0.6.0 this program also had the commands of nukleusctl, and needed "--gui" to open its window. */
  int kept = 1;
  for (int i = 1; i < argc; i++)
    {
      if (g_str_equal (argv[i], "--gui"))
        continue;
      if (argv[i][0] != '-')
        {
          g_printerr ("nukleus-manager opens a window and takes no command. Use nukleusctl for “%s”.\n", argv[i]);
          return 2;
        }
      argv[kept++] = argv[i];
    }
  argv[kept] = NULL;

  g_set_application_name ("Nukleus Manager");
  g_autoptr (AdwApplication) application = adw_application_new (APPLICATION_ID, G_APPLICATION_DEFAULT_FLAGS);
  g_application_set_resource_base_path (G_APPLICATION (application), "/me/kodara/NukleusManager");
  static const struct
  {
    const char *action;
    const char *keys[2];
  } shortcuts[] = { { "win.save", { "<Control>s" } }, { "win.add", { "<Control>n" } }, { "window.close", { "<Control>w" } } };
  for (guint i = 0; i < G_N_ELEMENTS (shortcuts); i++)
    gtk_application_set_accels_for_action (GTK_APPLICATION (application), shortcuts[i].action, shortcuts[i].keys);
  g_signal_connect (application, "activate", G_CALLBACK (activate), NULL);
  return g_application_run (G_APPLICATION (application), kept, argv);
}
