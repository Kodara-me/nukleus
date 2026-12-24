#include "manager-settings.h"
#include "manager-rules.h"

#include <glib/gstdio.h>

#define DEFAULT_HOST "127.0.0.1"
#define DEFAULT_WIDTH 1000
#define DEFAULT_HEIGHT 680

struct _ManagerSettings
{
  GObject parent_instance;
  char *path;
  GKeyFile *values;
  char *host;
  char *old_paths[2]; /* The settings of 0.6.0, then those of the Kira Service that came before it. */
  char *old_key;
};

G_DEFINE_FINAL_TYPE (ManagerSettings, manager_settings, G_TYPE_OBJECT)

/* The old settings are not quite a key file: the values have an escaping of their own. */
static char *
decode_old_value (const char *text)
{
  g_autoptr (GString) value = g_string_new (NULL);
  if (g_str_has_prefix (text, "@@"))
    text++;
  while (*text != '\0')
    {
      if (*text == '"')
        {
          text++;
          continue;
        }
      if (*text != '\\')
        {
          g_string_append_c (value, *text++);
          continue;
        }
      text++;
      if (*text == 'x')
        {
          gunichar letter = 0;
          for (text++; g_ascii_isxdigit (*text); text++)
            letter = letter * 16 + (gunichar) g_ascii_xdigit_value (*text);
          if (letter != 0 && g_unichar_validate (letter))
            g_string_append_unichar (value, letter);
        }
      else if (*text != '\0')
        {
          static const char *const escapes = "a\ab\bf\fn\nr\rt\tv\v";
          char letter = *text++;
          for (const char *escape = escapes; *escape != '\0'; escape += 2)
            if (*escape == letter)
              {
                letter = escape[1];
                break;
              }
          g_string_append_c (value, letter);
        }
    }
  return g_string_free (g_steal_pointer (&value), FALSE);
}

/* The index of the line of a "[Service]" value, or -1. */
static int
find_old_line (GStrv lines, const char *key)
{
  gboolean in_service = FALSE;
  for (int i = 0; lines[i] != NULL; i++)
    {
      if (lines[i][0] == '[')
        in_service = g_str_has_prefix (lines[i], "[Service]");
      else if (in_service && g_str_has_prefix (lines[i], key) && lines[i][strlen (key)] == '=')
        return i;
    }
  return -1;
}

static char *
old_value (GStrv lines, const char *key)
{
  int line = find_old_line (lines, key);
  return line >= 0 ? decode_old_value (g_strchomp (lines[line]) + strlen (key) + 1) : NULL;
}

static void
read_old_settings (ManagerSettings *self)
{
  for (guint i = 0; i < G_N_ELEMENTS (self->old_paths); i++)
    {
      g_autofree char *text = NULL;
      if (!g_file_get_contents (self->old_paths[i], &text, NULL, NULL))
        continue;
      g_auto (GStrv) lines = g_strsplit (text, "\n", -1);
      g_autofree char *host = old_value (lines, "Host");
      g_autofree char *key = old_value (lines, "Token");
      if (host == NULL || !manager_is_host (host))
        g_set_str (&host, DEFAULT_HOST);
      if (self->host == NULL)
        self->host = g_strdup (host);
      if (key != NULL && *key != '\0' && g_str_equal (host, self->host))
        self->old_key = g_steal_pointer (&key);
      return; /* The older settings were copied into the newer ones. */
    }
}

static void
save (ManagerSettings *self)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *directory = g_path_get_dirname (self->path);
  if (g_mkdir_with_parents (directory, 0700) != 0 || !g_key_file_save_to_file (self->values, self->path, &error))
    g_warning ("The settings could not be saved: %s", error != NULL ? error->message : g_strerror (errno));
}

const char *
manager_settings_get_host (ManagerSettings *self)
{
  return self->host;
}

gboolean
manager_settings_get_key_saved (ManagerSettings *self)
{
  return g_key_file_get_boolean (self->values, "Service", "KeySaved", NULL);
}

void
manager_settings_set_connection (ManagerSettings *self, const char *host, gboolean key_saved)
{
  g_set_str (&self->host, host);
  g_key_file_set_string (self->values, "Service", "Host", host);
  g_key_file_set_boolean (self->values, "Service", "KeySaved", key_saved);
  save (self);
}

const char *
manager_settings_get_old_key (ManagerSettings *self)
{
  return self->old_key;
}

void
manager_settings_forget_old_key (ManagerSettings *self)
{
  g_clear_pointer (&self->old_key, g_free);
  for (guint i = 0; i < G_N_ELEMENTS (self->old_paths); i++)
    {
      g_autofree char *text = NULL;
      if (!g_file_get_contents (self->old_paths[i], &text, NULL, NULL))
        continue;
      g_auto (GStrv) lines = g_strsplit (text, "\n", -1);
      int line = find_old_line (lines, "Token");
      if (line < 0)
        continue;
      g_autoptr (GStrvBuilder) kept = g_strv_builder_new ();
      for (int j = 0; lines[j] != NULL; j++)
        if (j != line)
          g_strv_builder_add (kept, lines[j]);
      g_auto (GStrv) kept_lines = g_strv_builder_end (kept);
      g_autofree char *changed = g_strjoinv ("\n", kept_lines);
      g_autoptr (GError) error = NULL;
      if (!g_file_set_contents_full (self->old_paths[i], changed, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, &error))
        g_warning ("The key could not be removed from the settings of the previous version: %s", error->message);
    }
}

static int
window_size (ManagerSettings *self, const char *key, int fallback)
{
  int size = g_key_file_get_integer (self->values, "Window", key, NULL);
  return size > 0 ? size : fallback;
}

void
manager_settings_get_window (ManagerSettings *self, int *width, int *height, gboolean *maximized)
{
  *width = window_size (self, "Width", DEFAULT_WIDTH);
  *height = window_size (self, "Height", DEFAULT_HEIGHT);
  *maximized = g_key_file_get_boolean (self->values, "Window", "Maximized", NULL);
}

void
manager_settings_set_window (ManagerSettings *self, int width, int height, gboolean maximized)
{
  g_key_file_set_integer (self->values, "Window", "Width", width);
  g_key_file_set_integer (self->values, "Window", "Height", height);
  g_key_file_set_boolean (self->values, "Window", "Maximized", maximized);
  save (self);
}

static void
manager_settings_finalize (GObject *object)
{
  ManagerSettings *self = MANAGER_SETTINGS (object);
  g_free (self->path);
  g_key_file_unref (self->values);
  g_free (self->host);
  g_free (self->old_paths[0]);
  g_free (self->old_paths[1]);
  g_free (self->old_key);
  G_OBJECT_CLASS (manager_settings_parent_class)->finalize (object);
}

static void
manager_settings_class_init (ManagerSettingsClass *class)
{
  G_OBJECT_CLASS (class)->finalize = manager_settings_finalize;
}

static void
manager_settings_init (ManagerSettings *self)
{
  self->values = g_key_file_new ();
}

ManagerSettings *
manager_settings_new (const char *config_dir)
{
  ManagerSettings *self = g_object_new (MANAGER_TYPE_SETTINGS, NULL);
  self->path = g_build_filename (config_dir, "nukleus-manager", "settings.ini", NULL);
  self->old_paths[0] = g_build_filename (config_dir, "Nukleus", "Nukleus Manager.conf", NULL);
  self->old_paths[1] = g_build_filename (config_dir, "Kira Service", "Kira Service Manager.conf", NULL);
  g_key_file_load_from_file (self->values, self->path, G_KEY_FILE_KEEP_COMMENTS, NULL);
  g_autofree char *host = g_key_file_get_string (self->values, "Service", "Host", NULL);
  if (host != NULL && manager_is_host (host))
    self->host = g_steal_pointer (&host);
  read_old_settings (self);
  if (self->host == NULL)
    self->host = g_strdup (DEFAULT_HOST);
  return self;
}
