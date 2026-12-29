#include "library-web.h"

#ifdef __EMSCRIPTEN__

#include <emscripten.h>

EM_JS_DEPS(zx_files_library_dependencies, "$UTF8ToString");

#ifdef ZIRAN_WEB_HOST_SUSPENSION
/* Mount one private IDBFS filesystem at PATH and load the files stored for
 * this origin. The root node ships as world accessible, while every other
 * library directory stays private, so narrow it before the first use. */
/* clang-format off */
EM_ASYNC_JS(int, files_web_library_mount, (const char *path), {
  try {
    const mounted = UTF8ToString(path);
    FS.mkdirTree(mounted, 0o700);
    FS.mount(IDBFS, {}, mounted);
    FS.chmod(mounted, 0o700);
    await new Promise((resolve, reject) => {
      FS.syncfs(true, (error) => (error ? reject(error) : resolve()));
    });
    return 1;
  } catch (error) {
    console.warn("files library mount failed", error);
    return 0;
  }
});
/* clang-format on */

/* Push the changes of every mounted library into the browser database. The
 * browser stores whole files, so this waits for the commit transaction. */
/* clang-format off */
EM_ASYNC_JS(int, files_web_library_commit, (), {
  return new Promise((resolve) => { FS.syncfs(false, (error) => resolve(error ? 0 : 1)); });
});
/* clang-format on */

/* Best effort after an abandoned temporary file, so it cannot reappear in a
 * later session. Callers must not rely on the result. */
/* clang-format off */
EM_JS(void, files_web_library_commit_soon, (), { FS.syncfs(false, () => {}); });

/* clang-format on */
#else
/* A web build made with ZIRAN_WEB_WAITS=0 cannot wait for the browser database,
 * so no library opens in it. */
int files_web_library_mount(const char *path) {
  (void)path;
  return 0;
}

int files_web_library_commit(void) {
  return 0;
}

void files_web_library_commit_soon(void) {
}
#endif
#else

typedef int zx_files_library_needs_the_web_target;

#endif
