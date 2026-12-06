#!/usr/bin/env python3
"""Static regression checks for movable bottom dock behaviour."""
from pathlib import Path

src = Path('desktop/desktop.c').read_text(encoding='utf-8')
makefile = Path('Makefile').read_text(encoding='utf-8')

checks = {
    'dock has persistent runtime offsets':
        'static int dock_offset_x = 0;' in src and 'static int dock_offset_y = 0;' in src,
    'one geometry helper is used to draw and hit-test the dock':
        src.count('dock_panel_bounds(') >= 3,
    'dock icon targets include the horizontal offset':
        'w / 2 - total_w / 2 + dock_offset_x' in src,
    'dock panel can begin drag from empty panel area':
        'if (!over_dock_icon)' in src and 'dock_panel_pending = true;' in src,
    'drag uses a movement threshold':
        'dx * dx + dy * dy > GUI_POINTER_DRAG_THRESHOLD * GUI_POINTER_DRAG_THRESHOLD' in src,
    'dock drag is clamped to screen bounds':
        'if (new_left < min_left) new_left = min_left;' in src
        and 'if (new_top < min_top) new_top = min_top;' in src,
    'all icons move with the dock panel':
        'dock_buttons[i].current_x += shift_x;' in src
        and 'dock_buttons[i].target_x += shift_x;' in src,
    'individual icon drag is preserved':
        'drag_item_idx = i;' in src and 'dock_buttons[drag_item_idx].is_dragging = true;' in src,
    'panel press is consumed so it does not launch desktop widgets':
        'frame_left_clicked = false; /* Do not leak the press to desktop widgets. */' in src,
    'dock offsets reset during desktop initialization':
        'dock_offset_x = 0;\n    dock_offset_y = 0;' in src,
    'dock regression test is included in make check':
        'python3 tools/verify_dock_drag.py' in makefile,
}

failed = [name for name, ok in checks.items() if not ok]
for name, ok in checks.items():
    print(f"{'PASS' if ok else 'FAIL'}: {name}")
if failed:
    raise SystemExit(f"{len(failed)} dock drag regression check(s) failed")
print(f"Dock drag checks: {len(checks)}/{len(checks)} passed")
