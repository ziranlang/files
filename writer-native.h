#ifndef ZIRAN_FILES_WRITER_NATIVE_H
#define ZIRAN_FILES_WRITER_NATIVE_H

#include "writer.h"
#include "zx/runtime.h"

/* Transfers ownership of a successfully opened writer to runtime userdata. */
ZxValue files_writer_value(ZxRuntime *runtime, FilesWriter *writer);

#endif
