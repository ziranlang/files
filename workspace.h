#ifndef ZIRAN_FILES_WORKSPACE_H
#define ZIRAN_FILES_WORKSPACE_H

#include <stddef.h>
#include <stdint.h>
#include "writer.h"

typedef struct FilesWorkspace FilesWorkspace;
typedef struct FilesReader FilesReader;

#define FILES_READER_LIMIT 2147483647
#define FILES_READER_CHUNK 65536

FilesWorkspace *files_workspace_open(const char *namespace_name, char *error,
                                     size_t error_size);
/* A private, persistent namespace. Closing it never removes its contents. */
FilesWorkspace *files_library_open(const char *namespace_name, char *error,
                                   size_t error_size);
const char *files_workspace_root(const FilesWorkspace *workspace);
int files_workspace_remove(FilesWorkspace *workspace, const char *name, char *error,
                           size_t error_size);
/* Calls VISIT for each regular file; MODIFIED is in milliseconds since 1970. VISIT must
 * not change the folder. */
typedef void FilesVisit(void *context, const char *name, uint64_t size,
                        double modified);
int files_workspace_list(FilesWorkspace *workspace, FilesVisit *visit, void *context,
                         char *error, size_t error_size);
int files_workspace_close(FilesWorkspace *workspace, char *error, size_t error_size);
void files_workspace_dispose(FilesWorkspace *workspace);
FilesWriter *files_workspace_create_writer(FilesWorkspace *workspace, const char *name,
                                           size_t limit, char *error,
                                           size_t error_size);

/* Readers own a regular-file descriptor, not the workspace or a path.
 * Serialize access to each reader, including close and disposal. */
FilesReader *files_workspace_open_reader(FilesWorkspace *workspace, const char *name,
                                         size_t limit, char *error, size_t error_size);
/* Keep the same file open for an independent consumer. Dispose the returned
 * reader independently. Reads use explicit offsets on both readers. */
FilesReader *files_reader_from_descriptor(int descriptor);
FilesReader *files_reader_clone(FilesReader *reader, char *error, size_t error_size);
#ifdef __ANDROID__
/* A media extractor takes a descriptor rather than a path. The caller owns
 * this duplicate and keeps the reader to check its file remains unchanged. */
int files_reader_duplicate_descriptor(FilesReader *reader, char *error,
                                      size_t error_size);
#endif
int files_reader_size(FilesReader *reader, size_t *size, char *error,
                      size_t error_size);
int files_reader_read(FilesReader *reader, size_t offset, unsigned char *bytes,
                      size_t capacity, size_t *length, char *error, size_t error_size);
void files_reader_close(FilesReader *reader);
void files_reader_dispose(FilesReader *reader);

#endif
