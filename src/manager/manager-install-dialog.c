#include "manager-install-dialog.h"
#include "manager-json.h"
#include "manager-model-form.h"
#include "manager-rules.h"
#include "manager-widgets.h"

typedef struct
{
  const char *role;
  const char *title;
} FileRole;

static const FileRole image_files[] = { { "vae", "VAE" } };
static const FileRole animation_files[]
    = { { "high-noise", "High-noise model" }, { "lora-low-noise", "Low-noise LoRA" }, { "lora-high-noise", "High-noise LoRA" } };
static const char *const companion_keys[] = { "vaeModelId", "textEncoderModelId" };

struct _ManagerInstallDialog
{
  AdwDialog parent_instance;
  ManagerClient *client;
  char *model_id; /* NULL when adding a model. */
  char *category;
  ManagerModelForm *form;

  GtkWidget *start;
  GtkWidget *close;
  GtkWidget *banner;
  GtkWidget *stack;
  GtkWidget *page_bin;
  GtkWidget *category_row;
  GtkWidget *source_row;
  GtkWidget *type_row;
  GtkWidget *file_rows[G_N_ELEMENTS (animation_files)];
  const FileRole *files;
  guint file_count;
  GtkWidget *progress_page;
  GtkWidget *progress_bar;

  gboolean busy;
  gboolean canceling;
  gboolean removing;
  const char *installing; /* The option whose new companion is being installed, or NULL for the model. */
  guint step;
  guint steps;
};

G_DEFINE_FINAL_TYPE (ManagerInstallDialog, manager_install_dialog, ADW_TYPE_DIALOG)

static guint installed_signal;

static void rebuild (ManagerInstallDialog *self);

static void
show_problem (ManagerInstallDialog *self, const char *problem)
{
  adw_banner_set_title (ADW_BANNER (self->banner), problem);
  adw_banner_set_revealed (ADW_BANNER (self->banner), *problem != '\0');
}

static char *
source_of (GtkWidget *row)
{
  return row != NULL ? manager_source_row_get_source (MANAGER_SOURCE_ROW (row)) : NULL;
}

static gboolean
can_start (ManagerInstallDialog *self)
{
  if (self->busy || self->removing || !manager_client_is_connected (self->client))
    return FALSE;
  gboolean any_file = FALSE;
  for (guint i = 0; i < self->file_count; i++)
    {
      if (self->file_rows[i] == NULL)
        continue;
      g_autofree char *source = source_of (self->file_rows[i]);
      any_file |= source != NULL;
      if (!manager_source_row_is_valid (MANAGER_SOURCE_ROW (self->file_rows[i])))
        return FALSE;
    }
  if (self->model_id != NULL)
    return any_file || g_str_equal (self->category, "image-generation");
  g_autofree char *source = source_of (self->source_row);
  g_autofree char *problem = NULL;
  return source != NULL && manager_source_row_is_valid (MANAGER_SOURCE_ROW (self->source_row)) && manager_model_form_check (self->form, &problem);
}

static void
update (ManagerInstallDialog *self)
{
  gtk_widget_set_sensitive (self->start, can_start (self));
  gtk_widget_set_visible (self->start, !self->busy);
  gtk_widget_set_sensitive (self->close, !self->canceling);
  gtk_widget_set_sensitive (self->page_bin, !self->removing);
  gtk_stack_set_visible_child_name (GTK_STACK (self->stack), self->busy ? "progress" : "form");
  adw_dialog_set_can_close (ADW_DIALOG (self), !self->busy);
}

/* The name of a companion installed from the form: its file without the extension. */
static char *
name_of_source (const char *source)
{
  g_autoptr (GUri) uri = g_uri_parse (source, G_URI_FLAGS_PARSE_RELAXED, NULL);
  g_autofree char *name = g_path_get_basename (uri != NULL ? g_uri_get_path (uri) : source);
  char *dot = strrchr (name, '.');
  if (dot != NULL && dot != name)
    *dot = '\0';
  return g_utf8_substring (name, 0, MIN (g_utf8_strlen (name, -1), MANAGER_MAXIMUM_NAME_LENGTH));
}

static JsonObject *
companion_request (const char *key, const char *source)
{
  JsonObject *request = json_object_new ();
  JsonObject *options = json_object_new ();
  g_autofree char *name = name_of_source (source);
  json_object_set_string_member (options, "subtype", g_str_equal (key, "vaeModelId") ? "vae" : "t5xxl");
  json_object_set_string_member (request, "category", "companion");
  json_object_set_string_member (request, "url", source);
  json_object_set_string_member (request, "displayName", name);
  json_object_set_object_member (request, "recommendedOptions", options);
  return request;
}

static JsonObject *
model_request (ManagerInstallDialog *self)
{
  gboolean animation = g_str_equal (self->category, "animation");
  JsonObject *request = self->form != NULL ? manager_model_form_get_settings (self->form) : json_object_new ();
  json_object_set_string_member (request, "category", self->category);
  g_autofree char *source = source_of (self->source_row);
  json_object_set_string_member (request, "url", source != NULL ? source : "");
  if (self->model_id != NULL)
    json_object_set_string_member (request, "id", self->model_id);
  const char *type = animation ? "diffusion" : self->type_row != NULL ? manager_choice_row_get_id (MANAGER_CHOICE_ROW (self->type_row)) : "checkpoint";
  if (self->model_id != NULL || !g_str_equal (type, "checkpoint"))
    json_object_set_string_member (request, "modelType", type);
  JsonObject *options = manager_json_object (request, "recommendedOptions");
  if (options != NULL && json_object_get_size (options) == 0)
    json_object_remove_member (request, "recommendedOptions");

  g_autoptr (JsonObject) files = json_object_new ();
  for (guint i = 0; i < self->file_count; i++)
    {
      g_autofree char *file = source_of (self->file_rows[i]);
      if (file == NULL)
        continue;
      if (animation)
        json_object_set_string_member (files, self->files[i].role, file);
      else
        json_object_set_string_member (request, "companionUrl", file);
    }
  if (json_object_get_size (files) > 0)
    json_object_set_object_member (request, "companionUrls", json_object_ref (files));
  return request;
}

/* The next companion to install before the model, or NULL. */
static const char *
next_companion (ManagerInstallDialog *self, char **source)
{
  for (guint i = 0; self->form != NULL && i < G_N_ELEMENTS (companion_keys); i++)
    {
      *source = manager_model_form_get_new_source (self->form, companion_keys[i]);
      if (*source != NULL)
        return companion_keys[i];
    }
  return NULL;
}

static void
fail (ManagerInstallDialog *self, const char *problem)
{
  self->busy = FALSE;
  self->canceling = FALSE;
  show_problem (self, *problem != '\0' ? problem : "The installation failed.");
  update (self);
}

static void
start_step (ManagerInstallDialog *self)
{
  g_autofree char *source = NULL;
  self->installing = next_companion (self, &source);
  self->step++;
  g_autoptr (JsonObject) request = self->installing != NULL ? companion_request (self->installing, source) : model_request (self);
  if (!manager_client_install (self->client, request))
    fail (self, "The installation could not start.");
}

static void
start (ManagerInstallDialog *self)
{
  if (!can_start (self))
    return;
  self->busy = TRUE;
  self->step = 0;
  self->steps = 1;
  for (guint i = 0; self->form != NULL && i < G_N_ELEMENTS (companion_keys); i++)
    {
      g_autofree char *source = manager_model_form_get_new_source (self->form, companion_keys[i]);
      self->steps += source != NULL;
    }
  show_problem (self, "");
  gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (self->progress_bar), 0);
  adw_status_page_set_title (ADW_STATUS_PAGE (self->progress_page), "Requesting the installation…");
  adw_status_page_set_description (ADW_STATUS_PAGE (self->progress_page), NULL);
  update (self);
  start_step (self);
}

static void
show_progress (ManagerInstallDialog *self, const ManagerInstall *install)
{
  g_autofree char *title = NULL;
  g_autofree char *description = NULL;
  g_autofree char *step = self->steps > 1 ? g_strdup_printf ("Step %u of %u", self->step, self->steps) : g_strdup ("");
  if (self->canceling)
    title = g_strdup ("Canceling the installation…");
  else if (install->state == MANAGER_INSTALL_FINISHING)
    title = g_strdup ("Finishing the installation…");
  else if (install->state == MANAGER_INSTALL_DOWNLOADING)
    {
      const char *role = self->installing == NULL ? manager_file_role_label (install->role) : g_str_equal (self->installing, "vaeModelId") ? "VAE" : "Text encoder";
      g_autofree char *bytes = g_format_size ((guint64) MAX (install->bytes, 0));
      g_autofree char *total = install->total > 0 ? g_format_size ((guint64) install->total) : NULL;
      title = g_strdup_printf ("Downloading: %s", role);
      description = total != NULL ? g_strdup_printf ("%s of %s", bytes, total) : g_strdup (bytes);
    }
  else
    title = g_strdup ("Requesting the installation…");
  g_autofree char *text = g_strjoin (*step != '\0' && description != NULL ? "\n" : "", step, description != NULL ? description : "", NULL);
  adw_status_page_set_title (ADW_STATUS_PAGE (self->progress_page), title);
  adw_status_page_set_description (ADW_STATUS_PAGE (self->progress_page), text);
  if (install->state == MANAGER_INSTALL_DOWNLOADING && install->total > 0)
    gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (self->progress_bar), CLAMP ((double) install->bytes / (double) install->total, 0, 1));
  else
    gtk_progress_bar_pulse (GTK_PROGRESS_BAR (self->progress_bar));
}

static void
install_changed (ManagerClient *client, ManagerInstallDialog *self)
{
  if (!self->busy)
    return;
  const ManagerInstall *install = manager_client_get_install (client);
  g_autoptr (ManagerInstallDialog) alive = g_object_ref (self);
  g_autofree char *id = g_strdup (install->model_id);
  switch (install->state)
    {
    case MANAGER_INSTALL_COMPLETED:
      if (self->installing != NULL)
        {
          /* A retry will use the companion that is installed now. */
          manager_model_form_companion_installed (self->form, self->installing, id);
          if (self->canceling)
            fail (self, "The installation was canceled. The new companion stays installed.");
          else
            start_step (self);
          break;
        }
      self->busy = FALSE;
      g_signal_emit (self, installed_signal, 0, id);
      adw_dialog_force_close (ADW_DIALOG (self));
      break;
    case MANAGER_INSTALL_CANCELED:
      self->busy = FALSE;
      adw_dialog_force_close (ADW_DIALOG (self));
      break;
    case MANAGER_INSTALL_FAILED:
      fail (self, install->message);
      break;
    case MANAGER_INSTALL_NONE:
    case MANAGER_INSTALL_REQUESTED:
    case MANAGER_INSTALL_DOWNLOADING:
    case MANAGER_INSTALL_FINISHING:
    default:
      show_progress (self, install);
      break;
    }
}

static void
cancel (ManagerInstallDialog *self)
{
  if (!self->busy)
    {
      adw_dialog_close (ADW_DIALOG (self));
      return;
    }
  if (self->canceling || !manager_client_cancel_install (self->client))
    return;
  self->canceling = TRUE;
  show_progress (self, manager_client_get_install (self->client));
  update (self);
}

static GtkWidget *
new_source_row (ManagerInstallDialog *self, const char *title, const char *name)
{
  GtkWidget *row = manager_source_row_new (title, manager_client_is_local (self->client));
  gtk_widget_set_name (row, name);
  g_signal_connect_object (row, "changed", G_CALLBACK (update), self, G_CONNECT_SWAPPED);
  return row;
}

static void
add_type_row (ManagerInstallDialog *self, GtkWidget *group, const char *selected)
{
  self->type_row = manager_choice_row_new ("Contents");
  gtk_widget_set_name (self->type_row, "modelType");
  manager_choice_row_begin (MANAGER_CHOICE_ROW (self->type_row));
  manager_choice_row_add (MANAGER_CHOICE_ROW (self->type_row), "checkpoint", "Complete checkpoint");
  manager_choice_row_add (MANAGER_CHOICE_ROW (self->type_row), "diffusion", "Diffusion model only (UNet)");
  manager_choice_row_end (MANAGER_CHOICE_ROW (self->type_row), *selected != '\0' ? selected : "checkpoint");
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), self->type_row);
}

static gboolean
show_category (gpointer data)
{
  g_autoptr (ManagerInstallDialog) self = data;
  if (self->client == NULL || self->busy)
    return G_SOURCE_REMOVE;
  g_autofree char *source = g_strdup (gtk_editable_get_text (GTK_EDITABLE (self->source_row)));
  g_set_str (&self->category, manager_choice_row_get_id (MANAGER_CHOICE_ROW (self->category_row)));
  rebuild (self);
  gtk_editable_set_text (GTK_EDITABLE (self->source_row), source);
  return G_SOURCE_REMOVE;
}

static void
category_chosen (ManagerInstallDialog *self)
{
  /* The page holds the row that is telling its change: it is replaced once the row is done. */
  g_idle_add_full (G_PRIORITY_DEFAULT, show_category, g_object_ref (self), NULL);
}

static GtkWidget *
add_page (ManagerInstallDialog *self)
{
  static const char *const categories[][2] = { { "image-generation", "Image generation" }, { "animation", "Animation" }, { "upscaler", "Upscaler" },
                                               { "llm-chat", "LLM" }, { "companion", "Companion" } };
  GtkWidget *page = adw_preferences_page_new ();
  GtkWidget *group = manager_group_new ("", NULL);
  gboolean animation = g_str_equal (self->category, "animation");
  self->category_row = manager_choice_row_new ("Category");
  gtk_widget_set_name (self->category_row, "category");
  manager_choice_row_begin (MANAGER_CHOICE_ROW (self->category_row));
  for (guint i = 0; i < G_N_ELEMENTS (categories); i++)
    manager_choice_row_add (MANAGER_CHOICE_ROW (self->category_row), categories[i][0], categories[i][1]);
  manager_choice_row_end (MANAGER_CHOICE_ROW (self->category_row), self->category);
  g_signal_connect_object (self->category_row, "chosen", G_CALLBACK (category_chosen), self, G_CONNECT_SWAPPED);
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), self->category_row);
  self->source_row = new_source_row (self, animation ? "Address or file of the diffusion model" : "Address or file of the model", "source");
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), self->source_row);
  if (g_str_equal (self->category, "image-generation"))
    add_type_row (self, group, "checkpoint");
  adw_preferences_page_add (ADW_PREFERENCES_PAGE (page), ADW_PREFERENCES_GROUP (group));
  if (animation)
    {
      GtkWidget *files = manager_group_new ("Optional files", NULL);
      for (guint i = 0; i < self->file_count; i++)
        {
          self->file_rows[i] = new_source_row (self, self->files[i].title, self->files[i].role);
          adw_preferences_group_add (ADW_PREFERENCES_GROUP (files), self->file_rows[i]);
        }
      adw_preferences_page_add (ADW_PREFERENCES_PAGE (page), ADW_PREFERENCES_GROUP (files));
    }
  self->form = manager_model_form_new (self->client, self->category, NULL);
  g_signal_connect_object (self->form, "changed", G_CALLBACK (update), self, G_CONNECT_SWAPPED);
  manager_model_form_fill (self->form, ADW_PREFERENCES_PAGE (page));
  return page;
}

static void
removal_answered (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GtkWidget) button = data;
  const char *answer = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);
  ManagerInstallDialog *self = MANAGER_INSTALL_DIALOG (gtk_widget_get_ancestor (button, MANAGER_TYPE_INSTALL_DIALOG));
  if (self == NULL || !g_str_equal (answer, "remove"))
    return;
  self->removing = manager_client_delete_companion (self->client, self->model_id, g_object_get_data (G_OBJECT (button), "role"));
  update (self);
}

static void
ask_removal (GtkButton *button, ManagerInstallDialog *self)
{
  AdwDialog *dialog = adw_alert_dialog_new ("Remove This File?", "The model and its other files stay. This cannot be undone.");
  adw_alert_dialog_add_responses (ADW_ALERT_DIALOG (dialog), "cancel", "_Cancel", "remove", "_Remove", NULL);
  adw_alert_dialog_set_response_appearance (ADW_ALERT_DIALOG (dialog), "remove", ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_close_response (ADW_ALERT_DIALOG (dialog), "cancel");
  adw_alert_dialog_choose (ADW_ALERT_DIALOG (dialog), GTK_WIDGET (self), NULL, removal_answered, g_object_ref (button));
}

static const char *
attached_file (JsonObject *model, const char *role)
{
  const char *path = manager_json_text (manager_json_object (model, "companionFiles"), role);
  if (*path == '\0' && g_str_equal (manager_json_text (model, "companionRole"), role))
    path = manager_json_text (model, "companionFileName");
  const char *slash = strrchr (path, '/');
  return slash != NULL ? slash + 1 : path;
}

static GtkWidget *
files_page (ManagerInstallDialog *self)
{
  GtkWidget *page = adw_preferences_page_new ();
  GtkWidget *group = manager_group_new ("", "An attached file has to be removed before another one takes its place. A missing one can be attached again.");
  JsonObject *model = manager_client_find_model (self->client, self->model_id);
  for (guint i = 0; i < self->file_count; i++)
    {
      const FileRole *file = &self->files[i];
      const char *name = attached_file (model, file->role);
      gboolean missing = manager_json_array_has (manager_json_array (model, "missingFiles"), file->role);
      if (*name != '\0')
        {
          GtkWidget *row = adw_action_row_new ();
          g_autofree char *subtitle = missing ? g_strdup_printf ("Missing: %s", name) : g_strdup (name);
          adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), file->title);
          adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
          adw_action_row_set_subtitle (ADW_ACTION_ROW (row), subtitle);
          if (missing)
            gtk_widget_add_css_class (row, "error");
          GtkWidget *button = gtk_button_new_from_icon_name ("user-trash-symbolic");
          g_autofree char *button_name = g_strdup_printf ("remove-%s", file->role);
          gtk_widget_set_name (button, button_name);
          gtk_widget_set_tooltip_text (button, "Remove");
          gtk_widget_set_valign (button, GTK_ALIGN_CENTER);
          gtk_widget_add_css_class (button, "flat");
          g_object_set_data (G_OBJECT (button), "role", (gpointer) file->role);
          g_signal_connect_object (button, "clicked", G_CALLBACK (ask_removal), self, 0);
          adw_action_row_add_suffix (ADW_ACTION_ROW (row), button);
          adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), row);
        }
      if (*name == '\0' || missing)
        {
          g_autofree char *title = g_strdup_printf ("Address or file: %s", file->title);
          self->file_rows[i] = new_source_row (self, title, file->role);
          adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), self->file_rows[i]);
        }
    }
  if (g_str_equal (self->category, "image-generation"))
    add_type_row (self, group, manager_json_text (model, "modelType"));
  adw_preferences_page_add (ADW_PREFERENCES_PAGE (page), ADW_PREFERENCES_GROUP (group));
  return page;
}

static void
rebuild (ManagerInstallDialog *self)
{
  gboolean animation = g_str_equal (self->category, "animation");
  gboolean image_files_shown = g_str_equal (self->category, "image-generation") && self->model_id != NULL;
  self->files = animation ? animation_files : image_files;
  self->file_count = animation ? G_N_ELEMENTS (animation_files) : image_files_shown ? G_N_ELEMENTS (image_files) : 0;
  self->category_row = NULL;
  self->source_row = NULL;
  self->type_row = NULL;
  for (guint i = 0; i < G_N_ELEMENTS (self->file_rows); i++)
    self->file_rows[i] = NULL;
  g_clear_object (&self->form);
  adw_bin_set_child (ADW_BIN (self->page_bin), self->model_id != NULL ? files_page (self) : add_page (self));
  update (self);
}

static void
models_changed (ManagerInstallDialog *self)
{
  /* An optional file was attached or removed. What is typed for another one would be lost, but a removal comes first. */
  if (self->model_id != NULL && !self->busy && manager_client_find_model (self->client, self->model_id) != NULL)
    rebuild (self);
}

static void
companion_deleted (ManagerClient *client, const char *id, const char *role, ManagerInstallDialog *self)
{
  self->removing = FALSE;
  update (self);
}

static void
operation_failed (ManagerClient *client, const char *id, const char *message, ManagerInstallDialog *self)
{
  if (!self->removing || g_strcmp0 (id, self->model_id) != 0)
    return;
  self->removing = FALSE;
  show_problem (self, message);
  update (self);
}

static void
state_changed (ManagerInstallDialog *self)
{
  if (!manager_client_is_connected (self->client))
    self->removing = FALSE;
  update (self);
}

static void
manager_install_dialog_dispose (GObject *object)
{
  ManagerInstallDialog *self = MANAGER_INSTALL_DIALOG (object);
  if (self->busy)
    manager_client_cancel_install (self->client);
  self->busy = FALSE;
  g_clear_object (&self->client);
  g_clear_object (&self->form);
  g_clear_pointer (&self->model_id, g_free);
  g_clear_pointer (&self->category, g_free);
  G_OBJECT_CLASS (manager_install_dialog_parent_class)->dispose (object);
}

static void
manager_install_dialog_class_init (ManagerInstallDialogClass *class)
{
  G_OBJECT_CLASS (class)->dispose = manager_install_dialog_dispose;
  installed_signal
      = g_signal_new ("installed", MANAGER_TYPE_INSTALL_DIALOG, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
}

static void
manager_install_dialog_init (ManagerInstallDialog *self)
{
  GtkWidget *view = adw_toolbar_view_new ();
  GtkWidget *header = adw_header_bar_new ();
  adw_header_bar_set_show_start_title_buttons (ADW_HEADER_BAR (header), FALSE);
  adw_header_bar_set_show_end_title_buttons (ADW_HEADER_BAR (header), FALSE);
  self->close = gtk_button_new_with_mnemonic ("_Cancel");
  gtk_widget_set_name (self->close, "cancel");
  g_signal_connect_object (self->close, "clicked", G_CALLBACK (cancel), self, G_CONNECT_SWAPPED);
  adw_header_bar_pack_start (ADW_HEADER_BAR (header), self->close);
  self->start = gtk_button_new_with_mnemonic ("_Install");
  gtk_widget_set_name (self->start, "start");
  gtk_widget_add_css_class (self->start, "suggested-action");
  g_signal_connect_object (self->start, "clicked", G_CALLBACK (start), self, G_CONNECT_SWAPPED);
  adw_header_bar_pack_end (ADW_HEADER_BAR (header), self->start);
  adw_toolbar_view_add_top_bar (ADW_TOOLBAR_VIEW (view), header);
  self->banner = adw_banner_new ("");
  adw_banner_set_use_markup (ADW_BANNER (self->banner), FALSE);
  adw_toolbar_view_add_top_bar (ADW_TOOLBAR_VIEW (view), self->banner);

  self->stack = gtk_stack_new ();
  self->page_bin = adw_bin_new ();
  gtk_stack_add_named (GTK_STACK (self->stack), self->page_bin, "form");
  self->progress_page = adw_status_page_new ();
  adw_status_page_set_icon_name (ADW_STATUS_PAGE (self->progress_page), "folder-download-symbolic");
  self->progress_bar = gtk_progress_bar_new ();
  gtk_progress_bar_set_pulse_step (GTK_PROGRESS_BAR (self->progress_bar), 0.05);
  gtk_widget_set_size_request (self->progress_bar, 240, -1);
  gtk_widget_set_halign (self->progress_bar, GTK_ALIGN_CENTER);
  adw_status_page_set_child (ADW_STATUS_PAGE (self->progress_page), self->progress_bar);
  gtk_stack_add_named (GTK_STACK (self->stack), self->progress_page, "progress");
  adw_toolbar_view_set_content (ADW_TOOLBAR_VIEW (view), self->stack);
  adw_dialog_set_child (ADW_DIALOG (self), view);
  adw_dialog_set_content_width (ADW_DIALOG (self), 560);
  adw_dialog_set_content_height (ADW_DIALOG (self), 640);
  g_signal_connect (self, "close-attempt", G_CALLBACK (cancel), NULL);
}

static AdwDialog *
new_dialog (ManagerClient *client, const char *category, const char *model_id)
{
  ManagerInstallDialog *self = g_object_new (MANAGER_TYPE_INSTALL_DIALOG, NULL);
  self->client = g_object_ref (client);
  self->category = g_strdup (category);
  self->model_id = g_strdup (model_id);
  adw_dialog_set_title (ADW_DIALOG (self), model_id != NULL ? "Optional Files" : "Add Model");
  g_signal_connect_object (client, "install-changed", G_CALLBACK (install_changed), self, 0);
  g_signal_connect_object (client, "models-changed", G_CALLBACK (models_changed), self, G_CONNECT_SWAPPED);
  g_signal_connect_object (client, "companion-deleted", G_CALLBACK (companion_deleted), self, 0);
  g_signal_connect_object (client, "operation-failed", G_CALLBACK (operation_failed), self, 0);
  g_signal_connect_object (client, "state-changed", G_CALLBACK (state_changed), self, G_CONNECT_SWAPPED);
  rebuild (self);
  return ADW_DIALOG (self);
}

AdwDialog *
manager_add_dialog_new (ManagerClient *client, const char *category)
{
  return new_dialog (client, category, NULL);
}

AdwDialog *
manager_files_dialog_new (ManagerClient *client, const char *model_id)
{
  g_autofree char *category = g_strndup (model_id, strcspn (model_id, ":"));
  return new_dialog (client, category, model_id);
}
