#include "request.h"
#include "writer-native.h"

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

void zx_files_web_transfer_register(ZxRuntime *runtime) {
  zx_register_native(runtime, "files.importWriter", open_writer);
  zx_register_native(runtime, "files.importStreamWriter", open_stream_writer);
}
