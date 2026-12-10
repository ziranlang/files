#include "request.h"
#include "zx/json.h"

#define COUNT(values) (sizeof(values) / sizeof((values)[0]))

static ZxValue object(ZxRuntime *r, const char *const *names, const ZxValue *values,
                      size_t count) {
  ZxValue result = zx_object(r, NULL, NULL, 0);
  for (size_t i = 0; i < count; i++) {
    zx_set(r, result, zx_utf8(r, names[i]), values[i]);
  }
  return result;
}

static ZxValue error_result(ZxRuntime *r, ZxValue error) {
  const char *names[] = {"state", "error"};
  const ZxValue values[] = {zx_utf8(r, "error"), error};
  return object(r, names, values, COUNT(names));
}

static ZxValue invoke(ZxRuntime *r, ZxValue transport, ZxValue request) {
  ZxValue message = zx_json_stringify(r, request);
  ZxValue reply = zx_call(r, transport, &message, 1);
  if (reply.type == ZX_VOID) {
    return error_result(r, zx_utf8(r, "unavailable"));
  }
  if (reply.type == ZX_STRING && reply.heap->length <= FILES_MESSAGE_LIMIT) {
    ZxValue parsed = zx_json_parse(r, reply, 1);
    ZxValue result = files_field(r, parsed, "value");
    ZxValue state = files_field(r, result, "state");
    if (files_word(state, "started")) {
      ZxValue id = files_field(r, result, "id");
      if (files_integer(id, 1, FILES_ID_LIMIT)) {
        const char *names[] = {"state", "id"};
        const ZxValue values[] = {state, id};
        return object(r, names, values, COUNT(names));
      }
    } else if (files_word(state, "pending") || files_word(state, "cancelled")) {
      return object(r, (const char *[]){"state"}, &state, 1);
    } else if (files_word(state, "error")) {
      ZxValue error = files_field(r, result, "error");
      if (error.type == ZX_STRING) {
        return error_result(r, error);
      }
    } else if (files_word(state, "done")) {
      ZxValue name = files_field(r, result, "name");
      ZxValue text = files_field(r, result, "text");
      if (files_text(name, 1024, 1) && files_text(text, FILES_TEXT_LIMIT, 1)) {
        const char *names[] = {"state", "name", "text"};
        const ZxValue values[] = {state, name, text};
        return object(r, names, values, COUNT(names));
      }
    }
  }
  return error_result(r, zx_utf8(r, "protocol"));
}

static ZxValue picker_types(ZxRuntime *r, ZxValue options) {
  ZxValue types = files_field(r, options, "types");
  if (types.type != ZX_TABLE) {
    return types;
  }
  /* The Lua bridge preserves tables nested inside a typed record. */
  ZxValue entries[8];
  ZxValue length = zx_get(r, types, zx_utf8(r, "length"));
  if (!files_integer(length, 1, COUNT(entries))) {
    return zx_void();
  }
  size_t count = (size_t)length.number;
  for (size_t i = 0; i < count; i++) {
    entries[i] = zx_get(r, types, zx_number(i));
  }
  return zx_array(r, entries, count);
}

static ZxValue start(ZxRuntime *r, const ZxValue *args, size_t count, int save) {
  if (count < 2 || (save && count < 4)) {
    return error_result(r, zx_utf8(r, "request"));
  }
  ZxValue title = files_field(r, args[1], "title");
  ZxValue confirm = files_field(r, args[1], "confirm");
  ZxValue cancel = files_field(r, args[1], "cancel");
  ZxValue types = picker_types(r, args[1]);
  if (!files_picker(title, confirm, cancel, types)) {
    return error_result(r, zx_utf8(r, "request"));
  }
  const char *names[] = {"op",    "title",    "confirm", "cancel",
                         "types", "maxBytes", "text"};
  ZxValue values[] = {zx_utf8(r, save ? "save" : "open"),
                      title,
                      confirm,
                      cancel,
                      types,
                      zx_void(),
                      zx_void()};
  size_t fields = COUNT(names) - 1;
  if (save) {
    if (!files_basename(args[2]) || !files_text(args[3], FILES_TEXT_LIMIT, 1)) {
      return error_result(r, zx_utf8(r, "request"));
    }
    names[5] = "name";
    values[5] = args[2];
    values[6] = args[3];
    fields++;
  } else {
    ZxValue limit = count > 2 && args[2].type != ZX_VOID ? args[2] : zx_number(65536);
    if (!files_integer(limit, 1, FILES_TEXT_LIMIT)) {
      return error_result(r, zx_utf8(r, "request"));
    }
    values[5] = limit;
  }
  return invoke(r, args[0], object(r, names, values, fields));
}

static ZxValue transfer(ZxRuntime *r, const ZxValue *args, size_t count, int export,
                        int streaming) {
  if (count < (export ? 6u : 5u)) {
    return error_result(r, zx_utf8(r, "request"));
  }
  ZxValue title = files_field(r, args[1], "title");
  ZxValue confirm = files_field(r, args[1], "confirm");
  ZxValue cancel = files_field(r, args[1], "cancel");
  ZxValue types = picker_types(r, args[1]);
  ZxValue limit = args[export ? 5 : 4];
  if (!files_picker(title, confirm, cancel, types) || !files_root(args[2]) ||
      !files_basename(args[3]) || (export && !files_basename(args[4])) ||
      !files_integer(limit, 1, streaming ? FILES_STREAM_LIMIT : FILES_BINARY_LIMIT)) {
    return error_result(r, zx_utf8(r, "request"));
  }
  const char *names[] = {"op",   "title", "confirm",  "cancel",   "types",
                         "root", "name",  "maxBytes", "suggested"};
  const ZxValue values[] = {zx_utf8(r, export      ? "export"
                                       : streaming ? "importStream"
                                                   : "import"),
                            title,
                            confirm,
                            cancel,
                            types,
                            args[2],
                            args[3],
                            limit,
                            export ? args[4] : zx_void()};
  return invoke(r, args[0], object(r, names, values, COUNT(names) - (export ? 0 : 1)));
}

static ZxValue import_file(ZxRuntime *r, ZxValue fn, const ZxValue *args,
                           size_t count) {
  (void)fn;
  return transfer(r, args, count, 0, 0);
}

static ZxValue import_stream(ZxRuntime *r, ZxValue fn, const ZxValue *args,
                             size_t count) {
  (void)fn;
  return transfer(r, args, count, 0, 1);
}

static ZxValue export_file(ZxRuntime *r, ZxValue fn, const ZxValue *args,
                           size_t count) {
  (void)fn;
  return transfer(r, args, count, 1, 0);
}

static ZxValue ticket(ZxRuntime *r, const ZxValue *args, size_t count, const char *op) {
  if (count < 2 || !files_integer(args[1], 1, FILES_ID_LIMIT)) {
    return error_result(r, zx_utf8(r, "request"));
  }
  const char *names[] = {"op", "id"};
  const ZxValue values[] = {zx_utf8(r, op), args[1]};
  return invoke(r, args[0], object(r, names, values, COUNT(names)));
}

static ZxValue open_text(ZxRuntime *r, ZxValue fn, const ZxValue *args, size_t count) {
  (void)fn;
  return start(r, args, count, 0);
}

static ZxValue save_text(ZxRuntime *r, ZxValue fn, const ZxValue *args, size_t count) {
  (void)fn;
  return start(r, args, count, 1);
}

static ZxValue poll(ZxRuntime *r, ZxValue fn, const ZxValue *args, size_t count) {
  (void)fn;
  return ticket(r, args, count, "poll");
}

static ZxValue cancel(ZxRuntime *r, ZxValue fn, const ZxValue *args, size_t count) {
  (void)fn;
  return ticket(r, args, count, "cancel");
}

void zx_files_workspace_register(ZxRuntime *r);
#ifdef __EMSCRIPTEN__
void zx_files_web_transfer_register(ZxRuntime *r);
#endif

void zx_files_register(ZxRuntime *r, void *host) {
  (void)host;
  zx_files_workspace_register(r);
#ifdef __EMSCRIPTEN__
  zx_files_web_transfer_register(r);
#endif
  zx_register_native(r, "files.openText", open_text);
  zx_register_native(r, "files.saveText", save_text);
  zx_register_native(r, "files.importFile", import_file);
  zx_register_native(r, "files.importStream", import_stream);
  zx_register_native(r, "files.exportFile", export_file);
  zx_register_native(r, "files.poll", poll);
  zx_register_native(r, "files.cancel", cancel);
}
