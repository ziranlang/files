import { service } from "ziran";
import {
  zx_files_folder,
  zx_files_entry,
  zx_files_open_text,
  zx_files_save_text,
  zx_files_poll,
  zx_files_cancel
} from "./client.c";

export interface Picker {
  title: string;
  confirm: string;
  cancel: string;
  types: string[];
}

export type Result =
  | { state: "started"; id: number }
  | { state: "pending" }
  | { state: "done"; name: string; text: string; names?: string[] }
  | { state: "cancelled" }
  | { state: "error"; error: string };

const provider = service("files");

export function openText(options: Picker, maxBytes?: number): Result {
  return zx_files_open_text(provider, options, maxBytes) as Result;
}

export function saveText(options: Picker, name: string, text: string): Result {
  return zx_files_save_text(provider, options, name, text) as Result;
}

export function poll(id: number): Result {
  return zx_files_poll(provider, id) as Result;
}

export function cancel(id: number): Result {
  return zx_files_cancel(provider, id) as Result;
}

export function openFolder(options: Picker): Result {
  return zx_files_folder(provider, options) as Result;
}

export function readFolderText(id: number, index: number, maxBytes: number): Result {
  return zx_files_entry(provider, id, index, maxBytes) as Result;
}
