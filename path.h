#ifndef ZIRAN_FILES_PATH_H
#define ZIRAN_FILES_PATH_H

#include <stddef.h>
#include <string.h>

#define FILES_NAMESPACE_LIMIT 64

static inline int files_namespace_unit(unsigned c, size_t index) {
  return (c >= 'a' && c <= 'z') || (index && ((c >= '0' && c <= '9') || c == '-'));
}

static inline int files_namespace_valid(const char *name) {
  if (!name || !*name) {
    return 0;
  }
  for (size_t index = 0; name[index]; index++) {
    if (index >= FILES_NAMESPACE_LIMIT ||
        !files_namespace_unit((unsigned char)name[index], index)) {
      return 0;
    }
  }
  return 1;
}

static inline int files_basename_valid(const char *name) {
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

#endif
