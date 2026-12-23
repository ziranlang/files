#ifndef ZIRAN_FILES_LIBRARY_WEB_H
#define ZIRAN_FILES_LIBRARY_WEB_H

/* Browser-only helpers behind a persistent library, compiled into the web
 * target. A mount either loads the namespace's stored files or fails; a
 * commit returns after the browser database has the changes. */
int files_web_library_mount(const char *path);
int files_web_library_commit(void);
void files_web_library_commit_soon(void);

#endif
