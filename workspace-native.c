#include "workspace.h"
#include "reader-native.h"
#include "request.h"
#include "writer-native.h"
#include "zx/runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void finalize_workspace(void *data) {
  files_workspace_dispose(data);
}

static const ZxClass workspace_class = {"FileWorkspace", finalize_workspace, NULL};

static void finalize_reader(void *data) {
  files_reader_dispose(data);
}

static const ZxClass reader_class = {"FileReader", finalize_reader, NULL};

FilesReader *files_reader_from_value(ZxValue value) {
  return zx_userdata_data(value, &reader_class);
}

static _Noreturn void fail(ZxRuntime *r, const char *message) {
  char text[256];
  snprintf(text, sizeof text, "files.workspace: %s", message);
  zx_throw(r, zx_utf8(r, text));
}

static FilesWorkspace *get_workspace(const ZxValue *args, size_t count) {
  return zx_check_userdata(args, count, 0, &workspace_class, "files.workspace");
}

static ZxValue root(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t count) {
  (void)self;
  const char *path = files_workspace_root(get_workspace(args, count));
  if (!path) {
    fail(r, "workspace is closed");
  }
  return zx_utf8(r, path);
}

static ZxValue remove_file(ZxRuntime *r, ZxValue self, const ZxValue *args,
                           size_t count) {
  (void)self;
  FilesWorkspace *workspace = get_workspace(args, count);
  if (count < 2 || args[1].type != ZX_STRING) {
    fail(r, "expected a basename");
  }
  size_t length;
  char *name = zx_to_utf8_bytes(r, args[1], &length);
  char error[192];
  if (length != strlen(name)) {
    free(name);
    fail(r, "invalid basename");
  }
  int removed = files_workspace_remove(workspace, name, error, sizeof error);
  free(name);
  if (!removed) {
    fail(r, error);
  }
  return zx_void();
}

typedef struct {
  ZxRuntime *runtime;
  ZxValue items;
  size_t count;
} FileList;

static void list_file(void *context, const char *name, uint64_t size, double modified) {
  FileList *list = context;
  ZxRuntime *r = list->runtime;
  ZxValue item = zx_object(r, NULL, NULL, 0);
  zx_set(r, list->items, zx_number((double)list->count++), item);
  zx_set(r, item, zx_utf8(r, "name"), zx_utf8(r, name));
  zx_set(r, item, zx_utf8(r, "size"), zx_number((double)size));
  zx_set(r, item, zx_utf8(r, "modified"), zx_number(modified));
}

static ZxValue list_files(ZxRuntime *r, ZxValue self, const ZxValue *args,
                          size_t count) {
  (void)self;
  FileList list = {r, zx_array(r, NULL, 0), 0};
  char error[192];
  if (!files_workspace_list(get_workspace(args, count), list_file, &list, error,
                            sizeof error)) {
    fail(r, error);
  }
  return list.items;
}

static ZxValue close_workspace(ZxRuntime *r, ZxValue self, const ZxValue *args,
                               size_t count) {
  (void)self;
  char error[192];
  if (!files_workspace_close(get_workspace(args, count), error, sizeof error)) {
    fail(r, error);
  }
  return zx_void();
}

static void method(ZxRuntime *r, ZxValue methods, const char *name, ZxNative value) {
  zx_set(r, methods, zx_utf8(r, name), zx_native_closure(r, value, NULL, 0));
}

static FilesReader *get_reader(const ZxValue *args, size_t count) {
  return zx_check_userdata(args, count, 0, &reader_class, "files.reader");
}

static ZxValue reader_size(ZxRuntime *r, ZxValue self, const ZxValue *args,
                           size_t count) {
  (void)self;
  size_t size;
  char error[192];
  if (!files_reader_size(get_reader(args, count), &size, error, sizeof error)) {
    fail(r, error);
  }
  return zx_number((double)size);
}

static ZxValue reader_read(ZxRuntime *r, ZxValue self, const ZxValue *args,
                           size_t count) {
  (void)self;
  FilesReader *reader = get_reader(args, count);
  if (count < 3 || !files_integer(args[1], 0, FILES_READER_LIMIT) ||
      !files_integer(args[2], 1, FILES_READER_CHUNK)) {
    fail(r, "invalid reader offset or chunk size");
  }
  size_t capacity = (size_t)args[2].number;
  unsigned char *bytes = malloc(capacity);
  if (!bytes) {
    fail(r, "out of memory");
  }
  size_t length;
  char error[192];
  if (!files_reader_read(reader, (size_t)args[1].number, bytes, capacity, &length,
                         error, sizeof error)) {
    free(bytes);
    fail(r, error);
  }
  ZxValue result = zx_array(r, NULL, 0);
  for (size_t i = 0; i < length; i++) {
    zx_set(r, result, zx_number((double)i), zx_number(bytes[i]));
  }
  free(bytes);
  return result;
}

static ZxValue reader_close(ZxRuntime *r, ZxValue self, const ZxValue *args,
                            size_t count) {
  (void)r;
  (void)self;
  files_reader_close(get_reader(args, count));
  return zx_void();
}

static ZxValue wrap_reader(ZxRuntime *r, FilesReader *reader) {
  ZxValue methods = zx_object(r, NULL, NULL, 0);
  method(r, methods, "size", reader_size);
  method(r, methods, "read", reader_read);
  method(r, methods, "close", reader_close);
  return zx_userdata(r, &reader_class, reader, methods);
}

ZxValue files_reader_wrap_file(ZxRuntime *r, FILE *file) {
  FilesReader *reader = file ? files_reader_from_descriptor(fileno(file)) : NULL;
  return reader ? wrap_reader(r, reader) : zx_void();
}

static ZxValue open_reader(ZxRuntime *r, ZxValue self, const ZxValue *args,
                           size_t count) {
  (void)self;
  FilesWorkspace *workspace = get_workspace(args, count);
  if (count < 3 || !files_basename(args[1]) ||
      !files_integer(args[2], 1, FILES_READER_LIMIT)) {
    fail(r, "invalid reader basename or file limit");
  }
  char *name = zx_to_utf8(r, args[1]);
  char error[192];
  FilesReader *reader = files_workspace_open_reader(
      workspace, name, (size_t)args[2].number, error, sizeof error);
  free(name);
  if (!reader) {
    fail(r, error);
  }
  return wrap_reader(r, reader);
}

static ZxValue create_writer(ZxRuntime *r, ZxValue self, const ZxValue *args,
                             size_t count) {
  (void)self;
  FilesWorkspace *workspace = get_workspace(args, count);
  if (count < 3 || !files_basename(args[1]) ||
      !files_integer(args[2], 1, FILES_WRITER_LIMIT)) {
    fail(r, "invalid writer basename or file limit");
  }
  char *name = zx_to_utf8(r, args[1]);
  char error[192];
  FilesWriter *writer = files_workspace_create_writer(
      workspace, name, (size_t)args[2].number, error, sizeof error);
  free(name);
  if (!writer) {
    fail(r, error);
  }
  return files_writer_value(r, writer);
}

static ZxValue open_workspace(ZxRuntime *r, ZxValue self, const ZxValue *args,
                              size_t count) {
  (void)self;
  if (count < 1 || args[0].type != ZX_STRING) {
    fail(r, "expected a namespace");
  }
  size_t length;
  char *namespace_name = zx_to_utf8_bytes(r, args[0], &length);
  if (length != strlen(namespace_name)) {
    free(namespace_name);
    fail(r, "invalid namespace");
  }
  char error[192];
  int library = count > 1 && zx_truth(args[1]);
  FilesWorkspace *workspace =
      library ? files_library_open(namespace_name, error, sizeof error)
              : files_workspace_open(namespace_name, error, sizeof error);
  free(namespace_name);
  if (!workspace) {
    fail(r, error);
  }
  ZxValue methods = zx_object(r, NULL, NULL, 0);
  method(r, methods, "root", root);
  method(r, methods, "open", open_reader);
  method(r, methods, "create", create_writer);
  method(r, methods, "remove", remove_file);
  method(r, methods, "list", list_files);
  method(r, methods, "close", close_workspace);
  return zx_userdata(r, &workspace_class, workspace, methods);
}

/* Windows has no photo picker here, and a browser no folder that lasts. */
static ZxValue photos_kept(ZxRuntime *r, ZxValue self, const ZxValue *args,
                           size_t count) {
  (void)r;
  (void)self;
  (void)args;
  (void)count;
#if defined(__EMSCRIPTEN__) || defined(_WIN32)
  return zx_boolean(0);
#else
  return zx_boolean(1);
#endif
}

#ifdef __EMSCRIPTEN__
void zx_files_web_transfer_register(ZxRuntime *runtime);
#endif

void zx_files_register(ZxRuntime *r, void *host) {
  (void)host;
#ifdef __EMSCRIPTEN__
  zx_files_web_transfer_register(r);
#endif
  zx_register_native(r, "files.workspace", open_workspace);
  zx_register_native(r, "files.photosKept", photos_kept);
}
