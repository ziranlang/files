#include "workspace.h"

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

static int failure(char *error, size_t size, const char *message) {
  if (size) {
    snprintf(error, size, "%s", message);
  }
  return 0;
}

static int basename_valid(const char *name) {
  if (!name) {
    return 0;
  }
  size_t length = strlen(name);
  if (!length || length > 255 || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
    return 0;
  }
  for (size_t index = 0; index < length; index++) {
    unsigned char value = (unsigned char)name[index];
    if (value < 32 || value == 127 || value == '/' || value == '\\') {
      return 0;
    }
  }
  return 1;
}

static int namespace_valid(const char *name) {
  if (!name) {
    return 0;
  }
  size_t length = strlen(name);
  if (!length || length > 64 || name[0] < 'a' || name[0] > 'z') {
    return 0;
  }
  for (size_t index = 1; index < length; index++) {
    char value = name[index];
    if (!((value >= 'a' && value <= 'z') || (value >= '0' && value <= '9') ||
          value == '-')) {
      return 0;
    }
  }
  return 1;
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
    if (!basename_valid(start)) {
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
    if (++count > WORKSPACE_FILE_LIMIT || !basename_valid(entry->d_name) ||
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

FilesWorkspace *files_workspace_open(const char *namespace_name, char *error,
                                     size_t error_size) {
  if (!namespace_valid(namespace_name)) {
    failure(error, error_size, "invalid workspace namespace");
    return NULL;
  }
  const char *relative = "ziran/files";
#if defined(__EMSCRIPTEN__)
  const char *base = "/";
#elif defined(__ANDROID__)
  const char *base = getenv("XDG_DATA_HOME");
#else
  const char *base = getenv("XDG_CACHE_HOME");
  const char *home = getenv("HOME");
  if (!base && home) {
    base = home;
    relative = ".cache/ziran/files";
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
  if (parent < 0 || lease(parent, LOCK_EX) != 0) {
    if (parent >= 0) {
      close(parent);
    }
    failure(error, error_size, "cannot open private workspace directory");
    return NULL;
  }
  if (!remove_stale(parent, error, error_size)) {
    close(parent);
    return NULL;
  }
  FilesWorkspace *workspace = calloc(1, sizeof *workspace);
  if (!workspace) {
    close(parent);
    failure(error, error_size, "out of memory");
    return NULL;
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

const char *files_workspace_root(const FilesWorkspace *workspace) {
  return workspace && workspace->directory >= 0 ? workspace->path : NULL;
}

int files_workspace_remove(FilesWorkspace *workspace, const char *name, char *error,
                           size_t error_size) {
  if (!workspace || workspace->directory < 0 || !basename_valid(name)) {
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
  return unlinkat(workspace->directory, name, 0) == 0 ||
         failure(error, error_size, "cannot remove workspace file");
}

int files_workspace_close(FilesWorkspace *workspace, char *error, size_t error_size) {
  if (!workspace || workspace->directory < 0) {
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
