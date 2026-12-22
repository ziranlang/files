#include "photos-gtk.h"
#include "protocol.h"
#include "../host/services.h"
#include "../json/host.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <gtk/gtk.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { PICKING = 1, WORKING, FINISHED, CANCELLED, FAILED };

typedef struct {
  int op, directory;
  GFile *file;
  char *text, *root, *name;
  size_t length, limit;
  GSList *files; /* FILES_PHOTOS */
  int edge, preview, quality;
  gint *ready;
} Work;

typedef struct {
  char *name, *text;
  size_t length;
  DIR *folder;
  GPtrArray *names;
  const char *error;
  FilesPhoto *photos;
  int count, root; /* the folder the pictures are in */
} Output;

typedef struct {
  int next, id, state;
  GtkWidget *dialog;
  GCancellable *cancel;
  Work *work;
  Output *output, *folder;
  int folder_id;
  int chosen;
  gint ready; /* written by the worker */
} Files;

static void work_free(void *p) {
  Work *w = p;
  if (w->op == FILES_ENTRY && w->directory >= 0) {
    close(w->directory);
  }
  g_clear_object(&w->file);
  g_slist_free_full(w->files, g_object_unref);
  free(w->root);
  free(w->name);
  if (w->text) {
    memset(w->text, 0, w->length);
    g_free(w->text);
  }
  g_free(w);
}

static void output_free(void *p) {
  Output *o = p;
  if (!o) {
    return;
  }
  if (o->folder) {
    closedir(o->folder);
  }
  if (o->names) {
    g_ptr_array_unref(o->names);
  }
  if (o->photos) {
    /* Nobody has heard of these pictures. */
    for (int i = 0; i < o->count; i++) {
      files_photo_clear(&o->photos[i], o->root, 1);
    }
    g_free(o->photos);
    close(o->root);
  }
  g_free(o->name);
  if (o->text) {
    memset(o->text, 0, o->length);
    g_free(o->text);
  }
  g_free(o);
}

static void reset(Files *f) {
  output_free(f->output);
  f->output = NULL;
  g_clear_object(&f->cancel);
  f->id = 0;
  f->state = 0;
}

static void import_file(Work *w, Output *o, GCancellable *cancel) {
  if (g_file_query_file_type(w->file, G_FILE_QUERY_INFO_NONE, cancel) !=
      G_FILE_TYPE_REGULAR) {
    o->error = "io";
    return;
  }
  int root = open(w->root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (root < 0) {
    o->error = "io";
    return;
  }
  GFileInputStream *stream = g_file_read(w->file, cancel, NULL);
  char temporary[64];
  int fd = stream ? files_temporary(root, temporary) : -1;
  if (!stream || fd < 0) {
    o->error = "io";
    if (stream) {
      g_object_unref(stream);
    }
    close(root);
    return;
  }
  char buffer[65536];
  size_t total = 0;
  for (;;) {
    gssize count = g_input_stream_read(G_INPUT_STREAM(stream), buffer, sizeof buffer,
                                       cancel, NULL);
    if (count < 0) {
      o->error = "io";
      break;
    }
    if (!count) {
      break;
    }
    total += (size_t)count;
    if (total > w->limit) {
      o->error = "size";
      break;
    }
    if (!files_write(fd, buffer, (size_t)count)) {
      o->error = "io";
      break;
    }
  }
  g_object_unref(stream);
  if (!o->error && fsync(fd)) {
    o->error = "io";
  }
  if (close(fd) && !o->error) {
    o->error = "io";
  }
  if (!o->error && renameat(root, temporary, root, w->name)) {
    o->error = "io";
  }
  if (o->error) {
    unlinkat(root, temporary, 0);
  } else {
    fsync(root);
  }
  close(root);
}

static void import_photos(Work *w, Output *o, GCancellable *cancel) {
  int root = open(w->root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (root < 0) {
    o->error = "io";
    return;
  }
  o->root = root;
  o->photos = g_new0(FilesPhoto, g_slist_length(w->files));
  for (GSList *at = w->files; at && !g_cancellable_is_cancelled(cancel);
       at = at->next) {
    char *name = g_strdup_printf("%s-%d", w->name, o->count);
    files_photo_prepare(at->data, root, name, w->edge, w->preview, w->quality,
                        &o->photos[o->count++], cancel);
    g_free(name);
    g_atomic_int_inc(w->ready);
  }
  fsync(root);
}

static void export_file(Work *w, Output *o, GCancellable *cancel) {
  int root = open(w->root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  int fd = root < 0 ? -1 : openat(root, w->name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  if (root >= 0) {
    close(root);
  }
  struct stat info;
  if (fd < 0 || fstat(fd, &info) || !S_ISREG(info.st_mode)) {
    o->error = "io";
  } else if ((unsigned long long)info.st_size > w->limit) {
    o->error = "size";
  }
  GFileOutputStream *stream =
      o->error
          ? NULL
          : g_file_replace(w->file, NULL, FALSE,
                           G_FILE_CREATE_PRIVATE | G_FILE_CREATE_REPLACE_DESTINATION,
                           cancel, NULL);
  if (!o->error && !stream) {
    o->error = "io";
  }
  char buffer[65536];
  size_t total = 0;
  while (!o->error) {
    ssize_t count = read(fd, buffer, sizeof buffer);
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count < 0) {
      o->error = "io";
      break;
    }
    if (!count) {
      break;
    }
    total += (size_t)count;
    if (total > w->limit) {
      o->error = "size";
      break;
    }
    if (!g_output_stream_write_all(G_OUTPUT_STREAM(stream), buffer, (size_t)count, NULL,
                                   cancel, NULL)) {
      o->error = "io";
    }
  }
  if (stream) {
    if (o->error) {
      GCancellable *abandon = g_cancellable_new();
      g_cancellable_cancel(abandon);
      g_output_stream_close(G_OUTPUT_STREAM(stream), abandon, NULL);
      g_object_unref(abandon);
    } else if (!g_output_stream_close(G_OUTPUT_STREAM(stream), cancel, NULL)) {
      o->error = "io";
    }
    g_object_unref(stream);
  }
  if (fd >= 0) {
    close(fd);
  }
}

static void list_folder(Work *w, Output *o, GCancellable *cancel) {
  char *path = g_file_get_path(w->file);
  int fd = path ? open(path, O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW) : -1;
  g_free(path);
  DIR *dir = fd < 0 ? NULL : fdopendir(fd);
  if (!dir) {
    if (fd >= 0) {
      close(fd);
    }
    o->error = "io";
    return;
  }
  o->folder = dir;
  o->names = g_ptr_array_new_with_free_func(g_free);
  while (!g_cancellable_is_cancelled(cancel)) {
    errno = 0;
    struct dirent *entry = readdir(dir);
    if (!entry) {
      if (errno) {
        o->error = "io";
      }
      break;
    }
    const char *name = entry->d_name;
    struct stat info;
    if (name[0] == '.' || !g_utf8_validate(name, -1, NULL) ||
        fstatat(fd, name, &info, AT_SYMLINK_NOFOLLOW) || !S_ISREG(info.st_mode)) {
      continue;
    }
    if (o->names->len == 1024) {
      o->error = "capacity";
      break;
    }
    g_ptr_array_add(o->names, g_strdup(name));
  }
}

static void read_entry(Work *w, Output *o, GCancellable *cancel) {
  o->name = g_strdup(w->name);
  int fd =
      openat(w->directory, w->name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  struct stat info;
  if (fd < 0 || fstat(fd, &info) || !S_ISREG(info.st_mode)) {
    o->error = "io";
  } else {
    o->text = g_malloc(w->limit + 1);
    while (!g_cancellable_is_cancelled(cancel)) {
      ssize_t n = read(fd, o->text + o->length, w->limit + 1 - o->length);
      if (n < 0 && errno == EINTR) {
        continue;
      }
      if (n < 0) {
        o->error = "io";
      }
      if (n <= 0) {
        break;
      }
      o->length += (size_t)n;
      if (o->length > w->limit) {
        o->error = "size";
        break;
      }
    }
    if (!o->error && !zx_files_utf8((unsigned char *)o->text, o->length)) {
      o->error = "utf8";
    }
  }
  if (fd >= 0) {
    close(fd);
  }
}

/* Replies are raw JSON data. A value with no RFC 8259 form is a defect in
 * this provider: fail with its name instead of dropping it. */
static ZxValue files_wire(ZxRuntime *r, ZxValue data) {
  ZiranJsonHostResult written = ziran_json_host_write(r, data);
  if (written.error) {
    zx_error("files JSON data: %s", written.error);
  }
  return written.value;
}

static ZxValue listing(ZxRuntime *r, Files *f) {
  output_free(f->folder);
  f->folder = f->output;
  f->output = NULL;
  f->folder_id = f->id;
  ZxValue names = zx_array(r, NULL, 0);
  for (guint i = 0; i < f->folder->names->len; i++) {
    ZxValue name = zx_utf8(r, g_ptr_array_index(f->folder->names, i));
    zx_array_push(r, names, name);
  }
  ZxValue keys[] = {zx_utf8(r, "state"), zx_utf8(r, "name"), zx_utf8(r, "text"),
                    zx_utf8(r, "names")};
  ZxValue values[] = {zx_utf8(r, "done"), zx_utf8(r, f->folder->name), zx_utf8(r, ""),
                      names};
  return files_wire(r, zx_object(r, keys, values, 4));
}

static ZxValue photo_value(ZxRuntime *r, const FilesPhotoFile *file) {
  ZxValue keys[] = {zx_utf8(r, "file"), zx_utf8(r, "width"), zx_utf8(r, "height"),
                    zx_utf8(r, "bytes")};
  ZxValue values[] = {zx_utf8(r, file->name), zx_number(file->width),
                      zx_number(file->height), zx_number((double)file->bytes)};
  return zx_object(r, keys, values, 4);
}

static ZxValue photos(ZxRuntime *r, Files *f) {
  Output *o = f->output;
  ZxValue list = zx_array(r, NULL, 0);
  for (int i = 0; i < o->count; i++) {
    FilesPhoto *photo = &o->photos[i];
    ZxValue item;
    if (photo->error) {
      ZxValue key = zx_utf8(r, "error"), value = zx_utf8(r, photo->error);
      item = zx_object(r, &key, &value, 1);
    } else {
      ZxValue keys[] = {zx_utf8(r, "photo"), zx_utf8(r, "preview")};
      ZxValue values[] = {photo_value(r, &photo->photo),
                          photo_value(r, &photo->preview)};
      item = zx_object(r, keys, values, 2);
    }
    zx_array_push(r, list, item);
    files_photo_clear(photo, o->root, 0);
  }
  ZxValue keys[] = {zx_utf8(r, "state"), zx_utf8(r, "photos")};
  ZxValue values[] = {zx_utf8(r, "done"), list};
  return files_wire(r, zx_object(r, keys, values, 2));
}

static void worker(GTask *task, void *source, void *data, GCancellable *cancel) {
  (void)source;
  Work *w = data;
  Output *o = g_new0(Output, 1);
  GError *error = NULL;
  if (w->op == FILES_ENTRY) {
    read_entry(w, o, cancel);
    g_task_return_pointer(task, o, output_free);
    return;
  }
  if (w->op == FILES_PHOTOS) {
    import_photos(w, o, cancel);
    g_task_return_pointer(task, o, output_free);
    return;
  }
  o->name = g_file_get_basename(w->file);
  if (!o->name || strlen(o->name) > 1024 ||
      !zx_files_utf8((unsigned char *)o->name, strlen(o->name))) {
    o->error = "utf8";
  } else if (w->op == FILES_FOLDER) {
    list_folder(w, o, cancel);
  } else if (w->op == FILES_IMPORT) {
    import_file(w, o, cancel);
  } else if (w->op == FILES_EXPORT) {
    export_file(w, o, cancel);
  } else if (w->op == FILES_SAVE) {
    if (!g_file_replace_contents(w->file, w->text, w->length, NULL, FALSE,
                                 G_FILE_CREATE_PRIVATE |
                                     G_FILE_CREATE_REPLACE_DESTINATION,
                                 NULL, cancel, &error)) {
      o->error = "io";
    }
  } else if (g_file_query_file_type(w->file, G_FILE_QUERY_INFO_NONE, cancel) !=
             G_FILE_TYPE_REGULAR) {
    o->error = "io";
  } else {
    GFileInputStream *stream = g_file_read(w->file, cancel, &error);
    if (!stream) {
      o->error = "io";
    } else {
      o->text = g_malloc(w->limit + 1);
      while (o->length <= w->limit) {
        gssize n = g_input_stream_read(G_INPUT_STREAM(stream), o->text + o->length,
                                       w->limit + 1 - o->length, cancel, &error);
        if (n < 0) {
          o->error = "io";
          break;
        }
        if (!n) {
          break;
        }
        o->length += (size_t)n;
        if (o->length > w->limit) {
          o->error = "size";
          break;
        }
      }
      if (!o->error && !zx_files_utf8((unsigned char *)o->text, o->length)) {
        o->error = "utf8";
      }
      g_object_unref(stream);
    }
  }
  g_clear_error(&error);
  g_task_return_pointer(task, o, output_free);
}

static void completed(GObject *source, GAsyncResult *result, void *data) {
  (void)source;
  Files *f = data;
  GError *error = NULL;
  f->output = g_task_propagate_pointer(G_TASK(result), &error);
  g_clear_error(&error);
  f->work = NULL;
  if (!f->id) {
    reset(f);
    return;
  }
  f->state = f->output && !f->output->error ? FINISHED : FAILED;
}

static void start_work(Files *f) {
  f->cancel = g_cancellable_new();
  f->state = WORKING;
  GTask *task = g_task_new(NULL, f->cancel, completed, f);
  g_task_set_task_data(task, f->work, work_free);
  g_task_run_in_thread(task, worker);
  g_object_unref(task);
}

static void response(GtkDialog *dialog, int code, void *data) {
  Files *f = data;
  GtkFileChooser *chooser = GTK_FILE_CHOOSER(dialog);
  int accepted = code == GTK_RESPONSE_ACCEPT, many = f->work->op == FILES_PHOTOS;
  GFile *file = accepted && !many ? gtk_file_chooser_get_file(chooser) : NULL;
  GSList *files = accepted && many ? gtk_file_chooser_get_files(chooser) : NULL;
  f->dialog = NULL;
  gtk_widget_destroy(GTK_WIDGET(dialog));
  if (!file && !files) {
    work_free(f->work);
    f->work = NULL;
    f->state = CANCELLED;
    return;
  }
  f->work->file = file;
  /* The dialog cannot limit the choice; the first ones count. */
  GSList *rest = g_slist_nth(files, (guint)f->chosen);
  if (rest) {
    g_slist_nth(files, (guint)f->chosen - 1)->next = NULL;
    g_slist_free_full(rest, g_object_unref);
  }
  f->work->files = files;
  f->chosen = (int)g_slist_length(files);
  start_work(f);
}

static void pump(void) {
  for (int i = 0; i < 32 && g_main_context_pending(NULL); i++) {
    g_main_context_iteration(NULL, FALSE);
  }
}

static void cancel(Files *f) {
  f->id = 0;
  if (f->dialog) {
    GtkWidget *dialog = f->dialog;
    f->dialog = NULL;
    gtk_widget_destroy(dialog);
    work_free(f->work);
    f->work = NULL;
    reset(f);
  } else if (f->state == WORKING) {
    g_cancellable_cancel(f->cancel);
  } else {
    reset(f);
  }
}

static ZxValue call(ZxRuntime *r, void *state, ZxValue input) {
  Files *f = state;
  ZxFilesRequest q = {0};
  pump();
  if (!zx_files_request(r, input, &q)) {
    zx_files_request_free(&q);
    return zx_files_error(r, "request");
  }
  ZxValue result;
  if (q.op == FILES_CANCEL && q.id == f->folder_id) {
    output_free(f->folder);
    f->folder = NULL;
    f->folder_id = 0;
    result = zx_utf8(r, "{\"state\":\"cancelled\"}");
  } else if (q.op == FILES_ENTRY) {
    if (f->state || !f->folder || f->folder_id != q.id ||
        (guint)q.index >= f->folder->names->len || f->next == 2147483647) {
      result = zx_files_error(r, "unavailable");
    } else {
      f->id = ++f->next;
      f->work = g_new0(Work, 1);
      f->work->op = q.op;
      f->work->limit = q.limit;
      f->work->directory = fcntl(dirfd(f->folder->folder), F_DUPFD_CLOEXEC, 0);
      f->work->name = g_strdup(g_ptr_array_index(f->folder->names, q.index));
      start_work(f);
      char json[64];
      g_snprintf(json, sizeof json, "{\"state\":\"started\",\"id\":%d}", f->id);
      result = zx_utf8(r, json);
    }
  } else if (q.op == FILES_FOLDER || q.op == FILES_OPEN || q.op == FILES_SAVE ||
             q.op == FILES_IMPORT || q.op == FILES_EXPORT || q.op == FILES_PHOTOS) {
    if (f->state) {
      result = zx_files_error(r, "busy");
    } else if (f->next == 2147483647) {
      result = zx_files_error(r, "capacity");
    } else if (!gtk_init_check(NULL, NULL)) {
      result = zx_files_error(r, "unavailable");
    } else {
      f->id = ++f->next;
      f->state = PICKING;
      f->work = g_new0(Work, 1);
      f->work->op = q.op;
      f->work->limit = q.limit;
      f->work->length = q.length;
      f->work->text = q.text;
      int many = q.op == FILES_PHOTOS;
      int transfer = q.op == FILES_IMPORT || q.op == FILES_EXPORT || many;
      f->work->edge = q.edge;
      f->work->preview = q.preview;
      f->work->quality = q.quality;
      f->work->ready = &f->ready;
      f->ready = 0;
      f->chosen = q.photos;
      f->work->root = q.root;
      f->work->name = transfer ? q.name : NULL;
      q.text = NULL;
      q.root = NULL;
      if (transfer) {
        q.name = NULL;
      }
      int saving = q.op == FILES_SAVE || q.op == FILES_EXPORT;
      f->dialog = gtk_file_chooser_dialog_new(
          q.title, NULL,
          q.op == FILES_FOLDER ? GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER
          : saving             ? GTK_FILE_CHOOSER_ACTION_SAVE
                               : GTK_FILE_CHOOSER_ACTION_OPEN,
          q.cancel, GTK_RESPONSE_CANCEL, q.confirm, GTK_RESPONSE_ACCEPT, NULL);
      gtk_file_chooser_set_local_only(GTK_FILE_CHOOSER(f->dialog), TRUE);
      gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(f->dialog), many);
      if (saving) {
        gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(f->dialog),
                                          q.op == FILES_SAVE ? q.name : q.suggested);
        gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(f->dialog),
                                                       TRUE);
      }
      if (q.op != FILES_FOLDER) {
        GtkFileFilter *filter = gtk_file_filter_new();
        for (size_t i = 0; i < q.count; i++) {
          gtk_file_filter_add_mime_type(filter, q.types[i]);
        }
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(f->dialog), filter);
      }
      g_signal_connect(f->dialog, "response", G_CALLBACK(response), f);
      gtk_widget_show(f->dialog);
      char json[64];
      g_snprintf(json, sizeof json, "{\"state\":\"started\",\"id\":%d}", f->id);
      result = zx_utf8(r, json);
    }
  } else if (q.id != f->id) {
    result = zx_files_error(r, "unknown");
  } else if (q.op == FILES_CANCEL) {
    cancel(f);
    result = zx_utf8(r, "{\"state\":\"cancelled\"}");
  } else if (f->state == WORKING && f->work->op == FILES_PHOTOS) {
    char json[80];
    g_snprintf(json, sizeof json, "{\"state\":\"pending\",\"ready\":%d,\"count\":%d}",
               g_atomic_int_get(&f->ready), f->chosen);
    result = zx_utf8(r, json);
  } else if (f->state == PICKING || f->state == WORKING) {
    result = zx_utf8(r, "{\"state\":\"pending\"}");
  } else {
    result =
        f->state == CANCELLED ? zx_utf8(r, "{\"state\":\"cancelled\"}")
        : f->state == FINISHED && f->output->folder ? listing(r, f)
        : f->state == FINISHED && f->output->photos ? photos(r, f)
        : f->state == FINISHED
            ? zx_files_done(r, f->output->name, f->output->text ? f->output->text : "",
                            f->output->length)
            : zx_files_error(r,
                             f->output && f->output->error ? f->output->error : "io");
    reset(f);
  }
  zx_files_request_free(&q);
  return result;
}

static void dispose(void *state) {
  Files *f = state;
  cancel(f);
  while (f->state == WORKING) {
    g_main_context_iteration(NULL, TRUE);
  }
  reset(f);
  output_free(f->folder);
  g_free(f);
}

void zx_files_prepare(ZxRuntime *r, void *platform) {
  (void)platform;
  zx_register_service(r, "files", call, g_new0(Files, 1), dispose);
}
