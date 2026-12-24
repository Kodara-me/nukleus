#include "manager-rules.h"
#include "manager-json.h"

#include <gio/gio.h>
#include <math.h>
#include <string.h>

#define INTEGER(key, group, flag, low, high) { key, group, flag, MANAGER_KIND_INTEGER, low, high, 0, NULL }
#define NUMBER(key, group, flag, low, high) { key, group, flag, MANAGER_KIND_NUMBER, low, high, 0, NULL }
#define PLAIN(key, group, flag, kind) { key, group, flag, MANAGER_KIND_##kind, 0, 0, 0, NULL }
#define CHOICE(key, group, flag, names) { key, group, flag, MANAGER_KIND_CHOICE, 0, 0, 0, names }

/* In the order the form shows them. A name listed by sd-cli itself is free text here: only the service knows them. */
const ManagerAnimationOption manager_animation_options[] = {
  { "width", "Video", "-W", MANAGER_KIND_INTEGER, 64, 4096, 16, NULL },
  { "height", "Video", "-H", MANAGER_KIND_INTEGER, 64, 4096, 16, NULL },
  INTEGER ("videoFrames", "Video", "--video-frames", 1, 1024),
  INTEGER ("fps", "Video", "--fps", 1, 120),
  CHOICE ("container", "Video", NULL, "webm|webp|avi|mp4"),
  INTEGER ("compressionQuality", "Video", "--compression-quality", 0, 100),
  PLAIN ("pingPong", "Video", NULL, BOOLEAN),
  INTEGER ("steps", "Sampling", "--steps", 1, 200),
  INTEGER ("highNoiseSteps", "Sampling", "--high-noise-steps", -1, 200),
  NUMBER ("cfgScale", "Sampling", "--cfg-scale", 0, 100),
  NUMBER ("highNoiseCfgScale", "Sampling", "--high-noise-cfg-scale", 0, 100),
  NUMBER ("imgCfgScale", "Sampling", "--img-cfg-scale", 0, 100),
  NUMBER ("highNoiseImgCfgScale", "Sampling", "--high-noise-img-cfg-scale", 0, 100),
  NUMBER ("guidance", "Sampling", "--guidance", 0, 100),
  NUMBER ("highNoiseGuidance", "Sampling", "--high-noise-guidance", 0, 100),
  PLAIN ("sampler", "Sampling", "--sampling-method", TEXT),
  PLAIN ("highNoiseSampler", "Sampling", "--high-noise-sampling-method", TEXT),
  PLAIN ("scheduler", "Sampling", "--scheduler", TEXT),
  PLAIN ("sigmas", "Sampling", "--sigmas", SIGMAS),
  NUMBER ("eta", "Sampling", "--eta", 0, 10),
  NUMBER ("highNoiseEta", "Sampling", "--high-noise-eta", 0, 10),
  NUMBER ("flowShift", "Sampling", "--flow-shift", 0, 100),
  NUMBER ("moeBoundary", "Sampling", "--moe-boundary", 0, 1),
  NUMBER ("strength", "Sampling", "--strength", 0, 1),
  NUMBER ("slgScale", "Sampling", "--slg-scale", 0, 100),
  NUMBER ("highNoiseSlgScale", "Sampling", "--high-noise-slg-scale", 0, 100),
  { "skipLayers", "Sampling", "--skip-layers", MANAGER_KIND_INTEGERS, 0, 255, 0, NULL },
  { "highNoiseSkipLayers", "Sampling", "--high-noise-skip-layers", MANAGER_KIND_INTEGERS, 0, 255, 0, NULL },
  NUMBER ("skipLayerStart", "Sampling", "--skip-layer-start", 0, 1),
  NUMBER ("highNoiseSkipLayerStart", "Sampling", "--high-noise-skip-layer-start", 0, 1),
  NUMBER ("skipLayerEnd", "Sampling", "--skip-layer-end", 0, 1),
  NUMBER ("highNoiseSkipLayerEnd", "Sampling", "--high-noise-skip-layer-end", 0, 1),
  PLAIN ("extraSampleArgs", "Sampling", "--extra-sample-args", KEY_VALUES),
  CHOICE ("rng", "Sampling", "--rng", "std_default|cuda|cpu"),
  CHOICE ("samplerRng", "Sampling", "--sampler-rng", "std_default|cuda|cpu"),
  PLAIN ("prediction", "Sampling", "--prediction", TEXT),
  { "loraWeights", "LoRA", NULL, MANAGER_KIND_LORA_WEIGHTS, -10, 10, 0, NULL },
  CHOICE ("loraApplyMode", "LoRA", "--lora-apply-mode", "auto|immediately|at_runtime"),
  CHOICE ("cacheMode", "Cache", "--cache-mode", "easycache|ucache|dbcache|taylorseer|cache-dit|spectrum"),
  PLAIN ("cacheOption", "Cache", "--cache-option", KEY_VALUES),
  PLAIN ("scmMask", "Cache", "--scm-mask", MASK),
  CHOICE ("scmPolicy", "Cache", "--scm-policy", "dynamic|static"),
  PLAIN ("offloadToCpu", "Memory", "--offload-to-cpu", BOOLEAN),
  PLAIN ("mmap", "Memory", "--mmap", BOOLEAN),
  PLAIN ("eagerLoad", "Memory", "--eager-load", BOOLEAN),
  PLAIN ("disablePrefetch", "Memory", "--disable-prefetch", BOOLEAN),
  PLAIN ("disableSegmentedCompute", "Memory", "--disable-segmented-compute", BOOLEAN),
  PLAIN ("flashAttention", "Memory", "--flash-attn", TEXT),
  PLAIN ("convDirect", "Memory", "--conv-direct", TEXT),
  CHOICE ("autoFit", "Memory", "--auto-fit", "on|off"),
  CHOICE ("batchedCfg", "Memory", "--batched-cfg", "on|off"),
  { "maxVram", "Memory", "--max-vram", MANAGER_KIND_NUMBER_OR_TEXT, -1024, 1024, 0, NULL },
  PLAIN ("backend", "Memory", "--backend", TEXT),
  PLAIN ("paramsBackend", "Memory", "--params-backend", TEXT),
  PLAIN ("splitMode", "Memory", "--split-mode", TEXT),
  INTEGER ("threads", "Memory", "-t", -1, 1024),
  INTEGER ("conditioningCacheSize", "Memory", "--conditioning-cache-size", 0, 64),
  PLAIN ("weightType", "Memory", "--type", TEXT),
  CHOICE ("vaeFormat", "Memory", "--vae-format", "auto|flux|sd3|flux2|wan"),
  NUMBER ("linearScale", "Memory", "--linear-scale", 0, 100),
  NUMBER ("attnScale", "Memory", "--attn-scale", 0, 100),
  PLAIN ("vaeTiling", "VAE tiling", "--vae-tiling", BOOLEAN),
  PLAIN ("temporalTiling", "VAE tiling", "--temporal-tiling", BOOLEAN),
  PLAIN ("vaeTileSize", "VAE tiling", "--vae-tile-size", TILE_SIZE),
  PLAIN ("vaeRelativeTileSize", "VAE tiling", "--vae-relative-tile-size", TILE_SIZE),
  NUMBER ("vaeTileOverlap", "VAE tiling", "--vae-tile-overlap", 0, 1),
  PLAIN ("extraTilingArgs", "VAE tiling", "--extra-tiling-args", KEY_VALUES),
};
const guint manager_animation_option_count = G_N_ELEMENTS (manager_animation_options);

const char *const manager_samplers[] = { "", "euler", "euler_a", "heun", "dpm2", "dpm++2m", "lcm", NULL };
const char *const manager_schedulers[] = { "", "discrete", "karras", "exponential", "ays", "sgm_uniform", "simple", NULL };

const ManagerAnimationOption *
manager_animation_option_find (const char *key)
{
  for (guint i = 0; i < manager_animation_option_count; i++)
    if (g_str_equal (manager_animation_options[i].key, key))
      return &manager_animation_options[i];
  return NULL;
}

static JsonNode *
number_node (double value)
{
  JsonNode *node = json_node_new (JSON_NODE_VALUE);
  if (value == floor (value) && fabs (value) < 1e15)
    json_node_set_int (node, (gint64) value);
  else
    json_node_set_double (node, value);
  return node;
}

static JsonNode *
text_node (const char *text)
{
  JsonNode *node = json_node_new (JSON_NODE_VALUE);
  json_node_set_string (node, text);
  return node;
}

JsonNode *
manager_animation_option_read (const ManagerAnimationOption *option, const char *text)
{
  double number = 0;
  switch (option->kind)
    {
    case MANAGER_KIND_INTEGER:
    case MANAGER_KIND_NUMBER:
    case MANAGER_KIND_NUMBER_OR_TEXT:
    case MANAGER_KIND_LORA_WEIGHTS: /* One of its two weights. */
      return manager_number_parse (text, &number) ? number_node (number) : text_node (text);
    case MANAGER_KIND_INTEGERS:
      {
        g_autoptr (JsonArray) list = json_array_new ();
        g_auto (GStrv) items = g_strsplit (text, ",", -1);
        for (char **item = items; *item != NULL; item++)
          {
            if (!manager_number_parse (g_strstrip (*item), &number))
              return text_node (text);
            json_array_add_element (list, number_node (number));
          }
        JsonNode *node = json_node_new (JSON_NODE_ARRAY);
        json_node_set_array (node, list);
        return node;
      }
    case MANAGER_KIND_BOOLEAN:
    case MANAGER_KIND_CHOICE:
    case MANAGER_KIND_TEXT:
    case MANAGER_KIND_KEY_VALUES:
    case MANAGER_KIND_MASK:
    case MANAGER_KIND_TILE_SIZE:
    case MANAGER_KIND_SIGMAS:
    default:
      return text_node (text);
    }
}

static gboolean
node_number (JsonNode *node, double *value)
{
  if (!JSON_NODE_HOLDS_VALUE (node))
    return FALSE;
  GType type = json_node_get_value_type (node);
  if (type != G_TYPE_INT64 && type != G_TYPE_DOUBLE)
    return FALSE;
  *value = json_node_get_double (node);
  return TRUE;
}

static const char *
node_text (JsonNode *node)
{
  return JSON_NODE_HOLDS_VALUE (node) && json_node_get_value_type (node) == G_TYPE_STRING ? json_node_get_string (node) : NULL;
}

char *
manager_animation_option_write (const ManagerAnimationOption *option, JsonNode *value)
{
  double number = 0;
  if (value == NULL)
    return g_strdup ("");
  if (option->kind == MANAGER_KIND_INTEGERS && JSON_NODE_HOLDS_ARRAY (value))
    {
      g_autoptr (GString) text = g_string_new (NULL);
      JsonArray *list = json_node_get_array (value);
      for (guint i = 0; i < json_array_get_length (list); i++)
        {
          if (!node_number (json_array_get_element (list, i), &number))
            continue;
          g_autofree char *item = manager_number_text (number);
          g_string_append_printf (text, "%s%s", text->len > 0 ? "," : "", item);
        }
      return g_string_free (g_steal_pointer (&text), FALSE);
    }
  if (node_number (value, &number))
    return manager_number_text (number);
  return g_strdup (node_text (value) != NULL ? node_text (value) : "");
}

static gboolean
number_in_range (JsonNode *node, double minimum, double maximum, gboolean integer)
{
  double value = 0;
  return node_number (node, &value) && isfinite (value) && value >= minimum && value <= maximum
         && (!integer || value == floor (value));
}

static gboolean
matches (JsonNode *node, const char *pattern)
{
  /* Free text never names a file or an address: none of the patterns lets a slash, a space or a quote through. */
  const char *text = node_text (node);
  return text != NULL && strlen (text) <= 256 && g_regex_match_simple (pattern, text, G_REGEX_RAW, 0);
}

static gboolean
is_choice (JsonNode *node, const char *choices)
{
  const char *text = node_text (node);
  g_auto (GStrv) names = g_strsplit (choices, "|", -1);
  return text != NULL && g_strv_contains ((const char *const *) names, text);
}

gboolean
manager_animation_option_accepts (const ManagerAnimationOption *option, JsonNode *node)
{
  switch (option->kind)
    {
    case MANAGER_KIND_INTEGER:
      {
        if (!number_in_range (node, option->minimum, option->maximum, TRUE))
          return FALSE;
        int value = (int) json_node_get_double (node);
        /* -1 splits the steps automatically; 0 means nothing. */
        return (option->multiple_of == 0 || value % option->multiple_of == 0)
               && !(value == 0 && g_str_equal (option->key, "highNoiseSteps"));
      }
    case MANAGER_KIND_NUMBER:
      return number_in_range (node, option->minimum, option->maximum, FALSE);
    case MANAGER_KIND_BOOLEAN:
      return JSON_NODE_HOLDS_VALUE (node) && json_node_get_value_type (node) == G_TYPE_BOOLEAN;
    case MANAGER_KIND_CHOICE:
      return is_choice (node, option->choices);
    case MANAGER_KIND_TEXT:
      return matches (node, "^[A-Za-z0-9_.,=:&+-]+$");
    case MANAGER_KIND_KEY_VALUES:
      return matches (node, "^[A-Za-z0-9_.+-]+=[A-Za-z0-9_.:&+-]*(,[A-Za-z0-9_.+-]+=[A-Za-z0-9_.:&+-]*)*$");
    case MANAGER_KIND_MASK:
      return matches (node, "^[01](,[01])*$");
    case MANAGER_KIND_TILE_SIZE:
      return matches (node, "^[0-9]+(\\.[0-9]+)?(x[0-9]+(\\.[0-9]+)?)?$");
    case MANAGER_KIND_NUMBER_OR_TEXT:
      return number_in_range (node, option->minimum, option->maximum, FALSE) || matches (node, "^[A-Za-z0-9_.,=:&+-]+$");
    case MANAGER_KIND_SIGMAS:
      return matches (node, "^-?[0-9]+(\\.[0-9]+)?(,-?[0-9]+(\\.[0-9]+)?)*$") || matches (node, "^[A-Za-z0-9_.+-]+$");
    case MANAGER_KIND_INTEGERS:
      {
        JsonArray *list = JSON_NODE_HOLDS_ARRAY (node) ? json_node_get_array (node) : NULL;
        guint length = list != NULL ? json_array_get_length (list) : 0;
        for (guint i = 0; i < length; i++)
          if (!number_in_range (json_array_get_element (list, i), option->minimum, option->maximum, TRUE))
            return FALSE;
        return length >= 1 && length <= 64;
      }
    case MANAGER_KIND_LORA_WEIGHTS:
      {
        if (!JSON_NODE_HOLDS_OBJECT (node))
          return FALSE;
        JsonObjectIter iter;
        const char *key;
        JsonNode *weight;
        json_object_iter_init (&iter, json_node_get_object (node));
        while (json_object_iter_next (&iter, &key, &weight))
          if ((!g_str_equal (key, "lowNoise") && !g_str_equal (key, "highNoise"))
              || !number_in_range (weight, option->minimum, option->maximum, FALSE))
            return FALSE;
        return TRUE;
      }
    default:
      return FALSE;
    }
}

JsonObject *
manager_default_options (const char *category)
{
  const char *text = "{}";
  if (g_str_equal (category, "image-generation"))
    text = "{\"width\":1024,\"height\":1024,\"steps\":28,\"cfgScale\":7,\"sampler\":\"\",\"scheduler\":\"\",\"canEdit\":true,"
           "\"canGenerate\":true,\"vaeModelId\":\"\",\"textEncoderModelId\":\"\",\"promptFormat\":\"phrases\"}";
  else if (g_str_equal (category, "llm-chat"))
    text = "{\"temperature\":0.8,\"topP\":0.95,\"contextLength\":4096,\"maxTokens\":1024,\"canBeTextEncoder\":false,"
           "\"defaultPromptEnhancer\":false,\"defaultPromptTranslator\":false,\"defaultImageDescriber\":false}";
  else if (g_str_equal (category, "companion"))
    text = "{\"subtype\":\"vae\"}";
  else if (g_str_equal (category, "animation"))
    text = "{\"vaeModelId\":\"\",\"textEncoderModelId\":\"\"}";
  return manager_json_parse (text, -1);
}

static gboolean
fail (char **error, const char *message)
{
  if (error != NULL)
    *error = g_strdup (message);
  return FALSE;
}

static gboolean
validate_animation (JsonObject *options, char **error)
{
  if (*manager_json_text (options, "vaeModelId") == '\0')
    return fail (error, "Choose a VAE.");
  if (*manager_json_text (options, "textEncoderModelId") == '\0')
    return fail (error, "Choose a text encoder.");
  JsonObjectIter iter;
  const char *key;
  JsonNode *value;
  json_object_iter_init (&iter, options);
  while (json_object_iter_next (&iter, &key, &value))
    {
      if (g_str_equal (key, "vaeModelId") || g_str_equal (key, "textEncoderModelId"))
        continue;
      const ManagerAnimationOption *option = manager_animation_option_find (key);
      if (option != NULL && manager_animation_option_accepts (option, value))
        continue;
      g_autofree char *label = manager_option_label (key);
      if (error != NULL && option != NULL && option->maximum > option->minimum)
        {
          g_autofree char *low = manager_number_text (option->minimum);
          g_autofree char *high = manager_number_text (option->maximum);
          g_autofree char *step = option->multiple_of > 0 ? g_strdup_printf (", a multiple of %d", option->multiple_of) : g_strdup ("");
          *error = g_strdup_printf ("%s must be from %s to %s%s.", label, low, high, step);
        }
      else if (error != NULL)
        *error = g_strdup_printf ("%s has a value the service does not accept.", label);
      return FALSE;
    }
  return TRUE;
}

gboolean
manager_validate_options (const char *category, JsonObject *options, char **error)
{
  if (g_str_equal (category, "animation"))
    return validate_animation (options, error);
  if (g_str_equal (category, "image-generation") && !manager_json_flag (options, "canEdit", TRUE)
      && !manager_json_flag (options, "canGenerate", TRUE))
    return fail (error, "The model must be able to generate, to edit, or both.");
  if (g_str_equal (category, "llm-chat")
      && manager_json_number (options, "maxTokens", 0) > manager_json_number (options, "contextLength", 0))
    return fail (error, "The maximum tokens cannot exceed the context length.");
  return TRUE;
}

static gboolean
prefixes_fit (JsonObject *item)
{
  return g_utf8_strlen (manager_json_text (item, "positivePrefix"), -1) <= MANAGER_MAXIMUM_PREFIX_LENGTH
         && g_utf8_strlen (manager_json_text (item, "negativePrefix"), -1) <= MANAGER_MAXIMUM_PREFIX_LENGTH;
}

gboolean
manager_validate_routing (JsonObject *routing, char **error)
{
  JsonArray *presets = manager_json_array (routing, "presets");
  JsonArray *qualities = manager_json_array (routing, "editingQualities");
  guint count = presets != NULL ? json_array_get_length (presets) : 0;
  if (count == 0 || count > MANAGER_MAXIMUM_PRESETS)
    return fail (error, "Keep from 1 to 16 presets.");
  for (guint i = 0; i < count; i++)
    {
      JsonObject *preset = json_array_get_object_element (presets, i);
      if (!manager_is_name (manager_json_text (preset, "name")) || !manager_is_name (manager_json_text (preset, "nameFr")))
        return fail (error, "Every preset needs an English and a French name, of at most 256 characters.");
      if (!prefixes_fit (preset))
        return fail (error, "A prefix is limited to 65536 characters.");
    }
  for (guint i = 0; qualities != NULL && i < json_array_get_length (qualities); i++)
    if (!prefixes_fit (json_array_get_object_element (qualities, i)))
      return fail (error, "A prefix is limited to 65536 characters.");
  return TRUE;
}

gboolean
manager_is_source (const char *text)
{
  g_autofree char *trimmed = g_strstrip (g_strdup (text));
  g_autoptr (GUri) uri = g_uri_parse (trimmed, G_URI_FLAGS_ENCODED | G_URI_FLAGS_PARSE_RELAXED, NULL);
  if (uri == NULL)
    return FALSE;
  if (g_str_equal (g_uri_get_scheme (uri), "file"))
    {
      g_autofree char *path = g_filename_from_uri (trimmed, NULL, NULL);
      g_autoptr (GFile) file = path != NULL ? g_file_new_for_path (path) : NULL;
      g_autoptr (GFileInfo) info = file != NULL ? g_file_query_info (file, "standard::type,access::can-read", G_FILE_QUERY_INFO_NONE, NULL, NULL) : NULL;
      return info != NULL && g_file_info_get_file_type (info) == G_FILE_TYPE_REGULAR
             && g_file_info_get_attribute_boolean (info, G_FILE_ATTRIBUTE_ACCESS_CAN_READ);
    }
  const char *host = g_uri_get_host (uri);
  const char *path = g_uri_get_path (uri);
  return g_str_equal (g_uri_get_scheme (uri), "https") && host != NULL && *host != '\0' && g_uri_get_userinfo (uri) == NULL
         && g_uri_get_fragment (uri) == NULL && *path != '\0' && !g_str_has_suffix (path, "/");
}

gboolean
manager_is_host (const char *text)
{
  if (g_str_equal (text, "localhost"))
    return TRUE;
  g_autoptr (GInetAddress) address = g_inet_address_new_from_string (text);
  return address != NULL && g_inet_address_get_family (address) == G_SOCKET_FAMILY_IPV4;
}

gboolean
manager_is_blank (const char *text)
{
  for (; *text != '\0'; text = g_utf8_next_char (text))
    if (!g_unichar_isspace (g_utf8_get_char (text)))
      return FALSE;
  return TRUE;
}

gboolean
manager_is_name (const char *text)
{
  return !manager_is_blank (text) && g_utf8_strlen (text, -1) <= MANAGER_MAXIMUM_NAME_LENGTH;
}

const char *
manager_model_label (JsonObject *model)
{
  const char *name = manager_json_text (model, "displayName");
  return manager_is_blank (name) ? manager_json_text (model, "fileName") : name;
}

char *
manager_option_label (const char *key)
{
  static const char *const acronyms[][2] = { { "cfg", "CFG" }, { "vae", "VAE" }, { "slg", "SLG" }, { "rng", "RNG" }, { "scm", "SCM" },
                                             { "lora", "LoRA" }, { "vram", "VRAM" }, { "cpu", "CPU" }, { "fps", "Frames per second" } };
  g_autoptr (GString) words = g_string_new (NULL);
  for (const char *letter = key; *letter != '\0'; letter++)
    {
      if (g_ascii_isupper (*letter))
        g_string_append_c (words, ' ');
      g_string_append_c (words, g_ascii_tolower (*letter));
    }
  g_auto (GStrv) parts = g_strsplit (words->str, " ", -1);
  for (char **part = parts; *part != NULL; part++)
    for (guint i = 0; i < G_N_ELEMENTS (acronyms); i++)
      if (g_str_equal (*part, acronyms[i][0]))
        {
          g_free (*part);
          *part = g_strdup (acronyms[i][1]);
        }
  parts[0][0] = g_ascii_toupper (parts[0][0]);
  return g_strjoinv (" ", parts);
}

const char *
manager_file_role_label (const char *role)
{
  static const char *const labels[][2] = {
    { "primary", "Model" }, { "companion", "Companion" }, { "high-noise", "High-noise model" }, { "lora-low-noise", "Low-noise LoRA" },
    { "lora-high-noise", "High-noise LoRA" }, { "vae", "VAE" }, { "text-encoder", "Text encoder" }, { "clip-l", "CLIP-L" },
    { "clip-g", "CLIP-G" }, { "llm", "Text encoder" }, { "mmproj", "Vision projector" }
  };
  for (guint i = 0; i < G_N_ELEMENTS (labels); i++)
    if (g_str_equal (labels[i][0], role))
      return labels[i][1];
  return role;
}
