import { print } from "ziran";
import { fileLibrary } from "../workspace";
import type { Workspace } from "../workspace";

/* Writes, checks and removes a library file across page reloads. Each step
   only reports after its browser commit, so the next page proves that the
   stored copy kept the file and the removal. Run by library.py. */
const SONG = "Anthem.wav";
const MARK = "checked.txt";

function content(length: number): number[] {
  const bytes: number[] = [];
  for (let at = 0; at < length; at++) {
    bytes.push((at * 31 + (at >> 8)) & 255);
  }
  return bytes;
}

function names(folder: Workspace): string[] {
  return folder
    .list()
    .map((file) => file.name)
    .sort();
}

const library = fileLibrary("library-test");
const other = fileLibrary("library-other");

function write(file: { write: (bytes: number[]) => void }, bytes: number[]): void {
  for (let at = 0; at < bytes.length; at += 65536) {
    file.write(bytes.slice(at, at + 65536));
  }
}

if (names(library).includes(SONG)) {
  /* Second page: the stored file came back. Check it, then replace it with a
     marker, so the third page sees both the removal and the marker. */
  const want = content(70003);
  const listed = library.list().find((file) => file.name === SONG)!;
  if (listed.size !== want.length || Math.abs(listed.modified - Date.now()) > 60000) {
    throw new Error("stored size or time differs");
  }
  const reader = library.open(SONG, 1000000);
  if (reader.size() !== want.length) {
    throw new Error("stored reader size differs");
  }
  for (let at = 0; at < want.length; at += 65536) {
    const chunk = reader.read(at, 65536);
    const end = Math.min(at + 65536, want.length);
    if (
      chunk.length !== end - at ||
      chunk.some((byte, index) => byte !== want[at + index])
    ) {
      throw new Error("stored bytes differ");
    }
  }
  reader.close();
  library.remove(SONG);
  const marker = library.create(MARK, 100);
  marker.write([7, 8, 9]);
  marker.finish();
  if (names(library).join() !== MARK) {
    throw new Error("second page listing differs");
  }
  if (names(other).length) {
    throw new Error("the other namespace is not empty");
  }
  print("checked");
} else if (names(library).length) {
  /* Third page: the removal persisted and the marker came back. */
  if (names(library).join() !== MARK) {
    throw new Error("unexpected files after the removal");
  }
  const reader = library.open(MARK, 100);
  if (reader.size() !== 3 || reader.read(0, 3).join() !== "7,8,9") {
    throw new Error("marker bytes differ");
  }
  reader.close();
  library.remove(MARK);
  if (names(library).length || names(other).length) {
    throw new Error("the libraries are not empty");
  }
  print("cleared");
} else {
  if (names(other).length) {
    throw new Error("the other namespace is not empty");
  }
  const file = library.create(SONG, 1000000);
  write(file, content(70003));
  file.finish();
  if (names(library).join() !== SONG) {
    throw new Error("first page listing differs");
  }
  print("written");
}
