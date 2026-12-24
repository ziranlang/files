# File selection and workspaces

The typed entries use a portable C99 client compiled into ZX. `client.c`
validates picker arguments, encodes the JSON requests and checks each reply
before returning a `Result`. `workspace-client.c` validates the namespace.
The `files` service owns the system picker and transfer jobs. Workspace, reader
and writer handles stay with the filesystem host. `request.h` shares the
field rules with the native service adapter and the ZIP filesystem host.

`text.ts` binds the `files` service. `openText(picker, maxBytes)` and
`saveText(picker, name, text)` start a system file operation and return an ID.
The picker supplies its title, confirmation/cancellation labels and one to eight
MIME types. Use app translations for those labels. A save name is a basename,
not a path. Text must be valid Unicode; lone UTF-16 surrogates fail explicitly.

`poll(id)` returns pending, done with the selected basename and text, cancelled,
or an error. Saves return an empty text field after writing and closing the
destination. Open limits count UTF-8 bytes, from 1 byte to 1 MiB (64 KiB by
default); saves allow up to 1 MiB. Malformed UTF-8 and oversized input fail
without delivering partial text. A UTF-8 BOM and embedded NUL are preserved.

## Selected folders

`openFolder(picker)` starts a folder chooser. Keep the returned ID. When
`poll(id)` succeeds, `name` is the folder label and `names` lists the direct,
non-hidden files. Folder selection does not read file bodies. The picker MIME
list applies to single files only. Filter the names in the application and keep
**original zero-based indices** through sorting, even for equal display names.

`readFolderText(id, index, maxBytes)` starts a separate read. Poll the new
request ID for the usual text result. Cancel that request to stop a read and
call `cancel(id)` to discard the listing when leaving the view or changing
accounts. A new successful folder listing replaces the previous one. No path
or URI is accepted from the application. Limits are 1,024 files and 1 MiB per
read. An oversized directory returns `capacity`. Entries may change or disappear
between selection and reading.

The GTK 3 provider keeps an open directory descriptor, skips symbolic links
and uses `openat` without following links. Android uses `ACTION_OPEN_DOCUMENT_TREE`
with child URIs and no persisted permission. Browsers use a directory input
and retain selected `File` objects until closed. A browser may treat an empty
folder as cancellation. The Windows provider reports `unsupported` for folders.

The browser and Android pickers already own file handles. The existing BSD-3-Clause
C99 client and protocol validate requests for all callers. The separate namespace
module operates under a preconfigured root and cannot grant access to a newly
chosen folder. Reusing the GTK 3.24 (LGPL) picker and system document services
keeps the same contract for a bookshelf or a text editor without another dependency.

## File transfers

`transfer.ts` copies whole files between a system picker and a folder the
caller owns, without passing their bytes through the program.
`importFile(picker, root, name, maxBytes)` copies the chosen file into
`root/name`. `exportFile(picker, root, name, suggested, maxBytes)` copies
`root/name` to the chosen destination, proposing `suggested` as its name. `root`
is an absolute path without `.` or `..` components, `name` and `suggested` are
basenames. `maxBytes` is at most 64 MiB for `importFile` and 2 GiB less one byte for
`exportFile`. An import accepts a regular file. It
writes a private temporary file in `root` and renames it over `name`,
which replaces a symbolic link there instead of following it. An export reads
only a regular file that is not a symbolic link. A finished transfer reports
the chosen basename and empty text, and `poll` and `cancel` work as for text.
Cancellation or a failure removes the temporary file or the partly written
destination. Native imports sync the temporary file before publishing it.
Browser imports write to the runtime's memory filesystem.

A browser export copies the file in pieces to the place chosen in the browser's save
dialog and then reports `done`. Firefox, Safari and phone browsers have no such dialog.
There the browser downloads the file on its own, and `poll` reports `downloading` with
its name: the file was handed over, but nobody can tell whether it was saved. Never show
that as saved. `python3 modules/files/tests/export.py` checks both in Chromium.

`importStream(picker, root, name, maxBytes)` explicitly permits an import up to 2 GiB
less one byte, using the same 64 KiB copy buffers and cancellation contract. Text limits
are unchanged. No whole-file array is allocated by the native transfer worker.

`photos.ts` lets somebody choose up to 20 pictures.
`importPhotos(picker, root, { count, edge, preview, quality })` writes an
upright JPEG of each and a small one for lists into `root`. Both are named after
the SHA-256 of their bytes, so the same picture is kept once. The copies are at
most `edge` and `preview` pixels long, have a white background and carry no
location or other metadata.
The chosen files stay as they are. `poll` reports how many pictures are ready
and then, in the order chosen, the two files of each or its own error: `format`
when the system cannot read it (for example HEIC without a system HEIF
decoder), `size` above 128 MiB or 256 megapixels, or `io`. Cancelling removes
the copies that were not there before, except in the memory of a browser.

Android 13 and newer show the system photo picker. Older versions show the
system document picker. Neither needs a storage permission. Android first uses
its own decoder, which can subsample large JPEGs. When Android cannot read an
HEIC photo, the files provider can decode 8-, 10- and 12-bit HEIC offline.
This software path limits pictures to 16 megapixels and reports `size` when
libheif reaches its resource limits. Linux uses GdkPixbuf and the installed
HEIF library when available. Both hosts share the primary image selection,
transformations and pixel checks in `photos-heif.h`. Browsers use their own
decoders. Decoding runs off the program's thread.
On touch browsers with camera access and modal dialogs, the photo picker offers
both the standard file chooser and an in-page camera. Only choosing Camera
requests video permission. No microphone is requested. The preview stops on
capture, cancellation or leaving the page. Frames go through the same JPEG
and thumbnail processing as files. Camera access requires a secure context.
Windows answers `unsupported`. `photosKept()` says whether pictures can be chosen
and kept in a `fileLibrary`: on Linux and Android, not on Windows or in a browser.
`python3 modules/files/tests/photos.py` checks
Linux, and with `--web` or `--android SERIAL` the others. Add `--heic` on
Linux or Android for generated HEIC pictures, rotation and a damaged file.
The test needs ImageMagick with HEIC support and, for Android, the SDK and NDK.

One operation is active per runtime. IDs increase and are never reused during
that runtime. Poll consumes a terminal result once. `cancel(id)` consumes the
operation immediately and abandons any later result; a worker or system picker
may still need to finish before the next operation can start. Cancellation does
not promise to undo an accepted write. Provider disposal cancels its own work.
No background service or storage permission is requested.

The Linux provider uses GTK 3 for its file dialog and a GTask for bounded file
I/O. Only importing this service adds GTK; the execution core and other apps
keep their existing dependencies. Poll pumps GTK events without running a
nested dialog loop. Attach polling to an active view's `onFrame` while a request
is pending. Linux saves replace the chosen destination through GIO with
private creation permissions and GTK overwrite confirmation.

Windows uses the system open and save dialogs on an owned thread. Workspace
cleanup uses `FileDispositionInfoEx` with POSIX delete semantics so an open
reader can finish reading after `remove` or `close` has unlinked the file.

Android uses the Storage Access Framework (`OPEN_DOCUMENT`/`CREATE_DOCUMENT`),
the owning `ResultActivity`, scoped URI grants and one owned I/O thread. It
retains no document permission after the operation. Runtime disposal cancels
and joins that thread. A document provider controls the durability and atomicity
of its writes; success means the stream was written and closed successfully.

Browsers open files through a file input and save through the File System Access
save picker. Call from a user gesture. Save requires a secure context and browser
support; unsupported or policy-blocked operations fail explicitly. Only file exports
have the download described above, because it never reports a saved file.
Cancelling a browser request abandons its result; browser APIs cannot always
dismiss a picker programmatically. In the Ziran editor preview, the provider
uses the extension's injected `ziranPickText(query, signal)` bridge instead of
browser pickers. The extension shows the editor's file dialogs and performs
bounded local reads and completed writes. Its dialogs supply OS cancellation
labels and do not expose MIME filters. Nonlocal URI schemes fail explicitly.

Browser binary imports always use the browser file input. The provider copies
the selected file in 64 KiB chunks through the module's C writer into the same
memory filesystem used by workspaces, ZIP and SQLite. It does not interpret
the bytes as text. The destination is replaced only after the complete copy
succeeds. Cancelling or disposing the request aborts the writer and removes its
partial file. Callers cancel a pending import before closing its workspace.

`fileLibrary(namespace)` in `workspace.ts` opens a persistent private folder on
Android, Linux, Windows and in browsers. It accepts the same reader, writer and
file picker operations as temporary workspaces. Closing it releases handles and
retains the files across restarts. Call `remove(name)` to delete an imported
copy. Libraries use the app data directory, separate from temporary workspace
cleanup. A browser keeps each namespace in its own private database of the
origin's storage: a finished write, import or removal has reached that storage
before the call reports success, so files and removals survive a reload. Blocked
or exhausted browser storage fails the operation explicitly and keeps nothing.

`workspace.ts` gives a program a private folder for temporary files, such as
an imported archive and the files extracted from it. `workspace(namespace)`
creates a new folder and returns `root()`, `remove(name)` and `close()`. The
namespace names the caller's purpose (`habits-import`): 1 to 64 lowercase
ASCII letters, digits or hyphens, starting with a letter. It is never a path.
`root()` is an absolute path, `remove` deletes one regular file by basename,
and `close` removes every file and the folder. A closed workspace has no root.

`open(name, maxBytes)` opens a regular file in the workspace without following
symbolic links. The explicit limit is from 1 byte to 2 GiB less one. The returned owned
`FileReader` offers `size()`, `read(offset, maxBytes)` and idempotent `close()`.
Reads return at most 64 KiB as byte numbers, return an empty array at EOF and
reject offsets past EOF. Size changes, modification timestamps and short reads
invalidate the reader instead of delivering partial data. A reader keeps its
opened descriptor when the file is renamed, removed or the workspace is closed;
close each reader when finished. Garbage collection also closes its descriptor.
The pure C API in `workspace.h` provides the same bounded reads for other modules
without importing the picker or linking graphical dependencies.

`create(name, maxBytes)` returns a `FileWriter` for bounded reconstruction of a
file, for example from durable storage chunks. Its explicit maximum is 2 GiB less one byte.
`write(bytes)` accepts at most 64 KiB of integer bytes per call. `finish()` closes
the completed private temporary file and atomically renames it over the target;
the previous target remains readable until then. A target symbolic link is
replaced rather than followed. Native hosts sync the temporary file first.
`abort()` is idempotent. Invalid bytes, overflow, I/O failure and garbage
collection abort and remove the temporary file without replacing the target.
Close or abort every writer before closing its workspace. Writes and finish
after completion or abort fail. The same C core in `writer.h` serves workspace
writers and browser imports; neither path constructs a whole-file byte array.

Native adapters can borrow a reader using `files_reader_from_value` from
`reader-native.h`. They must retain the source userdata in the runtime for the
entire borrow and must not dispose it. Explicit close remains observable by all
adapters as a normal failed read.

The folder is `$XDG_CACHE_HOME/ziran/files/<namespace>/work-XXXXXX` on Linux
(`~/.cache` when unset), under `%APPDATA%/ziran/files` on Windows, under the
app's data folder on Android, and in the runtime's memory filesystem in
browsers. Folders are owner-only. Each workspace
holds a lock on its folder while open. Opening a workspace removes folders a
crashed program left behind and keeps those still locked by a running one. A
workspace holds at most 1,024 regular files; links and subfolders stop the
cleanup with an error.

The platform contracts are documented by [GTK](https://docs.gtk.org/gtk3/class.FileChooserDialog.html),
[Android](https://developer.android.com/training/data-storage/shared/documents-files)
and the [File System Access specification](https://wicg.github.io/file-system-access/).
