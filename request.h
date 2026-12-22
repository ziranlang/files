#ifndef ZIRAN_FILES_REQUEST_H
#define ZIRAN_FILES_REQUEST_H

#include <math.h>
#include <stddef.h>
#include <string.h>

#define FILES_TEXT_LIMIT 1048576
#define FILES_BINARY_LIMIT 67108864
#define FILES_STREAM_LIMIT 134217728
#define FILES_PATH_LIMIT 4096
#define FILES_MESSAGE_LIMIT 6300000
#define FILES_ID_LIMIT 2147483647
#define FILES_PHOTO_COUNT 20
#define FILES_PHOTO_EDGE 4096

/* The same field rules run in the ZX client and at the host boundary. Only
 * the representation of strings, arrays and numbers differs. */
#ifdef FILES_PORTABLE
#include <ziran_value.h>
typedef zx_value FilesValue;

static inline int files_word(FilesValue value, const char *word) {
  return zxv_equal(value, zxv_string(word));
}

static inline int files_integer(FilesValue value, int min, int max) {
  if (!zxv_is_number(value)) {
    return 0;
  }
  double number = zxv_as_number(value);
  return number >= min && number <= max && floor(number) == number;
}

static inline int files_string(FilesValue value) {
  return zxv_is_string(value);
}

static inline size_t files_length(FilesValue value) {
  return (size_t)zxv_length(value);
}

/* ZX indices and UTF-16 units are already numbers. Keep the bounded scan
 * in those registers instead of converting every character through C memory. */
typedef double FilesIndex;
#define files_unit(value, index) zxv_char_code((value), (index))

static inline int files_array(FilesValue value) {
  return zxv_is_array(value);
}

static inline FilesValue files_item(FilesValue array, size_t index) {
  return zxv_get(array, zxv_number(index));
}
#else
#include "protocol.h"
typedef ZxValue FilesValue;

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

static inline int files_string(FilesValue value) {
  return value.type == ZX_STRING;
}

static inline size_t files_length(FilesValue value) {
  return value.heap->length;
}

typedef size_t FilesIndex;

static inline unsigned files_unit(FilesValue value, size_t index) {
  return value.heap->text[index];
}

static inline int files_array(FilesValue value) {
  return value.type == ZX_ARRAY;
}

static inline FilesValue files_item(FilesValue array, size_t index) {
  return array.heap->items[index];
}
#endif

static inline int files_text(FilesValue value, size_t limit, int allow_nul) {
  if (!files_string(value) || files_length(value) > limit) {
    return 0;
  }
  /* Count one byte per UTF-16 unit up front. Non-ASCII scalars need one
   * or two more, including two extra bytes for each valid surrogate pair. */
  FilesIndex length = files_length(value), bytes = length;
  for (FilesIndex i = 0; i < length; i++) {
    FilesIndex c = files_unit(value, i);
    if (c < 0x80) {
      if (!allow_nul && !c) {
        return 0;
      }
      continue;
    }
    if (c < 0x800) {
      bytes++;
      continue;
    }
    if (c >= 0xd800 && c <= 0xdfff) {
      if (c > 0xdbff || ++i >= length) {
        return 0;
      }
      FilesIndex low = files_unit(value, i);
      if (low < 0xdc00 || low > 0xdfff) {
        return 0;
      }
    }
    bytes += 2;
  }
  return bytes <= limit;
}

static inline int files_label(FilesValue value) {
  return files_text(value, 256, 0) && files_length(value) > 0;
}

static inline int files_mime(FilesValue value) {
  if (!files_string(value) || files_length(value) > 127) {
    return 0;
  }
  int slash = 0;
  size_t length = files_length(value);
  for (size_t i = 0; i < length; i++) {
    unsigned c = files_unit(value, i);
    if (c == '/') {
      if (slash || i == 0 || i + 1 == length) {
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

static inline int files_picker(FilesValue title, FilesValue confirm, FilesValue cancel,
                               FilesValue types) {
  if (!files_label(title) || !files_label(confirm) || !files_label(cancel) ||
      !files_array(types) || !files_length(types) || files_length(types) > 8) {
    return 0;
  }
  for (size_t i = 0; i < files_length(types); i++) {
    if (!files_mime(files_item(types, i))) {
      return 0;
    }
  }
  return 1;
}

static inline int files_basename(FilesValue value) {
  if (!files_text(value, 255, 0) || !files_length(value) || files_word(value, ".") ||
      files_word(value, "..")) {
    return 0;
  }
  for (size_t i = 0; i < files_length(value); i++) {
    unsigned c = files_unit(value, i);
    if (c < 32 || c == 127 || c == '/' || c == '\\') {
      return 0;
    }
  }
  return 1;
}

static inline int files_root(FilesValue value) {
  if (!files_text(value, FILES_PATH_LIMIT, 0) || files_length(value) < 2) {
    return 0;
  }
  size_t length = files_length(value), start = 1;
  unsigned first = files_unit(value, 0), second = files_unit(value, 1);
  /* A portable image can run on either path syntax. Each host accepts only
   * its own absolute roots before passing them to the filesystem. */
#ifdef FILES_PORTABLE
  int windows = first != '/' || second == '/';
#elif defined(_WIN32)
  int windows = 1;
#else
  int windows = 0;
#endif
  if (windows) {
    unsigned drive = first | 32;
    if (length >= 3 && drive >= 'a' && drive <= 'z' && second == ':' &&
        files_unit(value, 2) == '/') {
      start = 3;
      if (length == 3) {
        return 1;
      }
    } else if (first == '/' && second == '/') {
      start = 2;
    } else {
      return 0;
    }
  } else if (first != '/') {
    return 0;
  }
  for (size_t i = start; i <= length; i++) {
    unsigned c = i == length ? '/' : files_unit(value, i);
    if (windows && (c == ':' || c == '\\')) {
      return 0;
    }
    if (c == '/') {
      size_t size = i - start;
      if (!size || (size == 1 && files_unit(value, start) == '.') ||
          (size == 2 && files_unit(value, start) == '.' &&
           files_unit(value, start + 1) == '.')) {
        return 0;
      }
      start = i + 1;
    }
  }
  return 1;
}

/* Room for the number and ending of each written file. */
static inline int files_photos(FilesValue root, FilesValue name, FilesValue count,
                               FilesValue edge, FilesValue preview,
                               FilesValue quality) {
  return files_root(root) && files_basename(name) && files_text(name, 200, 0) &&
         files_integer(count, 1, FILES_PHOTO_COUNT) &&
         files_integer(edge, 64, FILES_PHOTO_EDGE) &&
         files_integer(preview, 32, FILES_PHOTO_EDGE) && files_integer(quality, 1, 100);
}

static inline int files_transfer(FilesValue root, FilesValue name, FilesValue suggested,
                                 FilesValue limit, int exporting, int streaming) {
  return files_integer(limit, 1, streaming ? FILES_STREAM_LIMIT : FILES_BINARY_LIMIT) &&
         files_root(root) && files_basename(name) &&
         (!exporting || files_basename(suggested));
}

#endif
