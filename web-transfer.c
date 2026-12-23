#include "reader-native.h"
#include "request.h"
#include "writer-native.h"

#include <stdio.h>
#include <stdlib.h>

static ZxValue create_writer(ZxRuntime *runtime, const ZxValue *args, size_t count,
                             size_t ceiling) {
  if (count < 3 || !files_root(args[0]) || !files_basename(args[1]) ||
      !files_integer(args[2], 1, (long)ceiling)) {
    zx_throw(runtime, zx_utf8(runtime, "request"));
  }
  char *root = zx_to_utf8(runtime, args[0]);
  char *name = zx_to_utf8(runtime, args[1]);
  char error[192];
  FilesWriter *writer =
      files_writer_open(root, name, (size_t)args[2].number, error, sizeof error);
  free(root);
  free(name);
  if (!writer) {
    zx_throw(runtime, zx_utf8(runtime, error));
  }
  return files_writer_value(runtime, writer);
}

static ZxValue open_writer(ZxRuntime *runtime, ZxValue self, const ZxValue *args,
                           size_t count) {
  (void)self;
  return create_writer(runtime, args, count, FILES_BINARY_LIMIT);
}

static ZxValue open_stream_writer(ZxRuntime *runtime, ZxValue self, const ZxValue *args,
                                  size_t count) {
  (void)self;
  return create_writer(runtime, args, count, FILES_STREAM_LIMIT);
}

/* The file an export hands to the page, read in pieces. */
static ZxValue open_export(ZxRuntime *runtime, ZxValue self, const ZxValue *args,
                           size_t count) {
  (void)self;
  if (count < 2 || !files_root(args[0]) || !files_basename(args[1])) {
    zx_throw(runtime, zx_utf8(runtime, "request"));
  }
  char *root = zx_to_utf8(runtime, args[0]);
  char *name = zx_to_utf8(runtime, args[1]);
  char path[FILES_PATH_LIMIT + 258];
  snprintf(path, sizeof path, "%s/%s", root, name);
  free(root);
  free(name);
  FILE *file = fopen(path, "rb");
  ZxValue reader = files_reader_wrap_file(runtime, file);
  if (file) {
    fclose(file);
  }
  if (reader.type == ZX_VOID) {
    zx_throw(runtime, zx_utf8(runtime, "io"));
  }
  return reader;
}

void zx_files_web_transfer_register(ZxRuntime *runtime) {
  zx_register_native(runtime, "files.importWriter", open_writer);
  zx_register_native(runtime, "files.importStreamWriter", open_stream_writer);
  zx_register_native(runtime, "files.exportReader", open_export);
}
