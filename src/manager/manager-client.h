#pragma once

#include <gio/gio.h>
#include <json-glib/json-glib.h>

G_BEGIN_DECLS

typedef enum
{
  MANAGER_STATE_OFFLINE,
  MANAGER_STATE_CONNECTING,
  MANAGER_STATE_REFUSED, /* The service did not accept the key. */
  MANAGER_STATE_CONNECTED,
} ManagerState;

typedef enum
{
  MANAGER_INSTALL_NONE,
  MANAGER_INSTALL_REQUESTED,
  MANAGER_INSTALL_DOWNLOADING,
  MANAGER_INSTALL_FINISHING,
  MANAGER_INSTALL_COMPLETED,
  MANAGER_INSTALL_CANCELED,
  MANAGER_INSTALL_FAILED,
} ManagerInstallState;

/* The installation in progress, or the last one: the service runs one at a time. */
typedef struct
{
  ManagerInstallState state;
  char *id;
  char *role; /* The file being downloaded. */
  gint64 bytes;
  gint64 total; /* -1 when unknown. */
  char *message;
  char *model_id;
} ManagerInstall;

/* The manager's connection to nukleusd. It reconnects by itself until it is told to stop.
 *
 * Signals: "state-changed", "models-changed", "routing-changed", "install-changed", "routing-configured",
 * "routing-failed" (message), "model-configured" (id), "model-deleted" (id), "companion-deleted" (id, role),
 * "operation-failed" (id or "", message). */
#define MANAGER_TYPE_CLIENT (manager_client_get_type ())
G_DECLARE_FINAL_TYPE (ManagerClient, manager_client, MANAGER, CLIENT, GObject)

ManagerClient *manager_client_new (void);
/* For the tests: the service's port and the delay before a new attempt. */
void manager_client_set_port (ManagerClient *self, guint16 port, guint retry_ms);

/* Used by the next connection. FALSE when the host is neither "localhost" nor an IPv4 address. */
gboolean manager_client_set_connection (ManagerClient *self, const char *host, const char *token);
const char *manager_client_get_host (ManagerClient *self);
/* Whether the service runs on this computer, and can then download from it. */
gboolean manager_client_is_local (ManagerClient *self);
const char *manager_client_get_token (ManagerClient *self);
void manager_client_connect (ManagerClient *self);
void manager_client_disconnect (ManagerClient *self);

ManagerState manager_client_get_state (ManagerClient *self);
gboolean manager_client_is_connected (ManagerClient *self);
/* Why the service cannot be used, or "". */
const char *manager_client_get_problem (ManagerClient *self);

/* Whether the model list has arrived. */
gboolean manager_client_has_models (ManagerClient *self);
/* NULL when there are none. */
JsonArray *manager_client_get_models (ManagerClient *self, const char *category);
JsonObject *manager_client_find_model (ManagerClient *self, const char *id);
/* NULL until it arrives, or when the service has none. */
JsonObject *manager_client_get_routing (ManagerClient *self);

/* Each returns FALSE when the request could not be sent. */
gboolean manager_client_configure_model (ManagerClient *self, const char *id, JsonObject *settings);
gboolean manager_client_delete_model (ManagerClient *self, const char *id);
gboolean manager_client_delete_companion (ManagerClient *self, const char *id, const char *role);
gboolean manager_client_configure_routing (ManagerClient *self, JsonObject *routing);
/* The fields of "models.install" but its type and identifier. A local file is served to the service, which cannot
 * read it itself. */
gboolean manager_client_install (ManagerClient *self, JsonObject *request);
gboolean manager_client_cancel_install (ManagerClient *self);
const ManagerInstall *manager_client_get_install (ManagerClient *self);

G_END_DECLS
