"""Saves a file of a program from the browser: python3 modules/files/tests/export.py"""

import os
import pathlib
import subprocess
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[2]


def main() -> int:
    environment = {**os.environ, "ZIRAN_ROOT": str(ROOT)}
    with tempfile.TemporaryDirectory(prefix="files-export-") as folder:
        built = subprocess.run(
            [ROOT / "build/ziran-compile", "build", HERE / "export.ts", "--target", "web",
             "-o", pathlib.Path(folder) / "index"],
            cwd=ROOT, env=environment, capture_output=True, text=True)
        if built.returncode:
            raise SystemExit(built.stderr)
        subprocess.run(["node", HERE / "export.mjs", folder], cwd=ROOT, check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
