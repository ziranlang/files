import { print } from "ziran";
import { zx_files_import_photos, zx_files_poll_photos } from "../client.c";

/* The program's side of ziran/files/photos against made-up providers. */
const labels = { title: "Photos", confirm: "Add", cancel: "Cancel" };
let asked = "";

function answer(reply: string) {
  return (request: string) => {
    asked = request;
    return reply;
  };
}

function same(what: string, value: unknown, expected: unknown) {
  if (JSON.stringify(value) !== JSON.stringify(expected)) {
    throw new Error(`${what}: ${JSON.stringify(value)}`);
  }
}

const started = answer('{"state":"started","id":4}');
const ask = (root: string, name: string, count: number, edge = 2560, quality = 85) =>
  zx_files_import_photos(started, labels, root, name, count, edge, 512, quality);

same("start", ask("/data/library", "entry", 5), { state: "started", id: 4 });
same("request", JSON.parse(asked), {
  op: "photos",
  title: "Photos",
  confirm: "Add",
  cancel: "Cancel",
  types: ["image/*"],
  root: "/data/library",
  name: "entry",
  count: 5,
  edge: 2560,
  preview: 512,
  quality: 85
});
const refused = { state: "error", error: "request" };
same("relative folder", ask("library", "entry", 5), refused);
same("path as a name", ask("/data", "../entry", 5), refused);
same("no pictures", ask("/data", "entry", 0), refused);
same("too many", ask("/data", "entry", 21), refused);
same("too large", ask("/data", "entry", 1, 5000), refused);
same("quality", ask("/data", "entry", 1, 2560, 101), refused);

const poll = (reply: string) => zx_files_poll_photos(answer(reply), 4);
const file = '{"file":"entry-0.jpg","width":2560,"height":1920,"bytes":700000}';
const small = '{"file":"entry-0-preview.jpg","width":512,"height":384,"bytes":30000}';
const picture = `{"photo":${file},"preview":${small}}`;
same("choosing", poll('{"state":"pending"}'), { state: "pending", ready: 0, count: 0 });
same("preparing", poll('{"state":"pending","ready":1,"count":3}'), {
  state: "pending",
  ready: 1,
  count: 3
});
same("cancelled", poll('{"state":"cancelled"}'), { state: "cancelled" });
same("done", poll(`{"state":"done","photos":[${picture},{"error":"format"}]}`), {
  state: "done",
  photos: [JSON.parse(picture), { error: "format" }]
});
const broken = { state: "error", error: "protocol" };
same("no list", poll('{"state":"done"}'), broken);
same("empty list", poll('{"state":"done","photos":[]}'), broken);
same("half a picture", poll(`{"state":"done","photos":[{"photo":${file}}]}`), broken);
const outside = picture.replace("entry-0.jpg", "../entry-0.jpg");
same("file outside", poll(`{"state":"done","photos":[${outside}]}`), broken);
print("the program's side of choosing photos holds");
