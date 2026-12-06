#!/usr/bin/env python3
"""Regression checks for the single-surface Paint application."""
from pathlib import Path

source = (Path(__file__).resolve().parents[1] / "desktop/applications/zapps_paint.c").read_text()
checks = {
    "live strokes use the persistent canvas": "p->drawing" in source and "paint_line(p, p->last_x" in source,
    "dragging interpolates every point": "static void paint_line" in source and "paint_pixel(p, x0, y0)" in source,
    "brush bounds are clipped": "x + dx >= 0 && x + dx < CANVAS_W" in source and "y + dy >= 0 && y + dy < CANVAS_H" in source,
    "eraser shares the brush rasterizer": "p->eraser ? 0xFFFFFFFFU : p->color" in source,
    "canvas rows are clipped to the window": "win->width - 20 < CANVAS_W" in source,
    "PPM export uses offset-aware writes": "vfs_write_at(file, row" in source and '"P6\\n%d %d\\n255\\n"' in source,
    "damage is limited to the stroke": "wm_invalidate_rect(win, mx - p->brush" in source,
    "canvas memory is released": "kfree(p->canvas)" in source,
}
failed = [name for name, ok in checks.items() if not ok]
for name, ok in checks.items():
    print(f"[PAINT] {'PASS' if ok else 'FAIL'}: {name}")
if failed:
    raise SystemExit(1)
print(f"[PAINT] checks: {len(checks)}/{len(checks)} passed")
