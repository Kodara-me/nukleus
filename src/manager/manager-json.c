#include "manager-json.h"

#include <math.h>
#include <string.h>

static JsonNode *
find_member (JsonObject *object, const char *key)
{
  return object != NULL ? json_object_get_member (object, key) : NULL;
}

static gboolean
holds_number (JsonNode *node)
{
  if (node == NULL || !JSON_NODE_HOLDS_VALUE (node))
    return FALSE;
  GType type = json_node_get_value_type (node);
  return type == G_TYPE_INT64 || type == G_TYPE_DOUBLE;
}

const char *
manager_json_text (JsonObject *object, const char *key)
{
  JsonNode *node = find_member (object, key);
  if (node == NULL || !JSON_NODE_HOLDS_VALUE (node) || json_node_get_value_type (node) != G_TYPE_STRING)
    return "";
  return json_node_get_string (node);
}

gboolean
manager_json_flag (JsonObject *object, const char *key, gboolean fallback)
{
  JsonNode *node = find_member (object, key);
  if (node == NULL || !JSON_NODE_HOLDS_VALUE (node) || json_node_get_value_type (node) != G_TYPE_BOOLEAN)
    return fallback;
  return json_node_get_boolean (node);
}

double
manager_json_number (JsonObject *object, const char *key, double fallback)
{
  JsonNode *node = find_member (object, key);
  return holds_number (node) ? json_node_get_double (node) : fallback;
}

JsonObject *
manager_json_object (JsonObject *object, const char *key)
{
  JsonNode *node = find_member (object, key);
  return node != NULL && JSON_NODE_HOLDS_OBJECT (node) ? json_node_get_object (node) : NULL;
}

JsonArray *
manager_json_array (JsonObject *object, const char *key)
{
  JsonNode *node = find_member (object, key);
  return node != NULL && JSON_NODE_HOLDS_ARRAY (node) ? json_node_get_array (node) : NULL;
}

gboolean
manager_json_array_has (JsonArray *array, const char *text)
{
  for (guint i = 0; array != NULL && i < json_array_get_length (array); i++)
    {
      JsonNode *node = json_array_get_element (array, i);
      if (JSON_NODE_HOLDS_VALUE (node) && json_node_get_value_type (node) == G_TYPE_STRING
          && g_str_equal (json_node_get_string (node), text))
        return TRUE;
    }
  return FALSE;
}

void
manager_json_set_number (JsonObject *object, const char *key, double value)
{
  if (value == floor (value) && fabs (value) < 1e15)
    json_object_set_int_member (object, key, (gint64) value);
  else
    json_object_set_double_member (object, key, value);
}

JsonObject *
manager_json_copy (JsonObject *object)
{
  if (object == NULL)
    return json_object_new ();
  g_autofree char *text = manager_json_print (object);
  return manager_json_parse (text, -1);
}

gboolean
manager_json_objects_equal (JsonObject *left, JsonObject *right)
{
  if (left == NULL || right == NULL)
    return left == right;
  if (json_object_get_size (left) != json_object_get_size (right))
    return FALSE;
  JsonObjectIter iter;
  const char *key;
  JsonNode *value;
  json_object_iter_init (&iter, left);
  while (json_object_iter_next (&iter, &key, &value))
    if (!manager_json_equal (value, json_object_get_member (right, key)))
      return FALSE;
  return TRUE;
}

gboolean
manager_json_equal (JsonNode *left, JsonNode *right)
{
  if (left == NULL || right == NULL)
    return left == right;
  if (holds_number (left) && holds_number (right))
    return json_node_get_double (left) == json_node_get_double (right);
  if (JSON_NODE_HOLDS_OBJECT (left) && JSON_NODE_HOLDS_OBJECT (right))
    return manager_json_objects_equal (json_node_get_object (left), json_node_get_object (right));
  if (!JSON_NODE_HOLDS_ARRAY (left) || !JSON_NODE_HOLDS_ARRAY (right))
    return json_node_equal (left, right);
  JsonArray *first = json_node_get_array (left);
  JsonArray *second = json_node_get_array (right);
  if (json_array_get_length (first) != json_array_get_length (second))
    return FALSE;
  for (guint i = 0; i < json_array_get_length (first); i++)
    if (!manager_json_equal (json_array_get_element (first, i), json_array_get_element (second, i)))
      return FALSE;
  return TRUE;
}

char *
manager_json_print (JsonObject *object)
{
  g_autoptr (JsonNode) node = json_node_new (JSON_NODE_OBJECT);
  json_node_set_object (node, object);
  return json_to_string (node, FALSE);
}

JsonObject *
manager_json_parse (const char *text, gssize length)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, text, length, NULL))
    return NULL;
  JsonNode *root = json_parser_get_root (parser);
  return root != NULL && JSON_NODE_HOLDS_OBJECT (root) ? json_object_ref (json_node_get_object (root)) : NULL;
}

char *
manager_number_text (double value)
{
  char text[G_ASCII_DTOSTR_BUF_SIZE];
  for (int digits = 1; digits <= 17; digits++)
    {
      char format[8];
      g_snprintf (format, sizeof format, "%%.%dg", digits);
      g_ascii_formatd (text, sizeof text, format, value);
      if (g_ascii_strtod (text, NULL) == value)
        break;
    }
  return g_strdup (text);
}

gboolean
manager_number_parse (const char *text, double *value)
{
  /* Without this, "inf", "nan" and hexadecimal numbers would be accepted. */
  if (*text == '\0' || strspn (text, "0123456789+-.eE") != strlen (text))
    return FALSE;
  char *end = NULL;
  *value = g_ascii_strtod (text, &end);
  return *end == '\0' && isfinite (*value);
}
