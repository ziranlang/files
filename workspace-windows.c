#include <io.h>
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000002
#endif

#include "workspace.h"
#include "path.h"
#include "platform/windows/host.h"

#include <bcrypt.h>
#include <fcntl.h>
#include <io.h>
#include <stdint.h>
#include <stdlib.h>

struct FilesWorkspace {
  HANDLE parent, directory, lease;
  char *path;
};

struct FilesReader {
  HANDLE file;
  uint64_t size;
  FILETIME modified;
};

static int failure(char *error, size_t size, const char *message) {
  if (size) {
    snprintf(error, size, "%s", message);
  }
  return 0;
}

static int item_valid(const char *name) {
  return files_basename_valid(name) && _stricmp(name, ".ziran-lease");
}

static HANDLE lock_directory(HANDLE directory, int wait) {
  HANDLE lock = zx_windows_open_child(
      directory, ".ziran-lease", 0, GENERIC_READ | GENERIC_WRITE | DELETE, OPEN_ALWAYS);
  OVERLAPPED region = {0};
  if (lock != INVALID_HANDLE_VALUE &&
      !LockFileEx(lock,
                  LOCKFILE_EXCLUSIVE_LOCK | (wait ? 0 : LOCKFILE_FAIL_IMMEDIATELY), 0,
                  1, 0, &region)) {
    CloseHandle(lock);
    return INVALID_HANDLE_VALUE;
  }
  return lock;
}

static void unlock_directory(HANDLE lock) {
  OVERLAPPED region = {0};
  UnlockFileEx(lock, 0, 1, 0, &region);
}

typedef struct {
  HANDLE directory;
  int started;
  FILE_ID_BOTH_DIR_INFO *next;
  uint64_t size;
  double modified; /* milliseconds since 1970 */
  _Alignas(FILE_ID_BOTH_DIR_INFO) unsigned char bytes[16384];
} DirectoryItems;

static int directory_next(DirectoryItems *items, WCHAR name[MAX_PATH],
                          DWORD *attributes) {
  if (!items->next) {
    FILE_INFO_BY_HANDLE_CLASS kind =
        items->started ? FileIdBothDirectoryInfo : FileIdBothDirectoryRestartInfo;
    if (!GetFileInformationByHandleEx(items->directory, kind, items->bytes,
                                      sizeof items->bytes)) {
      return GetLastError() == ERROR_NO_MORE_FILES ? 0 : -1;
    }
    items->next = (FILE_ID_BOTH_DIR_INFO *)items->bytes;
    items->started = 1;
  }
  FILE_ID_BOTH_DIR_INFO *current = items->next;
  if (current->FileNameLength >= MAX_PATH * sizeof *name) {
    return -1;
  }
  size_t length = current->FileNameLength / sizeof *name;
  memcpy(name, current->FileName, current->FileNameLength);
  name[length] = 0;
  *attributes = current->FileAttributes;
  items->size = (uint64_t)current->EndOfFile.QuadPart;
  items->modified = (double)(current->LastWriteTime.QuadPart / 10000 - 11644473600000);
  items->next = current->NextEntryOffset
                    ? (FILE_ID_BOTH_DIR_INFO *)((unsigned char *)current +
                                                current->NextEntryOffset)
                    : NULL;
  return 1;
}

/* A reader can outlive both remove() and close(). Unlink the name when
 * this handle closes so surviving readers do not pin the workspace directory. */
static int unlink_file(HANDLE file) {
  FILE_DISPOSITION_INFO_EX disposition = {
      .Flags = FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS};
  return SetFileInformationByHandle(file, FileDispositionInfoEx, &disposition,
                                    sizeof disposition) != 0;
}

static int clear_workspace(HANDLE directory, HANDLE lease) {
  DirectoryItems items = {.directory = directory};
  WCHAR name[MAX_PATH];
  DWORD attributes;
  int found, count = 0;
  while ((found = directory_next(&items, name, &attributes)) > 0) {
    if (!wcscmp(name, L".") || !wcscmp(name, L"..") ||
        !_wcsicmp(name, L".ziran-lease")) {
      continue;
    }
    if ((attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        ++count > 1024) {
      return 0;
    }
    char *utf8 = zx_windows_utf8(name);
    HANDLE file = utf8
                      ? zx_windows_open_child(directory, utf8, 0, DELETE, OPEN_EXISTING)
                      : INVALID_HANDLE_VALUE;
    free(utf8);
    if (file == INVALID_HANDLE_VALUE) {
      if (GetLastError() == ERROR_FILE_NOT_FOUND) {
        continue;
      }
      return 0;
    }
    int removed = unlink_file(file);
    CloseHandle(file);
    if (!removed) {
      return 0;
    }
  }
  if (found < 0) {
    return 0;
  }
  unlock_directory(lease);
  return zx_windows_remove_handle(lease);
}

static int remove_stale(HANDLE parent) {
  DirectoryItems items = {.directory = parent};
  WCHAR name[MAX_PATH];
  DWORD attributes;
  int found;
  while ((found = directory_next(&items, name, &attributes)) > 0) {
    if ((attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) !=
            FILE_ATTRIBUTE_DIRECTORY ||
        wcslen(name) != 21 || wcsncmp(name, L"work-", 5) ||
        wcsspn(name + 5, L"0123456789abcdef") != 16) {
      continue;
    }
    char *utf8 = zx_windows_utf8(name);
    HANDLE directory = utf8 ? zx_windows_open_child(
                                  parent, utf8, 1,
                                  GENERIC_READ | GENERIC_WRITE | DELETE, OPEN_EXISTING)
                            : INVALID_HANDLE_VALUE;
    free(utf8);
    if (directory == INVALID_HANDLE_VALUE) {
      return 0;
    }
    HANDLE lease = lock_directory(directory, 0);
    int ok = 1;
    if (lease != INVALID_HANDLE_VALUE) {
      ok = clear_workspace(directory, lease);
      CloseHandle(lease);
      ok = ok && zx_windows_remove_handle(directory);
    }
    CloseHandle(directory);
    if (!ok) {
      return 0;
    }
  }
  return found == 0;
}

static FilesWorkspace *open_folder(const char *namespace_name, int library, char *error,
                                   size_t error_size) {
  if (!files_namespace_valid(namespace_name)) {
    failure(error, error_size, "invalid workspace namespace");
    return NULL;
  }
  char *base = zx_windows_appdata();
  HANDLE parent = base ? zx_windows_open_directory(base) : INVALID_HANDLE_VALUE;
  free(base);
  const char *folders[] = {"ziran", library ? "libraries" : "files", namespace_name};
  for (size_t i = 0;
       i < sizeof folders / sizeof *folders && parent != INVALID_HANDLE_VALUE; i++) {
    HANDLE next = zx_windows_open_child(parent, folders[i], 1,
                                        GENERIC_READ | GENERIC_WRITE, OPEN_ALWAYS);
    CloseHandle(parent);
    parent = next;
  }
  if (library && parent != INVALID_HANDLE_VALUE) {
    FilesWorkspace *folder = calloc(1, sizeof *folder);
    if (!folder || !(folder->path = zx_windows_handle_path(parent))) {
      CloseHandle(parent);
      free(folder);
      failure(error, error_size, "cannot open file library");
      return NULL;
    }
    folder->directory = parent;
    folder->parent = folder->lease = INVALID_HANDLE_VALUE;
    return folder;
  }
  HANDLE namespace_lock =
      parent == INVALID_HANDLE_VALUE ? INVALID_HANDLE_VALUE : lock_directory(parent, 1);
  FilesWorkspace *workspace =
      namespace_lock != INVALID_HANDLE_VALUE && remove_stale(parent)
          ? calloc(1, sizeof *workspace)
          : NULL;
  if (workspace) {
    workspace->parent = parent;
    workspace->directory = workspace->lease = INVALID_HANDLE_VALUE;
    for (unsigned i = 0; i < 16; i++) {
      uint64_t id;
      if (BCryptGenRandom(NULL, (unsigned char *)&id, sizeof id,
                          BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        break;
      }
      char name[32];
      snprintf(name, sizeof name, "work-%016llx", (unsigned long long)id);
      workspace->directory = zx_windows_open_child(
          parent, name, 1, GENERIC_READ | GENERIC_WRITE | DELETE, CREATE_NEW);
      if (workspace->directory != INVALID_HANDLE_VALUE ||
          GetLastError() != ERROR_FILE_EXISTS) {
        break;
      }
    }
    if (workspace->directory != INVALID_HANDLE_VALUE) {
      workspace->lease = lock_directory(workspace->directory, 0);
      workspace->path = zx_windows_handle_path(workspace->directory);
    }
  }
  if (namespace_lock != INVALID_HANDLE_VALUE) {
    unlock_directory(namespace_lock);
    CloseHandle(namespace_lock);
  }
  if (!workspace || !workspace->path || workspace->lease == INVALID_HANDLE_VALUE) {
    if (workspace) {
      files_workspace_dispose(workspace);
    } else if (parent != INVALID_HANDLE_VALUE) {
      CloseHandle(parent);
    }
    failure(error, error_size, "cannot open private workspace directory");
    return NULL;
  }
  return workspace;
}

FilesWorkspace *files_workspace_open(const char *namespace_name, char *error,
                                     size_t error_size) {
  return open_folder(namespace_name, 0, error, error_size);
}

FilesWorkspace *files_library_open(const char *namespace_name, char *error,
                                   size_t error_size) {
  return open_folder(namespace_name, 1, error, error_size);
}

const char *files_workspace_root(const FilesWorkspace *workspace) {
  return workspace && workspace->directory != INVALID_HANDLE_VALUE ? workspace->path
                                                                   : NULL;
}

int files_workspace_remove(FilesWorkspace *workspace, const char *name, char *error,
                           size_t error_size) {
  if (!files_workspace_root(workspace) || !item_valid(name)) {
    return failure(error, error_size, "closed workspace or invalid basename");
  }
  HANDLE file =
      zx_windows_open_child(workspace->directory, name, 0, DELETE, OPEN_EXISTING);
  if (file == INVALID_HANDLE_VALUE) {
    return GetLastError() == ERROR_FILE_NOT_FOUND ||
           failure(error, error_size, "cannot remove workspace file");
  }
  int removed = unlink_file(file);
  CloseHandle(file);
  return removed || failure(error, error_size, "cannot remove workspace file");
}

int files_workspace_list(FilesWorkspace *workspace, FilesVisit *visit, void *context,
                         char *error, size_t error_size) {
  if (!files_workspace_root(workspace)) {
    return failure(error, error_size, "closed workspace");
  }
  DirectoryItems items = {.directory = workspace->directory};
  WCHAR name[MAX_PATH];
  DWORD attributes;
  int found;
  while ((found = directory_next(&items, name, &attributes)) > 0) {
    char *utf8 = attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)
                     ? NULL
                     : zx_windows_utf8(name);
    if (utf8 && item_valid(utf8)) {
      visit(context, utf8, items.size, items.modified);
    }
    free(utf8);
  }
  return found == 0 || failure(error, error_size, "cannot list workspace contents");
}

int files_workspace_close(FilesWorkspace *workspace, char *error, size_t error_size) {
  if (!workspace || workspace->directory == INVALID_HANDLE_VALUE) {
    return 1;
  }
  if (workspace->parent == INVALID_HANDLE_VALUE) {
    CloseHandle(workspace->directory);
    workspace->directory = INVALID_HANDLE_VALUE;
    return 1;
  }
  HANDLE lock = lock_directory(workspace->parent, 1);
  if (lock == INVALID_HANDLE_VALUE) {
    return failure(error, error_size, "cannot lock workspace namespace");
  }
  int ok = workspace->lease != INVALID_HANDLE_VALUE &&
           clear_workspace(workspace->directory, workspace->lease);
  if (ok) {
    CloseHandle(workspace->lease);
    workspace->lease = INVALID_HANDLE_VALUE;
    ok = zx_windows_remove_handle(workspace->directory);
    if (!ok) {
      workspace->lease = lock_directory(workspace->directory, 0);
    }
  }
  unlock_directory(lock);
  CloseHandle(lock);
  if (ok) {
    CloseHandle(workspace->directory);
    workspace->directory = INVALID_HANDLE_VALUE;
  }
  return ok || failure(error, error_size, "cannot clear workspace directory");
}

void files_workspace_dispose(FilesWorkspace *workspace) {
  if (!workspace) {
    return;
  }
  files_workspace_close(workspace, NULL, 0);
  if (workspace->lease != INVALID_HANDLE_VALUE) {
    CloseHandle(workspace->lease);
  }
  if (workspace->directory != INVALID_HANDLE_VALUE) {
    CloseHandle(workspace->directory);
  }
  if (workspace->parent != INVALID_HANDLE_VALUE) {
    CloseHandle(workspace->parent);
  }
  free(workspace->path);
  free(workspace);
}

FilesWriter *files_workspace_create_writer(FilesWorkspace *workspace, const char *name,
                                           size_t limit, char *error,
                                           size_t error_size) {
  HANDLE copy;
  if (!files_workspace_root(workspace) || !item_valid(name) ||
      !DuplicateHandle(GetCurrentProcess(), workspace->directory, GetCurrentProcess(),
                       &copy, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
    failure(error, error_size, "closed workspace or invalid writer request");
    return NULL;
  }
  int directory = _open_osfhandle((intptr_t)copy, O_RDONLY | O_BINARY);
  if (directory < 0) {
    CloseHandle(copy);
    failure(error, error_size, "cannot duplicate workspace directory");
    return NULL;
  }
  FilesWriter *writer = files_writer_open_at(directory, name, limit, error, error_size);
  _close(directory);
  return writer;
}

static int information(HANDLE file, uint64_t *size, FILETIME *modified) {
  BY_HANDLE_FILE_INFORMATION info;
  if (!GetFileInformationByHandle(file, &info)) {
    return 0;
  }
  *size = (uint64_t)info.nFileSizeHigh << 32 | info.nFileSizeLow;
  *modified = info.ftLastWriteTime;
  return 1;
}

FilesReader *files_workspace_open_reader(FilesWorkspace *workspace, const char *name,
                                         size_t limit, char *error, size_t error_size) {
  if (!files_workspace_root(workspace) || !item_valid(name) || !limit ||
      limit > FILES_READER_LIMIT) {
    failure(error, error_size, "closed workspace or invalid reader request");
    return NULL;
  }
  FilesReader candidate = {.file = zx_windows_open_child(workspace->directory, name, 0,
                                                         GENERIC_READ, OPEN_EXISTING)};
  if (candidate.file == INVALID_HANDLE_VALUE ||
      !information(candidate.file, &candidate.size, &candidate.modified) ||
      candidate.size > limit) {
    files_reader_close(&candidate);
    failure(error, error_size, "reader requires a regular file within its limit");
    return NULL;
  }
  FilesReader *reader = malloc(sizeof *reader);
  if (!reader) {
    files_reader_close(&candidate);
    failure(error, error_size, "out of memory");
    return NULL;
  }
  *reader = candidate;
  return reader;
}

void files_reader_close(FilesReader *reader) {
  if (reader && reader->file != INVALID_HANDLE_VALUE) {
    CloseHandle(reader->file);
    reader->file = INVALID_HANDLE_VALUE;
  }
}

static int unchanged(FilesReader *reader, char *error, size_t error_size) {
  if (!reader || reader->file == INVALID_HANDLE_VALUE) {
    return failure(error, error_size, "reader is closed");
  }
  uint64_t size;
  FILETIME modified;
  if (!information(reader->file, &size, &modified) || size != reader->size ||
      CompareFileTime(&modified, &reader->modified)) {
    files_reader_close(reader);
    return failure(error, error_size, "reader file changed");
  }
  return 1;
}

FilesReader *files_reader_from_descriptor(int descriptor) {
  FilesReader borrowed = {.file = (HANDLE)_get_osfhandle(descriptor)};
  if (borrowed.file == INVALID_HANDLE_VALUE ||
      !information(borrowed.file, &borrowed.size, &borrowed.modified) ||
      borrowed.size > FILES_READER_LIMIT) {
    return NULL;
  }
  return files_reader_clone(&borrowed, NULL, 0);
}

FilesReader *files_reader_clone(FilesReader *reader, char *error, size_t error_size) {
  if (!unchanged(reader, error, error_size)) {
    return NULL;
  }
  HANDLE file = ReOpenFile(reader->file, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0);
  FilesReader *copy = file == INVALID_HANDLE_VALUE ? NULL : malloc(sizeof *copy);
  if (!copy) {
    if (file != INVALID_HANDLE_VALUE) {
      CloseHandle(file);
    }
    failure(error, error_size, "cannot duplicate reader file");
    return NULL;
  }
  *copy = *reader;
  copy->file = file;
  return copy;
}

int files_reader_size(FilesReader *reader, size_t *size, char *error,
                      size_t error_size) {
  if (!size) {
    return failure(error, error_size, "invalid reader size output");
  }
  *size = 0;
  if (!unchanged(reader, error, error_size)) {
    return 0;
  }
  *size = (size_t)reader->size;
  return 1;
}

int files_reader_read(FilesReader *reader, size_t offset, unsigned char *bytes,
                      size_t capacity, size_t *length, char *error, size_t error_size) {
  if (length) {
    *length = 0;
  }
  if (!bytes || !length || !capacity || capacity > FILES_READER_CHUNK) {
    return failure(error, error_size, "invalid reader buffer");
  }
  size_t size;
  if (!files_reader_size(reader, &size, error, error_size)) {
    return 0;
  }
  if (offset > size) {
    return failure(error, error_size, "reader offset is past end of file");
  }
  DWORD wanted = (DWORD)(size - offset < capacity ? size - offset : capacity);
  DWORD copied = 0;
  LARGE_INTEGER position = {.QuadPart = (LONGLONG)offset};
  if (!SetFilePointerEx(reader->file, position, NULL, FILE_BEGIN) ||
      (wanted &&
       (!ReadFile(reader->file, bytes, wanted, &copied, NULL) || copied != wanted))) {
    files_reader_close(reader);
    return failure(error, error_size, "cannot read complete file chunk");
  }
  if (!unchanged(reader, error, error_size)) {
    return 0;
  }
  *length = wanted;
  return 1;
}

void files_reader_dispose(FilesReader *reader) {
  files_reader_close(reader);
  free(reader);
}
