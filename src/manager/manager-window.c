#include "manager-window.h"
#include "manager-connection-dialog.h"
#include "manager-install-dialog.h"
#include "manager-json.h"
#include "manager-model-form.h"
#include "manager-presets-dialog.h"
#include "manager-rules.h"
#include "manager-widgets.h"

#include "config.h"

/* What has to wait until the changes to the current model are saved or given up. */
typedef enum
{
  STEP_NONE,
  STEP_SELECT,
  STEP_CLOSE,
  STEP_ADD,
  STEP_FILES,
  STEP_DELETE,
  STEP_PRESETS,
} Step;

struct _ManagerWindow
{
  AdwApplicationWindow parent_instance;
  ManagerClient *client;
  ManagerConnection *connection;
  ManagerSettings *settings;

  GtkWidget *toasts;
  GtkWidget *split;
  GtkWidget *list;
  GtkWidget *sidebar_stack;
  GtkWidget *sidebar_status;
  GtkWidget *sidebar_banner;
  GtkWidget *content_page;
  GtkWidget *content_title;
  GtkWidget *content_stack;
  GtkWidget *content_status;
  GtkWidget *content_banner;
  GtkWidget *problem_banner;
  GtkWidget *form_bin;
  GtkWidget *save;
  GtkWidget *model_menu;

  char *selected;
  JsonObject *shown_files; /* The files of the model when the page was made. */
  ManagerModelForm *form;
  gboolean updating_list;
  gboolean saving;
  gboolean closing;
  gboolean asked_key;
  Step next;
  char *next_id;
};

G_DEFINE_FINAL_TYPE (ManagerWindow, manager_window, ADW_TYPE_APPLICATION_WINDOW)

/* The sections of the sidebar, in order. Companions have one for each kind. */
typedef struct
{
  const char *category;
  const char *kind;
  const char *title;
  const char *icon;
} Section;

static const Section sections[] = {
  { "llm-chat", NULL, "LLM", "text-x-generic-symbolic" },
  { "image-generation", NULL, "Image Generation", "image-x-generic-symbolic" },
  { "animation", NULL, "Animation", "video-x-generic-symbolic" },
  { "upscaler", NULL, "Upscaler", "view-fullscreen-symbolic" },
  { "companion", "vae", "VAE", "application-x-addon-symbolic" },
  { "companion", "t5xxl", "Text Encoders", "application-x-addon-symbolic" },
  { "companion", "mmproj", "Vision Projectors", "application-x-addon-symbolic" },
  { "companion", "controlnet", "ControlNet", "application-x-addon-symbolic" },
  { "companion", "lora", "LoRA", "application-x-addon-symbolic" },
  { "companion", NULL, "Other Companions", "application-x-addon-symbolic" },
};

static void run_step (ManagerWindow *self, Step step, const char *id);

static void
show_toast (ManagerWindow *self, const char *message)
{
  AdwToast *toast = adw_toast_new (message);
  adw_toast_set_use_markup (toast, FALSE);
  adw_toast_overlay_add_toast (ADW_TOAST_OVERLAY (self->toasts), toast);
}

static gboolean
is_dirty (ManagerWindow *self)
{
  return self->form != NULL && manager_model_form_is_dirty (self->form);
}

static void
set_action (ManagerWindow *self, const char *name, gboolean enabled)
{
  g_simple_action_set_enabled (G_SIMPLE_ACTION (g_action_map_lookup_action (G_ACTION_MAP (self), name)), enabled);
}

static void
show_banner (GtkWidget *banner, const char *text)
{
  adw_banner_set_title (ADW_BANNER (banner), text);
  adw_banner_set_revealed (ADW_BANNER (banner), *text != '\0');
}

static void
update (ManagerWindow *self)
{
  gboolean ready = manager_client_is_connected (self->client) && manager_client_has_models (self->client) && !self->saving;
  gboolean has_files = self->selected != NULL && (g_str_has_prefix (self->selected, "image-generation:") || g_str_has_prefix (self->selected, "animation:"));
  g_autofree char *problem = NULL;
  gboolean valid = self->form != NULL && manager_model_form_check (self->form, &problem);
  gboolean changed = is_dirty (self) || (self->form != NULL && manager_model_form_is_new (self->form));
  set_action (self, "add", ready);
  set_action (self, "presets", ready && manager_client_get_routing (self->client) != NULL);
  set_action (self, "save", ready && valid && changed);
  set_action (self, "files", ready && has_files);
  set_action (self, "delete", ready && self->selected != NULL);
  gtk_widget_set_visible (self->save, self->form != NULL);
  gtk_widget_set_visible (self->model_menu, self->form != NULL);
  gtk_widget_set_sensitive (self->form_bin, ready);
  gtk_widget_set_sensitive (self->list, !self->saving);
  show_banner (self->problem_banner, is_dirty (self) && !valid ? problem : "");

  const char *connection = manager_client_get_problem (self->client);
  /* Beside the content, one banner is enough. */
  show_banner (self->sidebar_banner, adw_navigation_split_view_get_collapsed (ADW_NAVIGATION_SPLIT_VIEW (self->split)) ? connection : "");
  show_banner (self->content_banner, connection);
}

static void
update_status_pages (ManagerWindow *self)
{
  gboolean loaded = manager_client_has_models (self->client);
  gboolean empty = adw_sidebar_get_item (ADW_SIDEBAR (self->list), 0) == NULL;
  gboolean connecting = manager_client_get_state (self->client) == MANAGER_STATE_CONNECTING || manager_client_is_connected (self->client);
  adw_status_page_set_title (ADW_STATUS_PAGE (self->sidebar_status), loaded ? "No Models" : connecting ? "Connecting…" : "Not Connected");
  gtk_stack_set_visible_child_name (GTK_STACK (self->sidebar_stack), empty ? "status" : "list");
  adw_status_page_set_title (ADW_STATUS_PAGE (self->content_status), !loaded ? (connecting ? "Connecting…" : "Not Connected") : empty ? "Add a First Model" : "Select a Model");
  adw_status_page_set_description (ADW_STATUS_PAGE (self->content_status),
                                   !loaded || !empty ? NULL : "Models come from an HTTPS address or from a file of this computer.");
  gtk_stack_set_visible_child_name (GTK_STACK (self->content_stack), self->form != NULL ? "form" : "status");
}

/* The files of an animation model and its shared companions; for the others, their companion files. */
static void
add_file_row (GtkWidget *group, const char *title, const char *name, gboolean missing)
{
  GtkWidget *row = adw_action_row_new ();
  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), title);
  g_autofree char *subtitle = missing ? g_strdup_printf (*name != '\0' ? "Missing: %s" : "Missing", name) : g_strdup (name);
  adw_action_row_set_subtitle (ADW_ACTION_ROW (row), subtitle);
  adw_action_row_set_subtitle_selectable (ADW_ACTION_ROW (row), TRUE);
  gtk_widget_add_css_class (row, "property");
  if (missing)
    {
      GtkWidget *icon = gtk_image_new_from_icon_name ("dialog-warning-symbolic");
      gtk_widget_add_css_class (icon, "warning");
      gtk_widget_set_tooltip_text (icon, "The model cannot be used until this file is attached again.");
      adw_action_row_add_suffix (ADW_ACTION_ROW (row), icon);
    }
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), row);
}

static const char *
file_name (const char *path)
{
  const char *slash = strrchr (path, '/');
  return slash != NULL ? slash + 1 : path;
}

static GtkWidget *
files_group (ManagerWindow *self, JsonObject *model)
{
  GtkWidget *group = manager_group_new ("Files", NULL);
  JsonArray *missing = manager_json_array (model, "missingFiles");
  JsonObject *files = manager_json_object (model, "companionFiles");
  JsonObject *options = manager_json_object (model, "recommendedOptions");
  double bytes = manager_json_number (model, "bytes", 0);
  g_autofree char *size = bytes > 0 ? g_format_size ((guint64) bytes) : NULL;
  g_autofree char *name = size != NULL ? g_strdup_printf ("%s (%s)", manager_json_text (model, "fileName"), size) : g_strdup (manager_json_text (model, "fileName"));
  add_file_row (group, "Model", name, manager_json_array_has (missing, "primary"));

  g_autoptr (JsonObject) all = manager_json_copy (files);
  const char *role = manager_json_text (model, "companionRole");
  if (*role != '\0' && *manager_json_text (model, "companionFileName") != '\0')
    json_object_set_string_member (all, role, manager_json_text (model, "companionFileName"));
  for (guint i = 0; missing != NULL && i < json_array_get_length (missing); i++)
    if (!json_object_has_member (all, json_array_get_string_element (missing, i)))
      json_object_set_string_member (all, json_array_get_string_element (missing, i), "");
  static const char *const shared[][2] = { { "vae", "vaeModelId" }, { "text-encoder", "textEncoderModelId" } };
  for (guint i = 0; g_str_has_prefix (self->selected, "animation:") && i < G_N_ELEMENTS (shared); i++)
    {
      const char *id = manager_json_text (options, shared[i][1]);
      JsonObject *companion = manager_client_find_model (self->client, id);
      json_object_set_string_member (all, shared[i][0], companion != NULL ? manager_model_label (companion) : id);
    }
  g_autoptr (GList) roles = json_object_get_members (all);
  for (GList *item = roles; item != NULL; item = item->next)
    if (!g_str_equal (item->data, "primary"))
      add_file_row (group, manager_file_role_label (item->data), file_name (manager_json_text (all, item->data)), manager_json_array_has (missing, item->data));
  return group;
}

static JsonObject *
files_of (JsonObject *model)
{
  JsonObject *files = json_object_new ();
  for (const char *const *key = (const char *const[]) { "companionFiles", "missingFiles", "companionFileName", "bytes", NULL }; *key != NULL; key++)
    if (json_object_has_member (model, *key))
      json_object_set_member (files, *key, json_node_copy (json_object_get_member (model, *key)));
  return files;
}

static void
clear_form (ManagerWindow *self)
{
  g_clear_object (&self->form);
  g_clear_pointer (&self->shown_files, json_object_unref);
  adw_bin_set_child (ADW_BIN (self->form_bin), NULL);
}

static void
show_model (ManagerWindow *self, const char *id)
{
  JsonObject *model = id != NULL ? manager_client_find_model (self->client, id) : NULL;
  g_autofree char *kept = model != NULL ? g_strdup (id) : NULL;
  clear_form (self);
  g_free (self->selected);
  self->selected = g_steal_pointer (&kept);
  if (model != NULL)
    {
      g_autofree char *category = g_strndup (id, strcspn (id, ":"));
      GtkWidget *page = adw_preferences_page_new ();
      self->form = manager_model_form_new (self->client, category, model);
      self->shown_files = files_of (model);
      manager_model_form_fill (self->form, ADW_PREFERENCES_PAGE (page));
      adw_preferences_page_add (ADW_PREFERENCES_PAGE (page), ADW_PREFERENCES_GROUP (files_group (self, model)));
      g_signal_connect_object (self->form, "changed", G_CALLBACK (update), self, G_CONNECT_SWAPPED);
      adw_bin_set_child (ADW_BIN (self->form_bin), page);
    }
  adw_navigation_page_set_title (ADW_NAVIGATION_PAGE (self->content_page), model != NULL ? manager_model_label (model) : "Nukleus Manager");
  update_status_pages (self);
  update (self);
}

static const char *
item_id (AdwSidebarItem *item)
{
  return item != NULL ? g_object_get_data (G_OBJECT (item), "id") : NULL;
}

/* Marks the current model in the list, without showing it again. */
static void
mark_selected (ManagerWindow *self)
{
  AdwSidebarItem *item = NULL;
  guint index = 0;
  while ((item = adw_sidebar_get_item (ADW_SIDEBAR (self->list), index)) != NULL && g_strcmp0 (item_id (item), self->selected) != 0)
    index++;
  self->updating_list = TRUE;
  adw_sidebar_set_selected (ADW_SIDEBAR (self->list), item != NULL ? index : GTK_INVALID_LIST_POSITION);
  self->updating_list = FALSE;
}

static const Section *
section_of (JsonObject *model, const char *category)
{
  const char *kind = manager_json_text (manager_json_object (model, "recommendedOptions"), "subtype");
  guint i = 0;
  while (i < G_N_ELEMENTS (sections) - 1 && !(g_str_equal (sections[i].category, category) && (sections[i].kind == NULL || g_str_equal (sections[i].kind, kind))))
    i++;
  return &sections[i];
}

static void
show_in_item (AdwSidebarItem *item, JsonObject *model)
{
  JsonArray *missing = manager_json_array (model, "missingFiles");
  g_autoptr (GString) detail = g_string_new (NULL);
  for (guint i = 0; missing != NULL && i < json_array_get_length (missing); i++)
    g_string_append_printf (detail, "%s%s", i > 0 ? ", " : "Missing: ", manager_file_role_label (json_array_get_string_element (missing, i)));
  GtkWidget *warning = NULL;
  if (detail->len > 0)
    {
      warning = gtk_image_new_from_icon_name ("dialog-warning-symbolic");
      gtk_widget_add_css_class (warning, "warning");
    }
  adw_sidebar_item_set_title (item, manager_model_label (model));
  adw_sidebar_item_set_subtitle (item, detail->len > 0 ? detail->str : NULL);
  adw_sidebar_item_set_suffix (item, warning);
  adw_sidebar_item_set_tooltip (item, manager_json_text (model, "fileName"));
}

static void
fill_list (ManagerWindow *self)
{
  AdwSidebar *list = ADW_SIDEBAR (self->list);
  g_autoptr (GPtrArray) models = g_ptr_array_new ();
  g_autoptr (GPtrArray) places = g_ptr_array_new ();
  for (guint i = 0; i < G_N_ELEMENTS (sections); i++)
    {
      JsonArray *all = manager_client_get_models (self->client, sections[i].category);
      for (guint j = 0; all != NULL && j < json_array_get_length (all); j++)
        if (section_of (json_array_get_object_element (all, j), sections[i].category) == &sections[i])
          {
            g_ptr_array_add (models, json_array_get_object_element (all, j));
            g_ptr_array_add (places, (gpointer) &sections[i]);
          }
    }

  /* The same models in the same places keep their items, and the list its position. */
  gboolean same = adw_sidebar_get_item (list, models->len) == NULL;
  for (guint i = 0; same && i < models->len; i++)
    {
      AdwSidebarItem *item = adw_sidebar_get_item (list, i);
      same = item != NULL && g_str_equal (item_id (item), manager_json_text (models->pdata[i], "id")) && g_object_get_data (G_OBJECT (item), "section") == places->pdata[i];
    }
  self->updating_list = TRUE;
  if (!same)
    adw_sidebar_remove_all (list);
  AdwSidebarSection *shown = NULL;
  for (guint i = 0; i < models->len; i++)
    {
      const Section *place = places->pdata[i];
      if (same)
        {
          show_in_item (adw_sidebar_get_item (list, i), models->pdata[i]);
          continue;
        }
      if (i == 0 || places->pdata[i - 1] != place)
        {
          shown = adw_sidebar_section_new ();
          adw_sidebar_section_set_title (shown, place->title);
          adw_sidebar_append (list, shown);
        }
      AdwSidebarItem *item = adw_sidebar_item_new ("");
      adw_sidebar_item_set_icon_name (item, place->icon);
      g_object_set_data_full (G_OBJECT (item), "id", g_strdup (manager_json_text (models->pdata[i], "id")), g_free);
      g_object_set_data (G_OBJECT (item), "section", (gpointer) place);
      show_in_item (item, models->pdata[i]);
      adw_sidebar_section_append (shown, item);
    }
  self->updating_list = FALSE;
  mark_selected (self);
}

static void
models_changed (ManagerWindow *self)
{
  fill_list (self);
  /* While the service is away, what the user typed stays. */
  if (manager_client_has_models (self->client) && self->selected != NULL)
    {
      JsonObject *model = manager_client_find_model (self->client, self->selected);
      g_autoptr (JsonObject) files = model != NULL ? files_of (model) : NULL;
      gboolean same = model != NULL && self->form != NULL && manager_model_form_matches (self->form, model) && manager_json_objects_equal (files, self->shown_files);
      if (model == NULL || (!same && !is_dirty (self) && !self->saving))
        {
          g_autofree char *id = g_strdup (self->selected);
          show_model (self, id);
          mark_selected (self);
        }
    }
  update_status_pages (self);
  update (self);
}

static void
forget_next (ManagerWindow *self)
{
  self->next = STEP_NONE;
  g_clear_pointer (&self->next_id, g_free);
}

static void
save (ManagerWindow *self)
{
  g_autoptr (JsonObject) settings = manager_model_form_get_settings (self->form);
  self->saving = manager_client_configure_model (self->client, self->selected, settings);
  if (!self->saving)
    {
      forget_next (self);
      show_toast (self, "The changes could not be sent to the service.");
    }
  update (self);
}

static void
model_configured (ManagerClient *client, const char *id, ManagerWindow *self)
{
  if (!self->saving || g_strcmp0 (id, self->selected) != 0)
    return;
  self->saving = FALSE;
  manager_model_form_mark_saved (self->form);
  g_autoptr (JsonObject) settings = manager_model_form_get_settings (self->form);
  adw_navigation_page_set_title (ADW_NAVIGATION_PAGE (self->content_page), manager_json_text (settings, "displayName"));
  update (self);
  Step next = self->next;
  g_autofree char *next_id = g_steal_pointer (&self->next_id);
  forget_next (self);
  if (next == STEP_NONE)
    show_toast (self, "Changes saved");
  else
    run_step (self, next, next_id);
}

static void
stop_saving (ManagerWindow *self)
{
  self->saving = FALSE;
  forget_next (self);
}

static void
operation_failed (ManagerClient *client, const char *id, const char *message, ManagerWindow *self)
{
  stop_saving (self);
  show_toast (self, message);
  update (self);
}

static void
installed (ManagerInstallDialog *dialog, const char *id, ManagerWindow *self)
{
  /* The list with the new model is on its way: it is shown when it arrives. */
  if (manager_client_find_model (self->client, id) != NULL)
    {
      show_model (self, id);
      mark_selected (self);
    }
  else
    {
      clear_form (self);
      g_set_str (&self->selected, id);
    }
  adw_navigation_split_view_set_show_content (ADW_NAVIGATION_SPLIT_VIEW (self->split), TRUE);
}

static void
delete_answered (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (ManagerWindow) self = data;
  const char *answer = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);
  if (g_str_equal (answer, "delete") && self->selected != NULL && !manager_client_delete_model (self->client, self->selected))
    show_toast (self, "The model could not be deleted.");
}

static void
ask_deletion (ManagerWindow *self)
{
  JsonObject *model = manager_client_find_model (self->client, self->selected);
  AdwDialog *dialog = adw_alert_dialog_new ("Delete This Model?", NULL);
  g_autofree char *body = g_strdup_printf ("“%s” and its companion files will be deleted. This cannot be undone.", manager_model_label (model));
  adw_alert_dialog_set_body (ADW_ALERT_DIALOG (dialog), body);
  adw_alert_dialog_add_responses (ADW_ALERT_DIALOG (dialog), "cancel", "_Cancel", "delete", "_Delete", NULL);
  adw_alert_dialog_set_response_appearance (ADW_ALERT_DIALOG (dialog), "delete", ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_close_response (ADW_ALERT_DIALOG (dialog), "cancel");
  adw_alert_dialog_choose (ADW_ALERT_DIALOG (dialog), GTK_WIDGET (self), NULL, delete_answered, g_object_ref (self));
}

static void
show_install_dialog (ManagerWindow *self, AdwDialog *dialog)
{
  g_signal_connect_object (dialog, "installed", G_CALLBACK (installed), self, 0);
  adw_dialog_present (dialog, GTK_WIDGET (self));
}

static void
run_step (ManagerWindow *self, Step step, const char *id)
{
  switch (step)
    {
    case STEP_SELECT:
      show_model (self, id);
      mark_selected (self);
      break;
    case STEP_CLOSE:
      self->closing = TRUE;
      gtk_window_close (GTK_WINDOW (self));
      break;
    case STEP_ADD:
      {
        g_autofree char *category = self->selected != NULL ? g_strndup (self->selected, strcspn (self->selected, ":")) : g_strdup ("image-generation");
        show_install_dialog (self, manager_add_dialog_new (self->client, category));
        break;
      }
    case STEP_FILES:
      if (self->selected != NULL)
        show_install_dialog (self, manager_files_dialog_new (self->client, self->selected));
      break;
    case STEP_DELETE:
      if (self->selected != NULL)
        ask_deletion (self);
      break;
    case STEP_PRESETS:
      adw_dialog_present (manager_presets_dialog_new (self->client), GTK_WIDGET (self));
      break;
    case STEP_NONE:
    default:
      break;
    }
}

static void
unsaved_answered (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (ManagerWindow) self = data;
  const char *answer = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);
  Step next = self->next;
  g_autofree char *next_id = g_strdup (self->next_id);
  if (g_str_equal (answer, "save") && g_action_get_enabled (g_action_map_lookup_action (G_ACTION_MAP (self), "save")))
    {
      save (self);
      return;
    }
  forget_next (self);
  if (!g_str_equal (answer, "discard"))
    return;
  g_autofree char *selected = g_strdup (self->selected);
  show_model (self, selected);
  run_step (self, next, next_id);
}

/* Does the step now, or once the user said what becomes of the changes. */
static void
request_step (ManagerWindow *self, Step step, const char *id)
{
  if (self->saving || self->next != STEP_NONE)
    return;
  if (!is_dirty (self))
    {
      run_step (self, step, id);
      return;
    }
  self->next = step;
  self->next_id = g_strdup (id);
  AdwDialog *dialog = adw_alert_dialog_new ("Save Changes?", "The changes to this model are not saved.");
  adw_alert_dialog_add_responses (ADW_ALERT_DIALOG (dialog), "cancel", "_Cancel", "discard", "_Discard", "save", "_Save", NULL);
  adw_alert_dialog_set_response_appearance (ADW_ALERT_DIALOG (dialog), "discard", ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_response_appearance (ADW_ALERT_DIALOG (dialog), "save", ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_response_enabled (ADW_ALERT_DIALOG (dialog), "save",
                                         g_action_get_enabled (g_action_map_lookup_action (G_ACTION_MAP (self), "save")));
  adw_alert_dialog_set_default_response (ADW_ALERT_DIALOG (dialog), "save");
  adw_alert_dialog_set_close_response (ADW_ALERT_DIALOG (dialog), "cancel");
  adw_alert_dialog_choose (ADW_ALERT_DIALOG (dialog), GTK_WIDGET (self), NULL, unsaved_answered, g_object_ref (self));
}

static void
item_selected (ManagerWindow *self)
{
  const char *chosen = item_id (adw_sidebar_get_selected_item (ADW_SIDEBAR (self->list)));
  if (self->updating_list || chosen == NULL || g_strcmp0 (chosen, self->selected) == 0)
    return;
  g_autofree char *id = g_strdup (chosen);
  if (is_dirty (self))
    mark_selected (self);
  request_step (self, STEP_SELECT, id);
}

static void
item_activated (ManagerWindow *self)
{
  adw_navigation_split_view_set_show_content (ADW_NAVIGATION_SPLIT_VIEW (self->split), TRUE);
}

static void
open_connection (ManagerWindow *self)
{
  if (adw_application_window_get_visible_dialog (ADW_APPLICATION_WINDOW (self)) != NULL)
    return;
  const char *problem = manager_client_get_state (self->client) == MANAGER_STATE_REFUSED ? manager_client_get_problem (self->client) : "";
  g_autofree char *kept = g_strdup (problem);
  adw_dialog_present (manager_connection_dialog_new (self->connection, manager_client_get_host (self->client), kept), GTK_WIDGET (self));
}

static void
state_changed (ManagerWindow *self)
{
  if (!manager_client_is_connected (self->client))
    stop_saving (self);
  update_status_pages (self);
  update (self);
  /* Only the user has the key. The banner offers the dialog again after this. */
  if (manager_client_get_state (self->client) == MANAGER_STATE_REFUSED && !self->asked_key)
    {
      self->asked_key = TRUE;
      open_connection (self);
    }
}

static void
add_activated (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  request_step (data, STEP_ADD, NULL);
}

static void
files_activated (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  request_step (data, STEP_FILES, NULL);
}

static void
delete_activated (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  request_step (data, STEP_DELETE, NULL);
}

static void
presets_activated (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  request_step (data, STEP_PRESETS, NULL);
}

static void
save_activated (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  save (data);
}

static void
connection_activated (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  open_connection (data);
}

static void
about_activated (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  adw_show_about_dialog (GTK_WIDGET (data), "application-name", "Nukleus Manager", "application-icon", APPLICATION_ID, "version", APPLICATION_VERSION,
                         "developer-name", "Kodara", "website", "https://github.com/Kodara-me/nukleus", "issue-url",
                         "https://github.com/Kodara-me/nukleus/issues", NULL);
}

static gboolean
manager_window_close_request (GtkWindow *window)
{
  ManagerWindow *self = MANAGER_WINDOW (window);
  if (!self->closing && (is_dirty (self) || self->saving))
    {
      request_step (self, STEP_CLOSE, NULL);
      return GDK_EVENT_STOP;
    }
  int width, height;
  gtk_window_get_default_size (window, &width, &height);
  manager_settings_set_window (self->settings, width, height, gtk_window_is_maximized (window));
  return GTK_WINDOW_CLASS (manager_window_parent_class)->close_request (window);
}

static void
manager_window_dispose (GObject *object)
{
  ManagerWindow *self = MANAGER_WINDOW (object);
  g_clear_object (&self->form);
  g_clear_pointer (&self->shown_files, json_object_unref);
  g_clear_object (&self->client);
  g_clear_object (&self->connection);
  g_clear_object (&self->settings);
  g_clear_pointer (&self->selected, g_free);
  g_clear_pointer (&self->next_id, g_free);
  G_OBJECT_CLASS (manager_window_parent_class)->dispose (object);
}

static void
manager_window_class_init (ManagerWindowClass *class)
{
  G_OBJECT_CLASS (class)->dispose = manager_window_dispose;
  GTK_WINDOW_CLASS (class)->close_request = manager_window_close_request;
}

static GtkWidget *
connection_banner (void)
{
  GtkWidget *banner = adw_banner_new ("");
  adw_banner_set_use_markup (ADW_BANNER (banner), FALSE);
  adw_banner_set_button_label (ADW_BANNER (banner), "Connection…");
  gtk_actionable_set_action_name (GTK_ACTIONABLE (banner), "win.connection");
  return banner;
}

static GtkWidget *
menu_button (GMenu *menu, const char *icon, const char *tooltip)
{
  GtkWidget *button = gtk_menu_button_new ();
  gtk_menu_button_set_icon_name (GTK_MENU_BUTTON (button), icon);
  gtk_menu_button_set_menu_model (GTK_MENU_BUTTON (button), G_MENU_MODEL (menu));
  gtk_widget_set_tooltip_text (button, tooltip);
  return button;
}

static GtkWidget *
make_sidebar (ManagerWindow *self)
{
  GtkWidget *view = adw_toolbar_view_new ();
  GtkWidget *header = adw_header_bar_new ();
  GtkWidget *add = gtk_button_new_from_icon_name ("list-add-symbolic");
  gtk_widget_set_tooltip_text (add, "Add Model");
  gtk_actionable_set_action_name (GTK_ACTIONABLE (add), "win.add");
  adw_header_bar_pack_start (ADW_HEADER_BAR (header), add);
  g_autoptr (GMenu) menu = g_menu_new ();
  g_menu_append (menu, "_Presets…", "win.presets");
  g_menu_append (menu, "_Connection…", "win.connection");
  g_menu_append (menu, "_About Nukleus Manager", "win.about");
  GtkWidget *menu_widget = menu_button (menu, "open-menu-symbolic", "Main Menu");
  gtk_menu_button_set_primary (GTK_MENU_BUTTON (menu_widget), TRUE);
  adw_header_bar_pack_end (ADW_HEADER_BAR (header), menu_widget);
  adw_toolbar_view_add_top_bar (ADW_TOOLBAR_VIEW (view), header);
  self->sidebar_banner = connection_banner ();
  adw_toolbar_view_add_top_bar (ADW_TOOLBAR_VIEW (view), self->sidebar_banner);

  self->list = adw_sidebar_new ();
  g_signal_connect_object (self->list, "notify::selected", G_CALLBACK (item_selected), self, G_CONNECT_SWAPPED);
  g_signal_connect_object (self->list, "activated", G_CALLBACK (item_activated), self, G_CONNECT_SWAPPED);
  self->sidebar_status = adw_status_page_new ();
  gtk_widget_add_css_class (self->sidebar_status, "compact");
  self->sidebar_stack = gtk_stack_new ();
  gtk_stack_add_named (GTK_STACK (self->sidebar_stack), self->sidebar_status, "status");
  gtk_stack_add_named (GTK_STACK (self->sidebar_stack), self->list, "list");
  adw_toolbar_view_set_content (ADW_TOOLBAR_VIEW (view), self->sidebar_stack);
  return manager_page_new ("Models", "models", view);
}

static GtkWidget *
make_content (ManagerWindow *self)
{
  GtkWidget *view = adw_toolbar_view_new ();
  GtkWidget *header = adw_header_bar_new ();
  g_autoptr (GMenu) menu = g_menu_new ();
  g_menu_append (menu, "_Optional Files…", "win.files");
  g_menu_append (menu, "_Delete…", "win.delete");
  self->model_menu = menu_button (menu, "view-more-symbolic", "Model Menu");
  self->save = gtk_button_new_with_mnemonic ("_Save");
  gtk_widget_add_css_class (self->save, "suggested-action");
  gtk_actionable_set_action_name (GTK_ACTIONABLE (self->save), "win.save");
  adw_header_bar_pack_end (ADW_HEADER_BAR (header), self->model_menu);
  adw_header_bar_pack_end (ADW_HEADER_BAR (header), self->save);
  adw_toolbar_view_add_top_bar (ADW_TOOLBAR_VIEW (view), header);
  self->content_banner = connection_banner ();
  self->problem_banner = adw_banner_new ("");
  adw_banner_set_use_markup (ADW_BANNER (self->problem_banner), FALSE);
  gtk_widget_set_name (self->problem_banner, "problem");
  adw_toolbar_view_add_top_bar (ADW_TOOLBAR_VIEW (view), self->content_banner);
  adw_toolbar_view_add_top_bar (ADW_TOOLBAR_VIEW (view), self->problem_banner);
  self->content_status = adw_status_page_new ();
  adw_status_page_set_icon_name (ADW_STATUS_PAGE (self->content_status), "package-x-generic-symbolic");
  self->form_bin = adw_bin_new ();
  self->content_stack = gtk_stack_new ();
  gtk_stack_add_named (GTK_STACK (self->content_stack), self->content_status, "status");
  gtk_stack_add_named (GTK_STACK (self->content_stack), self->form_bin, "form");
  adw_toolbar_view_set_content (ADW_TOOLBAR_VIEW (view), self->content_stack);
  self->content_page = manager_page_new ("Nukleus Manager", "model", view);
  return self->content_page;
}

static void
manager_window_init (ManagerWindow *self)
{
  static const GActionEntry actions[] = { { "add", add_activated, NULL, NULL, NULL, { 0 } },
                                          { "files", files_activated, NULL, NULL, NULL, { 0 } },
                                          { "delete", delete_activated, NULL, NULL, NULL, { 0 } },
                                          { "presets", presets_activated, NULL, NULL, NULL, { 0 } },
                                          { "save", save_activated, NULL, NULL, NULL, { 0 } },
                                          { "connection", connection_activated, NULL, NULL, NULL, { 0 } },
                                          { "about", about_activated, NULL, NULL, NULL, { 0 } } };
  g_action_map_add_action_entries (G_ACTION_MAP (self), actions, G_N_ELEMENTS (actions), self);
  gtk_window_set_title (GTK_WINDOW (self), "Nukleus Manager");
  gtk_window_set_icon_name (GTK_WINDOW (self), APPLICATION_ID);
  gtk_widget_set_size_request (GTK_WIDGET (self), 360, 294);
  self->split = adw_navigation_split_view_new ();
  adw_navigation_split_view_set_min_sidebar_width (ADW_NAVIGATION_SPLIT_VIEW (self->split), 260);
  adw_navigation_split_view_set_max_sidebar_width (ADW_NAVIGATION_SPLIT_VIEW (self->split), 360);
  adw_navigation_split_view_set_sidebar_width_fraction (ADW_NAVIGATION_SPLIT_VIEW (self->split), 0.33);
  adw_navigation_split_view_set_sidebar (ADW_NAVIGATION_SPLIT_VIEW (self->split), ADW_NAVIGATION_PAGE (make_sidebar (self)));
  adw_navigation_split_view_set_content (ADW_NAVIGATION_SPLIT_VIEW (self->split), ADW_NAVIGATION_PAGE (make_content (self)));
  self->toasts = adw_toast_overlay_new ();
  adw_toast_overlay_set_child (ADW_TOAST_OVERLAY (self->toasts), self->split);
  adw_application_window_set_content (ADW_APPLICATION_WINDOW (self), self->toasts);

  AdwBreakpoint *narrow = adw_breakpoint_new (adw_breakpoint_condition_parse ("max-width: 680sp"));
  g_auto (GValue) collapsed = G_VALUE_INIT;
  g_value_init (&collapsed, G_TYPE_BOOLEAN);
  g_value_set_boolean (&collapsed, TRUE);
  adw_breakpoint_add_setter (narrow, G_OBJECT (self->split), "collapsed", &collapsed);
  g_auto (GValue) page = G_VALUE_INIT;
  g_value_init (&page, ADW_TYPE_SIDEBAR_MODE);
  g_value_set_enum (&page, ADW_SIDEBAR_MODE_PAGE);
  adw_breakpoint_add_setter (narrow, G_OBJECT (self->list), "mode", &page);
  adw_application_window_add_breakpoint (ADW_APPLICATION_WINDOW (self), narrow);
}

GtkWindow *
manager_window_new (GtkApplication *application, ManagerClient *client, ManagerConnection *connection, ManagerSettings *settings)
{
  ManagerWindow *self = g_object_new (MANAGER_TYPE_WINDOW, "application", application, NULL);
  self->client = g_object_ref (client);
  self->connection = g_object_ref (connection);
  self->settings = g_object_ref (settings);
  int width, height;
  gboolean maximized;
  manager_settings_get_window (settings, &width, &height, &maximized);
  gtk_window_set_default_size (GTK_WINDOW (self), width, height);
  if (maximized)
    gtk_window_maximize (GTK_WINDOW (self));
  g_signal_connect_object (client, "state-changed", G_CALLBACK (state_changed), self, G_CONNECT_SWAPPED);
  g_signal_connect_object (client, "models-changed", G_CALLBACK (models_changed), self, G_CONNECT_SWAPPED);
  g_signal_connect_object (client, "routing-changed", G_CALLBACK (update), self, G_CONNECT_SWAPPED);
  g_signal_connect_object (client, "model-configured", G_CALLBACK (model_configured), self, 0);
  g_signal_connect_object (client, "operation-failed", G_CALLBACK (operation_failed), self, 0);
  g_signal_connect_object (self->split, "notify::collapsed", G_CALLBACK (update), self, G_CONNECT_SWAPPED);
  g_signal_connect_object (connection, "notice", G_CALLBACK (show_toast), self, G_CONNECT_SWAPPED);
  show_model (self, NULL);
  return GTK_WINDOW (self);
}
