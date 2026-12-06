#!/usr/bin/env python3
"""Check a FAT image after a ZARQAA_FAT_SELFTEST boot (see filesystem/fat.c).

usage: tools/verify_fat_write.py IMAGE
Uses mtools to read files back and fsck.fat -n for on-disk consistency.
"""
import subprocess
import sys


def mread(img, path):
    r = subprocess.run(["mtype", "-i", img, "::" + path], capture_output=True)
    return r.stdout if r.returncode == 0 else None


def main():
    img = sys.argv[1]
    big = bytes(((i * 31 + 7) & 0xFF) for i in range(9000)) + bytes(3000) + b"TAIL"
    checks = [
        ("new file content", mread(img, "ZQNEW.TXT") == b"written by ZarqaaOS\n"),
        ("multi-cluster file + zero gap", mread(img, "ZQDIR/BIG.BIN") == big),
        ("multi-cluster file shrunk in place", mread(img, "ZQSHRINK.TXT") == b"shrunk"),
        ("deleted file is gone", mread(img, "ZQDEL.TXT") is None),
        ("existing file overwritten", mread(img, "DISK_OK.TXT") == b"rewritten\n"),
    ]
    fsck = subprocess.run(["fsck.fat", "-n", img], capture_output=True, text=True)
    checks.append(("fsck.fat -n reports no errors", fsck.returncode == 0))
    fail = 0
    for name, ok in checks:
        print(("  PASS  " if ok else "  FAIL  ") + name)
        fail |= not ok
    if fsck.returncode != 0:
        print("    fsck: " + fsck.stdout.strip().replace("\n", "\n    fsck: "))
    return 1 if fail else 0


if __name__ == "__main__":
    sys.exit(main())
