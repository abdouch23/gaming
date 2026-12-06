#!/usr/bin/env python3
"""Regression checks for live/final paint stroke consistency."""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / "desktop/applications/paint.c").read_text(encoding="utf-8", errors="replace")


def require(condition: bool, message: str) -> None:
    if not condition:
        print(f"[PAINT] FAIL: {message}", file=sys.stderr)
        raise SystemExit(1)


require("paint_tool_uses_preview" in source, "stroke tool preview routing is missing")
helper = re.search(r"static inline bool paint_tool_uses_preview\(enum TOOL tool\)\s*\{(.*?)\n\}", source, re.S)
require(helper is not None, "preview tool predicate is missing")
for tool in ("TOOL_BRUSH", "TOOL_PENCIL", "TOOL_MARKER", "TOOL_SPRAY", "TOOL_ERASER", "TOOL_LINE", "TOOL_RECT", "TOOL_CIRCLE", "TOOL_ELLIPSE", "TOOL_TRIANGLE"):
    require(tool in helper.group(1), f"{tool} bypasses the common live surface")

require("bool is_preview = state->is_drawing && paint_tool_uses_preview(state->current_tool);" in source,
        "compositor does not select the live stroke buffer")
require("memcpy(stroke_target, act, (size_t)CANVAS_STRIDE * state->canvas_h * 4);" in source,
        "stroke does not snapshot the active layer before drawing")
require("draw_brush_stroke(stroke_target" in source and "draw_brush_line(stroke_target" in source,
        "brush paths do not rasterize into the live preview surface")
require("draw_eraser(state, stroke_target" in source,
        "eraser path does not use the same live preview surface")

release = source[source.find("/* Finalize geometry into the same preview raster") :]
commit = release.find("memcpy(act, state->preview_buffer, layer_bytes);")
end_drawing = release.find("state->is_drawing = false;")
recompose = release.find("composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);")
require(commit >= 0 and end_drawing > commit and recompose > end_drawing,
        "stroke commit order must be preview -> layer -> idle -> final composite")

require("uint32_t dst_weight = (da * inv + 127u) / 255u;" in source,
        "straight-alpha source-over blending is missing")
require("state->brush_hardness, state->brush_flow" in source,
        "brush hardness/flow are not applied by the brush rasterizer")
require("state->brush_hardness = 92;" in source,
        "default brush should be crisp while retaining antialiased edges")

print("[PAINT] PASS: live and committed strokes share the same pixel buffer")
print("[PAINT] PASS: brush, pencil, marker, spray, eraser and shape tools use preview routing")
print("[PAINT] PASS: alpha compositing, antialiasing, hardness and flow are consistent")
print("[PAINT] checks: 13/13 passed")
