#include "request.h"
#include "zx/json.h"

#include <stdlib.h>

void zx_files_request_free(ZxFilesRequest *q) {
  free(q->title);
  free(q->confirm);
  free(q->cancel);
  free(q->name);
  free(q->root);
  free(q->suggested);
  if (q->text) {
    memset(q->text, 0, q->length);
    free(q->text);
  }
  for (size_t i = 0; i < 8; i++) {
    free(q->types[i]);
  }
  memset(q, 0, sizeof *q);
}

int zx_files_request(ZxRuntime *r, ZxValue input, ZxFilesRequest *q) {
  if (input.type != ZX_STRING || input.heap->length > FILES_MESSAGE_LIMIT) {
    return 0;
  }
  ZxValue parsed = zx_json_parse(r, input, 1);
  if (!zx_truth(files_field(r, parsed, "ok"))) {
    return 0;
  }
  ZxValue request = files_field(r, parsed, "value");
  ZxValue op = files_field(r, request, "op");
  q->op = files_word(op, "open")           ? FILES_OPEN
          : files_word(op, "save")         ? FILES_SAVE
          : files_word(op, "import")       ? FILES_IMPORT
          : files_word(op, "importStream") ? FILES_IMPORT
          : files_word(op, "export")       ? FILES_EXPORT
          : files_word(op, "poll")         ? FILES_POLL
          : files_word(op, "cancel")       ? FILES_CANCEL
                                           : 0;
  if (!q->op) {
    return 0;
  }
  if (q->op >= FILES_POLL) {
    ZxValue id = files_field(r, request, "id");
    if (!files_integer(id, 1, FILES_ID_LIMIT)) {
      return 0;
    }
    q->id = (int)id.number;
    return 1;
  }
  ZxValue title = files_field(r, request, "title");
  ZxValue confirm = files_field(r, request, "confirm");
  ZxValue cancel = files_field(r, request, "cancel");
  ZxValue types = files_field(r, request, "types");
  if (!files_picker(title, confirm, cancel, types)) {
    return 0;
  }
  if (q->op == FILES_IMPORT || q->op == FILES_EXPORT) {
    ZxValue limit = files_field(r, request, "maxBytes");
    ZxValue root = files_field(r, request, "root");
    ZxValue name = files_field(r, request, "name");
    ZxValue suggested = files_field(r, request, "suggested");
    long ceiling =
        files_word(op, "importStream") ? FILES_STREAM_LIMIT : FILES_BINARY_LIMIT;
    if (!files_integer(limit, 1, ceiling) || !files_root(root) ||
        !files_basename(name) ||
        (q->op == FILES_EXPORT && !files_basename(suggested))) {
      return 0;
    }
    q->limit = (size_t)limit.number;
    q->root = zx_to_utf8(r, root);
    q->name = zx_to_utf8(r, name);
    if (q->op == FILES_EXPORT) {
      q->suggested = zx_to_utf8(r, suggested);
    }
  } else if (q->op == FILES_OPEN) {
    ZxValue limit = files_field(r, request, "maxBytes");
    if (!files_integer(limit, 1, FILES_TEXT_LIMIT)) {
      return 0;
    }
    q->limit = (size_t)limit.number;
  } else {
    ZxValue name = files_field(r, request, "name");
    ZxValue contents = files_field(r, request, "text");
    if (!files_basename(name) || !files_text(contents, FILES_TEXT_LIMIT, 1)) {
      return 0;
    }
    q->name = zx_to_utf8(r, name);
    q->text = zx_to_utf8_bytes(r, contents, &q->length);
  }
  q->title = zx_to_utf8(r, title);
  q->confirm = zx_to_utf8(r, confirm);
  q->cancel = zx_to_utf8(r, cancel);
  q->count = types.heap->length;
  for (size_t i = 0; i < q->count; i++) {
    q->types[i] = zx_to_utf8(r, types.heap->items[i]);
  }
  return 1;
}

int zx_files_utf8(const unsigned char *s, size_t n) {
  for (size_t i = 0; i < n;) {
    unsigned c = s[i++], k, value, min;
    if (c < 128) {
      continue;
    }
    if (c >= 194 && c <= 223) {
      k = 1;
      value = c & 31;
      min = 128;
    } else if (c >= 224 && c <= 239) {
      k = 2;
      value = c & 15;
      min = 2048;
    } else if (c >= 240 && c <= 244) {
      k = 3;
      value = c & 7;
      min = 65536;
    } else {
      return 0;
    }
    if (k > n - i) {
      return 0;
    }
    while (k--) {
      c = s[i++];
      if ((c & 192) != 128) {
        return 0;
      }
      value = (value << 6) | (c & 63);
    }
    if (value < min || value > 1114111 || (value >= 55296 && value <= 57343)) {
      return 0;
    }
  }
  return 1;
}

ZxValue zx_files_error(ZxRuntime *r, const char *error) {
  ZxValue keys[] = {zx_utf8(r, "state"), zx_utf8(r, "error")},
          values[] = {zx_utf8(r, "error"), zx_utf8(r, error)};
  return zx_json_stringify(r, zx_object(r, keys, values, 2));
}

ZxValue zx_files_done(ZxRuntime *r, const char *name, const char *text, size_t n) {
  ZxValue keys[] = {zx_utf8(r, "state"), zx_utf8(r, "name"), zx_utf8(r, "text")},
          values[] = {zx_utf8(r, "done"), zx_utf8(r, name), zx_utf8_bytes(r, text, n)};
  return zx_json_stringify(r, zx_object(r, keys, values, 3));
}
