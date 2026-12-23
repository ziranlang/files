#ifndef ZIRAN_FILES_WRITER_H
#define ZIRAN_FILES_WRITER_H

#include <stddef.h>

typedef struct FilesWriter FilesWriter;

#define FILES_WRITER_LIMIT 2147483647
#define FILES_WRITER_CHUNK 65536

/* Writers own an independent directory descriptor and one temporary file.
 * Serialize each writer. Failed writes and abort remove its temporary file. */
FilesWriter *files_writer_open(const char *root, const char *name, size_t limit,
                               char *error, size_t error_size);
FilesWriter *files_writer_open_at(int directory, const char *name, size_t limit,
                                  char *error, size_t error_size);
int files_writer_write(FilesWriter *writer, const unsigned char *bytes, size_t length,
                       char *error, size_t error_size);
/* Waits until the disk has the file, then puts it in its place. */
int files_writer_finish(FilesWriter *writer, char *error, size_t error_size);
/* The same without that wait, for a file that can be made again: after a crash of the
 * whole system it may be incomplete. */
int files_writer_publish(FilesWriter *writer, char *error, size_t error_size);
void files_writer_abort(FilesWriter *writer);
void files_writer_dispose(FilesWriter *writer);

#ifdef __EMSCRIPTEN__
/* A library writer waits for the stored copy before finish reports success. */
void files_writer_library(FilesWriter *writer);
/* Pushes finished or removed library files into browser storage now, so a
 * caller that bypasses finish, such as ZIP extraction, stays durable. */
int files_web_library_commit(void);
#endif

#endif
