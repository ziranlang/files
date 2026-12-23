/* Portable picker protocol. Only the JSON request crosses the service boundary. */
#define FILES_PORTABLE 1
#include "request.h"

static int record(zx_value value) {
  return !zxv_equal(value, zxv_null()) && !zxv_is_array(value) &&
         zxv_equal(zxv_typeof(value), zxv_string("object"));
}

static zx_value get(zx_value object, const char *key) {
  return zxv_get(object, zxv_string(key));
}

static void set(zx_value object, const char *key, zx_value value) {
  zxv_set(object, zxv_string(key), value);
}

static zx_value result(zx_value state) {
  zx_value value = zxv_object();
  set(value, "state", state);
  return value;
}

static zx_value failure(const char *reason) {
  zx_value value = result(zxv_string("error"));
  set(value, "error", zxv_string(reason));
  return value;
}

/* Return only the public fields for the reported state. */
static zx_value invoke(zx_value transport, zx_value request) {
  zx_value reply = zxv_call1(transport, zxv_json_stringify(request));
  if (zxv_equal(reply, zxv_undefined())) {
    return failure("unavailable");
  }
  if (!zxv_is_string(reply) || zxv_length(reply) > FILES_MESSAGE_LIMIT) {
    return failure("protocol");
  }
  zx_value parsed = zxv_json_parse_safe(reply);
  zx_value body = get(parsed, "value");
  if (!zxv_truth(get(parsed, "ok")) || !record(body)) {
    return failure("protocol");
  }
  zx_value state = get(body, "state");
  zx_value value = result(state);
  if (files_word(state, "started")) {
    zx_value id = get(body, "id");
    if (files_integer(id, 1, FILES_ID_LIMIT)) {
      set(value, "id", id);
      return value;
    }
  } else if (files_word(state, "pending") || files_word(state, "cancelled")) {
    return value;
  } else if (files_word(state, "downloading")) {
    zx_value name = get(body, "name");
    if (files_basename(name)) {
      set(value, "name", name);
      return value;
    }
  } else if (files_word(state, "error")) {
    zx_value error = get(body, "error");
    if (zxv_is_string(error)) {
      set(value, "error", error);
      return value;
    }
  } else if (files_word(state, "done")) {
    zx_value name = get(body, "name"), text = get(body, "text");
    if (files_text(name, 1024, 1) && files_text(text, FILES_TEXT_LIMIT, 1)) {
      zx_value names = get(body, "names");
      if (!zxv_equal(names, zxv_undefined())) {
        if (!zxv_is_array(names) || zxv_length(names) > 1024) {
          return failure("protocol");
        }
        for (int i = 0; i < zxv_length(names); i++) {
          if (!files_text(zxv_get(names, zxv_number(i)), 1024, 0)) {
            return failure("protocol");
          }
        }
        set(value, "names", names);
      }
      set(value, "name", name);
      set(value, "text", text);
      return value;
    }
  }
  return failure("protocol");
}

static int photo_file(zx_value file) {
  return record(file) && files_basename(get(file, "file")) &&
         files_integer(get(file, "width"), 1, FILES_PHOTO_EDGE) &&
         files_integer(get(file, "height"), 1, FILES_PHOTO_EDGE) &&
         files_integer(get(file, "bytes"), 1, FILES_BINARY_LIMIT);
}

/* The answer of a finished or running choice of pictures. */
static zx_value photos_reply(zx_value transport, zx_value request) {
  zx_value reply = zxv_call1(transport, zxv_json_stringify(request));
  if (zxv_equal(reply, zxv_undefined())) {
    return failure("unavailable");
  }
  if (!zxv_is_string(reply) || zxv_length(reply) > FILES_MESSAGE_LIMIT) {
    return failure("protocol");
  }
  zx_value parsed = zxv_json_parse_safe(reply);
  zx_value body = get(parsed, "value");
  if (!zxv_truth(get(parsed, "ok")) || !record(body)) {
    return failure("protocol");
  }
  zx_value state = get(body, "state");
  zx_value value = result(state);
  if (files_word(state, "cancelled")) {
    return value;
  }
  if (files_word(state, "error") && zxv_is_string(get(body, "error"))) {
    set(value, "error", get(body, "error"));
    return value;
  }
  if (files_word(state, "pending")) {
    zx_value ready = get(body, "ready"), count = get(body, "count");
    int known = files_integer(ready, 0, FILES_PHOTO_COUNT) &&
                files_integer(count, 0, FILES_PHOTO_COUNT);
    set(value, "ready", known ? ready : zxv_number(0));
    set(value, "count", known ? count : zxv_number(0));
    return value;
  }
  zx_value photos = get(body, "photos");
  if (!files_word(state, "done") || !zxv_is_array(photos) || !zxv_length(photos) ||
      zxv_length(photos) > FILES_PHOTO_COUNT) {
    return failure("protocol");
  }
  for (int i = 0; i < zxv_length(photos); i++) {
    zx_value item = zxv_get(photos, zxv_number(i));
    if (!record(item) ||
        (!zxv_is_string(get(item, "error")) &&
         (!photo_file(get(item, "photo")) || !photo_file(get(item, "preview"))))) {
      return failure("protocol");
    }
  }
  set(value, "photos", photos);
  return value;
}

static zx_value picker_types(zx_value types) {
  if (!record(types)) {
    return types;
  }
  /* The Lua bridge preserves tables nested inside a typed record. These
   * sequences have a length and zero-based access but no JSON object form. */
  zx_value length = get(types, "length");
  if (!files_integer(length, 1, 8) || !files_word(zxv_json_stringify(types), "null")) {
    return zxv_undefined();
  }
  zx_value array = zxv_array();
  for (int i = 0; i < zxv_as_number(length); i++) {
    zxv_set(array, zxv_number(i), zxv_get(types, zxv_number(i)));
  }
  return array;
}

static zx_value picker(const char *operation, zx_value options) {
  if (!record(options)) {
    return zxv_undefined();
  }
  zx_value title = get(options, "title"), confirm = get(options, "confirm");
  zx_value cancel = get(options, "cancel"), types = picker_types(get(options, "types"));
  if (!files_picker(title, confirm, cancel, types)) {
    return zxv_undefined();
  }
  zx_value request = zxv_object();
  set(request, "op", zxv_string(operation));
  set(request, "title", title);
  set(request, "confirm", confirm);
  set(request, "cancel", cancel);
  set(request, "types", types);
  return request;
}

zx_value zx_files_open_text(zx_value transport, zx_value options, zx_value limit) {
  if (zxv_equal(limit, zxv_undefined())) {
    limit = zxv_number(65536);
  }
  zx_value request = picker("open", options);
  if (!zxv_truth(request) || !files_integer(limit, 1, FILES_TEXT_LIMIT)) {
    return failure("request");
  }
  set(request, "maxBytes", limit);
  return invoke(transport, request);
}

zx_value zx_files_save_text(zx_value transport, zx_value options, zx_value name,
                            zx_value text) {
  zx_value request = picker("save", options);
  if (!zxv_truth(request) || !files_basename(name) ||
      !files_text(text, FILES_TEXT_LIMIT, 1)) {
    return failure("request");
  }
  set(request, "name", name);
  set(request, "text", text);
  return invoke(transport, request);
}

static zx_value transfer(zx_value transport, zx_value options, zx_value root,
                         zx_value name, zx_value suggested, zx_value limit,
                         int exporting, int streaming) {
  const char *op = exporting ? "export" : streaming ? "importStream" : "import";
  zx_value request = picker(op, options);
  if (!zxv_truth(request) ||
      !files_transfer(root, name, suggested, limit, exporting, streaming)) {
    return failure("request");
  }
  set(request, "root", root);
  set(request, "name", name);
  set(request, "maxBytes", limit);
  if (exporting) {
    set(request, "suggested", suggested);
  }
  return invoke(transport, request);
}

zx_value zx_files_import_file(zx_value transport, zx_value options, zx_value root,
                              zx_value name, zx_value limit) {
  return transfer(transport, options, root, name, zxv_undefined(), limit, 0, 0);
}

zx_value zx_files_import_stream(zx_value transport, zx_value options, zx_value root,
                                zx_value name, zx_value limit) {
  return transfer(transport, options, root, name, zxv_undefined(), limit, 0, 1);
}

zx_value zx_files_export_file(zx_value transport, zx_value options, zx_value root,
                              zx_value name, zx_value suggested, zx_value limit) {
  return transfer(transport, options, root, name, suggested, limit, 1, 0);
}

zx_value zx_files_import_photos(zx_value transport, zx_value options, zx_value root,
                                zx_value count, zx_value edge, zx_value preview,
                                zx_value quality) {
  if (!record(options)) {
    return failure("request");
  }
  zx_value types = zxv_array();
  zxv_set(types, zxv_number(0), zxv_string("image/*"));
  zx_value labels = zxv_object();
  set(labels, "title", get(options, "title"));
  set(labels, "confirm", get(options, "confirm"));
  set(labels, "cancel", get(options, "cancel"));
  set(labels, "types", types);
  zx_value request = picker("photos", labels);
  if (!zxv_truth(request) || !files_photos(root, count, edge, preview, quality)) {
    return failure("request");
  }
  set(request, "root", root);
  set(request, "count", count);
  set(request, "edge", edge);
  set(request, "preview", preview);
  set(request, "quality", quality);
  return invoke(transport, request);
}

zx_value zx_files_poll_photos(zx_value transport, zx_value id) {
  if (!files_integer(id, 1, FILES_ID_LIMIT)) {
    return failure("request");
  }
  zx_value request = zxv_object();
  set(request, "op", zxv_string("poll"));
  set(request, "id", id);
  return photos_reply(transport, request);
}

static zx_value ticket(zx_value transport, const char *operation, zx_value id) {
  if (!files_integer(id, 1, FILES_ID_LIMIT)) {
    return failure("request");
  }
  zx_value request = zxv_object();
  set(request, "op", zxv_string(operation));
  set(request, "id", id);
  return invoke(transport, request);
}

zx_value zx_files_poll(zx_value transport, zx_value id) {
  return ticket(transport, "poll", id);
}

zx_value zx_files_cancel(zx_value transport, zx_value id) {
  return ticket(transport, "cancel", id);
}

zx_value zx_files_folder(zx_value transport, zx_value options) {
  zx_value request = picker("folder", options);
  if (!zxv_truth(request)) {
    return failure("request");
  }
  return invoke(transport, request);
}

zx_value zx_files_entry(zx_value transport, zx_value id, zx_value index,
                        zx_value limit) {
  if (!files_integer(id, 1, FILES_ID_LIMIT) || !files_integer(index, 0, 1023) ||
      !files_integer(limit, 1, FILES_TEXT_LIMIT)) {
    return failure("request");
  }
  zx_value request = zxv_object();
  set(request, "op", zxv_string("entry"));
  set(request, "id", id);
  set(request, "index", index);
  set(request, "maxBytes", limit);
  return invoke(transport, request);
}
