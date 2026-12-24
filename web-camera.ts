// On memory-constrained phones opening a second application for the camera
// can evict the browser and lose the pending selection. Keep the live preview
// here, behind an explicit choice, and never request audio or gallery access.
const labels: Record<string, [string, string]> = {
  en: ["Camera", "Choose photos"],
  de: ["Kamera", "Fotos auswählen"],
  es: ["Cámara", "Elegir fotos"],
  ar: ["الكاميرا", "اختيار الصور"],
  fr: ["Appareil photo", "Choisir des photos"],
  pt: ["Câmera", "Escolher fotos"],
  it: ["Fotocamera", "Scegli foto"]
};

export function cameraAvailable() {
  return (
    typeof HTMLDialogElement !== "undefined" &&
    typeof HTMLDialogElement.prototype.showModal === "function" &&
    typeof navigator.mediaDevices?.getUserMedia === "function" &&
    matchMedia("(pointer: coarse)").matches
  );
}

export function choosePhoto(
  q: { title: string; confirm: string; cancel: string; edge: number },
  signal: AbortSignal,
  files: () => void,
  capture: (frame: ImageBitmap) => void,
  cancel: () => void,
  fail: (error: unknown) => void
) {
  const dialog = document.createElement("dialog");
  Reflect.set(dialog, Symbol.for("ziran.web.hostNode"), true);
  dialog.setAttribute("aria-label", q.title);
  dialog.style.cssText =
    "box-sizing:border-box;width:min(92vw,28rem);padding:18px;border:0;border-radius:20px;box-shadow:0 12px 60px #0006;color-scheme:light dark;background:Canvas;color:CanvasText;font:500 17px system-ui;text-align:center";
  const lang = navigator.language.split("-")[0];
  const [camera, library] = labels[lang] ?? labels.en;
  const video = document.createElement("video");
  video.playsInline = true;
  video.muted = true;
  video.hidden = true;
  video.style.cssText =
    "width:100%;max-height:55vh;object-fit:contain;background:black;border-radius:12px";
  dialog.append(video);
  let stream: MediaStream | undefined;
  let closed = false;
  function close() {
    if (closed) {
      return;
    }
    closed = true;
    signal.removeEventListener("abort", close);
    document.removeEventListener("visibilitychange", hidden);
    window.removeEventListener("pagehide", dismiss);
    stream?.getTracks().forEach((track) => track.stop());
    video.srcObject = null;
    dialog.close();
    dialog.remove();
  }
  function dismiss() {
    if (closed) {
      return;
    }
    close();
    cancel();
  }
  function hidden() {
    if (document.hidden && stream) {
      dismiss();
    }
  }
  function failed(e: unknown) {
    if (closed) {
      return;
    }
    close();
    fail(e);
  }
  function button(label: string, action: () => void) {
    const element = document.createElement("button");
    element.type = "button";
    element.textContent = label;
    element.style.cssText =
      "width:100%;min-height:48px;margin:5px 0;padding:8px;border:0;border-radius:12px;font:inherit;background:ButtonFace;color:ButtonText";
    element.onclick = action;
    dialog.append(element);
    return element;
  }
  const shutter = button(q.confirm, async () => {
    shutter.disabled = true;
    try {
      const frame = await createImageBitmap(video);
      if (closed) {
        return frame.close();
      }
      close();
      capture(frame);
    } catch (e) {
      failed(e);
    }
  });
  shutter.hidden = true;
  shutter.style.cssText += ";background:#14665c;color:white";
  const start = button(camera, async () => {
    start.disabled = true;
    try {
      const live = await navigator.mediaDevices.getUserMedia({
        video: {
          facingMode: { ideal: "environment" },
          width: { ideal: Math.min(q.edge, 1920) },
          height: { ideal: Math.min(q.edge, 1440) }
        },
        audio: false
      });
      if (closed || document.hidden) {
        live.getTracks().forEach((track) => track.stop());
        dismiss();
        return;
      }
      stream = live;
      live.getVideoTracks()[0].addEventListener("ended", dismiss, { once: true });
      video.srcObject = live;
      video.hidden = false;
      await video.play();
      if (closed) {
        return;
      }
      start.hidden = select.hidden = true;
      shutter.hidden = false;
      shutter.focus();
    } catch (e) {
      failed(e);
    }
  });
  const select = button(library, () => {
    close();
    files();
  });
  button(q.cancel, dismiss).style.background = "transparent";
  signal.addEventListener("abort", close, { once: true });
  dialog.oncancel = dismiss;
  document.addEventListener("visibilitychange", hidden);
  window.addEventListener("pagehide", dismiss);
  document.body.append(dialog);
  try {
    dialog.showModal();
  } catch (e) {
    failed(e);
  }
}
