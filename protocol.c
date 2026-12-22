/* Native picker boundary. Validate direct service calls before allocating
 * the strings and byte buffers owned by the platform worker. */
#include "request.h"
#include "../json/host.h"
#include "../text/ziran_text.h"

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
  ZiranJsonHostResult parsed = ziran_json_host_read(r, input);
  if (parsed.error) {
    return 0;
  }
  ZxValue request = parsed.value;
  ZxValue op = files_field(r, request, "op");
  q->op = files_word(op, "folder")         ? FILES_FOLDER
          : files_word(op, "entry")        ? FILES_ENTRY
          : files_word(op, "photos")       ? FILES_PHOTOS
          : files_word(op, "open")         ? FILES_OPEN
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
  if (q->op == FILES_POLL || q->op == FILES_CANCEL || q->op == FILES_ENTRY) {
    ZxValue id = files_field(r, request, "id");
    if (!files_integer(id, 1, FILES_ID_LIMIT)) {
      return 0;
    }
    if (q->op == FILES_ENTRY) {
      ZxValue index = files_field(r, request, "index");
      ZxValue limit = files_field(r, request, "maxBytes");
      if (!files_integer(index, 0, 1023) ||
          !files_integer(limit, 1, FILES_TEXT_LIMIT)) {
        return 0;
      }
      q->index = (int)index.number;
      q->limit = (size_t)limit.number;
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
    if (!files_transfer(root, name, suggested, limit, q->op == FILES_EXPORT,
                        files_word(op, "importStream"))) {
      return 0;
    }
    q->limit = (size_t)limit.number;
    q->root = zx_to_utf8(r, root);
    q->name = zx_to_utf8(r, name);
    if (q->op == FILES_EXPORT) {
      q->suggested = zx_to_utf8(r, suggested);
    }
  } else if (q->op == FILES_PHOTOS) {
    ZxValue root = files_field(r, request, "root");
    ZxValue name = files_field(r, request, "name");
    ZxValue count = files_field(r, request, "count");
    ZxValue edge = files_field(r, request, "edge");
    ZxValue preview = files_field(r, request, "preview");
    ZxValue quality = files_field(r, request, "quality");
    if (!files_photos(root, name, count, edge, preview, quality)) {
      return 0;
    }
    q->root = zx_to_utf8(r, root);
    q->name = zx_to_utf8(r, name);
    q->photos = (int)count.number;
    q->edge = (int)edge.number;
    q->preview = (int)preview.number;
    q->quality = (int)quality.number;
  } else if (q->op == FILES_OPEN) {
    ZxValue limit = files_field(r, request, "maxBytes");
    if (!files_integer(limit, 1, FILES_TEXT_LIMIT)) {
      return 0;
    }
    q->limit = (size_t)limit.number;
  } else if (q->op == FILES_SAVE) {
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
  return zx_text_utf8_valid(s, n);
}

/* Replies are raw JSON data. A value with no RFC 8259 form is a defect in
 * this provider: fail with its name instead of dropping it. */
static ZxValue files_wire(ZxRuntime *r, ZxValue data) {
  ZiranJsonHostResult written = ziran_json_host_write(r, data);
  if (written.error) {
    zx_error("files JSON data: %s", written.error);
  }
  return written.value;
}

ZxValue zx_files_error(ZxRuntime *r, const char *error) {
  ZxValue keys[] = {zx_utf8(r, "state"), zx_utf8(r, "error")},
          values[] = {zx_utf8(r, "error"), zx_utf8(r, error)};
  return files_wire(r, zx_object(r, keys, values, 2));
}

ZxValue zx_files_done(ZxRuntime *r, const char *name, const char *text, size_t n) {
  ZxValue keys[] = {zx_utf8(r, "state"), zx_utf8(r, "name"), zx_utf8(r, "text")},
          values[] = {zx_utf8(r, "done"), zx_utf8(r, name), zx_utf8_bytes(r, text, n)};
  return files_wire(r, zx_object(r, keys, values, 3));
}
