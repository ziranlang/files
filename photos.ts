import { native, service } from "ziran";
import {
  zx_files_cancel,
  zx_files_import_photos,
  zx_files_poll_photos
} from "./client.c";
import type { Picker } from "./text";

/** Labels of the system picker. */
export type PhotoPicker = Omit<Picker, "types">;

export interface PhotoOptions {
  /** How many pictures can be chosen at once, 1 to 20. */
  count: number;
  /** The longest side of a prepared picture; smaller ones keep their size. */
  edge: number;
  /** The longest side of its small copy. */
  preview: number;
  /** JPEG quality, 1 to 100. */
  quality: number;
}

/** A JPEG in the caller's folder, named after its content: `SHA256.jpg`. */
export interface PhotoFile {
  file: string;
  width: number;
  height: number;
  bytes: number;
}

/** `format`: this system cannot read the picture. `size`: it is too large. */
export type PhotoError = "format" | "size" | "io";

export type ImportedPhoto =
  | { photo: PhotoFile; preview: PhotoFile; error?: undefined }
  | { error: PhotoError; photo?: undefined; preview?: undefined };

export type PhotosResult =
  | { state: "started"; id: number }
  /** `ready` of `count` pictures are prepared; both are 0 while the picker is open. */
  | { state: "pending"; ready: number; count: number }
  | { state: "done"; photos: ImportedPhoto[] }
  | { state: "cancelled" }
  | { state: "error"; error: string };

const provider = service("files");

/**
 * Whether somebody can choose pictures here and have them kept in a `fileLibrary`.
 * No on Windows and in browsers; don't offer it there.
 */
export function photosKept(): boolean {
  return (native("files.photosKept") as () => boolean)();
}

/**
 * Lets somebody choose pictures and writes an upright JPEG of each, without location or
 * other metadata, and a small copy into ROOT. A file that is already there stays, so the
 * same picture is kept once. The chosen files stay as they are.
 */
export function importPhotos(
  picker: PhotoPicker,
  root: string,
  options: PhotoOptions
): PhotosResult {
  return zx_files_import_photos(
    provider,
    picker,
    root,
    options.count,
    options.edge,
    options.preview,
    options.quality
  ) as PhotosResult;
}

export function poll(id: number): PhotosResult {
  return zx_files_poll_photos(provider, id) as PhotosResult;
}

/** Also removes what this choice has already written. */
export function cancel(id: number): PhotosResult {
  return zx_files_cancel(provider, id) as PhotosResult;
}
