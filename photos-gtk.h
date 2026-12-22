#ifndef ZIRAN_FILES_PHOTOS_GTK_H
#define ZIRAN_FILES_PHOTOS_GTK_H
#include <gio/gio.h>

typedef struct {
  char *name;
  int width, height;
  size_t bytes;
  int added; /* 0 when this content was already there */
} FilesPhotoFile;

typedef struct {
  FilesPhotoFile photo, preview;
  const char *error;
} FilesPhoto;

/* Writes both copies into the folder ROOT as SHA256.jpg. Returns 0 when OUT has an
 * error; nothing is left behind then. */
int files_photo_prepare(GFile *source, int root, int edge, int preview, int quality,
                        FilesPhoto *out, GCancellable *);
/* Forgets the names, and with REMOVE also the files it added. */
void files_photo_clear(FilesPhoto *, int root, int remove);
/* Creates a private file in ROOT and puts its name into NAME[64]. */
int files_temporary(int root, char *name);
int files_write(int fd, const char *bytes, size_t length);
#endif
