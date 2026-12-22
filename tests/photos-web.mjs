/* The browser provider: choose files in Chromium and compare the written JPEGs.
 * Run by photos.py --web. */
import { chromium } from "playwright-core";
import { build } from "esbuild";
import { writeFileSync } from "node:fs";
import { join } from "node:path";

const [root, ...files] = process.argv.slice(2);
const bundle = await build({
  entryPoints: [new URL("../web.ts", import.meta.url).pathname],
  bundle: true,
  write: false,
  format: "iife",
  globalName: "provider"
});
const browser = await chromium.launch({
  executablePath: process.env.CHROMIUM ?? "/usr/bin/chromium"
});
try {
  const page = await browser.newPage();
  // Checksums need a secure page.
  await page.route("https://photos.test/", (route) =>
    route.fulfill({ contentType: "text/html", body: "<!doctype html>" })
  );
  await page.goto("https://photos.test/");
  await page.addScriptTag({ content: bundle.outputFiles[0].text });
  const started = page.waitForEvent("filechooser");
  await page.evaluate(() => {
    window.written = {};
    const writer = (_root, name) => {
      const bytes = [];
      return {
        write: (part) => bytes.push(...part),
        finish: () => (window.written[name] = bytes),
        abort() {}
      };
    };
    window.files = window.provider.prepare({ native: () => writer });
    const request = {
      op: "photos",
      title: "Photos",
      confirm: "Add",
      cancel: "Cancel",
      types: ["image/*"],
      root: "/data",
      count: 20,
      edge: 2560,
      preview: 512,
      quality: 85
    };
    window.id = JSON.parse(window.files.call(JSON.stringify(request))).id;
  });
  await (await started).setFiles(files);
  await page.waitForFunction(() => {
    const reply = window.files.call(JSON.stringify({ op: "poll", id: window.id }));
    window.reply = JSON.parse(reply);
    return window.reply.state !== "pending";
  });
  const { photos } = await page.evaluate(() => window.reply);
  const written = await page.evaluate(() => window.written);
  for (const [name, bytes] of Object.entries(written)) {
    writeFileSync(join(root, name), Buffer.from(bytes));
  }
  const line = (file) => `${file.file} ${file.width} ${file.height} ${file.bytes}`;
  for (const item of photos) {
    console.log(
      item.error ? `error ${item.error}` : `${line(item.photo)} ${line(item.preview)}`
    );
  }
} finally {
  await browser.close();
}
