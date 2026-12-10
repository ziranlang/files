import { native } from "ziran";

/** An owned regular file; read returns at most 64 KiB, or [] at EOF. */
export interface FileReader {
  size: () => number;
  read: (offset: number, maxBytes: number) => number[];
  close: () => void;
}

export interface Workspace {
  root: () => string;
  open: (name: string, maxBytes: number) => FileReader;
  remove: (name: string) => void;
  close: () => void;
}

/** Creates temporary private files owned by this host and logical namespace. */
export const workspace: (namespace: string) => Workspace = native("files.workspace");
