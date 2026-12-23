#include "writer.h"
#include "path.h"
#include "platform/windows/host.h"

#include <bcrypt.h>
#include <io.h>
#include <stdint.h>
#include <stdlib.h>

struct FilesWriter {
  HANDLE directory, file;
  size_t length, limit;
  char name[256];
};

void files_writer_abort(FilesWriter *writer) {
  if (!writer) {
    return;
  }
  if (writer->file != INVALID_HANDLE_VALUE) {
    zx_windows_remove_handle(writer->file);
    CloseHandle(writer->file);
    writer->file = INVALID_HANDLE_VALUE;
  }
  if (writer->directory != INVALID_HANDLE_VALUE) {
    CloseHandle(writer->directory);
    writer->directory = INVALID_HANDLE_VALUE;
  }
}

static int failure(FilesWriter *writer, char *error, size_t size, const char *message) {
  files_writer_abort(writer);
  if (size) {
    snprintf(error, size, "%s", message);
  }
  return 0;
}

static FilesWriter *open_writer(HANDLE directory, const char *name, size_t limit,
                                char *error, size_t error_size) {
  if (directory == INVALID_HANDLE_VALUE || !files_basename_valid(name) || !limit ||
      limit > FILES_WRITER_LIMIT) {
    failure(NULL, error, error_size,
            "invalid writer directory, basename or file limit");
    return NULL;
  }
  FilesWriter *writer = calloc(1, sizeof *writer);
  if (!writer) {
    failure(NULL, error, error_size, "out of memory");
    return NULL;
  }
  writer->directory = writer->file = INVALID_HANDLE_VALUE;
  writer->limit = limit;
  strcpy(writer->name, name);
  if (DuplicateHandle(GetCurrentProcess(), directory, GetCurrentProcess(),
                      &writer->directory, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
    for (unsigned i = 0; i < 16; i++) {
      uint64_t id;
      if (BCryptGenRandom(NULL, (unsigned char *)&id, sizeof id,
                          BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        break;
      }
      char temporary[64];
      snprintf(temporary, sizeof temporary, ".import-%016llx", (unsigned long long)id);
      if (_stricmp(temporary, name)) {
        writer->file =
            zx_windows_open_child(writer->directory, temporary, 0,
                                  GENERIC_WRITE | GENERIC_READ | DELETE, CREATE_NEW);
        if (writer->file != INVALID_HANDLE_VALUE ||
            GetLastError() != ERROR_FILE_EXISTS) {
          break;
        }
      }
    }
  }
  if (writer->file == INVALID_HANDLE_VALUE) {
    failure(writer, error, error_size, "cannot create writer temporary file");
    free(writer);
    return NULL;
  }
  return writer;
}

FilesWriter *files_writer_open_at(int directory, const char *name, size_t limit,
                                  char *error, size_t error_size) {
  return open_writer(directory < 0 ? INVALID_HANDLE_VALUE
                                   : (HANDLE)_get_osfhandle(directory),
                     name, limit, error, error_size);
}

FilesWriter *files_writer_open(const char *root, const char *name, size_t limit,
                               char *error, size_t error_size) {
  HANDLE directory = root ? zx_windows_open_directory(root) : INVALID_HANDLE_VALUE;
  FilesWriter *result = open_writer(directory, name, limit, error, error_size);
  if (directory != INVALID_HANDLE_VALUE) {
    CloseHandle(directory);
  }
  return result;
}

int files_writer_write(FilesWriter *writer, const unsigned char *bytes, size_t length,
                       char *error, size_t error_size) {
  if (!writer || writer->file == INVALID_HANDLE_VALUE || (!bytes && length) ||
      length > FILES_WRITER_CHUNK) {
    return failure(writer, error, error_size, "invalid or closed writer chunk");
  }
  if (length > writer->limit - writer->length) {
    return failure(writer, error, error_size, "writer exceeds file limit");
  }
  for (size_t at = 0; at < length;) {
    DWORD written;
    if (!WriteFile(writer->file, bytes + at, (DWORD)(length - at), &written, NULL) ||
        !written) {
      return failure(writer, error, error_size, "cannot write complete file chunk");
    }
    at += written;
  }
  writer->length += length;
  return 1;
}

int files_writer_publish(FilesWriter *writer, char *error, size_t error_size) {
  if (!writer || writer->file == INVALID_HANDLE_VALUE) {
    return failure(writer, error, error_size, "writer is closed");
  }
  if (!zx_windows_rename_handle(writer->file, writer->directory, writer->name)) {
    return failure(writer, error, error_size, "cannot publish complete writer file");
  }
  CloseHandle(writer->file);
  writer->file = INVALID_HANDLE_VALUE;
  files_writer_abort(writer);
  return 1;
}

int files_writer_finish(FilesWriter *writer, char *error, size_t error_size) {
  if (writer && writer->file != INVALID_HANDLE_VALUE &&
      !FlushFileBuffers(writer->file)) {
    return failure(writer, error, error_size, "cannot publish complete writer file");
  }
  return files_writer_publish(writer, error, error_size);
}

void files_writer_dispose(FilesWriter *writer) {
  files_writer_abort(writer);
  free(writer);
}
