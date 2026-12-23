#include "workspace.h"
#include "path.h"

#ifdef __EMSCRIPTEN__
#include "library-web.h"
#endif

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#define WORKSPACE_PATH_LIMIT 4096
#define WORKSPACE_FILE_LIMIT 1024

struct FilesWorkspace {
  int directory;
  int parent;
  char path[WORKSPACE_PATH_LIMIT];
  char leaf[12];
};

struct FilesReader {
  int file;
  struct stat original;
};

static int failure(char *error, size_t size, const char *message) {
  if (size) {
    snprintf(error, size, "%s", message);
  }
  return 0;
}

static int lease(int descriptor, int operation) {
#ifdef __EMSCRIPTEN__
  /* Each browser instance has its own ephemeral filesystem. There are no
     cross-process leases to acquire in this provider. */
  (void)descriptor;
  (void)operation;
  return 0;
#else
  return flock(descriptor, operation);
#endif
}

static int open_base(char *base) {
  int directory = open(base, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (directory >= 0 || errno != ENOENT) {
    return directory;
  }
  for (char *separator = strchr(base + 1, '/'); separator;
       separator = strchr(separator + 1, '/')) {
    *separator = 0;
    int made = mkdir(base, 0700) == 0 || errno == EEXIST;
    *separator = '/';
    if (!made) {
      return -1;
    }
  }
  if (mkdir(base, 0700) != 0 && errno != EEXIST) {
    return -1;
  }
  return open(base, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
}

static int open_root(char *base, char *path) {
  if (base[0] != '/') {
    errno = EINVAL;
    return -1;
  }
  int directory = open_base(base);
  char *start = path;
  while (directory >= 0 && *start) {
    char *end = strchr(start, '/');
    if (end) {
      *end = 0;
    }
    if (!files_basename_valid(start)) {
      close(directory);
      directory = -1;
      errno = EINVAL;
    } else if (mkdirat(directory, start, 0700) != 0 && errno != EEXIST) {
      close(directory);
      directory = -1;
    } else {
      int next =
          openat(directory, start, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
      close(directory);
      directory = next;
    }
    if (end) {
      *end = '/';
      start = end + 1;
    } else {
      break;
    }
  }
  if (directory >= 0) {
    struct stat information;
    if (fstat(directory, &information) != 0 || information.st_uid != geteuid() ||
        (information.st_mode & 0077) != 0) {
      close(directory);
      errno = EACCES;
      return -1;
    }
  }
  return directory;
}

static int remove_contents(int directory, char *error, size_t error_size) {
  int reader = openat(directory, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  DIR *entries = reader < 0 ? NULL : fdopendir(reader);
  if (!entries) {
    if (reader >= 0) {
      close(reader);
    }
    return failure(error, error_size, "cannot inspect workspace contents");
  }
  size_t count = 0;
  int complete = 1;
  struct dirent *entry;
  errno = 0;
  while ((entry = readdir(entries)) != NULL) {
    if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
      continue;
    }
    struct stat information;
    if (++count > WORKSPACE_FILE_LIMIT || !files_basename_valid(entry->d_name) ||
        fstatat(directory, entry->d_name, &information, AT_SYMLINK_NOFOLLOW) != 0 ||
        !S_ISREG(information.st_mode)) {
      complete = failure(error, error_size,
                         "workspace contains a link, directory or too many files");
      break;
    }
  }
  if (complete && errno != 0) {
    complete = failure(error, error_size, "cannot list workspace contents");
  }
  if (complete) {
    rewinddir(entries);
    errno = 0;
    while ((entry = readdir(entries)) != NULL) {
      if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0 &&
          unlinkat(directory, entry->d_name, 0) != 0) {
        complete = failure(error, error_size, "cannot remove workspace file");
        break;
      }
    }
    if (complete && errno != 0) {
      complete = failure(error, error_size, "cannot finish workspace cleanup");
    }
  }
  closedir(entries);
  return complete;
}

#ifdef __EMSCRIPTEN__
static int remove_stale(int parent, char *error, size_t error_size) {
  /* Browser workspaces disappear with their owning filesystem on refresh.
     Another workspace in this instance may still be active. */
  (void)parent;
  (void)error;
  (void)error_size;
  return 1;
}
#else
static int workspace_leaf(const char *name) {
  if (strlen(name) != 11 || memcmp(name, "work-", 5) != 0) {
    return 0;
  }
  for (size_t index = 5; index < 11; index++) {
    char value = name[index];
    if (!((value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z') ||
          (value >= '0' && value <= '9'))) {
      return 0;
    }
  }
  return 1;
}

static int remove_stale(int parent, char *error, size_t error_size) {
  int reader = openat(parent, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  DIR *entries = reader < 0 ? NULL : fdopendir(reader);
  if (!entries) {
    if (reader >= 0) {
      close(reader);
    }
    return failure(error, error_size, "cannot inspect previous workspaces");
  }
  int complete = 1;
  size_t count = 0;
  struct dirent *entry;
  errno = 0;
  while ((entry = readdir(entries)) != NULL) {
    if (!workspace_leaf(entry->d_name)) {
      continue;
    }
    int directory =
        openat(parent, entry->d_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (++count > WORKSPACE_FILE_LIMIT || directory < 0) {
      if (directory >= 0) {
        close(directory);
      }
      complete = failure(error, error_size, "invalid previous workspace");
      break;
    }
    if (lease(directory, LOCK_EX | LOCK_NB) != 0) {
      int busy = errno == EWOULDBLOCK || errno == EAGAIN;
      close(directory);
      if (busy) {
        errno = 0;
        continue;
      }
      complete = failure(error, error_size, "cannot inspect workspace lease");
      break;
    }
    complete = remove_contents(directory, error, error_size);
    if (complete && unlinkat(parent, entry->d_name, AT_REMOVEDIR) != 0) {
      complete = failure(error, error_size, "cannot remove previous workspace");
    }
    close(directory);
    if (!complete) {
      break;
    }
    errno = 0;
  }
  if (complete && errno != 0) {
    complete = failure(error, error_size, "cannot list previous workspaces");
  }
  closedir(entries);
  return complete;
}
#endif

static FilesWorkspace *open_folder(const char *namespace_name, int library, char *error,
                                   size_t error_size) {
  if (!files_namespace_valid(namespace_name)) {
    failure(error, error_size, "invalid workspace namespace");
    return NULL;
  }
  const char *relative = library ? "ziran/libraries" : "ziran/files";
#if defined(__EMSCRIPTEN__)
  const char *base = "/";
#elif defined(__ANDROID__)
  const char *base = getenv("XDG_DATA_HOME");
#else
  const char *base = getenv(library ? "XDG_DATA_HOME" : "XDG_CACHE_HOME");
  const char *home = getenv("HOME");
  if (!base && home) {
    base = home;
    relative = library ? ".local/share/ziran/libraries" : ".cache/ziran/files";
  }
#endif
  char base_path[WORKSPACE_PATH_LIMIT];
  char walk[WORKSPACE_PATH_LIMIT];
  char root[WORKSPACE_PATH_LIMIT];
  int length = -1;
  if (base && base[0] == '/') {
    size_t base_length = strlen(base);
    while (base_length > 1 && base[base_length - 1] == '/') {
      base_length--;
    }
    int prefix = base_length == 1 ? 0 : (int)base_length;
    int copied = snprintf(base_path, sizeof base_path, "%.*s", (int)base_length, base);
    int walked = snprintf(walk, sizeof walk, "%s/%s", relative, namespace_name);
    length = snprintf(root, sizeof root, "%.*s/%s", prefix, base, walk);
    if (copied < 0 || (size_t)copied >= sizeof base_path || walked < 0 ||
        (size_t)walked >= sizeof walk) {
      length = -1;
    }
  }
  if (length < 0 || (size_t)length + 13 > sizeof root) {
    failure(error, error_size, "no valid host workspace directory");
    return NULL;
  }
  int parent = open_root(base_path, walk);
  if (parent < 0 || (!library && lease(parent, LOCK_EX) != 0)) {
    if (parent >= 0) {
      close(parent);
    }
    failure(error, error_size, "cannot open private workspace directory");
    return NULL;
  }
  if (!library && !remove_stale(parent, error, error_size)) {
    close(parent);
    return NULL;
  }
  FilesWorkspace *workspace = calloc(1, sizeof *workspace);
  if (!workspace) {
    close(parent);
    failure(error, error_size, "out of memory");
    return NULL;
  }
  if (library) {
    workspace->directory = parent;
    workspace->parent = -1;
    memcpy(workspace->path, root, (size_t)length + 1);
    return workspace;
  }
  workspace->directory = -1;
  workspace->parent = parent;
  int written =
      snprintf(workspace->path, sizeof workspace->path, "%s/work-XXXXXX", root);
  if (written != length + 12 || !mkdtemp(workspace->path)) {
    files_workspace_dispose(workspace);
    failure(error, error_size, "cannot create private workspace");
    return NULL;
  }
  memcpy(workspace->leaf, workspace->path + length + 1, sizeof workspace->leaf);
  workspace->directory =
      openat(parent, workspace->leaf, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
  if (workspace->directory < 0 || lease(workspace->directory, LOCK_EX) != 0) {
    unlinkat(parent, workspace->leaf, AT_REMOVEDIR);
    files_workspace_dispose(workspace);
    failure(error, error_size, "cannot hold private workspace lease");
    return NULL;
  }
  lease(parent, LOCK_UN);
  return workspace;
}

FilesWorkspace *files_workspace_open(const char *namespace_name, char *error,
                                     size_t error_size) {
  return open_folder(namespace_name, 0, error, error_size);
}

#ifdef __EMSCRIPTEN__
/* A mounted namespace keeps its loaded files for this whole runtime; a
 * later load would discard changes that are not committed yet. */
static char **library_mounts;
static size_t library_mount_count;

static int library_mounted(const char *name) {
  for (size_t index = 0; index < library_mount_count; index++) {
    if (strcmp(library_mounts[index], name) == 0) {
      return 1;
    }
  }
  return 0;
}

static int remember_library(const char *name) {
  char *copy = strdup(name);
  char **grown =
      realloc(library_mounts, (library_mount_count + 1) * sizeof *library_mounts);
  if (!copy || !grown) {
    free(copy);
    return 0;
  }
  library_mounts = grown;
  library_mounts[library_mount_count++] = copy;
  return 1;
}

static void forget_library(const char *name) {
  for (size_t index = 0; index < library_mount_count; index++) {
    if (strcmp(library_mounts[index], name) == 0) {
      free(library_mounts[index]);
      library_mounts[index] = library_mounts[--library_mount_count];
      return;
    }
  }
}
#endif

FilesWorkspace *files_library_open(const char *namespace_name, char *error,
                                   size_t error_size) {
#ifndef __EMSCRIPTEN__
  return open_folder(namespace_name, 1, error, error_size);
#else
  if (!files_namespace_valid(namespace_name)) {
    failure(error, error_size, "invalid workspace namespace");
    return NULL;
  }
  if (!library_mounted(namespace_name)) {
    char path[20 + FILES_NAMESPACE_LIMIT];
    int length = snprintf(path, sizeof path, "/ziran/libraries/%s", namespace_name);
    if (length < 0 || (size_t)length >= sizeof path) {
      failure(error, error_size, "no valid host library directory");
      return NULL;
    }
    /* Remember first: a failed mount never leaks a half-registered entry. */
    if (!remember_library(namespace_name)) {
      failure(error, error_size, "out of memory");
      return NULL;
    }
    if (!files_web_library_mount(path)) {
      forget_library(namespace_name);
      failure(error, error_size, "cannot keep files in browser storage");
      return NULL;
    }
  }
  return open_folder(namespace_name, 1, error, error_size);
#endif
}

const char *files_workspace_root(const FilesWorkspace *workspace) {
  return workspace && workspace->directory >= 0 ? workspace->path : NULL;
}

int files_workspace_remove(FilesWorkspace *workspace, const char *name, char *error,
                           size_t error_size) {
  if (!workspace || workspace->directory < 0 || !files_basename_valid(name)) {
    return failure(error, error_size, "closed workspace or invalid basename");
  }
  struct stat information;
  if (fstatat(workspace->directory, name, &information, AT_SYMLINK_NOFOLLOW) != 0) {
    return errno == ENOENT ||
           failure(error, error_size, "cannot inspect workspace file");
  }
  if (!S_ISREG(information.st_mode)) {
    return failure(error, error_size, "workspace file must be regular");
  }
  if (unlinkat(workspace->directory, name, 0) != 0) {
    return failure(error, error_size, "cannot remove workspace file");
  }
#ifdef __EMSCRIPTEN__
  /* A library lives on a mounted browser filesystem; the removal must reach
   * the stored copy before the caller may rely on it. */
  if (workspace->parent < 0 && !files_web_library_commit()) {
    return failure(error, error_size, "cannot commit the removal in browser storage");
  }
#endif
  return 1;
}

int files_workspace_list(FilesWorkspace *workspace, FilesVisit *visit, void *context,
                         char *error, size_t error_size) {
  if (!workspace || workspace->directory < 0) {
    return failure(error, error_size, "closed workspace");
  }
  int reader = openat(workspace->directory, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  DIR *entries = reader < 0 ? NULL : fdopendir(reader);
  if (!entries) {
    if (reader >= 0) {
      close(reader);
    }
    return failure(error, error_size, "cannot inspect workspace contents");
  }
  struct dirent *entry;
  while ((errno = 0, entry = readdir(entries)) != NULL) {
    struct stat information;
    if (files_basename_valid(entry->d_name) &&
        fstatat(workspace->directory, entry->d_name, &information,
                AT_SYMLINK_NOFOLLOW) == 0 &&
        S_ISREG(information.st_mode)) {
      visit(context, entry->d_name, (uint64_t)information.st_size,
            (double)information.st_mtim.tv_sec * 1000 +
                (double)(information.st_mtim.tv_nsec / 1000000));
    }
  }
  int complete = errno == 0;
  closedir(entries);
  return complete || failure(error, error_size, "cannot list workspace contents");
}

int files_workspace_close(FilesWorkspace *workspace, char *error, size_t error_size) {
  if (!workspace || workspace->directory < 0) {
    return 1;
  }
  if (workspace->parent < 0) {
    close(workspace->directory);
    workspace->directory = -1;
    return 1;
  }
  if (!remove_contents(workspace->directory, error, error_size) ||
      unlinkat(workspace->parent, workspace->leaf, AT_REMOVEDIR) != 0) {
    return failure(error, error_size, "cannot completely remove workspace");
  }
  close(workspace->directory);
  close(workspace->parent);
  workspace->directory = -1;
  workspace->parent = -1;
  return 1;
}

void files_workspace_dispose(FilesWorkspace *workspace) {
  if (!workspace) {
    return;
  }
  char error[192];
  files_workspace_close(workspace, error, sizeof error);
  if (workspace->directory >= 0) {
    close(workspace->directory);
  }
  if (workspace->parent >= 0) {
    close(workspace->parent);
  }
  free(workspace);
}

FilesWriter *files_workspace_create_writer(FilesWorkspace *workspace, const char *name,
                                           size_t limit, char *error,
                                           size_t error_size) {
  FilesWriter *writer = files_writer_open_at(workspace ? workspace->directory : -1,
                                             name, limit, error, error_size);
#ifdef __EMSCRIPTEN__
  /* A library write reaches browser storage before finish succeeds. */
  if (writer && workspace->parent < 0) {
    files_writer_library(writer);
  }
#endif
  return writer;
}

FilesReader *files_workspace_open_reader(FilesWorkspace *workspace, const char *name,
                                         size_t limit, char *error, size_t error_size) {
  if (!workspace || workspace->directory < 0 || !files_basename_valid(name) || !limit ||
      limit > FILES_READER_LIMIT) {
    failure(error, error_size, "closed workspace or invalid reader request");
    return NULL;
  }
  /* O_NONBLOCK keeps a hostile FIFO from blocking before fstat rejects it. */
  int file = openat(workspace->directory, name,
                    O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  struct stat information;
  if (file < 0 || fstat(file, &information) != 0 || !S_ISREG(information.st_mode) ||
      information.st_size < 0 || (unsigned long long)information.st_size > limit) {
    if (file >= 0) {
      close(file);
    }
    failure(error, error_size, "reader requires a regular file within its limit");
    return NULL;
  }
  FilesReader *reader = malloc(sizeof *reader);
  if (!reader) {
    close(file);
    failure(error, error_size, "out of memory");
    return NULL;
  }
  reader->file = file;
  reader->original = information;
  return reader;
}

void files_reader_close(FilesReader *reader) {
  if (reader && reader->file >= 0) {
    close(reader->file);
    reader->file = -1;
  }
}

static int reader_unchanged(FilesReader *reader, char *error, size_t error_size) {
  if (!reader || reader->file < 0) {
    return failure(error, error_size, "reader is closed");
  }
  struct stat current;
  if (fstat(reader->file, &current) != 0 ||
      current.st_size != reader->original.st_size ||
      current.st_mtim.tv_sec != reader->original.st_mtim.tv_sec ||
      current.st_mtim.tv_nsec != reader->original.st_mtim.tv_nsec) {
    files_reader_close(reader);
    return failure(error, error_size, "reader file changed");
  }
  return 1;
}

#ifndef __ANDROID__
static
#endif
    int
    files_reader_duplicate_descriptor(FilesReader *reader, char *error,
                                      size_t error_size) {
  if (!reader_unchanged(reader, error, error_size)) {
    return -1;
  }
#ifdef __EMSCRIPTEN__
  int descriptor = dup(reader->file);
#else
  int descriptor = fcntl(reader->file, F_DUPFD_CLOEXEC, 0);
#endif
  if (descriptor < 0) {
    failure(error, error_size, "cannot duplicate reader descriptor");
  }
  return descriptor;
}

FilesReader *files_reader_from_descriptor(int descriptor) {
  FilesReader borrowed = {.file = descriptor};
  if (descriptor < 0 || fstat(descriptor, &borrowed.original) != 0 ||
      !S_ISREG(borrowed.original.st_mode) || borrowed.original.st_size < 0 ||
      (unsigned long long)borrowed.original.st_size > FILES_READER_LIMIT) {
    return NULL;
  }
  int file = files_reader_duplicate_descriptor(&borrowed, NULL, 0);
  if (file < 0) {
    return NULL;
  }
  FilesReader *reader = malloc(sizeof *reader);
  if (!reader) {
    close(file);
    return NULL;
  }
  *reader = borrowed;
  reader->file = file;
  return reader;
}

FilesReader *files_reader_clone(FilesReader *reader, char *error, size_t error_size) {
  int descriptor = files_reader_duplicate_descriptor(reader, error, error_size);
  if (descriptor < 0) {
    return NULL;
  }
  FilesReader *copy = malloc(sizeof *copy);
  if (!copy) {
    close(descriptor);
    failure(error, error_size, "out of memory");
    return NULL;
  }
  *copy = (FilesReader){descriptor, reader->original};
  return copy;
}

int files_reader_size(FilesReader *reader, size_t *size, char *error,
                      size_t error_size) {
  if (!size) {
    return failure(error, error_size, "invalid reader size output");
  }
  *size = 0;
  if (!reader_unchanged(reader, error, error_size)) {
    return 0;
  }
  *size = (size_t)reader->original.st_size;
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
  size_t wanted = size - offset < capacity ? size - offset : capacity;
  size_t copied = 0;
  while (copied < wanted) {
    ssize_t count =
        pread(reader->file, bytes + copied, wanted - copied, (off_t)(offset + copied));
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count <= 0) {
      files_reader_close(reader);
      return failure(error, error_size, "cannot read complete file chunk");
    }
    copied += (size_t)count;
  }
  if (!reader_unchanged(reader, error, error_size)) {
    return 0;
  }
  *length = wanted;
  return 1;
}

void files_reader_dispose(FilesReader *reader) {
  files_reader_close(reader);
  free(reader);
}
