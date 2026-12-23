import { native } from "ziran";
import { zx_files_workspace } from "./workspace-client.c";

/** An owned regular file; read returns at most 64 KiB, or [] at EOF. */
export interface FileReader {
  size: () => number;
  read: (offset: number, maxBytes: number) => number[];
  close: () => void;
}

/** Atomic temporary-file writer; each write accepts at most 64 KiB. */
export interface FileWriter {
  write: (bytes: number[]) => void;
  finish: () => void;
  abort: () => void;
}

export interface WorkspaceFile {
  name: string;
  size: number;
  /** When it was last written, in milliseconds since 1970. */
  modified: number;
}

export interface Workspace {
  root: () => string;
  open: (name: string, maxBytes: number) => FileReader;
  create: (name: string, maxBytes: number) => FileWriter;
  remove: (name: string) => void;
  /** The files of this folder, in no order. */
  list: () => WorkspaceFile[];
  close: () => void;
}

function openWorkspace(namespace: string): unknown {
  const open = native("files.workspace") as (name: string) => unknown;
  return open(namespace);
}

/** Creates temporary private files owned by this host and logical namespace. */
export const workspace: (namespace: string) => Workspace = (namespace: string) =>
  zx_files_workspace(openWorkspace, namespace) as Workspace;

function openLibrary(namespace: string): unknown {
  const open = native("files.workspace") as (
    name: string,
    persistent: boolean
  ) => unknown;
  return open(namespace, true);
}

/** Imported files in a private folder that survives restarts: app data on
 * Linux, Android and Windows, the origin's browser storage in a browser. Close
 * releases handles, remove deletes a file, and in a browser a finished write
 * or removal is stored before the call returns. */
export const fileLibrary: (namespace: string) => Workspace = (namespace: string) =>
  zx_files_workspace(openLibrary, namespace) as Workspace;
