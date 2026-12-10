#include "workspace.h"
#include "zx/runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void finalize_workspace(void *data) {
  files_workspace_dispose(data);
}

static const ZxClass workspace_class = {"FileWorkspace", finalize_workspace, NULL};

static _Noreturn void fail(ZxRuntime *r, const char *message) {
  char text[256];
  snprintf(text, sizeof text, "files.workspace: %s", message);
  zx_throw(r, zx_utf8(r, text));
}

static FilesWorkspace *get_workspace(const ZxValue *args, size_t count) {
  return zx_check_userdata(args, count, 0, &workspace_class, "files.workspace");
}

static ZxValue root(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t count) {
  (void)self;
  const char *path = files_workspace_root(get_workspace(args, count));
  if (!path) {
    fail(r, "workspace is closed");
  }
  return zx_utf8(r, path);
}

static ZxValue remove_file(ZxRuntime *r, ZxValue self, const ZxValue *args,
                           size_t count) {
  (void)self;
  FilesWorkspace *workspace = get_workspace(args, count);
  if (count < 2 || args[1].type != ZX_STRING) {
    fail(r, "expected a basename");
  }
  size_t length;
  char *name = zx_to_utf8_bytes(r, args[1], &length);
  char error[192];
  if (length != strlen(name)) {
    free(name);
    fail(r, "invalid basename");
  }
  int removed = files_workspace_remove(workspace, name, error, sizeof error);
  free(name);
  if (!removed) {
    fail(r, error);
  }
  return zx_void();
}

static ZxValue close_workspace(ZxRuntime *r, ZxValue self, const ZxValue *args,
                               size_t count) {
  (void)self;
  char error[192];
  if (!files_workspace_close(get_workspace(args, count), error, sizeof error)) {
    fail(r, error);
  }
  return zx_void();
}

static void method(ZxRuntime *r, ZxValue methods, const char *name, ZxNative value) {
  zx_set(r, methods, zx_utf8(r, name), zx_native_closure(r, value, NULL, 0));
}

static ZxValue open_workspace(ZxRuntime *r, ZxValue self, const ZxValue *args,
                              size_t count) {
  (void)self;
  if (count < 1 || args[0].type != ZX_STRING) {
    fail(r, "expected a namespace");
  }
  size_t length;
  char *namespace_name = zx_to_utf8_bytes(r, args[0], &length);
  if (length != strlen(namespace_name)) {
    free(namespace_name);
    fail(r, "invalid namespace");
  }
  char error[192];
  FilesWorkspace *workspace = files_workspace_open(namespace_name, error, sizeof error);
  free(namespace_name);
  if (!workspace) {
    fail(r, error);
  }
  ZxValue methods = zx_object(r, NULL, NULL, 0);
  method(r, methods, "root", root);
  method(r, methods, "remove", remove_file);
  method(r, methods, "close", close_workspace);
  return zx_userdata(r, &workspace_class, workspace, methods);
}

void zx_files_workspace_register(ZxRuntime *r) {
  zx_register_native(r, "files.workspace", open_workspace);
}
