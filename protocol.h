#ifndef ZIRAN_FILES_PROTOCOL_H
#define ZIRAN_FILES_PROTOCOL_H
#include "zx/runtime.h"

enum {
  FILES_OPEN = 1,
  FILES_SAVE,
  FILES_IMPORT,
  FILES_EXPORT,
  FILES_POLL,
  FILES_CANCEL,
  FILES_FOLDER,
  FILES_ENTRY,
  FILES_PHOTOS
};

typedef struct {
  int op, id, index;
  size_t limit, length;
  char *title, *confirm, *cancel, *types[8], *name, *text, *root, *suggested;
  size_t count;
  int photos, edge, preview, quality; /* FILES_PHOTOS */
} ZxFilesRequest;

int zx_files_request(ZxRuntime *, ZxValue, ZxFilesRequest *);
void zx_files_request_free(ZxFilesRequest *);
int zx_files_utf8(const unsigned char *, size_t);
ZxValue zx_files_error(ZxRuntime *, const char *);
ZxValue zx_files_done(ZxRuntime *, const char *, const char *, size_t);
#endif
