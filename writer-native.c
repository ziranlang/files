#include "writer-native.h"
#include "request.h"

#include <stdlib.h>

static void finalize_writer(void *data) {
  files_writer_dispose(data);
}

static const ZxClass writer_class = {"FileWriter", finalize_writer, NULL};

static FilesWriter *get_writer(const ZxValue *args, size_t count) {
  return zx_check_userdata(args, count, 0, &writer_class, "files.writer");
}

static _Noreturn void fail(ZxRuntime *runtime, FilesWriter *writer,
                           const char *message) {
  files_writer_abort(writer);
  zx_throw(runtime, zx_utf8(runtime, message));
}

static ZxValue write_chunk(ZxRuntime *runtime, ZxValue self, const ZxValue *args,
                           size_t count) {
  (void)self;
  FilesWriter *writer = get_writer(args, count);
  if (count < 2 || args[1].type != ZX_ARRAY ||
      args[1].heap->length > FILES_WRITER_CHUNK) {
    fail(runtime, writer, "invalid writer byte array");
  }
  size_t length = args[1].heap->length;
  /* Validate the whole chunk before writing any of it. */
  for (size_t index = 0; index < length; index++) {
    if (!files_integer(args[1].heap->items[index], 0, 255)) {
      fail(runtime, writer, "invalid writer byte");
    }
  }
  unsigned char *bytes = malloc(length ? length : 1);
  if (!bytes) {
    fail(runtime, writer, "out of memory");
  }
  for (size_t index = 0; index < length; index++) {
    bytes[index] = (unsigned char)args[1].heap->items[index].number;
  }
  char error[192];
  int written = files_writer_write(writer, bytes, length, error, sizeof error);
  free(bytes);
  if (!written) {
    fail(runtime, writer, error);
  }
  return zx_void();
}

static ZxValue finish_writer(ZxRuntime *runtime, ZxValue self, const ZxValue *args,
                             size_t count) {
  (void)self;
  FilesWriter *writer = get_writer(args, count);
  char error[192];
  if (!files_writer_finish(writer, error, sizeof error)) {
    fail(runtime, writer, error);
  }
  return zx_void();
}

static ZxValue abort_writer(ZxRuntime *runtime, ZxValue self, const ZxValue *args,
                            size_t count) {
  (void)runtime;
  (void)self;
  files_writer_abort(get_writer(args, count));
  return zx_void();
}

ZxValue files_writer_value(ZxRuntime *runtime, FilesWriter *writer) {
  ZxValue methods = zx_object(runtime, NULL, NULL, 0);
  zx_set(runtime, methods, zx_utf8(runtime, "write"),
         zx_native_closure(runtime, write_chunk, NULL, 0));
  zx_set(runtime, methods, zx_utf8(runtime, "finish"),
         zx_native_closure(runtime, finish_writer, NULL, 0));
  zx_set(runtime, methods, zx_utf8(runtime, "abort"),
         zx_native_closure(runtime, abort_writer, NULL, 0));
  return zx_userdata(runtime, &writer_class, writer, methods);
}
