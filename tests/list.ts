import { print } from "ziran";
import { fileLibrary, workspace } from "../workspace";
import type { Workspace } from "../workspace";

/* Lists what a folder holds, and an empty and a closed one. */
function check(what: string, value: boolean) {
  if (!value) {
    throw new Error(what);
  }
}

function look(folder: Workspace) {
  for (const file of folder.list()) {
    folder.remove(file.name);
  }
  check("empty", folder.list().length === 0);
  const before = Date.now();
  for (const [name, size] of [
    ["one.part", 3],
    ["Grüße.txt", 70]
  ] as [string, number][]) {
    const file = folder.create(name, 100);
    file.write(new Array<number>(size).fill(7));
    file.finish();
  }
  const files = folder.list().sort((left, right) => left.size - right.size);
  check("count", files.length === 2);
  check("names", files[0].name === "one.part" && files[1].name === "Grüße.txt");
  check("sizes", files[0].size === 3 && files[1].size === 70);
  check(
    "times",
    files.every((file) => Math.abs(file.modified - before) < 5000)
  );
  folder.remove("one.part");
  check("removed", folder.list().length === 1);
  folder.remove("Grüße.txt");
  folder.close();
  let refused = false;
  try {
    folder.list();
  } catch {
    refused = true;
  }
  check("closed", refused);
}

look(workspace("list-test"));
look(fileLibrary("list-test"));
print("a folder lists its files with size and time");
