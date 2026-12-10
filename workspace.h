#ifndef ZIRAN_FILES_WORKSPACE_H
#define ZIRAN_FILES_WORKSPACE_H

#include <stddef.h>

typedef struct FilesWorkspace FilesWorkspace;

FilesWorkspace *files_workspace_open(const char *namespace_name, char *error,
                                     size_t error_size);
const char *files_workspace_root(const FilesWorkspace *workspace);
int files_workspace_remove(FilesWorkspace *workspace, const char *name, char *error,
                           size_t error_size);
int files_workspace_close(FilesWorkspace *workspace, char *error, size_t error_size);
void files_workspace_dispose(FilesWorkspace *workspace);

#endif
