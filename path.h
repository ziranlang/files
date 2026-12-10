#ifndef ZIRAN_FILES_PATH_H
#define ZIRAN_FILES_PATH_H

#include <stddef.h>
#include <string.h>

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
