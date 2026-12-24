#include "manager-model-form.h"
#include "manager-json.h"
#include "manager-rules.h"
#include "manager-widgets.h"

struct _ManagerModelForm
{
  GObject parent_instance;
  ManagerClient *client;
  char *category;
  gboolean adding;
  gboolean is_new;
  JsonObject *settings;
  JsonObject *options; /* Inside the settings. */
  JsonObject *saved;
  GtkWidget *name_row;
  GPtrArray *model_rows;     /* The rows that choose among the installed models. */
  GtkWidget *new_sources[2]; /* One for each key of new_keys. */
  GPtrArray *expanders;
};

G_DEFINE_FINAL_TYPE (ManagerModelForm, manager_model_form, G_TYPE_OBJECT)

static const char *const new_keys[] = { "vaeModelId", "textEncoderModelId" };
static guint changed_signal;

static void
emit_changed (ManagerModelForm *self)
{
  g_signal_emit (self, changed_signal, 0);
}

static const char *
key_of (gpointer row)
{
  return g_object_get_data (G_OBJECT (row), "key");
}

/* The keys are string literals. */
static GtkWidget *
with_key (GtkWidget *row, const char *key)
{
  g_object_set_data (G_OBJECT (row), "key", (gpointer) key);
  gtk_widget_set_name (row, key);
  return row;
}

static gboolean
is_category (ManagerModelForm *self, const char *category)
{
  return g_str_equal (self->category, category);
}

/* What the service accepts for this category. */
static JsonObject *
settings_of (const char *category, JsonObject *model)
{
  JsonObject *settings = json_object_new ();
  JsonObject *options = manager_default_options (category);
  JsonObject *saved = manager_json_object (model, "recommendedOptions");
  if (saved != NULL)
    {
      JsonObjectIter iter;
      const char *key;
      JsonNode *value;
      json_object_iter_init (&iter, saved);
      while (json_object_iter_next (&iter, &key, &value))
        json_object_set_member (options, key, json_node_copy (value));
    }
  json_object_set_string_member (settings, "displayName", model != NULL ? manager_model_label (model) : "");
  json_object_set_object_member (settings, "recommendedOptions", options);
  if (!g_str_equal (category, "upscaler") && !g_str_equal (category, "companion"))
    json_object_set_boolean_member (settings, "explicitContent", manager_json_flag (model, "explicitContent", FALSE));
  if (g_str_equal (category, "llm-chat"))
    json_object_set_string_member (settings, "mmprojModelId", manager_json_text (model, "mmprojModelId"));
  return settings;
}

static void
name_changed (GtkEditable *row, ManagerModelForm *self)
{
  g_autofree char *name = g_strstrip (g_strdup (gtk_editable_get_text (row)));
  json_object_set_string_member (self->settings, "displayName", name);
  manager_mark_row (GTK_WIDGET (row), self->adding || manager_is_name (name));
  emit_changed (self);
}

static void
explicit_changed (AdwSwitchRow *row, GParamSpec *property, ManagerModelForm *self)
{
  json_object_set_boolean_member (self->settings, "explicitContent", adw_switch_row_get_active (row));
  emit_changed (self);
}

static void
switch_changed (AdwSwitchRow *row, GParamSpec *property, ManagerModelForm *self)
{
  json_object_set_boolean_member (self->options, key_of (row), adw_switch_row_get_active (row));
  emit_changed (self);
}

static void
number_changed (AdwSpinRow *row, GParamSpec *property, ManagerModelForm *self)
{
  /* The value of a spin row may carry the rounding error of its steps. */
  g_autofree char *text = g_strdup_printf ("%.*f", (int) adw_spin_row_get_digits (row), adw_spin_row_get_value (row));
  double value = g_strtod (text, NULL);
  manager_json_set_number (self->options, key_of (row), value);
  emit_changed (self);
}

static void
choice_changed (ManagerChoiceRow *row, ManagerModelForm *self)
{
  json_object_set_string_member (self->options, key_of (row), manager_choice_row_get_id (row));
  emit_changed (self);
}

static void
resolution_changed (ManagerChoiceRow *row, ManagerModelForm *self)
{
  gint64 side = g_ascii_strtoll (manager_choice_row_get_id (row), NULL, 10);
  json_object_set_int_member (self->options, "width", side);
  json_object_set_int_member (self->options, "height", side);
  emit_changed (self);
}

static void
add_switch (ManagerModelForm *self, GtkWidget *group, const char *title, const char *subtitle, const char *key, gboolean fallback)
{
  GtkWidget *row = with_key (adw_switch_row_new (), key);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), title);
  adw_action_row_set_subtitle (ADW_ACTION_ROW (row), subtitle);
  adw_switch_row_set_active (ADW_SWITCH_ROW (row), manager_json_flag (self->options, key, fallback));
  g_signal_connect_object (row, "notify::active", G_CALLBACK (switch_changed), self, 0);
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), row);
}

static void
add_number (ManagerModelForm *self, GtkWidget *group, const char *title, const char *key, double minimum, double maximum, double step, guint digits)
{
  GtkWidget *row = with_key (adw_spin_row_new_with_range (minimum, maximum, step), key);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), title);
  adw_spin_row_set_digits (ADW_SPIN_ROW (row), digits);
  adw_spin_row_set_value (ADW_SPIN_ROW (row), manager_json_number (self->options, key, minimum));
  g_signal_connect_object (row, "notify::value", G_CALLBACK (number_changed), self, 0);
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), row);
}

/* Each choice is an identifier followed by its name. */
static GtkWidget *
add_choice (ManagerModelForm *self, GtkWidget *group, const char *title, const char *key, const char *const *choices)
{
  GtkWidget *row = with_key (manager_choice_row_new (title), key);
  manager_choice_row_begin (MANAGER_CHOICE_ROW (row));
  for (; choices[0] != NULL; choices += 2)
    manager_choice_row_add (MANAGER_CHOICE_ROW (row), choices[0], choices[1]);
  manager_choice_row_end (MANAGER_CHOICE_ROW (row), manager_json_text (self->options, key));
  g_signal_connect_object (row, "chosen", G_CALLBACK (choice_changed), self, 0);
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), row);
  return row;
}

static void
add_names (ManagerModelForm *self, GtkWidget *group, const char *title, const char *key, const char *const *names)
{
  g_autoptr (GPtrArray) choices = g_ptr_array_new ();
  for (; *names != NULL; names++)
    {
      g_ptr_array_add (choices, (gpointer) *names);
      g_ptr_array_add (choices, (gpointer) (**names != '\0' ? *names : "Automatic"));
    }
  g_ptr_array_add (choices, NULL);
  add_choice (self, group, title, key, (const char *const *) choices->pdata);
}

/* Fills a row with the installed companions of its subtype, or with the LLMs that can encode text. */
static void
fill_model_row (ManagerModelForm *self, ManagerChoiceRow *row)
{
  const char *key = key_of (row);
  const char *subtype = g_object_get_data (G_OBJECT (row), "subtype");
  gboolean animation = is_category (self, "animation");
  gboolean encoders = subtype == NULL;
  JsonObject *holder = g_str_equal (key, "mmprojModelId") ? self->settings : self->options;
  JsonArray *models = manager_client_get_models (self->client, encoders ? "llm-chat" : "companion");
  const char *selected = manager_json_text (holder, key);
  manager_choice_row_begin (row);
  manager_choice_row_add (row, "", animation ? "Choose…" : g_str_equal (key, "mmprojModelId") ? "None" : "Built into the model");
  for (guint i = 0; models != NULL && i < json_array_get_length (models); i++)
    {
      JsonObject *model = json_array_get_object_element (models, i);
      JsonObject *options = manager_json_object (model, "recommendedOptions");
      if (encoders ? manager_json_flag (options, "canBeTextEncoder", FALSE) : g_str_equal (manager_json_text (options, "subtype"), subtype))
        manager_choice_row_add (row, manager_json_text (model, "id"), manager_model_label (model));
    }
  if (animation && self->adding)
    manager_choice_row_add (row, MANAGER_NEW_COMPANION, "New, from an address or a file…");
  manager_choice_row_end (row, selected);
}

static void
model_chosen (ManagerChoiceRow *row, ManagerModelForm *self)
{
  const char *key = key_of (row);
  const char *id = manager_choice_row_get_id (row);
  json_object_set_string_member (g_str_equal (key, "mmprojModelId") ? self->settings : self->options, key, id);
  for (guint i = 0; i < G_N_ELEMENTS (new_keys); i++)
    if (self->new_sources[i] != NULL && g_str_equal (new_keys[i], key))
      gtk_widget_set_visible (self->new_sources[i], g_str_equal (id, MANAGER_NEW_COMPANION));
  emit_changed (self);
}

static void
add_model_choice (ManagerModelForm *self, GtkWidget *group, const char *title, const char *key, const char *subtype)
{
  GtkWidget *row = with_key (manager_choice_row_new (title), key);
  g_object_set_data (G_OBJECT (row), "subtype", (gpointer) subtype);
  g_ptr_array_add (self->model_rows, g_object_ref (row));
  fill_model_row (self, MANAGER_CHOICE_ROW (row));
  g_signal_connect_object (row, "chosen", G_CALLBACK (model_chosen), self, 0);
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), row);
  if (!self->adding || !is_category (self, "animation"))
    return;
  for (guint i = 0; i < G_N_ELEMENTS (new_keys); i++)
    if (g_str_equal (new_keys[i], key))
      {
        g_autofree char *source_title = g_strdup_printf ("Address or file of the new %s", i == 0 ? "VAE" : "text encoder");
        self->new_sources[i] = manager_source_row_new (source_title, manager_client_is_local (self->client));
        g_object_ref_sink (self->new_sources[i]);
        gtk_widget_set_name (self->new_sources[i], i == 0 ? "newVae" : "newTextEncoder");
        gtk_widget_set_visible (self->new_sources[i], FALSE);
        g_signal_connect_object (self->new_sources[i], "changed", G_CALLBACK (emit_changed), self, G_CONNECT_SWAPPED);
        adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), self->new_sources[i]);
      }
}

static void
add_image_options (ManagerModelForm *self, GtkWidget *use, GtkWidget *sampling)
{
  static const char *const formats[]
      = { "phrases", "Short phrases (SDXL)", "natural", "Natural sentences (Flux)", "tags", "Tags (Illustrious)", NULL };
  add_switch (self, use, "Can generate", "Offered for new images", "canGenerate", TRUE);
  add_switch (self, use, "Can edit", "Offered to change an image", "canEdit", TRUE);
  add_choice (self, use, "Prompt format", "promptFormat", formats);
  add_model_choice (self, use, "VAE", "vaeModelId", "vae");
  add_model_choice (self, use, "Text encoder", "textEncoderModelId", NULL);

  GtkWidget *row = with_key (manager_choice_row_new ("Resolution"), "resolution");
  manager_choice_row_begin (MANAGER_CHOICE_ROW (row));
  for (int side = 256; side <= 2048; side += 256)
    {
      g_autofree char *id = g_strdup_printf ("%d", side);
      g_autofree char *name = g_strdup_printf ("%d × %d", side, side);
      manager_choice_row_add (MANAGER_CHOICE_ROW (row), id, name);
    }
  g_autofree char *side = g_strdup_printf ("%d", (int) manager_json_number (self->options, "width", 1024));
  manager_choice_row_end (MANAGER_CHOICE_ROW (row), side);
  g_signal_connect_object (row, "chosen", G_CALLBACK (resolution_changed), self, 0);
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (sampling), row);

  add_number (self, sampling, "Steps", "steps", 1, 200, 1, 0);
  add_number (self, sampling, "CFG scale", "cfgScale", 0, 100, 0.5, 1);
  add_names (self, sampling, "Sampler", "sampler", manager_samplers);
  add_names (self, sampling, "Scheduler", "scheduler", manager_schedulers);
}

static void
add_llm_options (ManagerModelForm *self, GtkWidget *use, GtkWidget *sampling)
{
  add_model_choice (self, use, "Vision projector (MMPROJ)", "mmprojModelId", "mmproj");
  add_switch (self, use, "Can be a text encoder", "Offered to image models", "canBeTextEncoder", FALSE);
  add_switch (self, use, "Enhances prompts by default", "Replaces the model that has this role", "defaultPromptEnhancer", FALSE);
  add_switch (self, use, "Translates prompts by default", "Replaces the model that has this role", "defaultPromptTranslator", FALSE);
  add_switch (self, use, "Describes images by default", "Replaces the model that has this role", "defaultImageDescriber", FALSE);
  add_number (self, sampling, "Temperature", "temperature", 0, 2, 0.05, 2);
  add_number (self, sampling, "Top P", "topP", 0.01, 1, 0.05, 2);
  add_number (self, sampling, "Context length", "contextLength", 256, 131072, 256, 0);
  add_number (self, sampling, "Maximum tokens", "maxTokens", 1, 131072, 128, 0);
}

/* Counts the options set in each group, since a closed group hides them. */
static void
update_expanders (ManagerModelForm *self)
{
  for (guint i = 0; i < self->expanders->len; i++)
    {
      AdwExpanderRow *expander = g_ptr_array_index (self->expanders, i);
      guint count = 0;
      for (guint j = 0; j < manager_animation_option_count; j++)
        if (g_str_equal (manager_animation_options[j].group, key_of (expander)) && json_object_has_member (self->options, manager_animation_options[j].key))
          count++;
      g_autofree char *subtitle = count == 0 ? g_strdup ("No default") : g_strdup_printf (count == 1 ? "%u default" : "%u defaults", count);
      adw_expander_row_set_subtitle (expander, subtitle);
    }
}

static void
animation_value_changed (ManagerModelForm *self, GtkWidget *row, const ManagerAnimationOption *option, JsonNode *value)
{
  const char *weight = g_object_get_data (G_OBJECT (row), "weight");
  if (weight != NULL)
    {
      g_autoptr (JsonObject) weights = manager_json_copy (manager_json_object (self->options, option->key));
      if (value != NULL)
        json_object_set_member (weights, weight, value);
      else
        json_object_remove_member (weights, weight);
      value = json_node_new (JSON_NODE_OBJECT);
      json_node_set_object (value, weights);
      if (json_object_get_size (weights) == 0)
        g_clear_pointer (&value, json_node_unref);
    }
  manager_mark_row (row, value == NULL || manager_animation_option_accepts (option, value));
  if (value != NULL)
    json_object_set_member (self->options, option->key, value);
  else if (json_object_has_member (self->options, option->key))
    json_object_remove_member (self->options, option->key);
  update_expanders (self);
  emit_changed (self);
}

static void
animation_text_changed (GtkEditable *row, ManagerModelForm *self)
{
  const ManagerAnimationOption *option = manager_animation_option_find (key_of (row));
  g_autofree char *text = g_strstrip (g_strdup (gtk_editable_get_text (row)));
  animation_value_changed (self, GTK_WIDGET (row), option, *text != '\0' ? manager_animation_option_read (option, text) : NULL);
}

static void
animation_choice_changed (ManagerChoiceRow *row, ManagerModelForm *self)
{
  const ManagerAnimationOption *option = manager_animation_option_find (key_of (row));
  const char *id = manager_choice_row_get_id (row);
  JsonNode *value = NULL;
  if (*id != '\0')
    {
      value = json_node_new (JSON_NODE_VALUE);
      if (option->kind == MANAGER_KIND_BOOLEAN)
        json_node_set_boolean (value, g_str_equal (id, "true"));
      else
        json_node_set_string (value, id);
    }
  animation_value_changed (self, GTK_WIDGET (row), option, value);
}

static GtkWidget *
animation_text_row (ManagerModelForm *self, const ManagerAnimationOption *option, const char *title, JsonNode *value)
{
  GtkWidget *row = with_key (adw_entry_row_new (), option->key);
  g_autofree char *text = manager_animation_option_write (option, value);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), title);
  gtk_editable_set_text (GTK_EDITABLE (row), text);
  g_autofree char *low = manager_number_text (option->minimum);
  g_autofree char *high = manager_number_text (option->maximum);
  g_autofree char *hint = option->maximum > option->minimum ? g_strdup_printf ("%s (from %s to %s)", option->flag != NULL ? option->flag : title, low, high)
                                                            : g_strdup (option->flag);
  gtk_widget_set_tooltip_text (row, hint);
  g_signal_connect_object (row, "changed", G_CALLBACK (animation_text_changed), self, 0);
  return row;
}

static void
add_animation_option (ManagerModelForm *self, AdwExpanderRow *expander, const ManagerAnimationOption *option)
{
  g_autofree char *title = manager_option_label (option->key);
  JsonNode *value = json_object_get_member (self->options, option->key);
  if (option->kind == MANAGER_KIND_LORA_WEIGHTS)
    {
      static const char *const weights[][2] = { { "lowNoise", "Low-noise LoRA weight" }, { "highNoise", "High-noise LoRA weight" } };
      JsonObject *saved = manager_json_object (self->options, option->key);
      for (guint i = 0; i < G_N_ELEMENTS (weights); i++)
        {
          GtkWidget *row = animation_text_row (self, option, weights[i][1], saved != NULL ? json_object_get_member (saved, weights[i][0]) : NULL);
          g_object_set_data (G_OBJECT (row), "weight", (gpointer) weights[i][0]);
          gtk_widget_set_name (row, weights[i][0]);
          adw_expander_row_add_row (expander, row);
        }
      return;
    }
  if (option->kind != MANAGER_KIND_BOOLEAN && option->kind != MANAGER_KIND_CHOICE)
    {
      GtkWidget *row = animation_text_row (self, option, title, value);
      manager_mark_row (row, value == NULL || manager_animation_option_accepts (option, value));
      adw_expander_row_add_row (expander, row);
      return;
    }
  GtkWidget *row = with_key (manager_choice_row_new (title), option->key);
  g_autofree char *selected = option->kind == MANAGER_KIND_CHOICE ? manager_animation_option_write (option, value) : NULL;
  if (selected == NULL)
    selected = g_strdup (value == NULL ? "" : manager_json_flag (self->options, option->key, FALSE) ? "true" : "false");
  manager_choice_row_begin (MANAGER_CHOICE_ROW (row));
  manager_choice_row_add (MANAGER_CHOICE_ROW (row), "", "No default");
  if (option->kind == MANAGER_KIND_BOOLEAN)
    {
      manager_choice_row_add (MANAGER_CHOICE_ROW (row), "true", "On");
      manager_choice_row_add (MANAGER_CHOICE_ROW (row), "false", "Off");
    }
  else
    {
      g_auto (GStrv) names = g_strsplit (option->choices, "|", -1);
      for (char **name = names; *name != NULL; name++)
        manager_choice_row_add (MANAGER_CHOICE_ROW (row), *name, *name);
    }
  manager_choice_row_end (MANAGER_CHOICE_ROW (row), selected);
  gtk_widget_set_tooltip_text (row, option->flag);
  g_signal_connect_object (row, "chosen", G_CALLBACK (animation_choice_changed), self, 0);
  adw_expander_row_add_row (expander, row);
}

static void
add_animation_options (ManagerModelForm *self, GtkWidget *use, GtkWidget *defaults)
{
  add_model_choice (self, use, "VAE", "vaeModelId", "vae");
  add_model_choice (self, use, "Text encoder (T5-XXL)", "textEncoderModelId", "t5xxl");
  AdwExpanderRow *expander = NULL;
  for (guint i = 0; i < manager_animation_option_count; i++)
    {
      const ManagerAnimationOption *option = &manager_animation_options[i];
      if (expander == NULL || !g_str_equal (key_of (expander), option->group))
        {
          expander = ADW_EXPANDER_ROW (with_key (adw_expander_row_new (), option->group));
          adw_preferences_row_set_title (ADW_PREFERENCES_ROW (expander), option->group);
          g_ptr_array_add (self->expanders, g_object_ref (expander));
          adw_preferences_group_add (ADW_PREFERENCES_GROUP (defaults), GTK_WIDGET (expander));
        }
      add_animation_option (self, expander, option);
    }
  update_expanders (self);
}

void
manager_model_form_fill (ManagerModelForm *self, AdwPreferencesPage *page)
{
  static const char *const subtypes[] = { "vae", "VAE", "mmproj", "Vision projector (MMPROJ)", "t5xxl", "Text encoder (T5-XXL)",
                                          "controlnet", "ControlNet", "lora", "LoRA", NULL };
  GtkWidget *general = manager_group_new ("", NULL);
  self->name_row = with_key (adw_entry_row_new (), "displayName");
  g_object_ref_sink (self->name_row);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (self->name_row), "Name");
  adw_entry_row_set_max_length (ADW_ENTRY_ROW (self->name_row), MANAGER_MAXIMUM_NAME_LENGTH);
  gtk_editable_set_text (GTK_EDITABLE (self->name_row), manager_json_text (self->settings, "displayName"));
  g_signal_connect_object (self->name_row, "changed", G_CALLBACK (name_changed), self, 0);
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (general), self->name_row);
  if (is_category (self, "companion"))
    add_choice (self, general, "Kind", "subtype", subtypes);
  if (json_object_has_member (self->settings, "explicitContent"))
    {
      GtkWidget *row = with_key (adw_switch_row_new (), "explicitContent");
      adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), "Explicit content (NSFW)");
      adw_switch_row_set_active (ADW_SWITCH_ROW (row), manager_json_flag (self->settings, "explicitContent", FALSE));
      g_signal_connect_object (row, "notify::active", G_CALLBACK (explicit_changed), self, 0);
      adw_preferences_group_add (ADW_PREFERENCES_GROUP (general), row);
    }
  adw_preferences_page_add (page, ADW_PREFERENCES_GROUP (general));
  if (is_category (self, "companion") || is_category (self, "upscaler"))
    return;

  gboolean animation = is_category (self, "animation");
  GtkWidget *use = manager_group_new (animation ? "Companions" : "Use", NULL);
  GtkWidget *recommended = manager_group_new (animation ? "Default video options" : "Recommended options",
                                              animation ? "An empty option leaves the choice to the engine." : NULL);
  if (animation)
    add_animation_options (self, use, recommended);
  else if (is_category (self, "llm-chat"))
    add_llm_options (self, use, recommended);
  else
    add_image_options (self, use, recommended);
  adw_preferences_page_add (page, ADW_PREFERENCES_GROUP (use));
  adw_preferences_page_add (page, ADW_PREFERENCES_GROUP (recommended));
}

static void
refresh_model_rows (ManagerModelForm *self)
{
  /* Without a list, every model would look unavailable. */
  if (!manager_client_has_models (self->client))
    return;
  for (guint i = 0; i < self->model_rows->len; i++)
    fill_model_row (self, g_ptr_array_index (self->model_rows, i));
}

JsonObject *
manager_model_form_get_settings (ManagerModelForm *self)
{
  return manager_json_copy (self->settings);
}

gboolean
manager_model_form_is_dirty (ManagerModelForm *self)
{
  return !manager_json_objects_equal (self->settings, self->saved);
}

gboolean
manager_model_form_is_new (ManagerModelForm *self)
{
  return self->is_new;
}

void
manager_model_form_mark_saved (ManagerModelForm *self)
{
  g_clear_pointer (&self->saved, json_object_unref);
  self->saved = manager_json_copy (self->settings);
  self->is_new = FALSE;
}

gboolean
manager_model_form_matches (ManagerModelForm *self, JsonObject *model)
{
  g_autoptr (JsonObject) settings = settings_of (self->category, model);
  return manager_json_objects_equal (settings, self->saved);
}

gboolean
manager_model_form_check (ManagerModelForm *self, char **problem)
{
  if (!manager_is_name (manager_json_text (self->settings, "displayName")))
    {
      *problem = g_strdup ("Give the model a name.");
      return FALSE;
    }
  if (!manager_validate_options (self->category, self->options, problem))
    return FALSE;
  for (guint i = 0; i < G_N_ELEMENTS (new_keys); i++)
    {
      if (self->new_sources[i] == NULL || !gtk_widget_get_visible (self->new_sources[i]))
        continue;
      g_autofree char *source = manager_model_form_get_new_source (self, new_keys[i]);
      if (source == NULL || !manager_source_row_is_valid (MANAGER_SOURCE_ROW (self->new_sources[i])))
        {
          *problem = g_strdup_printf ("Give the address or the file of the new %s.", i == 0 ? "VAE" : "text encoder");
          return FALSE;
        }
    }
  return TRUE;
}

char *
manager_model_form_get_new_source (ManagerModelForm *self, const char *key)
{
  for (guint i = 0; i < G_N_ELEMENTS (new_keys); i++)
    if (self->new_sources[i] != NULL && g_str_equal (new_keys[i], key)
        && g_str_equal (manager_json_text (self->options, key), MANAGER_NEW_COMPANION))
      return manager_source_row_get_source (MANAGER_SOURCE_ROW (self->new_sources[i]));
  return NULL;
}

void
manager_model_form_companion_installed (ManagerModelForm *self, const char *key, const char *id)
{
  json_object_set_string_member (self->options, key, id);
  for (guint i = 0; i < G_N_ELEMENTS (new_keys); i++)
    if (self->new_sources[i] != NULL && g_str_equal (new_keys[i], key))
      {
        gtk_editable_set_text (GTK_EDITABLE (self->new_sources[i]), "");
        gtk_widget_set_visible (self->new_sources[i], FALSE);
      }
  refresh_model_rows (self);
}

static void
manager_model_form_dispose (GObject *object)
{
  ManagerModelForm *self = MANAGER_MODEL_FORM (object);
  g_clear_object (&self->client);
  g_clear_object (&self->name_row);
  g_clear_object (&self->new_sources[0]);
  g_clear_object (&self->new_sources[1]);
  g_clear_pointer (&self->model_rows, g_ptr_array_unref);
  g_clear_pointer (&self->expanders, g_ptr_array_unref);
  G_OBJECT_CLASS (manager_model_form_parent_class)->dispose (object);
}

static void
manager_model_form_finalize (GObject *object)
{
  ManagerModelForm *self = MANAGER_MODEL_FORM (object);
  g_free (self->category);
  json_object_unref (self->settings);
  json_object_unref (self->saved);
  G_OBJECT_CLASS (manager_model_form_parent_class)->finalize (object);
}

static void
manager_model_form_class_init (ManagerModelFormClass *class)
{
  G_OBJECT_CLASS (class)->dispose = manager_model_form_dispose;
  G_OBJECT_CLASS (class)->finalize = manager_model_form_finalize;
  changed_signal = g_signal_new ("changed", MANAGER_TYPE_MODEL_FORM, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
manager_model_form_init (ManagerModelForm *self)
{
  self->model_rows = g_ptr_array_new_with_free_func (g_object_unref);
  self->expanders = g_ptr_array_new_with_free_func (g_object_unref);
}

ManagerModelForm *
manager_model_form_new (ManagerClient *client, const char *category, JsonObject *model)
{
  ManagerModelForm *self = g_object_new (MANAGER_TYPE_MODEL_FORM, NULL);
  JsonObject *options = manager_json_object (model, "recommendedOptions");
  self->client = g_object_ref (client);
  self->category = g_strdup (category);
  self->adding = model == NULL;
  self->is_new = !g_str_equal (category, "upscaler") && (options == NULL || json_object_get_size (options) == 0);
  self->settings = settings_of (category, model);
  self->options = manager_json_object (self->settings, "recommendedOptions");
  self->saved = manager_json_copy (self->settings);
  g_signal_connect_object (client, "models-changed", G_CALLBACK (refresh_model_rows), self, G_CONNECT_SWAPPED);
  return self;
}
