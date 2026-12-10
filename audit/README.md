# Files source review

Internal source review dated 2026-12-10 at `05b7543`.

The typed entries open and save UTF-8 text up to 1 MiB and import or export
whole files up to 64 MiB between a system picker and a caller folder. The C
client and provider validate picker labels, MIME types, basenames, roots and
limits. The GTK provider runs one dialog and one GTask worker at a time, the
Android provider uses the Storage Access Framework on one owned thread, and the
browser provider handles text and imports binary files into runtime memory.

Local Linux checks drove the GTK chooser on a private display in a host built
with AddressSanitizer and UndefinedBehaviorSanitizer. Imports of a gzip Gnumeric
file and a zip OpenDocument spreadsheet and an export back out were
byte-identical and left no temporary files. An import over a symbolic link
replaced the link and left its target unchanged. An export from a symbolic link
failed. Oversized imports and exports failed with size and left no output.
Cancelling in the dialog and during 60 MB imports left nothing behind. Basenames
with .., a relative root and a root with .. were rejected before any dialog. On
a private Android 11 x86_64 emulator, an app built with this module imported a
Gnumeric file from Downloads into its private folder byte-identical with mode
0600 and no temporary file, exported it through the Storage Access Framework
byte-identical, and reported cancelled with no partial file when the picker was
dismissed.

## Open findings

### FILES-1 Transfer confinement depends on the caller's root

Medium severity. `client.c`, `protocol.c`, `request.h`, `gtk.c`, `Files.java`,
`web.ts`, `web-transfer.c`.

Import and export accept any absolute root without . or .. components and a
basename. The provider confines the file to that root with openat, O_NOFOLLOW
and renameat, but it cannot tell whether the root is the caller's private
folder. A host that passes a guest-chosen root lets that guest read or replace
files there through the user's picker choice.

Hosts derive the root from their own private storage and never take it from a
guest request.

### FILES-2 Android exports rely on the document provider to delete partial output

Low severity. `Files.java`.

A cancelled or failed export deletes the created document through
DocumentsContract.deleteDocument. A provider that does not support deletion
keeps the partly written document.

Report an export as finished only after it succeeds, and tell users that a
cancelled export to such a provider may leave a partial file.

### FILES-3 The picker can choose a symbolic link as an import source

Low severity. `gtk.c`, `Files.java`.

The import source is the file the user picked. GIO follows a chosen symbolic
link to its regular target, as the system file chooser presents it.

Treat the picked file, including a link the user chose, as the user's grant.

### FILES-4 A folder or link inside a workspace stops its cleanup

Low severity. `workspace.c`.

Cleanup removes only regular files and refuses folders, links and more than
1,024 entries. If a program creates one of those in its workspace, close
reports an error and the folder stays. The next open of that namespace then
fails while it tries to clear the leftover folder.

Write only regular files into a workspace, by basename. Remove a blocking
leftover by hand after reading the error.

## Scope limits

GTK, GIO and the Android Storage Access Framework are reviewed only where this
module calls them. Their dialogs and document providers decide which locations a
user can choose.

Browser imports are temporary files in runtime memory and do not survive a
reload. Browser binary exports remain unsupported. Browser file dialogs may
remain open after cancellation; later selections are ignored.

Workspaces trust the host base folder (`XDG_CACHE_HOME`, `HOME` or the Android
files folder) and follow links in it. The `ziran`, `files`, namespace and work
folders created below it refuse links and must be owner-only.

[Reviewed GTK provider](https://git.waozi.xyz/ziran/files/src/commit/05b754336b41efc288521c1ddf9d1b1b78733453/gtk.c)
[Reviewed Android provider](https://git.waozi.xyz/ziran/files/src/commit/05b754336b41efc288521c1ddf9d1b1b78733453/Files.java)
[Reviewed request validation](https://git.waozi.xyz/ziran/files/src/commit/05b754336b41efc288521c1ddf9d1b1b78733453/request.h)

The manifest follow-up at `f7dbdc0f8392` verified the description edit.
All other manifest fields and reviewed source fingerprints matched.

The workspace follow-up at `8ecbfc0a2ff6` reviewed the new workspace entry, its
C provider and the registration and packaging changes in `client.c`,
`native.json` and `zx-package.json`. Local Linux checks under
AddressSanitizer and UndefinedBehaviorSanitizer passed 87 assertions, covering
crash recovery, a held lease, linked, missing and relative base folders, and a
link inside the created folders. Source and ZX runs created and removed
workspaces. On a Pixel 3a, a workspace in a debuggable app's `/data/user/0`
files folder was owner-only and was removed on close.

The browser follow-up at `037ecec3d75f` limits stale cleanup to native hosts so
browser builds compile without an unused function. Browser, Android and Linux
compiles were warning-free and the Linux sanitizer checks passed again.

The browser import follow-up at `0a99ce639e7d` reviewed `web.ts` and the new
C writer in `web-transfer.c`, including its Emscripten registration and package
metadata. A real Chromium file input imported a Breeze ZIP into a workspace,
then ZIP and read-only SQLite decoded its Habits records. The review checked
bounded 64 KiB reads, byte and size validation, exclusive temporary creation,
atomic replacement, abort and finalizer cleanup, and ignoring late selection.

Local browser checks passed 21 C boundary assertions and exercised oversized
input, cancellation after streaming, a byte-exact 4 MiB retry and disposal
while copying. Failure and cancellation preserved old destination bytes and
left no partial files. Text selection preserved Unicode, BOM and NUL. Strict
TypeScript, formatting, native C99 client and Emscripten C99 compiles passed.
No root browser provider or persistent browser storage changed. The existing
caller-root finding also applies to the browser C writer.
