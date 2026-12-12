#ifndef ZIRAN_FILES_READER_NATIVE_H
#define ZIRAN_FILES_READER_NATIVE_H

#include "workspace.h"
#include <stdio.h>
#include "zx/runtime.h"

/* Returns a borrowed reader, or NULL for a value of another class.
 * The caller must keep value reachable in its runtime (for example, in its
 * userdata's traced methods/closure) for every use of this pointer. Never
 * dispose the borrowed reader. Explicit FileReader.close() invalidates it;
 * subsequent C reads fail through the ordinary error result. Serialize reads
 * and close operations on each reader, including through this borrowed API. */
FilesReader *files_reader_from_value(ZxValue value);

/* Duplicate a regular file into a managed reader. The caller retains FILE. */
ZxValue files_reader_wrap_file(ZxRuntime *, FILE *);
#endif
