#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

/* Hands files of this user to the service over HTTP on 127.0.0.1. Only the files added are served, each under an
 * address nobody can guess. */
#define MANAGER_TYPE_FILE_SERVER (manager_file_server_get_type ())
G_DECLARE_FINAL_TYPE (ManagerFileServer, manager_file_server, MANAGER, FILE_SERVER, GObject)

ManagerFileServer *manager_file_server_new (void);
/* The address of a "file:" URI, or NULL when the file cannot be read. */
char *manager_file_server_add (ManagerFileServer *self, const char *uri);

G_END_DECLS
