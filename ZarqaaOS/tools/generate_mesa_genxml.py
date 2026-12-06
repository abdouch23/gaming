#!/usr/bin/env python3
"""Regenerate the Mesa Gen7 command packers from the vendored GenXML.

Outputs:
  third_party/mesa-genxml/generated/gen70_pack.h      (full GFX7 packer)
  third_party/mesa-genxml/generated/gen70_pack_min.h  (six commands used by the driver)
  third_party/mesa-genxml/generated/SHA256SUMS        (hashes of both)

Run from the repository root:
  python3 tools/generate_mesa_genxml.py
"""
import hashlib
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
UP = ROOT / "third_party/mesa-genxml/upstream"
OUT_DIR = ROOT / "third_party/mesa-genxml/generated"

FILES = [
    "gen_pack_header.py", "intel_genxml.py", "util.py",
    "gen70.xml", "gen60.xml", "gen50.xml", "gen45.xml", "gen40.xml",
]

MIN_SYMBOLS = ",".join([
    "MEDIA_OBJECT", "PIPE_CONTROL", "STATE_BASE_ADDRESS",
    "MEDIA_VFE_STATE", "MEDIA_INTERFACE_DESCRIPTOR_LOAD", "PIPELINE_SELECT",
])


def run_generator(tmp_path: pathlib.Path, extra_args):
    result = subprocess.run(
        [sys.executable, "gen_pack_header.py", "gen70.xml", "--pack"] + extra_args,
        cwd=tmp_path, capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(result.stderr)
    return result.stdout


def main() -> int:
    missing = [f for f in FILES if not (UP / f).is_file()]
    if missing:
        print("missing upstream inputs: " + ", ".join(missing))
        return 1

    with tempfile.TemporaryDirectory() as tmp:
        tmp_path = pathlib.Path(tmp)
        for name in FILES:
            shutil.copyfile(UP / name, tmp_path / name)
        full = run_generator(tmp_path, [])
        mini = run_generator(tmp_path, ["--include-symbols", MIN_SYMBOLS])

    if len(full) < 100_000 or len(mini) < 10_000:
        print(f"generated output too small: full={len(full)} mini={len(mini)}")
        return 1

    OUT_DIR.mkdir(parents=True, exist_ok=True)
    (OUT_DIR / "gen70_pack.h").write_text(full, encoding="utf-8")
    (OUT_DIR / "gen70_pack_min.h").write_text(mini, encoding="utf-8")

    lines = []
    for name in ("gen70_pack.h", "gen70_pack_min.h"):
        digest = hashlib.sha256((OUT_DIR / name).read_bytes()).hexdigest()
        lines.append(f"{digest}  {name}")
        print(f"{name}: {digest} ({len((OUT_DIR / name).read_bytes())} bytes)")
    (OUT_DIR / "SHA256SUMS").write_text("\n".join(lines) + "\n", encoding="ascii")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except RuntimeError as exc:
        print(exc)
        sys.exit(1)
