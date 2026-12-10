#include "request.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
  int root, file;
  size_t length, limit;
  char name[256], temporary[64];
} ImportWriter;

static void abandon(ImportWriter *writer) {
  if (writer->file >= 0) {
    close(writer->file);
    writer->file = -1;
  }
  if (writer->root >= 0) {
    if (writer->temporary[0]) {
      unlinkat(writer->root, writer->temporary, 0);
    }
    close(writer->root);
    writer->root = -1;
  }
}

static void finalize_writer(void *data) {
  abandon(data);
  free(data);
}

static const ZxClass writer_class = {"FileImportWriter", finalize_writer, NULL};

static _Noreturn void fail(ZxRuntime *r, ImportWriter *writer, const char *error) {
  if (writer) {
    abandon(writer);
  }
  zx_throw(r, zx_utf8(r, error));
}

static ImportWriter *get_writer(const ZxValue *args, size_t count) {
  return zx_check_userdata(args, count, 0, &writer_class, "files.importWriter");
}

static ZxValue write_chunk(ZxRuntime *r, ZxValue self, const ZxValue *args,
                           size_t count) {
  (void)self;
  ImportWriter *writer = get_writer(args, count);
  if (writer->file < 0 || count < 2 || args[1].type != ZX_ARRAY ||
      args[1].heap->length > 65536) {
    fail(r, writer, "request");
  }
  size_t length = args[1].heap->length;
  if (length > writer->limit - writer->length) {
    fail(r, writer, "size");
  }
  for (size_t i = 0; i < length; i++) {
    ZxValue byte = args[1].heap->items[i];
    if (!files_integer(byte, 0, 255)) {
      fail(r, writer, "request");
    }
  }
  unsigned char bytes[4096];
  size_t at = 0;
  while (at < length) {
    size_t block = length - at < sizeof bytes ? length - at : sizeof bytes;
    for (size_t i = 0; i < block; i++) {
      bytes[i] = (unsigned char)args[1].heap->items[at + i].number;
    }
    size_t copied = 0;
    while (copied < block) {
      ssize_t written = write(writer->file, bytes + copied, block - copied);
      if (written < 0 && errno == EINTR) {
        continue;
      }
      if (written <= 0) {
        fail(r, writer, "io");
      }
      copied += (size_t)written;
    }
    at += block;
  }
  writer->length += length;
  return zx_void();
}

static ZxValue finish_writer(ZxRuntime *r, ZxValue self, const ZxValue *args,
                             size_t count) {
  (void)self;
  ImportWriter *writer = get_writer(args, count);
  if (writer->file < 0) {
    fail(r, writer, "request");
  }
  int status = close(writer->file);
  writer->file = -1;
  if (status || renameat(writer->root, writer->temporary, writer->root, writer->name)) {
    fail(r, writer, "io");
  }
  writer->temporary[0] = 0;
  abandon(writer);
  return zx_void();
}

static ZxValue abort_writer(ZxRuntime *r, ZxValue self, const ZxValue *args,
                            size_t count) {
  (void)r;
  (void)self;
  abandon(get_writer(args, count));
  return zx_void();
}

static ZxValue create_writer(ZxRuntime *r, const ZxValue *args, size_t count,
                             size_t ceiling) {
  if (count < 3 || !files_root(args[0]) || !files_basename(args[1]) ||
      !files_integer(args[2], 1, (long)ceiling)) {
    fail(r, NULL, "request");
  }
  ImportWriter *writer = calloc(1, sizeof *writer);
  if (!writer) {
    fail(r, NULL, "io");
  }
  writer->root = writer->file = -1;
  writer->limit = (size_t)args[2].number;
  char *root = zx_to_utf8(r, args[0]);
  char *name = zx_to_utf8(r, args[1]);
  memcpy(writer->name, name, strlen(name) + 1);
  free(name);
  writer->root = open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  free(root);
  static unsigned sequence;
  if (writer->root >= 0) {
    for (unsigned attempt = 0; attempt < 128; attempt++) {
      snprintf(writer->temporary, sizeof writer->temporary, ".import-%08x", sequence++);
      if (!strcmp(writer->temporary, writer->name)) {
        continue;
      }
      writer->file = openat(writer->root, writer->temporary,
                            O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
      if (writer->file >= 0 || errno != EEXIST) {
        break;
      }
    }
  }
  if (writer->file < 0) {
    /* A failed exclusive create never owns the conflicting entry. */
    writer->temporary[0] = 0;
    abandon(writer);
    free(writer);
    fail(r, NULL, "io");
  }
  ZxValue methods = zx_object(r, NULL, NULL, 0);
  zx_set(r, methods, zx_utf8(r, "write"), zx_native_closure(r, write_chunk, NULL, 0));
  zx_set(r, methods, zx_utf8(r, "finish"),
         zx_native_closure(r, finish_writer, NULL, 0));
  zx_set(r, methods, zx_utf8(r, "abort"), zx_native_closure(r, abort_writer, NULL, 0));
  return zx_userdata(r, &writer_class, writer, methods);
}

static ZxValue open_writer(ZxRuntime *r, ZxValue self, const ZxValue *args,
                           size_t count) {
  (void)self;
  return create_writer(r, args, count, FILES_BINARY_LIMIT);
}

static ZxValue open_stream_writer(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                  size_t count) {
  (void)self;
  return create_writer(r, args, count, FILES_STREAM_LIMIT);
}

void zx_files_web_transfer_register(ZxRuntime *r) {
  zx_register_native(r, "files.importWriter", open_writer);
  zx_register_native(r, "files.importStreamWriter", open_stream_writer);
}
