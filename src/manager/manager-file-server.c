#include "manager-file-server.h"

#include <libsoup/soup.h>

#define CHUNK_BYTES (256 * 1024)

struct _ManagerFileServer
{
  GObject parent_instance;
  SoupServer *server;
  guint16 port;
  GHashTable *files; /* Request path to GFile. */
};

G_DEFINE_FINAL_TYPE (ManagerFileServer, manager_file_server, G_TYPE_OBJECT)

typedef struct
{
  SoupServerMessage *message;
  GInputStream *stream;
  GCancellable *cancellable;
  gboolean reading;
  gboolean finished;
} Transfer;

static void
transfer_free (gpointer data)
{
  Transfer *transfer = data;
  g_clear_object (&transfer->stream);
  g_clear_object (&transfer->cancellable);
  g_free (transfer);
}

static void send_chunk (Transfer *transfer);

static void
chunk_read (GObject *source, GAsyncResult *result, gpointer data)
{
  Transfer *transfer = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes = g_input_stream_read_bytes_finish (G_INPUT_STREAM (source), result, &error);
  transfer->reading = FALSE;
  if (transfer->finished) /* The service left meanwhile. */
    {
      transfer_free (transfer);
      return;
    }
  if (bytes == NULL)
    {
      /* A body shorter than announced tells the service that the file is not whole. */
      g_warning ("Could not read a model file: %s", error->message);
      soup_message_body_complete (soup_server_message_get_response_body (transfer->message));
    }
  else if (g_bytes_get_size (bytes) == 0)
    soup_message_body_complete (soup_server_message_get_response_body (transfer->message));
  else
    soup_message_body_append_bytes (soup_server_message_get_response_body (transfer->message), bytes);
  soup_server_message_unpause (transfer->message);
}

static void
send_chunk (Transfer *transfer)
{
  if (transfer->reading || transfer->finished)
    return;
  transfer->reading = TRUE;
  g_input_stream_read_bytes_async (transfer->stream, CHUNK_BYTES, G_PRIORITY_DEFAULT, transfer->cancellable, chunk_read, transfer);
}

static void
chunk_written (SoupServerMessage *message, gpointer data)
{
  soup_server_message_pause (message);
  send_chunk (data);
}

static void
transfer_finished (SoupServerMessage *message, gpointer data)
{
  Transfer *transfer = data;
  g_signal_handlers_disconnect_by_data (message, transfer);
  transfer->finished = TRUE;
  g_cancellable_cancel (transfer->cancellable);
  if (!transfer->reading)
    transfer_free (transfer);
}

static void
handle_request (SoupServer *server, SoupServerMessage *message, const char *path, GHashTable *query, gpointer data)
{
  ManagerFileServer *self = data;
  GFile *file = g_hash_table_lookup (self->files, path);
  g_autoptr (GFileInputStream) stream = file != NULL ? g_file_read (file, NULL, NULL) : NULL;
  g_autoptr (GFileInfo) info = stream != NULL ? g_file_input_stream_query_info (stream, G_FILE_ATTRIBUTE_STANDARD_SIZE, NULL, NULL) : NULL;
  if (info == NULL || !g_str_equal (soup_server_message_get_method (message), SOUP_METHOD_GET))
    {
      soup_server_message_set_status (message, SOUP_STATUS_NOT_FOUND, NULL);
      return;
    }
  Transfer *transfer = g_new0 (Transfer, 1);
  transfer->message = message;
  transfer->stream = G_INPUT_STREAM (g_steal_pointer (&stream));
  transfer->cancellable = g_cancellable_new ();
  soup_server_message_set_status (message, SOUP_STATUS_OK, NULL);
  soup_message_headers_set_content_length (soup_server_message_get_response_headers (message), g_file_info_get_size (info));
  /* Models are larger than memory: each chunk is dropped once it is sent. */
  soup_message_body_set_accumulate (soup_server_message_get_response_body (message), FALSE);
  g_signal_connect (message, "wrote-chunk", G_CALLBACK (chunk_written), transfer);
  g_signal_connect (message, "finished", G_CALLBACK (transfer_finished), transfer);
  soup_server_message_pause (message);
  send_chunk (transfer);
}

static gboolean
start (ManagerFileServer *self)
{
  if (self->server != NULL)
    return TRUE;
  g_autoptr (SoupServer) server = soup_server_new (NULL, NULL);
  if (!soup_server_listen_local (server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, NULL))
    return FALSE;
  GSList *uris = soup_server_get_uris (server);
  self->port = (guint16) g_uri_get_port (uris->data);
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
  soup_server_add_handler (server, NULL, handle_request, self, NULL);
  self->server = g_steal_pointer (&server);
  return TRUE;
}

char *
manager_file_server_add (ManagerFileServer *self, const char *uri)
{
  g_autoptr (GFile) file = g_file_new_for_uri (uri);
  g_autoptr (GFileInputStream) readable = g_file_read (file, NULL, NULL);
  if (readable == NULL || !start (self))
    return NULL;
  g_autofree char *name = g_file_get_basename (file);
  g_autofree char *key = g_uuid_string_random ();
  g_autofree char *escaped = g_uri_escape_string (name, NULL, FALSE);
  g_hash_table_insert (self->files, g_strdup_printf ("/%s/%s", key, name), g_steal_pointer (&file));
  return g_strdup_printf ("http://127.0.0.1:%u/%s/%s", self->port, key, escaped);
}

static void
manager_file_server_dispose (GObject *object)
{
  ManagerFileServer *self = MANAGER_FILE_SERVER (object);
  if (self->server != NULL)
    soup_server_disconnect (self->server);
  g_clear_object (&self->server);
  g_clear_pointer (&self->files, g_hash_table_unref);
  G_OBJECT_CLASS (manager_file_server_parent_class)->dispose (object);
}

static void
manager_file_server_class_init (ManagerFileServerClass *class)
{
  G_OBJECT_CLASS (class)->dispose = manager_file_server_dispose;
}

static void
manager_file_server_init (ManagerFileServer *self)
{
  self->files = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_object_unref);
}

ManagerFileServer *
manager_file_server_new (void)
{
  return g_object_new (MANAGER_TYPE_FILE_SERVER, NULL);
}
