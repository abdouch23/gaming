#!/usr/bin/env python3
"""Generate a tiny-dependency PNG fallback when optional boot artwork is absent."""
from __future__ import annotations
import math
import struct
import sys
import zlib
from pathlib import Path


def chunk(kind: bytes, payload: bytes) -> bytes:
    body = kind + payload
    return struct.pack(">I", len(payload)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)


def main() -> int:
    out = Path(sys.argv[1] if len(sys.argv) > 1 else "build/iso_root/boot/boot_bg.png")
    width, height = 1280, 720
    # Matches the kernel boot card backdrop (#030712 with a centred
    # rgba(30,64,175,.26) radial glow fading out at 42% of the corner distance)
    # so the hand-off from Limine to the kernel boot screen does not flash.
    raw = bytearray()
    cx, cy = (width - 1) / 2.0, (height - 1) / 2.0
    reach = 0.42 * math.hypot(cx, cy)
    for y in range(height):
        raw.append(0)  # PNG filter: None
        for x in range(width):
            t = max(0.0, 1.0 - math.hypot(x - cx, y - cy) / reach)
            a = 0.26 * t
            r = 3 + (30 - 3) * a
            g = 7 + (64 - 7) * a
            b = 18 + (175 - 18) * a
            raw.extend((int(r + 0.5), int(g + 0.5), int(b + 0.5)))

    png = (b"\x89PNG\r\n\x1a\n" +
           chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
           chunk(b"IDAT", zlib.compress(bytes(raw), 9)) +
           chunk(b"IEND", b""))
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(png)
    print(f"[BOOT ART] generated fallback: {out} ({width}x{height})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
