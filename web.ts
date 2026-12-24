import { cameraAvailable, choosePhoto } from "./web-camera.ts";

// Browser host provider; guest code has no DOM or file handle access.
export function prepare(host?: { native(name: string): (...args: any[]) => any }) {
  type ImportWriter = {
    write(bytes: number[]): void;
    finish(): void;
    abort(): void;
  };
  type ExportReader = {
    size(): number;
    read(offset: number, maxBytes: number): number[];
    close(): void;
  };
  type Job = {
    id: number;
    cancelled: boolean;
    result?: object;
    input?: HTMLInputElement;
    entries?: File[];
    writer?: any;
    editor?: AbortController;
    importer?: ImportWriter;
    ready?: number;
    count?: number;
  };
  let folder: Job | undefined;
  const pick = (globalThis as any).ziranPickText;
  let next = 0,
    job: Job | undefined,
    closed = false;
  const error = (error: string) => ({ state: "error", error });
  const bytes = (text: string) => new TextEncoder().encode(text);
  const text = (v: any, max: number, nul = false) =>
    typeof v === "string" &&
    bytes(v).length <= max &&
    new TextDecoder("utf-8", { ignoreBOM: true }).decode(bytes(v)) === v &&
    (nul || !v.includes("\0"));
  const basename = (name: any) =>
    text(name, 255) &&
    !!name &&
    ![".", ".."].includes(name) &&
    !/[\x00-\x1f\x7f/\\]/.test(name);
  function valid(q: any): boolean {
    if (
      !text(q.title, 256) ||
      !q.title ||
      !text(q.confirm, 256) ||
      !q.confirm ||
      !text(q.cancel, 256) ||
      !q.cancel ||
      !Array.isArray(q.types) ||
      q.types.length < 1 ||
      q.types.length > 8 ||
      !q.types.every(
        (v: any) =>
          typeof v === "string" &&
          v.length <= 127 &&
          /^[a-z0-9!#$&^_.+*\-]+\/[a-z0-9!#$&^_.+*\-]+$/i.test(v)
      )
    ) {
      return false;
    }
    if (q.op === "import" || q.op === "importStream" || q.op === "export") {
      return (
        basename(q.name) &&
        (q.op !== "export" || basename(q.suggested)) &&
        text(q.root, 4096) &&
        q.root.startsWith("/") &&
        q.root.length > 1 &&
        q.root
          .slice(1)
          .split("/")
          .every((part: string) => !!part && part !== "." && part !== "..") &&
        Number.isInteger(q.maxBytes) &&
        q.maxBytes >= 1 &&
        q.maxBytes <= (q.op === "import" ? 67108864 : 2147483647)
      );
    }
    if (q.op === "folder") {
      return true;
    }
    const between = (n: any, min: number, max: number) =>
      Number.isInteger(n) && n >= min && n <= max;
    if (q.op === "photos") {
      return (
        text(q.root, 4096) &&
        between(q.count, 1, 20) &&
        between(q.edge, 64, 4096) &&
        between(q.preview, 32, 4096) &&
        between(q.quality, 1, 100)
      );
    }
    return q.op === "open"
      ? Number.isInteger(q.maxBytes) && q.maxBytes >= 1 && q.maxBytes <= 1048576
      : basename(q.name) && text(q.text, 1048576, true);
  }
  function settle(t: Job, result: object) {
    t.input?.remove();
    t.input = undefined;
    t.writer = undefined;
    t.importer?.abort();
    t.importer = undefined;
    if (job !== t) {
      return;
    }
    if (t.cancelled || closed) {
      job = undefined;
    } else {
      t.result = result;
    }
  }
  function failure(e: any): object {
    return e?.name === "AbortError"
      ? { state: "cancelled" }
      : error(
          ["SecurityError", "NotAllowedError"].includes(e?.name) ? "permission" : "io"
        );
  }
  async function editor(q: any, t: Job) {
    t.editor = new AbortController();
    try {
      settle(t, await pick(q, t.editor.signal));
    } catch (e) {
      settle(t, failure(e));
    } finally {
      q.text = "";
    }
  }
  async function readText(file: File, maxBytes: number, t: Job) {
    try {
      const data = await file.slice(0, maxBytes + 1).arrayBuffer();
      if (data.byteLength > maxBytes) {
        settle(t, error("size"));
        return;
      }
      let contents: string;
      try {
        contents = new TextDecoder("utf-8", {
          fatal: true,
          ignoreBOM: true
        }).decode(data);
      } catch {
        settle(t, error("utf8"));
        return;
      }
      settle(t, { state: "done", name: file.name, text: contents });
    } catch (e) {
      settle(t, failure(e));
    }
  }
  /** Draws IMAGE no longer than EDGE and writes it as a JPEG. */
  async function store(image: ImageBitmap, q: any, edge: number, t: Job) {
    const scale = Math.min(1, edge / Math.max(image.width, image.height));
    const canvas = document.createElement("canvas");
    Reflect.set(canvas, Symbol.for("ziran.web.hostNode"), true);
    const width = (canvas.width = Math.max(1, Math.round(image.width * scale)));
    const height = (canvas.height = Math.max(1, Math.round(image.height * scale)));
    const context = canvas.getContext("2d")!;
    // White shows through transparent parts, as on paper.
    context.fillStyle = "#fff";
    context.fillRect(0, 0, width, height);
    context.imageSmoothingQuality = "high";
    context.drawImage(image, 0, 0, width, height);
    const jpeg = await new Promise<Blob | null>((done) =>
      canvas.toBlob(done, "image/jpeg", q.quality / 100)
    );
    canvas.width = canvas.height = 0;
    if (!jpeg) {
      throw Error("io");
    }
    const data = new Uint8Array(await jpeg.arrayBuffer());
    const digest = new Uint8Array(await crypto.subtle.digest("SHA-256", data));
    const hash = Array.from(digest, (b) => b.toString(16).padStart(2, "0")).join("");
    const name = `${hash}.jpg`;
    if (t.cancelled || closed) {
      throw Error("cancelled");
    }
    const writer: ImportWriter = host!.native("files.importWriter")(
      q.root,
      name,
      67108864
    );
    t.importer = writer;
    for (let at = 0; at < data.length; at += 65536) {
      writer.write(Array.from(data.subarray(at, at + 65536)));
    }
    writer.finish();
    t.importer = undefined;
    return { file: name, width, height, bytes: data.length };
  }
  async function photos(files: (File | ImageBitmap)[], q: any, t: Job) {
    const items: object[] = [];
    t.count = files.length;
    t.ready = 0;
    for (const file of files) {
      if (t.cancelled || closed) {
        break;
      }
      let image: ImageBitmap | undefined;
      try {
        if (file instanceof ImageBitmap) {
          image = file;
        } else if (file.size > 134217728) {
          items.push({ error: "size" });
          continue;
        } else {
          image = await createImageBitmap(file, { imageOrientation: "from-image" });
        }
      } catch {
        items.push({ error: "format" });
        continue;
      } finally {
        t.ready++;
      }
      try {
        items.push({
          photo: await store(image, q, q.edge, t),
          preview: await store(image, q, q.preview, t)
        });
      } catch {
        t.importer?.abort();
        t.importer = undefined;
        items.push({ error: "io" });
      } finally {
        image.close();
      }
    }
    settle(t, { state: "done", photos: items });
  }
  function open(q: any, t: Job) {
    const input = (t.input = document.createElement("input"));
    Reflect.set(input, Symbol.for("ziran.web.hostNode"), true);
    input.type = "file";
    if (q.op === "folder") {
      if (!("webkitdirectory" in input)) {
        settle(t, error("unsupported"));
        return;
      }
      input.webkitdirectory = true;
    } else {
      input.accept = q.types.join(",");
      input.multiple = q.op === "photos" && q.count > 1;
    }
    input.hidden = true;
    input.addEventListener("cancel", () => settle(t, { state: "cancelled" }), {
      once: true
    });
    input.addEventListener(
      "change",
      () =>
        void (async () => {
          try {
            if (t.cancelled || closed || job !== t) {
              return;
            }
            const file = input.files?.[0];
            if (!file) {
              settle(t, { state: "cancelled" });
              return;
            }
            if (q.op === "photos") {
              await photos(Array.from(input.files!).slice(0, q.count), q, t);
              return;
            }
            if (q.op === "folder") {
              const name = file.webkitRelativePath.split("/")[0];
              t.entries = [];
              for (const item of Array.from(input.files!)) {
                if (
                  item.webkitRelativePath.split("/").length !== 2 ||
                  item.name.startsWith(".") ||
                  !text(item.name, 1024)
                ) {
                  continue;
                }
                if (t.entries.length === 1024) {
                  settle(t, error("capacity"));
                  return;
                }
                t.entries.push(item);
              }
              settle(t, {
                state: "done",
                name,
                text: "",
                names: t.entries.map((item) => item.name)
              });
              return;
            }
            if (file.size > q.maxBytes) {
              settle(t, error("size"));
              return;
            }
            if (q.op === "import" || q.op === "importStream") {
              const writer: ImportWriter = host!.native(
                q.op === "importStream"
                  ? "files.importStreamWriter"
                  : "files.importWriter"
              )(q.root, q.name, q.maxBytes);
              t.importer = writer;
              for (let offset = 0; offset < file.size; offset += 65536) {
                const end = Math.min(offset + 65536, file.size);
                const data = await file.slice(offset, end).arrayBuffer();
                if (t.cancelled || closed || job !== t) {
                  writer.abort();
                  t.importer = undefined;
                  return;
                }
                if (data.byteLength !== end - offset) {
                  throw Error("io");
                }
                writer.write(Array.from(new Uint8Array(data)));
              }
              writer.finish();
              t.importer = undefined;
              settle(t, { state: "done", name: file.name, text: "" });
              return;
            }
            await readText(file, q.maxBytes, t);
          } catch (e) {
            settle(t, failure(e));
          }
        })(),
      { once: true }
    );
    document.body.append(input);
    const select = () => {
      try {
        input.click();
      } catch (e) {
        settle(t, failure(e));
      }
    };
    if (q.op === "photos" && cameraAvailable()) {
      t.editor = new AbortController();
      choosePhoto(
        q,
        t.editor.signal,
        select,
        (frame) => void photos([frame], q, t),
        () => settle(t, { state: "cancelled" }),
        (e) => settle(t, failure(e))
      );
    } else {
      select();
    }
  }
  async function save(q: any, t: Job) {
    try {
      const handle = await (window as any).showSaveFilePicker({
        suggestedName: q.name
      });
      if (t.cancelled || closed) {
        return;
      }
      const writer = (t.writer = await handle.createWritable());
      if (t.cancelled || closed) {
        await writer.abort();
        return;
      }
      await writer.write(bytes(q.text));
      if (t.cancelled || closed) {
        await writer.abort();
        return;
      }
      await writer.close();
      settle(t, { state: "done", name: handle.name, text: "" });
    } catch (e) {
      settle(t, failure(e));
    } finally {
      q.text = "";
      if ((t.cancelled || closed) && job === t) {
        job = undefined;
      }
    }
  }
  /** Copies a file of the program to the place chosen in the browser's save dialog. Where
   * there is none the browser downloads it, and never tells how that went. */
  async function send(q: any, t: Job) {
    const ended = () => t.cancelled || closed;
    let reader: ExportReader | undefined;
    try {
      reader = host!.native("files.exportReader")(q.root, q.name) as ExportReader;
      const size = reader.size();
      if (size > q.maxBytes) {
        settle(t, error("size"));
        return;
      }
      const choose = (window as any).showSaveFilePicker;
      const handle =
        typeof choose === "function"
          ? await choose.call(window, { suggestedName: q.suggested })
          : undefined;
      if (ended()) {
        return;
      }
      const writer = handle && (t.writer = await handle.createWritable());
      const kept: Blob[] = [];
      let parts: Uint8Array<ArrayBuffer>[] = [];
      for (let offset = 0; offset < size && !ended();) {
        const part = new Uint8Array(reader.read(offset, 65536));
        if (!part.length) {
          throw Error("io");
        }
        offset += part.length;
        if (writer) {
          await writer.write(part);
          continue;
        }
        // A blob may lie on the disk; loose parts stay in memory.
        parts.push(part);
        if (parts.length === 128 || offset === size) {
          kept.push(new Blob(parts));
          parts = [];
          await new Promise((next) => setTimeout(next));
        }
      }
      if (ended()) {
        await writer?.abort();
        return;
      }
      if (writer) {
        await writer.close();
        settle(t, { state: "done", name: handle.name, text: "" });
        return;
      }
      const link = document.createElement("a");
      Reflect.set(link, Symbol.for("ziran.web.hostNode"), true);
      const address = URL.createObjectURL(new Blob(kept, { type: q.types[0] }));
      link.href = address;
      link.download = q.suggested;
      link.hidden = true;
      document.body.append(link);
      link.click();
      link.remove();
      setTimeout(() => URL.revokeObjectURL(address), 60000);
      settle(t, { state: "downloading", name: q.suggested });
    } catch (e) {
      if (t.writer) {
        await t.writer.abort().catch(() => {});
      }
      settle(t, failure(e));
    } finally {
      reader?.close();
      if (ended() && job === t) {
        job = undefined;
      }
    }
  }
  return {
    call(request: string): string {
      let q: any, result: object;
      try {
        if (request.length > 6300000) {
          return JSON.stringify(error("request"));
        }
        q = JSON.parse(request);
      } catch {
        return JSON.stringify(error("request"));
      }
      if (closed) {
        result = error("closed");
      } else if (q?.op === "cancel" && folder && folder.id === q.id) {
        folder = undefined;
        result = { state: "cancelled" };
      } else if (q?.op === "entry") {
        if (
          !Number.isInteger(q.index) ||
          q.index < 0 ||
          !Number.isInteger(q.maxBytes) ||
          q.maxBytes < 1 ||
          q.maxBytes > 1048576
        ) {
          result = error("request");
        } else if (
          job ||
          !folder ||
          folder.id !== q.id ||
          !folder.entries?.[q.index] ||
          next === 2147483647
        ) {
          result = error("unavailable");
        } else {
          const t: Job = { id: ++next, cancelled: false };
          job = t;
          void readText(folder.entries[q.index], q.maxBytes, t);
          result = { state: "started", id: t.id };
        }
      } else if (q?.op === "export" && typeof pick === "function") {
        result = error("unsupported");
      } else if (
        q?.op === "export" ||
        q?.op === "folder" ||
        q?.op === "open" ||
        q?.op === "save" ||
        q?.op === "import" ||
        q?.op === "importStream" ||
        q?.op === "photos"
      ) {
        if (!valid(q)) {
          result = error("request");
        } else if (job) {
          result = error("busy");
        } else if (next === 2147483647) {
          result = error("capacity");
        } else if (
          ["import", "importStream", "photos", "export"].includes(q.op) &&
          !host
        ) {
          result = error("unavailable");
        } else if (
          typeof pick !== "function" &&
          q.op === "save" &&
          typeof (window as any).showSaveFilePicker !== "function"
        ) {
          result = error("unavailable");
        } else {
          const t: Job = { id: ++next, cancelled: false };
          job = t;
          if (["folder", "import", "importStream", "photos"].includes(q.op)) {
            open(q, t);
          } else if (q.op === "export") {
            void send(q, t);
          } else if (typeof pick === "function") {
            void editor(q, t);
          } else if (q.op === "open") {
            open(q, t);
          } else {
            void save(q, t);
          }
          result = { state: "started", id: t.id };
        }
      } else if (
        !["poll", "cancel"].includes(q?.op) ||
        !Number.isInteger(q.id) ||
        q.id < 1 ||
        q.id > 2147483647
      ) {
        result = error("request");
      } else if (!job || job.id !== q.id || job.cancelled) {
        result = error("unknown");
      } else if (q.op === "cancel") {
        const t = job;
        t.cancelled = true;
        if (t.input || t.importer) {
          settle(t, { state: "cancelled" });
        } else if (t.result) {
          job = undefined;
        }
        t.editor?.abort();
        if (t.writer) {
          void t.writer.abort().catch(() => {});
        }
        result = { state: "cancelled" };
      } else if (job.result) {
        if (job.entries && "names" in job.result) {
          folder = job;
        }
        result = job.result;
        job = undefined;
      } else {
        result = { state: "pending", ready: job.ready, count: job.count };
      }
      return JSON.stringify(result);
    },
    dispose() {
      closed = true;
      folder = undefined;
      if (job) {
        job.cancelled = true;
        job.importer?.abort();
        job.importer = undefined;
        job.editor?.abort();
        job.input?.remove();
        if (job.writer) {
          void job.writer.abort().catch(() => {});
        }
        job = undefined;
      }
    }
  };
}
