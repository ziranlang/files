import { native } from "ziran";

export interface Workspace {
  root: () => string;
  remove: (name: string) => void;
  close: () => void;
}

/** Creates temporary private files owned by this host and logical namespace. */
export const workspace: (namespace: string) => Workspace = native("files.workspace");
