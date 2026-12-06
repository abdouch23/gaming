#!/usr/bin/env python3
"""Contract check for the generated Mesa Gen7 command packers.

Verifies both committed headers are byte-identical to the recorded hashes and
still contain the Ivy Bridge instructions the driver relies on.
"""
import hashlib
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
GEN = ROOT / "third_party/mesa-genxml/generated"
SUMS = GEN / "SHA256SUMS"

REQUIRED_FULL = [
    "GFX7_MEDIA_OBJECT_pack",
    "GFX7_PIPE_CONTROL_pack",
    "GFX7_STATE_BASE_ADDRESS_pack",
    "GFX7_MEDIA_VFE_STATE_pack",
    "GFX7_MEDIA_INTERFACE_DESCRIPTOR_LOAD_pack",
    "GFX7_PIPELINE_SELECT_pack",
]
REQUIRED_MIN = REQUIRED_FULL


def main() -> int:
    fail = 0
    if not SUMS.is_file():
        print("FAIL mesa-genxml: SHA256SUMS missing")
        return 1

    expected = {}
    for line in SUMS.read_text().splitlines():
        line = line.strip()
        if line:
            digest, name = line.split(None, 1)
            expected[name] = digest

    for name, required in (("gen70_pack.h", REQUIRED_FULL),
                           ("gen70_pack_min.h", REQUIRED_MIN)):
        path = GEN / name
        if not path.is_file():
            print(f"FAIL mesa-genxml: {name} missing")
            fail += 1
            continue
        actual = hashlib.sha256(path.read_bytes()).hexdigest()
        want = expected.get(name)
        if actual != want:
            print(f"FAIL mesa-genxml: {name} sha256 {actual} != {want}")
            fail += 1
        else:
            print(f"PASS mesa-genxml: {name} sha256 {actual}")

        text = path.read_text(errors="replace")
        for sym in required:
            if sym not in text:
                print(f"FAIL mesa-genxml: {name} missing {sym}")
                fail += 1
        print(f"PASS mesa-genxml: {name} symbols")

    print("mesa-genxml checks: " + ("PASS" if fail == 0 else f"{fail} FAILED"))
    return 1 if fail else 0


if __name__ == "__main__":
    sys.exit(main())
