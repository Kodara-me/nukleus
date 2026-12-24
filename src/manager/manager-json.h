#pragma once

#include <json-glib/json-glib.h>

G_BEGIN_DECLS

/* Reads members of the service's messages. A member that is missing, or of another type, reads as the fallback;
 * every function accepts a NULL object. */
const char *manager_json_text (JsonObject *object, const char *key);
gboolean manager_json_flag (JsonObject *object, const char *key, gboolean fallback);
double manager_json_number (JsonObject *object, const char *key, double fallback);
JsonObject *manager_json_object (JsonObject *object, const char *key);
JsonArray *manager_json_array (JsonObject *object, const char *key);
gboolean manager_json_array_has (JsonArray *array, const char *text);

/* Whole numbers are written without a decimal part, as the service does. */
void manager_json_set_number (JsonObject *object, const char *key, double value);
JsonObject *manager_json_copy (JsonObject *object);
/* Whether both hold the same values, in any order of members; 7 and 7.0 are the same number. */
gboolean manager_json_equal (JsonNode *left, JsonNode *right);
gboolean manager_json_objects_equal (JsonObject *left, JsonObject *right);
char *manager_json_print (JsonObject *object);
JsonObject *manager_json_parse (const char *text, gssize length);

/* The shortest text that reads back as the same number, in any locale. */
char *manager_number_text (double value);
gboolean manager_number_parse (const char *text, double *value);

G_END_DECLS
