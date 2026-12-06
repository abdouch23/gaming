#!/usr/bin/env python3
"""Compare a whole window frame between two screenshots after a translation.

Pixels inside --ignore (frame-local x,y,w,h, e.g. the pointer) are skipped.
"""
import argparse

from PIL import Image, ImageChops, ImageDraw


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("first")
    p.add_argument("second")
    p.add_argument("--from-origin", required=True, metavar="X,Y")
    p.add_argument("--to-origin", required=True, metavar="X,Y")
    p.add_argument("--size", required=True, metavar="W,H")
    p.add_argument("--ignore", action="append", default=[], metavar="X,Y,W,H")
    p.add_argument("--diff", help="write a difference mask PNG here")
    a = p.parse_args()
    w, h = map(int, a.size.split(","))
    crops = []
    for path, origin in ((a.first, a.from_origin), (a.second, a.to_origin)):
        x, y = map(int, origin.split(","))
        with Image.open(path) as im:
            crops.append(im.convert("RGB").crop((x, y, x + w, y + h)))
    mask = Image.new("L", (w, h), 255)
    for box in a.ignore:
        x, y, bw, bh = map(int, box.split(","))
        ImageDraw.Draw(mask).rectangle((x, y, x + bw - 1, y + bh - 1), fill=0)
    diff = ImageChops.difference(*crops).convert("L").point(lambda v: 255 if v else 0)
    diff = ImageChops.multiply(diff, mask)
    changed = sum(1 for v in diff.getdata() if v)
    if a.diff:
        diff.save(a.diff)
    checked = sum(1 for v in mask.getdata() if v)
    if changed:
        p.exit(1, f"FAIL: {changed} of {checked} compared pixels differ (bbox {diff.getbbox()})\n")
    print(f"PASS: all {checked} compared window pixels match after translation")


if __name__ == "__main__":
    main()
