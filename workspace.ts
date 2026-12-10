import { native } from "ziran";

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

export interface Workspace {
  root: () => string;
  open: (name: string, maxBytes: number) => FileReader;
  create: (name: string, maxBytes: number) => FileWriter;
  remove: (name: string) => void;
  close: () => void;
}

/** Creates temporary private files owned by this host and logical namespace. */
export const workspace: (namespace: string) => Workspace = native("files.workspace");
