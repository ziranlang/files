#ifndef ZIRAN_FILES_REQUEST_H
#define ZIRAN_FILES_REQUEST_H

#include "protocol.h"

#include <math.h>
#include <string.h>

#define FILES_TEXT_LIMIT 1048576
#define FILES_BINARY_LIMIT 67108864
#define FILES_STREAM_LIMIT 134217728
#define FILES_PATH_LIMIT 4096
#define FILES_MESSAGE_LIMIT 6300000
#define FILES_ID_LIMIT 2147483647

static inline ZxValue files_field(ZxRuntime *r, ZxValue object, const char *name) {
  return object.type == ZX_OBJECT ? zx_get(r, object, zx_utf8(r, name)) : zx_void();
}

static inline int files_integer(ZxValue value, long min, long max) {
  return value.type == ZX_NUMBER && value.number >= min && value.number <= max &&
         floor(value.number) == value.number;
}

static inline int files_word(ZxValue value, const char *word) {
  size_t length = strlen(word);
  if (value.type != ZX_STRING || value.heap->length != length) {
    return 0;
  }
  for (size_t i = 0; i < length; i++) {
    if (value.heap->text[i] != (unsigned char)word[i]) {
      return 0;
    }
  }
  return 1;
}

static inline int files_text(ZxValue value, size_t limit, int allow_nul) {
  if (value.type != ZX_STRING || value.heap->length > limit) {
    return 0;
  }
  size_t bytes = 0;
  for (size_t i = 0; i < value.heap->length; i++) {
    unsigned c = value.heap->text[i];
    if (!c && !allow_nul) {
      return 0;
    }
    if (c < 0x80) {
      bytes++;
    } else if (c < 0x800) {
      bytes += 2;
    } else if (c >= 0xd800 && c <= 0xdbff) {
      if (++i >= value.heap->length || value.heap->text[i] < 0xdc00 ||
          value.heap->text[i] > 0xdfff) {
        return 0;
      }
      bytes += 4;
    } else if (c >= 0xdc00 && c <= 0xdfff) {
      return 0;
    } else {
      bytes += 3;
    }
  }
  return bytes <= limit;
}

static inline int files_label(ZxValue value) {
  return files_text(value, 256, 0) && value.heap->length > 0;
}

static inline int files_mime(ZxValue value) {
  if (value.type != ZX_STRING || value.heap->length > 127) {
    return 0;
  }
  int slash = 0;
  for (size_t i = 0; i < value.heap->length; i++) {
    unsigned c = value.heap->text[i];
    if (c == '/') {
      if (slash || i == 0 || i + 1 == value.heap->length) {
        return 0;
      }
      slash = 1;
    } else if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
                 (c >= 'a' && c <= 'z') ||
                 (c > 0 && c < 128 && strchr("!#$&^_.+-*", c)))) {
      return 0;
    }
  }
  return slash;
}

static inline int files_picker(ZxValue title, ZxValue confirm, ZxValue cancel,
                               ZxValue types) {
  if (!files_label(title) || !files_label(confirm) || !files_label(cancel) ||
      types.type != ZX_ARRAY || !types.heap->length || types.heap->length > 8) {
    return 0;
  }
  for (size_t i = 0; i < types.heap->length; i++) {
    if (!files_mime(types.heap->items[i])) {
      return 0;
    }
  }
  return 1;
}

static inline int files_basename(ZxValue value) {
  if (!files_text(value, 255, 0) || !value.heap->length || files_word(value, ".") ||
      files_word(value, "..")) {
    return 0;
  }
  for (size_t i = 0; i < value.heap->length; i++) {
    unsigned c = value.heap->text[i];
    if (c < 32 || c == 127 || c == '/' || c == '\\') {
      return 0;
    }
  }
  return 1;
}

static inline int files_root(ZxValue value) {
  if (!files_text(value, FILES_PATH_LIMIT, 0) || value.heap->length < 2) {
    return 0;
  }
  const uint16_t *path = value.heap->text;
  size_t start = 1;
#ifdef _WIN32
  unsigned drive = path[0] | 32;
  if (value.heap->length >= 3 && drive >= 'a' && drive <= 'z' && path[1] == ':' &&
      path[2] == '/') {
    start = 3;
  } else if (path[0] == '/' && path[1] == '/') {
    start = 2;
  } else {
    return 0;
  }
  if (start == 3 && value.heap->length == 3) {
    return 1;
  }
#else
  if (path[0] != '/') {
    return 0;
  }
#endif
  for (size_t i = start; i <= value.heap->length; i++) {
#ifdef _WIN32
    if (i < value.heap->length && (path[i] == ':' || path[i] == '\\')) {
      return 0;
    }
#endif
    if (i == value.heap->length || path[i] == '/') {
      size_t length = i - start;
      if (!length || (length == 1 && value.heap->text[start] == '.') ||
          (length == 2 && value.heap->text[start] == '.' &&
           value.heap->text[start + 1] == '.')) {
        return 0;
      }
      start = i + 1;
    }
  }
  return 1;
}

#endif
