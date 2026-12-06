/*
 * ZarqaaOS GUI Policy
 * Central geometry and interaction rules shared by the desktop and WM.
 * Keep visual metrics and hit-test metrics in this file, not scattered literals.
 */
#ifndef DESKTOP_GUI_POLICY_H
#define DESKTOP_GUI_POLICY_H

#define GUI_TOP_BAR_HEIGHT             76
#define GUI_TITLEBAR_HEIGHT            52
#define GUI_COMPOSITOR_TOPBAR_HEIGHT   72
#define GUI_ZSR_TITLEBAR_HEIGHT        52
#define GUI_ZSR_WINDOW_TOP_GAP          4
#define GUI_ZSR_CONTROL_FIRST_CENTER   25
#define GUI_ZSR_CONTROL_STEP           32
#define GUI_ZSR_CONTROL_HIT_RADIUS     13
#define GUI_ZSR_CHROME_RADIUS          24
#define GUI_ZSR_SHADOW_BLUR            48
#define GUI_ZSR_SHADOW_OFFSET_Y         26
/* Desktop grid: 94px cells at (34,110); the 58px tile sits 10px below the cell top. */
#define GUI_DESKTOP_GRID_X             34
#define GUI_DESKTOP_GRID_Y            110
#define GUI_DESKTOP_CELL_W             94
#define GUI_DESKTOP_CELL_H            104
#define GUI_DESKTOP_CELL_PAD           10
#define GUI_DESKTOP_ROW_GAP            22
#define GUI_DESKTOP_ICON_X             (GUI_DESKTOP_GRID_X + (GUI_DESKTOP_CELL_W - GUI_DESKTOP_ICON_SIZE) / 2)
#define GUI_DESKTOP_ICON_SIZE          58
#define GUI_DESKTOP_ICON_RADIUS        20
#define GUI_DESKTOP_ICON_VERTICAL_GAP  (GUI_DESKTOP_CELL_H + GUI_DESKTOP_ROW_GAP - GUI_DESKTOP_ICON_SIZE)
#define GUI_DESKTOP_ICON_HIT_WIDTH     GUI_DESKTOP_CELL_W
#define GUI_DESKTOP_ICON_HIT_HEIGHT    GUI_DESKTOP_CELL_H
#define GUI_DESKTOP_ICON_TOP           (GUI_DESKTOP_GRID_Y + GUI_DESKTOP_CELL_PAD)
#define GUI_WINDOW_EDGE_MARGIN         10
#define GUI_WINDOW_MIN_WIDTH           280
#define GUI_WINDOW_MIN_HEIGHT          180
#define GUI_WINDOW_MAX_BUFFER_BYTES    (64U * 1024U * 1024U)
/* Floating top bar pill and ZSR dock pill (compositor). */
#define GUI_ZSR_TOPBAR_PILL_TOP        18
#define GUI_ZSR_TOPBAR_PILL_HEIGHT     48
#define GUI_ZSR_TOPBAR_PILL_MAX_WIDTH 760
#define GUI_ZSR_TOPBAR_PILL_RADIUS     20
#define GUI_ZSR_DOCK_BOTTOM            20
#define GUI_ZSR_DOCK_ITEM              55
#define GUI_ZSR_DOCK_ITEM_RADIUS       18
#define GUI_ZSR_DOCK_GAP               11
#define GUI_ZSR_DOCK_PAD_X             13
#define GUI_ZSR_DOCK_PAD_Y             10
#define GUI_ZSR_DOCK_RADIUS            25
#define GUI_ZSR_DOCK_LIFT              15
#define GUI_ZSR_CONTROL_SIZE           23
#define GUI_ZSR_CONTROL_RADIUS          8
#define GUI_ZSR_CONTROL_GAP             9
#define GUI_ZSR_CONTROL_RIGHT_PAD      14
#define GUI_ZSR_CHIP_SIZE              28
#define GUI_ZSR_CHIP_RADIUS            10
#define GUI_DOCK_ICON_SPACING          85
#define GUI_DOCK_PANEL_HEIGHT          70
#define GUI_DOCK_RESERVED_BOTTOM       100
/* Lowest y a window's content bottom may reach: above the dock pill, its gap and the chrome pad. */
#define GUI_WINDOW_BOTTOM_LIMIT(sh)    ((sh) - GUI_DOCK_RESERVED_BOTTOM - GUI_WINDOW_DOCK_GAP - GUI_WINDOW_EDGE_MARGIN)
#define GUI_WINDOW_DOCK_GAP             6
#define GUI_DOCK_BOTTOM_ANCHOR         135
#define GUI_POINTER_DRAG_THRESHOLD     5
#define GUI_WINDOW_SNAP_EDGE            8
#define GUI_WINDOW_SNAP_CENTER_GUTTER    4
#define GUI_WINDOW_CENTERING_GAP         10

/* Titlebar buttons are drawn and hit-tested using the same center offsets. */
#define GUI_TITLE_BUTTON_HALF_HIT      11
#define GUI_TITLE_MINIMIZE_OFFSET      101
#define GUI_TITLE_CLOSE_OFFSET         75
#define GUI_TITLE_MAXIMIZE_OFFSET      49

/* Top-bar search panel: drawing and hit-testing must use these same metrics. */
#define GUI_SEARCH_BAR_X               165
#define GUI_SEARCH_BAR_Y                22
#define GUI_SEARCH_BAR_WIDTH           210
#define GUI_SEARCH_BAR_HEIGHT           34
#define GUI_SEARCH_ICON_CENTER_X       183
#define GUI_SEARCH_ICON_CENTER_Y        34
#define GUI_SEARCH_TEXT_X              200
#define GUI_SEARCH_TEXT_Y               32
#define GUI_SEARCH_CHAR_WIDTH            8
#define GUI_SEARCH_DROPDOWN_Y           65
#define GUI_SEARCH_DROPDOWN_WIDTH      300
#define GUI_SEARCH_ITEM_HEIGHT          44
#define GUI_SEARCH_MAX_RESULTS          10

/* Keep a useful portion of a normal window visible during pointer dragging. */
#define GUI_WINDOW_MIN_VISIBLE_X       96
#define GUI_WINDOW_MIN_VISIBLE_Y       48

#endif /* DESKTOP_GUI_POLICY_H */
