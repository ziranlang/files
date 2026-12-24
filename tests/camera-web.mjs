// Exercise the touch picker with Chromium's generated video, never a real camera.
import assert from "node:assert/strict";
import { chromium } from "playwright-core";
import { build } from "esbuild";

const bundle = await build({
  entryPoints: [new URL("../web.ts", import.meta.url).pathname],
  bundle: true,
  write: false,
  format: "iife",
  globalName: "provider"
});
const browser = await chromium.launch({
  executablePath: process.env.CHROMIUM ?? "/usr/bin/chromium",
  args: ["--use-fake-device-for-media-stream", "--use-fake-ui-for-media-stream"]
});
try {
  const page = await browser.newPage({ hasTouch: true, locale: "en-US" });
  page.setDefaultTimeout(8000);
  await page.route("https://photos.test/", (route) =>
    route.fulfill({ contentType: "text/html", body: "<!doctype html>" })
  );
  await page.goto("https://photos.test/");
  await page.addScriptTag({ content: bundle.outputFiles[0].text });
  await page.evaluate(() => {
    window.written = new Map();
    const writer = (_root, name) => {
      const parts = [];
      return {
        write: (part) => parts.push(new Uint8Array(part)),
        finish: () => window.written.set(name, new Blob(parts)),
        abort() {}
      };
    };
    window.files = window.provider.prepare({ native: () => writer });
    window.request = {
      op: "photos",
      title: "Photos",
      confirm: "Add",
      cancel: "Cancel",
      types: ["image/*"],
      root: "/data",
      count: 20,
      edge: 640,
      preview: 128,
      quality: 85
    };
    window.call = (q) => JSON.parse(window.files.call(JSON.stringify(q)));
    const media = navigator.mediaDevices;
    const get = media.getUserMedia.bind(media);
    window.tracks = [];
    media.getUserMedia = async (q) => {
      if (q.audio !== false) {
        throw Error("Unexpected microphone request");
      }
      if (window.deny) {
        throw new DOMException("Denied", "NotAllowedError");
      }
      const stream = await get(q);
      window.tracks.push(...stream.getTracks());
      if (window.delay) {
        await new Promise((done) => {
          window.release = done;
        });
      }
      return stream;
    };
  });
  const start = async () => {
    await page.evaluate(() => {
      window.id = window.call(window.request).id;
    });
    await page.getByRole("dialog", { name: "Photos" }).waitFor();
  };
  const click = (name) => page.getByRole("button", { name, exact: true }).click();
  const poll = async () => {
    await page.waitForFunction(() => {
      window.reply = window.call({ op: "poll", id: window.id });
      return window.reply.state !== "pending";
    });
    return page.evaluate(() => window.reply);
  };
  const closed = async () => {
    await page.waitForFunction(
      () =>
        !document.querySelector("dialog,input[type=file]") &&
        window.tracks.every((t) => t.readyState === "ended")
    );
  };
  await start();
  const picker = page.waitForEvent("filechooser");
  await click("Choose photos");
  const chooser = await picker;
  assert(chooser.isMultiple());
  assert.equal(await chooser.element().getAttribute("accept"), "image/*");
  assert.equal(await page.evaluate(() => window.tracks.length), 0);
  await chooser.setFiles([]);
  assert.equal((await poll()).state, "cancelled");
  await closed();
  await start();
  await click("Camera");
  await click("Add");
  const result = await poll();
  assert.equal(result.state, "done");
  assert.equal(result.photos.length, 1);
  await closed();
  for (const [kind, edge] of [
    ["photo", 640],
    ["preview", 128]
  ]) {
    const item = result.photos[0][kind];
    const actual = await page.evaluate(async (name) => {
      const blob = window.written.get(name);
      const digest = new Uint8Array(
        await crypto.subtle.digest("SHA-256", await blob.arrayBuffer())
      );
      const file =
        Array.from(digest, (b) => b.toString(16).padStart(2, "0")).join("") + ".jpg";
      const image = await createImageBitmap(blob);
      const { width, height } = image;
      image.close();
      return { file, width, height, bytes: blob.size };
    }, item.file);
    assert.deepEqual(actual, item);
    assert.equal(Math.max(actual.width, actual.height), edge);
  }
  await start();
  await click("Camera");
  await page.getByRole("button", { name: "Add" }).waitFor();
  await click("Cancel");
  assert.equal((await poll()).state, "cancelled");
  await closed();
  await start();
  await page.evaluate(() => {
    window.deny = true;
  });
  await click("Camera");
  assert.deepEqual(await poll(), { state: "error", error: "permission" });
  await closed();
  await start();
  await page.evaluate(() => {
    window.deny = false;
    window.delay = true;
  });
  await click("Camera");
  await page.waitForFunction(() => typeof window.release === "function");
  await page.evaluate(() => {
    window.files.dispose();
    window.release();
  });
  await closed();
  assert.equal(await page.evaluate(() => window.written.size), 2);
  console.log(
    "Touch photos passed: file picker, capture, preview, cancellation, denial and late permission."
  );
} finally {
  await browser.close();
}
