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

const provider = service("files");

export function importFile(
  options: Picker,
  root: string,
  name: string,
  maxBytes: number
): Result {
  return zx_files_import_file(provider, options, root, name, maxBytes) as Result;
}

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

/** Explicit bounded streaming import for files up to 128 MiB. */
export function importStream(
  options: Picker,
  root: string,
  name: string,
  maxBytes: number
): Result {
  return zx_files_import_stream(provider, options, root, name, maxBytes) as Result;
}

export function poll(id: number): Result {
  return zx_files_poll(provider, id) as Result;
}

export function cancel(id: number): Result {
  return zx_files_cancel(provider, id) as Result;
}
