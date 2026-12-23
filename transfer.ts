import { service } from "ziran";
import {
  zx_files_import_file,
  zx_files_import_stream,
  zx_files_export_file,
  zx_files_poll,
  zx_files_cancel
} from "./client.c";
import type { Picker, Result } from "./text";

export type { Picker, Result } from "./text";

/** An export in a browser without a save dialog ends as "downloading": the browser took
    the file and never tells whether that worked. It is not a saved file. */
export type TransferResult = Result | { state: "downloading"; name: string };

const provider = service("files");

export function importFile(
  options: Picker,
  root: string,
  name: string,
  maxBytes: number
): Result {
  return zx_files_import_file(provider, options, root, name, maxBytes) as Result;
}

/** Copies root/name, at most 2 GiB less one byte, to the place the user chooses. A
    browser without a save dialog downloads it, see TransferResult. */
export function exportFile(
  options: Picker,
  root: string,
  name: string,
  suggested: string,
  maxBytes: number
): Result {
  return zx_files_export_file(
    provider,
    options,
    root,
    name,
    suggested,
    maxBytes
  ) as Result;
}

/** Explicit bounded streaming import for files up to 2 GiB less one byte. */
export function importStream(
  options: Picker,
  root: string,
  name: string,
  maxBytes: number
): Result {
  return zx_files_import_stream(provider, options, root, name, maxBytes) as Result;
}

export function poll(id: number): TransferResult {
  return zx_files_poll(provider, id) as TransferResult;
}

export function cancel(id: number): Result {
  return zx_files_cancel(provider, id) as Result;
}
