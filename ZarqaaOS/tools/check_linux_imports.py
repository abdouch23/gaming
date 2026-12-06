#!/usr/bin/env python3
"""Verify the vendored Linux i915 / Mesa reference files are untouched.

Every `upstream/` directory carries a `SHA256SUMS` manifest (one file per line,
`<sha256>  <filename>`). This script re-hashes each file and fails if any byte
differs from the pinned upstream commit, so a silent edit of a verbatim copy is
caught by `make check`-style CI.

It also asserts the Linux `.c`/`.h` files still carry their MIT SPDX header.
"""
import hashlib
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

UPSTREAM_DIRS = [
    ("third_party/linux-i915/upstream", "linux", True),
    ("third_party/mesa-genxml/upstream", "mesa-genxml", False),
    ("third_party/mesa/upstream", "mesa", False),
]


def sha256(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def main() -> int:
    fail = 0
    for rel, label, check_spdx in UPSTREAM_DIRS:
        d = ROOT / rel
        if not d.is_dir():
            print(f"FAIL {label}: missing {rel}")
            fail += 1
            continue
        manifest = d / "SHA256SUMS"
        if not manifest.is_file():
            print(f"FAIL {label}: missing SHA256SUMS")
            fail += 1
            continue

        expected = {}
        for line in manifest.read_text().splitlines():
            line = line.strip()
            if not line:
                continue
            digest, name = line.split(None, 1)
            expected[name] = digest

        for name, digest in sorted(expected.items()):
            path = d / name
            if not path.is_file():
                print(f"FAIL {label}/{name}: file missing")
                fail += 1
                continue
            actual = sha256(path)
            if actual != digest:
                print(f"FAIL {label}/{name}: sha256 {actual} != {digest}")
                fail += 1
                continue
            if check_spdx and path.suffix in (".c", ".h"):
                head = path.read_text(errors="replace")[:4096]
                if "SPDX-License-Identifier: MIT" not in head:
                    print(f"FAIL {label}/{name}: missing MIT SPDX header")
                    fail += 1
                    continue
            print(f"PASS {label}/{name}")

        # No unexpected files in the upstream dir (except SHA256SUMS).
        for path in sorted(d.iterdir()):
            if path.name == "SHA256SUMS":
                continue
            if path.name not in expected:
                print(f"WARN {label}/{path.name}: not listed in SHA256SUMS")

    print("linux/mesa import checks: " +
          ("PASS" if fail == 0 else f"{fail} FAILED"))
    return 1 if fail else 0


if __name__ == "__main__":
    sys.exit(main())
