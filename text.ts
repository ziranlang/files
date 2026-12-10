import { native, service } from "ziran";

export interface Picker {
  title: string;
  confirm: string;
  cancel: string;
  types: string[];
}

export type Result =
  | { state: "started"; id: number }
  | { state: "pending" }
  | { state: "done"; name: string; text: string }
  | { state: "cancelled" }
  | { state: "error"; error: string };

type Provider = (request: string) => string | undefined;
const provider = service("files");
const open = native("files.openText") as (
  provider: Provider,
  options: Picker,
  maxBytes?: number
) => Result;
const save = native("files.saveText") as (
  provider: Provider,
  options: Picker,
  name: string,
  text: string
) => Result;
const status = native("files.poll") as (provider: Provider, id: number) => Result;
const stop = native("files.cancel") as (provider: Provider, id: number) => Result;

export function openText(options: Picker, maxBytes?: number): Result {
  return open(provider, options, maxBytes);
}

export function saveText(options: Picker, name: string, text: string): Result {
  return save(provider, options, name, text);
}

export function poll(id: number): Result {
  return status(provider, id);
}

export function cancel(id: number): Result {
  return stop(provider, id);
}
