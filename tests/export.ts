import { print } from "ziran";
import { exportFile, poll } from "../transfer";
import { workspace } from "../workspace";

/* Hands a file to the browser. Run by export.py. */
const picker = {
  title: "Export",
  confirm: "Save",
  cancel: "Cancel",
  types: ["application/zip"]
};
const folder = workspace("export-test");
const file = folder.create("made.zip", 5000000);
const piece: number[] = [];
for (let i = 0; i < 65536; i++) {
  piece.push((i * 31 + (i >> 8)) & 255);
}
for (let i = 0; i < 40; i++) {
  file.write(piece);
}
file.write([1, 2, 3]);
file.finish();

function answer(state: string, text: string) {
  print(state + (text ? " " + text : ""));
}

const small = exportFile(picker, folder.root(), "made.zip", "backup.zip", 1000);
const wait = (id: number, then: () => void) => {
  const timer = setInterval(() => {
    const result = poll(id);
    if (result.state === "pending") {
      return;
    }
    clearInterval(timer);
    answer(
      result.state,
      result.state === "error"
        ? result.error
        : result.state === "done" || result.state === "downloading"
          ? result.name
          : ""
    );
    then();
  }, 10);
};

if (small.state !== "started") {
  answer(small.state, small.state === "error" ? small.error : "");
} else {
  wait(small.id, () => {
    const started = exportFile(
      picker,
      folder.root(),
      "made.zip",
      "backup.zip",
      2147483647
    );
    if (started.state === "started") {
      wait(started.id, () => print("end"));
    } else {
      answer(started.state, "");
    }
  });
}
