import { native, service } from "ziran";
import type { Picker, Result } from "./text";

export type { Picker, Result } from "./text";

type Provider = (request: string) => string | undefined;
const provider = service("files");
const importing = native("files.importFile") as (
  provider: Provider,
  options: Picker,
  root: string,
  name: string,
  maxBytes: number
) => Result;
const streaming = native("files.importStream") as (
  provider: Provider,
  options: Picker,
  root: string,
  name: string,
  maxBytes: number
) => Result;
const exporting = native("files.exportFile") as (
  provider: Provider,
  options: Picker,
  root: string,
  name: string,
  suggested: string,
  maxBytes: number
) => Result;
const status = native("files.poll") as (provider: Provider, id: number) => Result;
const stop = native("files.cancel") as (provider: Provider, id: number) => Result;

export function importFile(
  options: Picker,
  root: string,
  name: string,
  maxBytes: number
): Result {
  return importing(provider, options, root, name, maxBytes);
}

export function exportFile(
  options: Picker,
  root: string,
  name: string,
  suggested: string,
  maxBytes: number
): Result {
  return exporting(provider, options, root, name, suggested, maxBytes);
}

/** Explicit bounded streaming import for files up to 128 MiB. */
export function importStream(
  options: Picker,
  root: string,
  name: string,
  maxBytes: number
): Result {
  return streaming(provider, options, root, name, maxBytes);
}

export function poll(id: number): Result {
  return status(provider, id);
}

export function cancel(id: number): Result {
  return stop(provider, id);
}
