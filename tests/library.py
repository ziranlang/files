"""Checks browser file libraries across reloads: python3 modules/files/tests/library.py"""

import os
import pathlib
import subprocess
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[2]


def main() -> int:
    environment = {**os.environ, "ZIRAN_ROOT": str(ROOT)}
    if len(environment.get("TMPDIR", "")) > 70:
        # Chromium keeps a control socket under TMPDIR and refuses longer paths.
        environment["TMPDIR"] = "/tmp"
    with tempfile.TemporaryDirectory(prefix="files-library-") as folder:
        built = subprocess.run(
            [ROOT / "build/ziran-compile", "build", HERE / "library.ts", "--target", "web",
             "-o", pathlib.Path(folder) / "index"],
            cwd=ROOT, env=environment, capture_output=True, text=True)
        if built.returncode:
            raise SystemExit(built.stderr)
        subprocess.run(["node", HERE / "library.mjs", folder], cwd=ROOT, check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
