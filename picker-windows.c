#define COBJMACROS
#include "request.h"
#include "writer.h"
#include "../host/services.h"
#include "platform/windows/host.h"

#include <shobjidl.h>
#include <stdlib.h>

#define CLOSE_PICKER (WM_APP + 1)

typedef struct {
  int next, id;
  HANDLE thread;
  HWND parent;
  HWND volatile control;
  volatile LONG cancelled;
  ZxFilesRequest request;
  char *name, *text;
  size_t length;
  const char *error;
} Files;

static int cancelled(Files *state) {
  return InterlockedCompareExchange(&state->cancelled, 0, 0) != 0;
}

static LRESULT CALLBACK control(HWND window, UINT message, WPARAM wp, LPARAM lp) {
  if (message == CLOSE_PICKER) {
    IFileDialog *dialog = (IFileDialog *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (dialog) {
      IFileDialog_Close(dialog, HRESULT_FROM_WIN32(ERROR_CANCELLED));
    }
    return 0;
  }
  return DefWindowProcW(window, message, wp, lp);
}

static HRESULT filters(IFileDialog *dialog, ZxFilesRequest *request,
                       const WCHAR *label) {
  WCHAR pattern[520] = L"";
  for (size_t i = 0; i < request->count; i++) {
    WCHAR extension[32] = L"";
    WCHAR *mime = zx_windows_wide(request->types[i]);
    WCHAR key[160];
    if (mime && swprintf(key, sizeof key / sizeof *key,
                         L"MIME\\Database\\Content Type\\%ls", mime) > 0) {
      DWORD bytes = sizeof extension;
      RegGetValueW(HKEY_CLASSES_ROOT, key, L"Extension", RRF_RT_REG_SZ, NULL, extension,
                   &bytes);
    }
    free(mime);
    if (extension[0] != L'.') {
      if (!strcmp(request->types[i], "application/json")) {
        wcscpy(extension, L".json");
      } else if (!strcmp(request->types[i], "text/plain")) {
        wcscpy(extension, L".txt");
      } else {
        wcscpy(pattern, L"*.*");
        break;
      }
    }
    wcscat(pattern, i ? L";*" : L"*");
    wcscat(pattern, extension);
  }
  COMDLG_FILTERSPEC filter = {label, pattern};
  return IFileDialog_SetFileTypes(dialog, 1, &filter);
}

static HRESULT choose(Files *state, PWSTR *filename) {
  ZxFilesRequest *request = &state->request;
  int saving = request->op == FILES_SAVE || request->op == FILES_EXPORT;
  IFileDialog *dialog = NULL;
  HRESULT result =
      CoCreateInstance(saving ? &CLSID_FileSaveDialog : &CLSID_FileOpenDialog, NULL,
                       CLSCTX_INPROC_SERVER, &IID_IFileDialog, (void **)&dialog);
  if (FAILED(result)) {
    return result;
  }
  const WCHAR class_name[] = L"ZiranFileDialogControl";
  HINSTANCE instance = GetModuleHandleW(NULL);
  WNDCLASSW cls = {
      .lpfnWndProc = control, .hInstance = instance, .lpszClassName = class_name};
  RegisterClassW(&cls);
  HWND window = CreateWindowExW(0, class_name, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL,
                                instance, NULL);
  WCHAR *title = zx_windows_wide(request->title);
  WCHAR *confirm = zx_windows_wide(request->confirm);
  WCHAR *suggested =
      saving ? zx_windows_wide(request->op == FILES_SAVE ? request->name
                                                         : request->suggested)
             : NULL;
  result = E_FAIL;
  if (window && title && confirm && (!saving || suggested)) {
    FILEOPENDIALOGOPTIONS options;
    result = IFileDialog_GetOptions(dialog, &options);
    if (SUCCEEDED(result)) {
      result = IFileDialog_SetOptions(
          dialog, options | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_PATHMUSTEXIST |
                      (saving ? FOS_OVERWRITEPROMPT : FOS_FILEMUSTEXIST));
    }
    if (SUCCEEDED(result)) {
      result = IFileDialog_SetTitle(dialog, title);
    }
    if (SUCCEEDED(result)) {
      result = IFileDialog_SetOkButtonLabel(dialog, confirm);
    }
    if (SUCCEEDED(result)) {
      result = filters(dialog, request, title);
    }
    if (SUCCEEDED(result) && saving) {
      result = IFileDialog_SetFileName(dialog, suggested);
    }
    if (SUCCEEDED(result)) {
      SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)dialog);
      InterlockedExchangePointer((void *volatile *)&state->control, window);
      result = cancelled(state) ? HRESULT_FROM_WIN32(ERROR_CANCELLED)
                                : IFileDialog_Show(dialog, state->parent);
      InterlockedExchangePointer((void *volatile *)&state->control, NULL);
    }
    if (SUCCEEDED(result)) {
      IShellItem *item;
      result = IFileDialog_GetResult(dialog, &item);
      if (SUCCEEDED(result)) {
        result = IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, filename);
        IShellItem_Release(item);
      }
    }
  }
  if (window) {
    DestroyWindow(window);
  }
  free(title);
  free(confirm);
  free(suggested);
  IFileDialog_Release(dialog);
  return result;
}

static const char *transfer(Files *state, FILE *source, FilesWriter *writer,
                            size_t limit) {
  if (!writer || (!source && state->request.op != FILES_SAVE)) {
    return "io";
  }
  char error[1];
  size_t used = 0;
  unsigned char buffer[FILES_WRITER_CHUNK];
  while (!cancelled(state)) {
    const unsigned char *bytes = buffer;
    size_t length;
    if (source) {
      length = fread(buffer, 1, sizeof buffer, source);
      if (ferror(source)) {
        return "io";
      }
    } else {
      bytes = (const unsigned char *)state->request.text + used;
      length = state->request.length - used;
      if (length > sizeof buffer) {
        length = sizeof buffer;
      }
    }
    if (!length) {
      return files_writer_finish(writer, error, 0) ? NULL : "io";
    }
    if (length > limit - used) {
      return "size";
    }
    if (!files_writer_write(writer, bytes, length, error, 0)) {
      return "io";
    }
    used += length;
  }
  return NULL;
}

static const char *use_file(Files *state, char *filename, char *basename) {
  ZxFilesRequest *request = &state->request;
  if (request->op == FILES_OPEN) {
    FILE *source = zx_windows_open_regular(filename);
    if (!source) {
      return "io";
    }
    state->text = malloc(request->limit + 1);
    if (state->text) {
      state->length = fread(state->text, 1, request->limit + 1, source);
    }
    int ok = state->text && !ferror(source);
    fclose(source);
    if (!ok) {
      return "io";
    }
    if (state->length > request->limit) {
      return "size";
    }
    return zx_files_utf8((const unsigned char *)state->text, state->length) ? NULL
                                                                            : "utf8";
  }
  char error[1];
  size_t limit = request->op == FILES_SAVE ? FILES_TEXT_LIMIT : request->limit;
  FILE *source = NULL;
  FilesWriter *writer;
  if (request->op == FILES_IMPORT) {
    source = zx_windows_open_regular(filename);
    writer = files_writer_open(request->root, request->name, limit, error, 0);
  } else {
    if (request->op == FILES_EXPORT) {
      char path[FILES_PATH_LIMIT + 258];
      snprintf(path, sizeof path, "%s/%s", request->root, request->name);
      source = zx_windows_open_regular(path);
    }
    if (basename - filename == 3 && filename[1] == ':') {
      char root[] = {filename[0], ':', '/', 0};
      writer = files_writer_open(root, basename, limit, error, 0);
    } else {
      basename[-1] = 0;
      writer = files_writer_open(filename, basename, limit, error, 0);
    }
  }
  const char *result = transfer(state, source, writer, limit);
  files_writer_dispose(writer);
  if (source) {
    fclose(source);
  }
  return result;
}

static DWORD WINAPI worker(void *data) {
  Files *state = data;
  HRESULT result =
      CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  if (FAILED(result)) {
    state->error = "unavailable";
    return 0;
  }
  PWSTR wide = NULL;
  result = choose(state, &wide);
  if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
    InterlockedExchange(&state->cancelled, 1);
  } else if (FAILED(result)) {
    state->error = "unavailable";
  } else if (!cancelled(state)) {
    char *filename = zx_windows_utf8(wide);
    for (char *p = filename; p && *p; p++) {
      if (*p == '\\') {
        *p = '/';
      }
    }
    char *slash = filename ? strrchr(filename, '/') : NULL;
    state->name = slash && slash[1] ? strdup(slash + 1) : NULL;
    state->error = state->name ? use_file(state, filename, slash + 1) : "io";
    free(filename);
  }
  CoTaskMemFree(wide);
  CoUninitialize();
  return 0;
}

static void reset(Files *state) {
  if (state->thread) {
    CloseHandle(state->thread);
  }
  state->thread = NULL;
  state->id = 0;
  state->error = NULL;
  free(state->name);
  if (state->text) {
    SecureZeroMemory(state->text, state->length);
    free(state->text);
  }
  state->name = state->text = NULL;
  state->length = 0;
  InterlockedExchange(&state->cancelled, 0);
  zx_files_request_free(&state->request);
}

static void cancel(Files *state) {
  InterlockedExchange(&state->cancelled, 1);
  HWND window =
      InterlockedCompareExchangePointer((void *volatile *)&state->control, NULL, NULL);
  if (window) {
    PostMessageW(window, CLOSE_PICKER, 0, 0);
  }
  state->id = 0;
}

static ZxValue call(ZxRuntime *runtime, void *context, ZxValue input) {
  Files *state = context;
  ZxFilesRequest request = {0};
  if (!zx_files_request(runtime, input, &request)) {
    zx_files_request_free(&request);
    return zx_files_error(runtime, "request");
  }
  int done = state->thread && WaitForSingleObject(state->thread, 0) == WAIT_OBJECT_0;
  if (done && !state->id) {
    reset(state);
  }
  ZxValue result;
  if (request.op == FILES_FOLDER || request.op == FILES_ENTRY ||
      request.op == FILES_PHOTOS) {
    result = zx_files_error(runtime, "unsupported");
  } else if (request.op < FILES_POLL) {
    if (state->thread) {
      result = zx_files_error(runtime, "busy");
    } else if (state->next == FILES_ID_LIMIT) {
      result = zx_files_error(runtime, "capacity");
    } else {
      state->parent = GetActiveWindow();
      state->request = request;
      memset(&request, 0, sizeof request);
      state->thread = CreateThread(NULL, 0, worker, state, 0, NULL);
      if (state->thread) {
        state->id = ++state->next;
        char json[64];
        snprintf(json, sizeof json, "{\"state\":\"started\",\"id\":%d}", state->id);
        result = zx_utf8(runtime, json);
      } else {
        reset(state);
        result = zx_files_error(runtime, "unavailable");
      }
    }
  } else if (request.id != state->id) {
    result = zx_files_error(runtime, "unknown");
  } else if (request.op == FILES_CANCEL) {
    cancel(state);
    result = zx_utf8(runtime, "{\"state\":\"cancelled\"}");
  } else if (!done) {
    result = zx_utf8(runtime, "{\"state\":\"pending\"}");
  } else {
    if (cancelled(state)) {
      result = zx_utf8(runtime, "{\"state\":\"cancelled\"}");
    } else if (state->error) {
      result = zx_files_error(runtime, state->error);
    } else {
      result = zx_files_done(runtime, state->name, state->text ? state->text : "",
                             state->length);
    }
    reset(state);
  }
  zx_files_request_free(&request);
  return result;
}

static void dispose(void *context) {
  Files *state = context;
  if (state->thread) {
    cancel(state);
    while (MsgWaitForMultipleObjects(1, &state->thread, FALSE, INFINITE, QS_ALLINPUT) ==
           WAIT_OBJECT_0 + 1) {
      MSG message;
      while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
      }
    }
  }
  reset(state);
  free(state);
}

void zx_files_prepare(ZxRuntime *runtime, void *platform) {
  (void)platform;
  Files *state = calloc(1, sizeof *state);
  if (state) {
    zx_register_service(runtime, "files", call, state, dispose);
  }
}
