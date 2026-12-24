#pragma once

#include <json-glib/json-glib.h>

G_BEGIN_DECLS

/* The rules of protocol v3 a form needs before it sends anything. The service checks everything again. */

#define MANAGER_MAXIMUM_NAME_LENGTH 256
#define MANAGER_MAXIMUM_PRESETS 16
#define MANAGER_MAXIMUM_PREFIX_LENGTH 65536

typedef enum
{
  MANAGER_KIND_INTEGER,
  MANAGER_KIND_NUMBER,
  MANAGER_KIND_BOOLEAN,
  MANAGER_KIND_CHOICE,
  MANAGER_KIND_TEXT,
  MANAGER_KIND_KEY_VALUES,
  MANAGER_KIND_MASK,
  MANAGER_KIND_TILE_SIZE,
  MANAGER_KIND_NUMBER_OR_TEXT,
  MANAGER_KIND_INTEGERS,
  MANAGER_KIND_SIGMAS,
  MANAGER_KIND_LORA_WEIGHTS,
} ManagerKind;

/* One video option an animation model may have a default for. */
typedef struct
{
  const char *key;
  const char *group;
  const char *flag; /* The sd-cli option, or NULL. */
  ManagerKind kind;
  double minimum;
  double maximum;
  int multiple_of;
  const char *choices; /* Separated by "|", or NULL. */
} ManagerAnimationOption;

extern const ManagerAnimationOption manager_animation_options[];
extern const guint manager_animation_option_count;
const ManagerAnimationOption *manager_animation_option_find (const char *key);
/* The value typed in a field. Text that does not read as its type stays text, which is then refused. */
JsonNode *manager_animation_option_read (const ManagerAnimationOption *option, const char *text);
gboolean manager_animation_option_accepts (const ManagerAnimationOption *option, JsonNode *node);
/* The text of a saved value; empty without one. */
char *manager_animation_option_write (const ManagerAnimationOption *option, JsonNode *value);

extern const char *const manager_samplers[];
extern const char *const manager_schedulers[];

JsonObject *manager_default_options (const char *category);
/* On failure, sets a message for the user. */
gboolean manager_validate_options (const char *category, JsonObject *options, char **error);
gboolean manager_validate_routing (JsonObject *routing, char **error);

/* An HTTPS address of a file, or a readable local file. */
gboolean manager_is_source (const char *text);
/* "localhost" or an IPv4 address. */
gboolean manager_is_host (const char *text);
gboolean manager_is_blank (const char *text);
/* A name of a model or a preset: not blank, at most MANAGER_MAXIMUM_NAME_LENGTH characters. */
gboolean manager_is_name (const char *text);

/* The name the user gave a model, or its file name. */
const char *manager_model_label (JsonObject *model);
/* "Video frames" for "videoFrames". */
char *manager_option_label (const char *key);
const char *manager_file_role_label (const char *role);

G_END_DECLS
