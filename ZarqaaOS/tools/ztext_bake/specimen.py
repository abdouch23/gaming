#!/usr/bin/env python3
"""Emit the specimen layout for the harness (in.txt) and the matching Chromium page (ref.html).
usage: specimen.py out_dir"""
import os, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
FONTS = os.path.join(ROOT, "gui", "fonts")
# id, css weight, px, family file, asc, desc(px, as baked)
F = [(0, 400, 11, "Inter-Regular"), (1, 400, 12, "Inter-Regular"), (2, 400, 13, "Inter-Regular"),
     (3, 600, 13, "Inter-SemiBold"), (4, 700, 13, "Inter-Bold"), (5, 400, 16, "Inter-Regular"),
     (6, 700, 24, "Inter-Bold"), (7, 300, 48, "InterDisplay-Light"), (8, 300, 72, "InterDisplay-Light")]
PARA = "Orbit Home keeps your archives, workspaces and sessions close at hand."
W, H = 760, 900


def main(out):
    os.makedirs(out, exist_ok=True)
    rows, y = [], 0
    for fid, wt, px, fam in F:
        y += int(px * 1.5) + 8
        if fid == 8:
            rows.append((fid, 20, y, 0, "04:06 PM", px, wt)); y += 6
            continue
        rows.append((fid, 20, y, 0, "ZARQAA  Archives  Orbit Home  04:06 PM", px, wt))
        if fid <= 4:
            y += px + 6
            rows.append((fid, 20, y, int(px * 0.10 * 256), "WORKSPACE \u00b7 ORBIT ONE", px, wt))
            y += px + 6
            rows.append((fid, 20, y, 0, PARA, px, wt))
    with open(os.path.join(out, "in.txt"), "w") as f:
        for fid, x, by, ls, t, px, wt in rows:
            f.write("%d %d %d %d ffffff %s\n" % (fid, x, by, ls, t))
    css = "".join("@font-face{font-family:'%s';src:url('file://%s/%s.ttf');font-weight:%d}\n" % (fam, FONTS, fam, wt)
                  for _, wt, _, fam in {(a, b, c, d) for a, b, c, d in F} if True) if False else ""
    seen = set()
    for _, wt, _, fam in F:
        if (fam, wt) in seen: continue
        seen.add((fam, wt))
        css += "@font-face{font-family:'%s';src:url('file://%s/%s.ttf');font-weight:%d}\n" % (fam, FONTS, fam, wt)
    body = ""
    fam_of = {fid: fam for fid, _, _, fam in F}
    for fid, x, by, ls, t, px, wt in rows:
        asc = {11: 11, 12: 12, 13: 13, 16: 16, 24: 24, 48: 48, 72: 72}[px]
        # line-height = content box so baseline sits at top + ascent (Inter ascent .96875em)
        a = round(px * 0.96875); d = round(px * 0.2412)
        body += ("<div style=\"position:absolute;left:%dpx;top:%dpx;white-space:pre;font:%d %dpx/%dpx '%s';"
                 "letter-spacing:%.3fpx;color:#fff;font-kerning:normal\">%s</div>\n"
                 % (x, by - a, wt, px, a + d, fam_of[fid], ls / 256.0, t.replace("&", "&amp;")))
    html = ("<!doctype html><meta charset=utf-8><style>%sbody{margin:0;background:#0a1231;width:%dpx;height:%dpx;"
            "position:relative;overflow:hidden}</style>%s" % (css, W, H, body))
    open(os.path.join(out, "ref.html"), "w").write(html)
    print(W, H)


main(sys.argv[1])
