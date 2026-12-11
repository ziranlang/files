#include "path.h"
#include <ziran_value.h>

/* Namespace validation precedes host lookup. The host retains ownership of
 * filesystem handles, including readers borrowed by other native modules. */
zx_value zx_files_workspace(zx_value open, zx_value name) {
  if (!zxv_is_string(name)) {
    zxv_throw(zxv_string("files.workspace: expected a namespace"));
  }
  if (zxv_as_number(zxv_method1(name, "indexOf", zxv_char(0))) >= 0) {
    zxv_throw(zxv_string("files.workspace: invalid namespace"));
  }
  size_t length = (size_t)zxv_length(name);
  if (!length || length > FILES_NAMESPACE_LIMIT) {
    zxv_throw(zxv_string("files.workspace: invalid workspace namespace"));
  }
  for (size_t i = 0; i < length; i++) {
    if (!files_namespace_unit((unsigned)zxv_char_code(name, i), i)) {
      zxv_throw(zxv_string("files.workspace: invalid workspace namespace"));
    }
  }
  return zxv_call1(open, name);
}
