#include "manager-presets-dialog.h"
#include "manager-json.h"
#include "manager-rules.h"
#include "manager-widgets.h"

struct _ManagerPresetsDialog
{
  AdwDialog parent_instance;
  ManagerClient *client;
  JsonObject *draft;
  JsonObject *saved;
  GtkWidget *navigation;
  GtkWidget *list_bin;
  GtkWidget *save;
  GtkWidget *banner;
  gboolean saving;
};

G_DEFINE_FINAL_TYPE (ManagerPresetsDialog, manager_presets_dialog, ADW_TYPE_DIALOG)

static void show_list (ManagerPresetsDialog *self);

static void
show_message (ManagerPresetsDialog *self, const char *message)
{
  adw_banner_set_title (ADW_BANNER (self->banner), message);
  adw_banner_set_revealed (ADW_BANNER (self->banner), *message != '\0');
}

static gboolean
is_dirty (ManagerPresetsDialog *self)
{
  return !manager_json_objects_equal (self->draft, self->saved);
}

static void
update (ManagerPresetsDialog *self)
{
  g_autofree char *problem = NULL;
  gboolean valid = manager_validate_routing (self->draft, &problem);
  if (!valid)
    show_message (self, problem);
  else if (!manager_client_is_connected (self->client))
    show_message (self, "The service is not connected. Your changes are kept here.");
  else
    show_message (self, "");
  gtk_widget_set_sensitive (self->save, valid && is_dirty (self) && !self->saving && manager_client_is_connected (self->client));
  gtk_widget_set_sensitive (self->navigation, !self->saving);
  adw_dialog_set_can_close (ADW_DIALOG (self), !self->saving && !is_dirty (self));
}

/* The item being edited, a member of the draft, is kept by each row that changes it. */
static JsonObject *
item_of (gpointer row)
{
  return g_object_get_data (G_OBJECT (row), "item");
}

static void
bind (GtkWidget *row, JsonObject *item, const char *key)
{
  g_object_set_data_full (G_OBJECT (row), "item", json_object_ref (item), (GDestroyNotify) json_object_unref);
  g_object_set_data (G_OBJECT (row), "key", (gpointer) key);
  gtk_widget_set_name (row, key);
}

static void
text_changed (GtkEditable *row, ManagerPresetsDialog *self)
{
  const char *text = gtk_editable_get_text (row);
  json_object_set_string_member (item_of (row), g_object_get_data (G_OBJECT (row), "key"), text);
  manager_mark_row (GTK_WIDGET (row), manager_is_name (text));
  update (self);
}

static void
prefix_changed (GtkTextBuffer *buffer, ManagerPresetsDialog *self)
{
  GtkTextIter start, end;
  gtk_text_buffer_get_bounds (buffer, &start, &end);
  g_autofree char *text = gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
  json_object_set_string_member (item_of (buffer), g_object_get_data (G_OBJECT (buffer), "key"), text);
  update (self);
}

static void
number_changed (AdwSpinRow *row, GParamSpec *property, ManagerPresetsDialog *self)
{
  JsonObject *item = item_of (row);
  if (*manager_json_text (item, "modelId") == '\0')
    return;
  g_autofree char *text = g_strdup_printf ("%.*f", (int) adw_spin_row_get_digits (row), adw_spin_row_get_value (row));
  manager_json_set_number (item, g_object_get_data (G_OBJECT (row), "key"), g_strtod (text, NULL));
  update (self);
}

/* What the model recommends, or what the service uses without a recommendation. */
static double
recommended (ManagerPresetsDialog *self, const char *model_id, const char *key)
{
  g_autoptr (JsonObject) defaults = manager_default_options ("image-generation");
  JsonObject *options = manager_json_object (manager_client_find_model (self->client, model_id), "recommendedOptions");
  return manager_json_number (options, key, manager_json_number (defaults, key, 0));
}

static void
show_numbers (ManagerPresetsDialog *self, GtkWidget *model_row)
{
  JsonObject *item = item_of (model_row);
  const char *id = manager_json_text (item, "modelId");
  static const char *const keys[] = { "steps", "cfgScale" };
  for (guint i = 0; i < G_N_ELEMENTS (keys); i++)
    {
      GtkWidget *row = g_object_get_data (G_OBJECT (model_row), keys[i]);
      gtk_widget_set_visible (row, *id != '\0');
      if (*id != '\0')
        adw_spin_row_set_value (ADW_SPIN_ROW (row), manager_json_number (item, keys[i], recommended (self, id, keys[i])));
    }
}

static void
model_chosen (ManagerChoiceRow *row, ManagerPresetsDialog *self)
{
  JsonObject *item = item_of (row);
  const char *id = manager_choice_row_get_id (row);
  json_object_set_string_member (item, "modelId", id);
  if (*id != '\0')
    {
      manager_json_set_number (item, "steps", recommended (self, id, "steps"));
      manager_json_set_number (item, "cfgScale", recommended (self, id, "cfgScale"));
    }
  else
    {
      json_object_remove_member (item, "steps");
      json_object_remove_member (item, "cfgScale");
    }
  show_numbers (self, GTK_WIDGET (row));
  update (self);
}

static void
views_chosen (ManagerChoiceRow *row, ManagerPresetsDialog *self)
{
  json_object_set_int_member (item_of (row), "identityViews", g_ascii_strtoll (manager_choice_row_get_id (row), NULL, 10));
  update (self);
}

static void
default_changed (AdwSwitchRow *row, GParamSpec *property, ManagerPresetsDialog *self)
{
  /* Exactly one quality is the default: another one has to be chosen to change it. */
  if (!adw_switch_row_get_active (row))
    return;
  JsonArray *qualities = manager_json_array (self->draft, "editingQualities");
  for (guint i = 0; i < json_array_get_length (qualities); i++)
    {
      JsonObject *quality = json_array_get_object_element (qualities, i);
      json_object_set_boolean_member (quality, "default", quality == item_of (row));
    }
  gtk_widget_set_sensitive (GTK_WIDGET (row), FALSE);
  update (self);
}

static void
add_text_row (ManagerPresetsDialog *self, GtkWidget *group, JsonObject *item, const char *title, const char *key)
{
  GtkWidget *row = adw_entry_row_new ();
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), title);
  adw_entry_row_set_max_length (ADW_ENTRY_ROW (row), MANAGER_MAXIMUM_NAME_LENGTH);
  gtk_editable_set_text (GTK_EDITABLE (row), manager_json_text (item, key));
  bind (row, item, key);
  g_signal_connect_object (row, "changed", G_CALLBACK (text_changed), self, 0);
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), row);
}

static GtkWidget *
add_number_row (ManagerPresetsDialog *self, GtkWidget *group, JsonObject *item, const char *title, const char *key, double minimum, double maximum,
                double step, guint digits)
{
  GtkWidget *row = adw_spin_row_new_with_range (minimum, maximum, step);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), title);
  adw_spin_row_set_digits (ADW_SPIN_ROW (row), digits);
  bind (row, item, key);
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), row);
  return row;
}

static void
add_prefix (ManagerPresetsDialog *self, GtkWidget *page, JsonObject *item, const char *title, const char *key)
{
  GtkWidget *group = manager_group_new (title, NULL);
  GtkWidget *view = gtk_text_view_new ();
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (view), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_accepts_tab (GTK_TEXT_VIEW (view), FALSE);
  gtk_text_view_set_top_margin (GTK_TEXT_VIEW (view), 12);
  gtk_text_view_set_bottom_margin (GTK_TEXT_VIEW (view), 12);
  gtk_text_view_set_left_margin (GTK_TEXT_VIEW (view), 12);
  gtk_text_view_set_right_margin (GTK_TEXT_VIEW (view), 12);
  gtk_text_buffer_set_text (buffer, manager_json_text (item, key), -1);
  gtk_accessible_update_property (GTK_ACCESSIBLE (view), GTK_ACCESSIBLE_PROPERTY_LABEL, title, -1);
  gtk_widget_set_name (view, key);
  g_object_set_data_full (G_OBJECT (buffer), "item", json_object_ref (item), (GDestroyNotify) json_object_unref);
  g_object_set_data (G_OBJECT (buffer), "key", (gpointer) key);
  g_signal_connect_object (buffer, "changed", G_CALLBACK (prefix_changed), self, 0);
  GtkWidget *scroll = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_min_content_height (GTK_SCROLLED_WINDOW (scroll), 96);
  gtk_scrolled_window_set_max_content_height (GTK_SCROLLED_WINDOW (scroll), 240);
  gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (scroll), TRUE);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), view);
  gtk_widget_add_css_class (scroll, "card");
  gtk_widget_set_overflow (scroll, GTK_OVERFLOW_HIDDEN);
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), scroll);
  adw_preferences_page_add (ADW_PREFERENCES_PAGE (page), ADW_PREFERENCES_GROUP (group));
}

static void
remove_preset (GtkButton *button, ManagerPresetsDialog *self)
{
  JsonArray *presets = manager_json_array (self->draft, "presets");
  for (guint i = 0; i < json_array_get_length (presets); i++)
    if (json_array_get_object_element (presets, i) == item_of (button))
      {
        json_array_remove_element (presets, i);
        break;
      }
  adw_navigation_view_pop (ADW_NAVIGATION_VIEW (self->navigation));
  update (self);
}

static void
open_item (ManagerPresetsDialog *self, JsonObject *item)
{
  static const char *const portraits[][2] = { { "1", "1 portrait" }, { "2", "2 portraits" }, { "4", "4 portraits" } };
  gboolean preset = !json_object_has_member (item, "default");
  GtkWidget *page = adw_preferences_page_new ();
  GtkWidget *group = manager_group_new ("", NULL);
  if (preset)
    {
      add_text_row (self, group, item, "Name in English", "name");
      add_text_row (self, group, item, "Name in French", "nameFr");
    }
  GtkWidget *model_row = manager_choice_row_new ("Model");
  bind (model_row, item, "modelId");
  manager_choice_row_begin (MANAGER_CHOICE_ROW (model_row));
  manager_choice_row_add (MANAGER_CHOICE_ROW (model_row), "", "Not assigned");
  JsonArray *models = manager_client_get_models (self->client, "image-generation");
  for (guint i = 0; models != NULL && i < json_array_get_length (models); i++)
    {
      JsonObject *model = json_array_get_object_element (models, i);
      if (manager_json_flag (manager_json_object (model, "recommendedOptions"), preset ? "canGenerate" : "canEdit", TRUE))
        manager_choice_row_add (MANAGER_CHOICE_ROW (model_row), manager_json_text (model, "id"), manager_model_label (model));
    }
  manager_choice_row_end (MANAGER_CHOICE_ROW (model_row), manager_json_text (item, "modelId"));
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), model_row);
  GtkWidget *steps = add_number_row (self, group, item, "Steps", "steps", 1, 200, 1, 0);
  GtkWidget *cfg = add_number_row (self, group, item, "CFG scale", "cfgScale", 0, 100, 0.5, 2);
  g_object_set_data (G_OBJECT (model_row), "steps", steps);
  g_object_set_data (G_OBJECT (model_row), "cfgScale", cfg);
  show_numbers (self, model_row);
  g_signal_connect_object (steps, "notify::value", G_CALLBACK (number_changed), self, 0);
  g_signal_connect_object (cfg, "notify::value", G_CALLBACK (number_changed), self, 0);
  g_signal_connect_object (model_row, "chosen", G_CALLBACK (model_chosen), self, 0);
  if (preset)
    {
      GtkWidget *views = manager_choice_row_new ("Identity portraits");
      g_autofree char *selected = g_strdup_printf ("%d", (int) manager_json_number (item, "identityViews", 1));
      bind (views, item, "identityViews");
      manager_choice_row_begin (MANAGER_CHOICE_ROW (views));
      for (guint i = 0; i < G_N_ELEMENTS (portraits); i++)
        manager_choice_row_add (MANAGER_CHOICE_ROW (views), portraits[i][0], portraits[i][1]);
      manager_choice_row_end (MANAGER_CHOICE_ROW (views), selected);
      g_signal_connect_object (views, "chosen", G_CALLBACK (views_chosen), self, 0);
      adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), views);
    }
  else
    {
      GtkWidget *row = adw_switch_row_new ();
      gboolean is_default = manager_json_flag (item, "default", FALSE);
      adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), "Default quality");
      adw_action_row_set_subtitle (ADW_ACTION_ROW (row), "Used when an application does not offer the choice");
      bind (row, item, "default");
      adw_switch_row_set_active (ADW_SWITCH_ROW (row), is_default);
      gtk_widget_set_sensitive (row, !is_default);
      g_signal_connect_object (row, "notify::active", G_CALLBACK (default_changed), self, 0);
      adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), row);
    }
  adw_preferences_page_add (ADW_PREFERENCES_PAGE (page), ADW_PREFERENCES_GROUP (group));
  add_prefix (self, page, item, "Positive prefix", "positivePrefix");
  add_prefix (self, page, item, "Negative prefix", "negativePrefix");
  if (preset && json_array_get_length (manager_json_array (self->draft, "presets")) > 1)
    {
      GtkWidget *actions = adw_preferences_group_new ();
      GtkWidget *button = gtk_button_new_with_label ("Remove Preset");
      bind (button, item, "remove");
      gtk_widget_add_css_class (button, "destructive-action");
      gtk_widget_add_css_class (button, "pill");
      gtk_widget_set_halign (button, GTK_ALIGN_CENTER);
      g_signal_connect_object (button, "clicked", G_CALLBACK (remove_preset), self, 0);
      adw_preferences_group_add (ADW_PREFERENCES_GROUP (actions), button);
      adw_preferences_page_add (ADW_PREFERENCES_PAGE (page), ADW_PREFERENCES_GROUP (actions));
    }
  GtkWidget *view = adw_toolbar_view_new ();
  GtkWidget *header = adw_header_bar_new ();
  adw_toolbar_view_add_top_bar (ADW_TOOLBAR_VIEW (view), header);
  adw_toolbar_view_set_content (ADW_TOOLBAR_VIEW (view), page);
  adw_navigation_view_push (ADW_NAVIGATION_VIEW (self->navigation),
                            ADW_NAVIGATION_PAGE (manager_page_new (preset ? "Preset" : manager_json_text (item, "name"), "item", view)));
}

static void
item_activated (AdwActionRow *row, ManagerPresetsDialog *self)
{
  open_item (self, item_of (row));
}

static void
add_preset (ManagerPresetsDialog *self)
{
  JsonArray *presets = manager_json_array (self->draft, "presets");
  g_autofree char *uuid = g_uuid_string_random ();
  g_auto (GStrv) parts = g_strsplit (uuid, "-", -1);
  g_autofree char *id = g_strdup_printf ("preset-%s%s", parts[0], parts[1]);
  JsonObject *preset = json_object_new ();
  json_object_set_string_member (preset, "id", id);
  json_object_set_string_member (preset, "name", "New preset");
  json_object_set_string_member (preset, "nameFr", "Nouveau préréglage");
  json_object_set_string_member (preset, "positivePrefix", "");
  json_object_set_string_member (preset, "negativePrefix", "");
  json_object_set_int_member (preset, "identityViews", 1);
  json_object_set_string_member (preset, "modelId", "");
  json_array_add_object_element (presets, preset);
  update (self);
  show_list (self);
  open_item (self, preset);
}

static void
add_item_row (ManagerPresetsDialog *self, GtkWidget *group, JsonObject *item)
{
  GtkWidget *row = adw_action_row_new ();
  const char *id = manager_json_text (item, "modelId");
  JsonObject *model = manager_client_find_model (self->client, id);
  g_autofree char *subtitle = *id == '\0' ? g_strdup ("Not assigned") : model != NULL ? g_strdup (manager_model_label (model)) : g_strdup_printf ("Unavailable: %s", id);
  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), manager_json_text (item, "name"));
  adw_action_row_set_subtitle (ADW_ACTION_ROW (row), subtitle);
  bind (row, item, manager_json_text (item, "id"));
  if (manager_json_flag (item, "default", FALSE))
    {
      GtkWidget *label = gtk_label_new ("Default");
      gtk_widget_add_css_class (label, "dimmed");
      adw_action_row_add_suffix (ADW_ACTION_ROW (row), label);
    }
  adw_action_row_add_suffix (ADW_ACTION_ROW (row), gtk_image_new_from_icon_name ("go-next-symbolic"));
  gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (row), TRUE);
  g_signal_connect_object (row, "activated", G_CALLBACK (item_activated), self, 0);
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), row);
}

static void
show_list (ManagerPresetsDialog *self)
{
  GtkWidget *page = adw_preferences_page_new ();
  GtkWidget *generation = manager_group_new ("Generation", NULL);
  GtkWidget *editing = manager_group_new ("Editing", NULL);
  JsonArray *presets = manager_json_array (self->draft, "presets");
  JsonArray *qualities = manager_json_array (self->draft, "editingQualities");
  for (guint i = 0; presets != NULL && i < json_array_get_length (presets); i++)
    add_item_row (self, generation, json_array_get_object_element (presets, i));
  for (guint i = 0; qualities != NULL && i < json_array_get_length (qualities); i++)
    add_item_row (self, editing, json_array_get_object_element (qualities, i));
  GtkWidget *add = gtk_button_new_from_icon_name ("list-add-symbolic");
  gtk_widget_set_name (add, "addPreset");
  gtk_widget_set_tooltip_text (add, "Add Preset");
  gtk_widget_add_css_class (add, "flat");
  gtk_widget_set_sensitive (add, presets != NULL && json_array_get_length (presets) < MANAGER_MAXIMUM_PRESETS);
  g_signal_connect_object (add, "clicked", G_CALLBACK (add_preset), self, G_CONNECT_SWAPPED);
  adw_preferences_group_set_header_suffix (ADW_PREFERENCES_GROUP (generation), add);
  adw_preferences_page_add (ADW_PREFERENCES_PAGE (page), ADW_PREFERENCES_GROUP (generation));
  adw_preferences_page_add (ADW_PREFERENCES_PAGE (page), ADW_PREFERENCES_GROUP (editing));
  adw_bin_set_child (ADW_BIN (self->list_bin), page);
}

static void
save (ManagerPresetsDialog *self)
{
  self->saving = manager_client_configure_routing (self->client, self->draft);
  update (self);
  if (!self->saving)
    show_message (self, "The presets could not be sent to the service.");
}

static void
configured (ManagerPresetsDialog *self)
{
  if (self->saving)
    adw_dialog_force_close (ADW_DIALOG (self));
}

static void
failed (ManagerClient *client, const char *message, ManagerPresetsDialog *self)
{
  self->saving = FALSE;
  update (self);
  show_message (self, message);
}

static void
state_changed (ManagerPresetsDialog *self)
{
  if (!manager_client_is_connected (self->client))
    self->saving = FALSE;
  update (self);
}

static void
close_answered (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (ManagerPresetsDialog) self = data;
  const char *answer = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);
  if (g_str_equal (answer, "discard"))
    adw_dialog_force_close (ADW_DIALOG (self));
  else if (g_str_equal (answer, "save"))
    save (self);
}

static void
close_attempted (ManagerPresetsDialog *self)
{
  if (self->saving)
    return;
  AdwDialog *dialog = adw_alert_dialog_new ("Save Changes?", "The changes to the presets are not saved.");
  adw_alert_dialog_add_responses (ADW_ALERT_DIALOG (dialog), "cancel", "_Cancel", "discard", "_Discard", "save", "_Save", NULL);
  adw_alert_dialog_set_response_appearance (ADW_ALERT_DIALOG (dialog), "discard", ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_response_appearance (ADW_ALERT_DIALOG (dialog), "save", ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_response_enabled (ADW_ALERT_DIALOG (dialog), "save", gtk_widget_get_sensitive (self->save));
  adw_alert_dialog_set_default_response (ADW_ALERT_DIALOG (dialog), "save");
  adw_alert_dialog_set_close_response (ADW_ALERT_DIALOG (dialog), "cancel");
  adw_alert_dialog_choose (ADW_ALERT_DIALOG (dialog), GTK_WIDGET (self), NULL, close_answered, g_object_ref (self));
}

static void
manager_presets_dialog_dispose (GObject *object)
{
  ManagerPresetsDialog *self = MANAGER_PRESETS_DIALOG (object);
  g_clear_object (&self->client);
  g_clear_pointer (&self->draft, json_object_unref);
  g_clear_pointer (&self->saved, json_object_unref);
  G_OBJECT_CLASS (manager_presets_dialog_parent_class)->dispose (object);
}

static void
manager_presets_dialog_class_init (ManagerPresetsDialogClass *class)
{
  G_OBJECT_CLASS (class)->dispose = manager_presets_dialog_dispose;
}

static void
manager_presets_dialog_init (ManagerPresetsDialog *self)
{
  GtkWidget *view = adw_toolbar_view_new ();
  GtkWidget *header = adw_header_bar_new ();
  self->save = gtk_button_new_with_mnemonic ("_Save");
  gtk_widget_set_name (self->save, "savePresets");
  gtk_widget_add_css_class (self->save, "suggested-action");
  g_signal_connect_object (self->save, "clicked", G_CALLBACK (save), self, G_CONNECT_SWAPPED);
  adw_header_bar_pack_start (ADW_HEADER_BAR (header), self->save);
  adw_toolbar_view_add_top_bar (ADW_TOOLBAR_VIEW (view), header);
  self->list_bin = adw_bin_new ();
  adw_toolbar_view_set_content (ADW_TOOLBAR_VIEW (view), self->list_bin);
  self->navigation = adw_navigation_view_new ();
  adw_navigation_view_push (ADW_NAVIGATION_VIEW (self->navigation), ADW_NAVIGATION_PAGE (manager_page_new ("Presets", "list", view)));
  g_signal_connect_object (self->navigation, "popped", G_CALLBACK (show_list), self, G_CONNECT_SWAPPED);
  GtkWidget *outer = adw_toolbar_view_new ();
  self->banner = adw_banner_new ("");
  adw_banner_set_use_markup (ADW_BANNER (self->banner), FALSE);
  adw_toolbar_view_add_bottom_bar (ADW_TOOLBAR_VIEW (outer), self->banner);
  adw_toolbar_view_set_content (ADW_TOOLBAR_VIEW (outer), self->navigation);
  adw_dialog_set_child (ADW_DIALOG (self), outer);
  adw_dialog_set_title (ADW_DIALOG (self), "Presets");
  adw_dialog_set_content_width (ADW_DIALOG (self), 560);
  adw_dialog_set_content_height (ADW_DIALOG (self), 640);
  g_signal_connect (self, "close-attempt", G_CALLBACK (close_attempted), NULL);
}

AdwDialog *
manager_presets_dialog_new (ManagerClient *client)
{
  ManagerPresetsDialog *self = g_object_new (MANAGER_TYPE_PRESETS_DIALOG, NULL);
  self->client = g_object_ref (client);
  self->draft = manager_json_copy (manager_client_get_routing (client));
  self->saved = manager_json_copy (self->draft);
  g_signal_connect_object (client, "routing-configured", G_CALLBACK (configured), self, G_CONNECT_SWAPPED);
  g_signal_connect_object (client, "routing-failed", G_CALLBACK (failed), self, 0);
  g_signal_connect_object (client, "state-changed", G_CALLBACK (state_changed), self, G_CONNECT_SWAPPED);
  show_list (self);
  update (self);
  return ADW_DIALOG (self);
}
