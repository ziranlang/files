/* Saves a file through the browser's dialog, refuses to, and downloads it where there is
 * no dialog. Run by export.py. */
import { chromium } from "playwright-core";
import { createServer } from "node:http";
import { readFileSync } from "node:fs";
import { extname, join } from "node:path";

const root = process.argv[2];
const types = { ".html": "text/html", ".wasm": "application/wasm" };
const server = createServer((request, response) => {
  try {
    const data = readFileSync(join(root, new URL(request.url, "http://x").pathname));
    response.setHeader(
      "Content-Type",
      types[extname(request.url)] ?? "text/javascript"
    );
    response.end(data);
  } catch {
    response.writeHead(404).end();
  }
});
await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
const browser = await chromium.launch({
  executablePath: process.env.CHROMIUM ?? "/usr/bin/chromium"
});

function fail(what, value) {
  throw new Error(`${what}: ${JSON.stringify(value)}`);
}

function checkFile(what, bytes) {
  let right = bytes.length === 40 * 65536 + 3 && bytes.at(-1) === 3;
  for (let i = 0; right && i < bytes.length - 3; i++) {
    const at = i % 65536;
    right = bytes[i] === ((at * 31 + (at >> 8)) & 255);
  }
  if (!right) {
    fail(what, bytes.length);
  }
}

async function run(dialog, expected) {
  const page = await browser.newPage();
  const lines = [];
  page.on("console", (message) => {
    if (message.type() === "log") {
      lines.push(message.text());
    }
  });
  page.on("pageerror", (error) => lines.push(String(error)));
  await page.addInitScript((dialog) => {
    window.asked = [];
    window.showSaveFilePicker =
      dialog &&
      (async (options) => {
        window.asked.push(options.suggestedName);
        if (dialog === "cancel") {
          throw new DOMException("", "AbortError");
        }
        const folder = await navigator.storage.getDirectory();
        return folder.getFileHandle("chosen.zip", { create: true });
      });
  }, dialog);
  const downloads = [];
  page.on("download", (download) => downloads.push(download));
  await page.goto(`http://127.0.0.1:${server.address().port}/index.html`);
  for (let i = 0; i < 1500 && lines.at(-1) !== "end"; i++) {
    await page.waitForTimeout(20);
  }
  if (lines.join() !== expected) {
    fail(String(dialog), lines);
  }
  if (dialog === "save") {
    const bytes = await page.evaluate(async () => {
      const folder = await navigator.storage.getDirectory();
      const file = await (await folder.getFileHandle("chosen.zip")).getFile();
      return [...new Uint8Array(await file.arrayBuffer())];
    });
    checkFile("saved", bytes);
  }
  if ((await page.evaluate(() => window.asked)).some((name) => name !== "backup.zip")) {
    fail("name", dialog);
  }
  if (downloads.length !== (dialog ? 0 : 1)) {
    fail("downloads", downloads.length);
  }
  if (!dialog) {
    if (downloads[0].suggestedFilename() !== "backup.zip") {
      fail("download name", downloads[0].suggestedFilename());
    }
    checkFile("downloaded", readFileSync(await downloads[0].path()));
  }
  await page.close();
}

try {
  await run("save", "error size,done chosen.zip,end");
  await run("cancel", "error size,cancelled,end");
  await run(undefined, "error size,downloading backup.zip,end");
  console.log("files: saved, cancelled and downloaded in Chromium");
} finally {
  await browser.close();
  server.close();
}
