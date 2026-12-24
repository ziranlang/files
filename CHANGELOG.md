# Changelog

## [Unreleased]

- Take photos directly in a mobile browser without switching to another app.
- Import 8-, 10- and 12-bit HEIC photos offline on Android and on Linux with libheif.
- `fileLibrary` in a browser: each namespace keeps its files in private browser
  storage, a finished write, import or removal is stored before it reports
  success, and blocked or full browser storage fails the operation.
- Save files from a browser too, through its save dialog or as a download with its own
  result, and allow exports, streamed imports and workspace files up to 2 GiB.
- Choose several pictures with `ziran/files/photos`: upright JPEG copies of a
  limited size, without location or other metadata, each with a small preview.
  `photosKept()` says whether the system can choose and keep them.
- `list()` of a workspace or file library: name, size and time of each file.

- Read and write service JSON with the raw `ziran/json` host codec instead of
  the runner's JavaScript `JSON`. Malformed requests fail as before; a reply
  value with no JSON form is now a named error rather than silently omitted.

- Pin `host 48b66f11`.

- Pin Text to the latest committed sibling revisions.

- Browse a selected folder and read individual text files through revocable,
  session-local handles on Linux, Android and supported browsers.
