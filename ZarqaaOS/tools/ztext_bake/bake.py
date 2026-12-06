#!/usr/bin/env python3
"""Regenerate include/gui/ztext_fonts.h from gui/fonts/*.ttf.

Needs a host cc and `pip install uharfbuzz` (for GPOS kerning; skipped with
a warning if missing). Output is committed; the OS build never runs this.
"""
import os, subprocess, sys, tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
FONTS = os.path.join(ROOT, "gui", "fonts")
# order must match ztext_font_t
SPECS = [
    ("R11", "Inter-Regular.ttf", 11, 4, "full"),
    ("R12", "Inter-Regular.ttf", 12, 4, "full"),
    ("R13", "Inter-Regular.ttf", 13, 4, "full"),
    ("S13", "Inter-SemiBold.ttf", 13, 4, "full"),
    ("B13", "Inter-Bold.ttf", 13, 4, "full"),
    ("R16", "Inter-Regular.ttf", 16, 4, "full"),
    ("B24", "Inter-Bold.ttf", 24, 4, "full"),
    ("L48", "InterDisplay-Light.ttf", 48, 1, "full"),
    ("L72", "InterDisplay-Light.ttf", 72, 1, "clock"),
]
GAMMA_LIGHT = os.environ.get("ZT_GAMMA_LIGHT", "0.60")
GAMMA_DARK = os.environ.get("ZT_GAMMA_DARK", "1.00")


def cps():
    return [32 + i for i in range(95)] + [0xB7, 0x2026]


def kern_file(ttf, out):
    try:
        import uharfbuzz as hb
    except ImportError:
        print("warning: uharfbuzz missing, no kerning", file=sys.stderr)
        open(out, "w").close()
        return
    face = hb.Face(hb.Blob.from_file_path(ttf))
    font = hb.Font(face)
    feats = {"kern": True, "liga": False, "calt": False, "clig": False}

    def adv(s):
        buf = hb.Buffer(); buf.add_str(s); buf.guess_segment_properties()
        hb.shape(font, buf, feats)
        return buf.glyph_positions[0].x_advance
    chars = [chr(c) for c in cps()]
    single = [adv(c) for c in chars]
    with open(out, "w") as f:
        for i, a in enumerate(chars):
            for j, b in enumerate(chars):
                d = adv(a + b) - single[i]
                if d:
                    f.write("%d %d %d\n" % (i, j, d))


def main():
    out = os.path.join(ROOT, "include", "gui", "ztext_fonts.h")
    tmp = tempfile.mkdtemp()
    exe = os.path.join(tmp, "ztext_bake")
    here = os.path.dirname(os.path.abspath(__file__))
    subprocess.check_call(["cc", "-O2", "-o", exe, os.path.join(here, "ztext_bake.c"), "-lm"])
    kerns = {}
    args = []
    for name, ttf, px, nvar, cs in SPECS:
        path = os.path.join(FONTS, ttf)
        if ttf not in kerns:
            kerns[ttf] = os.path.join(tmp, ttf + ".kern")
            kern_file(path, kerns[ttf])
        args.append("%s,%s,%d,%d,%s,%s" % (name, path, px, nvar, cs, kerns[ttf]))
    subprocess.check_call([exe, out, GAMMA_LIGHT, GAMMA_DARK] + args)


if __name__ == "__main__":
    main()
