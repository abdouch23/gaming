#!/usr/bin/env python3
"""Compare the same calculator caption at two known frame origins in QEMU screenshots."""
import argparse
from PIL import Image, ImageChops

def caption(path, origin, width):
    x, y = map(int, origin.split(","))
    # Ignore traffic lights, rounded corners, and the cursor in the grab region.
    bounds = (x + width // 2 - 52, y + 2, x + width // 2 + 52, y + 42)
    with Image.open(path) as src:
        if not (0 <= bounds[0] < bounds[2] <= src.width and 0 <= bounds[1] < bounds[3] <= src.height):
            raise ValueError("title band outside screenshot")
        return src.convert("RGB").crop(bounds)

def luma(rgb):
    def linear(v):
        v = v / 255
        return v / 12.92 if v <= .04045 else ((v + .055) / 1.055) ** 2.4
    return sum(w * linear(v) for w, v in zip((.2126, .7152, .0722), rgb))

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("before")
    p.add_argument("after")
    p.add_argument("--from-origin", required=True, metavar="X,Y")
    p.add_argument("--to-origin", required=True, metavar="X,Y")
    p.add_argument("--frame-width", type=int, default=326)
    a = p.parse_args()
    if a.from_origin == a.to_origin:
        p.error("drag must change frame origin")
    start = caption(a.before, a.from_origin, a.frame_width)
    end = caption(a.after, a.to_origin, a.frame_width)
    if ImageChops.difference(start, end).getbbox():
        p.exit(1, "FAIL: caption changed after integer translation\n")
    colors = start.getcolors(start.width * start.height)
    background = max(colors)[1]
    ink = max((c for count, c in colors if count >= 3), key=luma)
    contrast = (luma(ink) + .05) / (luma(background) + .05)
    if contrast < 4.5:
        p.exit(1, f"FAIL: foreground/background contrast {contrast:.2f}:1\n")
    print(f"PASS: translated caption matches exactly; ink/background contrast {contrast:.2f}:1")

if __name__ == "__main__":
    main()
