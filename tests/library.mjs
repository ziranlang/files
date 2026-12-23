/* Checks that browser file libraries keep their files and removals across
 * reloads, in Firefox and Chromium. Run by library.py. */
import { chromium, firefox } from "playwright-core";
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

function fail(what, value) {
  throw new Error(`${what}: ${JSON.stringify(value)}`);
}

async function run(name, browser) {
  const page = await browser.newPage();
  const lines = [];
  page.on("console", (message) => {
    if (message.type() === "log") {
      lines.push(message.text());
    }
  });
  page.on("pageerror", (error) => lines.push(String(error)));
  await page.goto(`http://127.0.0.1:${server.address().port}/index.html`);
  for (const expected of ["written", "checked", "cleared"]) {
    for (let at = 0; at < 3000 && lines.at(-1) !== expected; at++) {
      await page.waitForTimeout(20);
    }
    if (lines.at(-1) !== expected) {
      fail(expected, lines);
    }
    await page.reload();
  }
  if (lines.join() !== "written,checked,cleared") {
    fail("lines", lines);
  }
  await page.close();
  console.log(`files library: written, checked and cleared across reloads in ${name}`);
}

const browsers = [];
if (process.env.FIREFOX !== "0") {
  try {
    browsers.push(["Firefox", await firefox.launch()]);
  } catch {
    if (process.env.FIREFOX === "1") {
      throw new Error("Firefox is required");
    }
    console.log("files library: Firefox is unavailable here");
  }
}
if (process.env.CHROMIUM !== "0") {
  try {
    browsers.push([
      "Chromium",
      await chromium.launch({
        executablePath: process.env.CHROMIUM ?? "/usr/bin/chromium"
      })
    ]);
  } catch {
    if (process.env.CHROMIUM === "1") {
      throw new Error("Chromium is required");
    }
    console.log("files library: Chromium is unavailable here");
  }
}

try {
  for (const [name, browser] of browsers) {
    await run(name, browser);
  }
  if (!browsers.length) {
    throw new Error("no browser ran the check");
  }
} finally {
  for (const [, browser] of browsers) {
    await browser.close();
  }
  server.close();
}
