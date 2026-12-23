#include "writer.h"
#include "path.h"

#ifdef __EMSCRIPTEN__
#include "library-web.h"
#endif

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

struct FilesWriter {
  int root, file;
  int library;
  size_t length, limit;
  char name[256], temporary[64];
};

void files_writer_library(FilesWriter *writer) {
  if (writer) {
    writer->library = 1;
  }
}

void files_writer_abort(FilesWriter *writer) {
  if (!writer) {
    return;
  }
  if (writer->file >= 0) {
    close(writer->file);
    writer->file = -1;
  }
  if (writer->root >= 0) {
    if (writer->temporary[0]) {
      unlinkat(writer->root, writer->temporary, 0);
#ifdef __EMSCRIPTEN__
      /* Drop the abandoned temporary from a stored library as well. */
      if (writer->library) {
        files_web_library_commit_soon();
      }
#endif
    }
    close(writer->root);
    writer->root = -1;
  }
}

static int failure(FilesWriter *writer, char *error, size_t size, const char *message) {
  files_writer_abort(writer);
  if (size) {
    snprintf(error, size, "%s", message);
  }
  return 0;
}

FilesWriter *files_writer_open_at(int directory, const char *name, size_t limit,
                                  char *error, size_t error_size) {
  if (directory < 0 || !files_basename_valid(name) || !limit ||
      limit > FILES_WRITER_LIMIT) {
    failure(NULL, error, error_size, "invalid writer basename or file limit");
    return NULL;
  }
  FilesWriter *writer = calloc(1, sizeof *writer);
  if (!writer) {
    failure(NULL, error, error_size, "out of memory");
    return NULL;
  }
  writer->root = writer->file = -1;
  writer->limit = limit;
  memcpy(writer->name, name, strlen(name) + 1);
#ifdef __EMSCRIPTEN__
  writer->root = dup(directory);
#else
  writer->root = fcntl(directory, F_DUPFD_CLOEXEC, 0);
#endif
  struct stat information;
  if (writer->root < 0 || fstat(writer->root, &information) != 0 ||
      !S_ISDIR(information.st_mode)) {
    failure(writer, error, error_size, "cannot open writer directory");
    free(writer);
    return NULL;
  }
  static unsigned sequence;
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
  if (writer->file < 0) {
    /* A failed exclusive create never owns the conflicting entry. */
    writer->temporary[0] = 0;
    failure(writer, error, error_size, "cannot create writer temporary file");
    free(writer);
    return NULL;
  }
  return writer;
}

FilesWriter *files_writer_open(const char *root, const char *name, size_t limit,
                               char *error, size_t error_size) {
  int directory =
      root ? open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) : -1;
  FilesWriter *writer = files_writer_open_at(directory, name, limit, error, error_size);
  if (directory >= 0) {
    close(directory);
  }
  return writer;
}

int files_writer_write(FilesWriter *writer, const unsigned char *bytes, size_t length,
                       char *error, size_t error_size) {
  if (!writer || writer->file < 0 || (!bytes && length) ||
      length > FILES_WRITER_CHUNK) {
    return failure(writer, error, error_size, "invalid or closed writer chunk");
  }
  if (length > writer->limit - writer->length) {
    return failure(writer, error, error_size, "writer exceeds file limit");
  }
  size_t copied = 0;
  while (copied < length) {
    ssize_t written = write(writer->file, bytes + copied, length - copied);
    if (written < 0 && errno == EINTR) {
      continue;
    }
    if (written <= 0) {
      return failure(writer, error, error_size, "cannot write complete file chunk");
    }
    copied += (size_t)written;
  }
  writer->length += length;
  return 1;
}

int files_writer_publish(FilesWriter *writer, char *error, size_t error_size) {
  if (!writer || writer->file < 0) {
    return failure(writer, error, error_size, "writer is closed");
  }
  int status = close(writer->file);
  writer->file = -1;
  if (status || renameat(writer->root, writer->temporary, writer->root, writer->name)) {
    return failure(writer, error, error_size, "cannot publish complete writer file");
  }
  writer->temporary[0] = 0;
  files_writer_abort(writer);
  return 1;
}

int files_writer_finish(FilesWriter *writer, char *error, size_t error_size) {
#ifndef __EMSCRIPTEN__
  if (writer && writer->file >= 0 && fsync(writer->file) != 0) {
    return failure(writer, error, error_size, "cannot sync writer temporary file");
  }
#endif
  if (!files_writer_publish(writer, error, error_size)) {
    return 0;
  }
#ifdef __EMSCRIPTEN__
  /* A finished library file must survive a reload; the browser stores it
   * whole. Ephemeral workspaces need no commit and never suspend. */
  if (writer->library && !files_web_library_commit()) {
    failure(writer, error, error_size, "cannot commit the file in browser storage");
    return 0;
  }
#endif
  return 1;
}

void files_writer_dispose(FilesWriter *writer) {
  files_writer_abort(writer);
  free(writer);
}
