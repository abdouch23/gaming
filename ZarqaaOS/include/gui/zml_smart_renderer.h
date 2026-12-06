/*
 * Zarqaa OS - ZML Smart Renderer Public Header
 * --------------------------------------------
 * Official Public API, Enums, Structs, and Types
 */

#ifndef GUI_ZML_SMART_RENDERER_H
#define GUI_ZML_SMART_RENDERER_H

#include <stdint.h>
#include <stdbool.h>
#include "zarqaa/types.h"
#include "desktop/gui_policy.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================
   1) CONFIGURATION CONSTANTS & MACROS
   ============================================================ */

#define ZSR_MAX_NODES            1024
#define ZSR_MAX_ATTRS            12
#define ZSR_MAX_DEPTH            24
#define ZSR_MAX_TAG              24
#define ZSR_MAX_ATTR_NAME        24
#define ZSR_MAX_ATTR_VALUE       96
#define ZSR_MAX_DAMAGE           32
#define ZSR_MAX_COMMANDS         4096
#define ZSR_MAX_TEXT             96

#define ZSR_MIN_WINDOW_WIDTH     GUI_WINDOW_MIN_WIDTH
#define ZSR_MIN_WINDOW_HEIGHT    GUI_WINDOW_MIN_HEIGHT

#define ZSR_TITLEBAR_HEIGHT      GUI_ZSR_TITLEBAR_HEIGHT
#define ZSR_RESIZE_MARGIN        GUI_WINDOW_EDGE_MARGIN

#define ZSR_RGBA(r, g, b, a) \
    (((uint32_t)(a) << 24) | \
     ((uint32_t)(r) << 16) | \
     ((uint32_t)(g) << 8)  | \
     ((uint32_t)(b)))

#define ZSR_RED(c)   (((c) >> 16) & 0xFF)
#define ZSR_GREEN(c) (((c) >> 8) & 0xFF)
#define ZSR_BLUE(c)  ((c) & 0xFF)
#define ZSR_ALPHA(c) (((c) >> 24) & 0xFF)

/* ============================================================
   2) BASIC TYPES & GEOMETRY
   ============================================================ */

typedef uint32_t zsr_color_t;

typedef struct {
    uint32_t *pixels;
    int width;
    int height;
    int pitch;
} zsr_surface_t;

typedef struct {
    int x;
    int y;
    int width;
    int height;
} zsr_rect_t;

typedef struct {
    int x;
    int y;
} zsr_point_t;

/* ============================================================
   3) NODE TYPES & SCENE TREE
   ============================================================ */

typedef enum {
    ZSR_NODE_UNKNOWN,
    ZSR_NODE_DESKTOP,
    ZSR_NODE_GLOW,
    ZSR_NODE_WINDOW,
    ZSR_NODE_TITLEBAR,
    ZSR_NODE_ROW,
    ZSR_NODE_COLUMN,
    ZSR_NODE_TEXT,
    ZSR_NODE_TABS,
    ZSR_NODE_TAB,
    ZSR_NODE_DOCK,
    ZSR_NODE_DOCK_ITEM,
    ZSR_NODE_ICON,
    ZSR_NODE_SPACER,
    ZSR_NODE_BOTTOM_BAR,
    ZSR_NODE_STATUS_DOT,
    ZSR_NODE_APP_SURFACE
} zsr_node_type_t;

typedef struct {
    char name[ZSR_MAX_ATTR_NAME];
    char value[ZSR_MAX_ATTR_VALUE];
} zsr_attr_t;

typedef struct zsr_node zsr_node_t;

struct zsr_node {
    zsr_node_type_t type;
    char tag[ZSR_MAX_TAG];

    zsr_attr_t attrs[ZSR_MAX_ATTRS];
    uint8_t attr_count;

    zsr_node_t *parent;
    zsr_node_t *first_child;
    zsr_node_t *last_child;
    zsr_node_t *next_sibling;

    zsr_rect_t bounds;
    zsr_rect_t old_bounds;

    bool visible;
    bool needs_layout;
    bool needs_paint;
    bool cacheable;
};

typedef struct {
    zsr_node_t nodes[ZSR_MAX_NODES];
    uint32_t node_count;
} zsr_document_t;

typedef struct {
    const char *message;
    uint32_t offset;
    uint32_t line;
    uint32_t column;
} zsr_parse_error_t;

/* ============================================================
   4) DAMAGE TRACKER
   ============================================================ */

typedef struct {
    zsr_rect_t rects[ZSR_MAX_DAMAGE];
    uint32_t count;
    bool full_redraw;
} zsr_damage_t;

/* ============================================================
   5) COMMAND LIST & OPCODES
   ============================================================ */

typedef enum {
    ZSR_CMD_FILL_RECT,
    ZSR_CMD_ROUNDED_RECT,
    ZSR_CMD_BORDER,
    ZSR_CMD_LINE,
    ZSR_CMD_TRIANGLE,
    ZSR_CMD_TEXT,
    ZSR_CMD_BLIT_BUFFER,
    ZSR_CMD_AA_ROUNDED,   /* anti-aliased rounded rect / circle fill */
    ZSR_CMD_AA_RING,      /* anti-aliased rounded border */
    ZSR_CMD_AA_LINE,      /* anti-aliased line, round caps */
    ZSR_CMD_SHADOW,       /* soft drop shadow, drawn outside rect only */
    ZSR_CMD_TTF_TEXT,     /* proportional baked-TTF text */
    ZSR_CMD_ALPHA_MASK,   /* pre-rasterized grayscale mask, never scaled */
    ZSR_CMD_RING_GAP,     /* circular ring with a notch at the top (power glyph) */
    ZSR_CMD_PAINT         /* callback paints into the surface, clipped to the command clip */
} zsr_opcode_t;

typedef struct zsr_command {
    zsr_opcode_t opcode;

    zsr_rect_t rect;
    zsr_rect_t clip;

    zsr_color_t color;
    zsr_color_t color2;

    int x0;
    int y0;
    int x1;
    int y1;

    int radius;
    int thickness;

    zsr_point_t a;
    zsr_point_t b;
    zsr_point_t c;

    char text[ZSR_MAX_TEXT];
    int text_scale;
    const uint8_t *alpha_mask;

    uint32_t *buffer;
    int buffer_width;
    int buffer_height;
    int buffer_pitch;
    /* Every source pixel has alpha 255, so the blit may copy instead of blend. */
    bool buffer_opaque;
    /* Optional per-row opaque spans (uint16 x0,x1 pairs) of a retained layer,
     * and the rectangle (screen space) that is fully opaque. */
    const uint16_t *row_spans;
    zsr_rect_t opaque_rect;

    /* ZSR_CMD_PAINT: callback and its context (rect/clip bound the painted area). */
    void (*paint_fn)(zsr_surface_t *surface, const struct zsr_command *cmd, zsr_rect_t clip);
    void *paint_user;
    /* Window that emitted this command (-1 for global overlays). The renderer
     * clips it to that window's visible fragments (occlusion culling). */
    int16_t owner;
} zsr_command_t;

typedef struct {
    zsr_command_t commands[ZSR_MAX_COMMANDS];
    uint32_t count;
} zsr_command_list_t;

/* ============================================================
   6) WINDOW STATE & COMPOSITOR
   ============================================================ */

typedef struct {
    zsr_rect_t bounds;
    zsr_rect_t previous_bounds;

    bool dragging;
    bool resize_right;
    bool resize_bottom;

    int drag_offset_x;
    int drag_offset_y;

    int start_mouse_x;
    int start_mouse_y;
    int start_width;
    int start_height;
} zsr_window_state_t;

typedef struct {
    zsr_surface_t *backbuffer;

    zsr_window_state_t main_window;

    zsr_damage_t damage;
    zsr_command_list_t commands;

    zsr_document_t document;
    zsr_node_t *root;
    zsr_parse_error_t error;
} zsr_compositor_t;

/* ============================================================
   7) PUBLIC FUNCTION PROTOTYPES
   ============================================================ */

void zsr_present(zsr_surface_t *surface);

void zsr_init(
    zsr_compositor_t *compositor,
    zsr_surface_t *backbuffer
);

void zsr_render(zsr_compositor_t *compositor);

/* Frame pacing: tick_apps runs the focused app's on_tick; draw lets the frame
 * be built and presented. Returns true when a frame was presented. */
bool zsr_render_paced(zsr_compositor_t *compositor, bool tick_apps, bool draw);
/* True when a draw-allowed call would present a frame (damage, animation). */
bool zsr_has_pending_frame(zsr_compositor_t *compositor);

/* TSC cycles per phase of the last zsr_render() call; diagnostics only. */
typedef struct {
    uint64_t gpu_wait, tick, build, render, present;
    uint64_t background;      /* wallpaper fill inside render */
    uint64_t op[16];          /* render cycles by zsr_opcode_t */
    uint32_t damage_rects;
    bool full;
    bool window_cache;        /* windows composited from cached surfaces */
} zsr_frame_phases_t;
void zsr_last_frame_phases(zsr_frame_phases_t *out);

void zsr_gpu_composite_all_windows(void);
void zsr_debug_cycle_focus(void);

void zsr_handle_mouse_down(
    zsr_compositor_t *compositor,
    int mouse_x,
    int mouse_y,
    bool right
);

void zsr_handle_mouse_move(
    zsr_compositor_t *compositor,
    int mouse_x,
    int mouse_y,
    bool left_down,
    bool right_down
);

void zsr_handle_mouse_up(zsr_compositor_t *compositor);

void zsr_request_full_redraw(zsr_compositor_t *compositor);
/* Lock screen: while active the compositor draws only the lock card and
 * swallows pointer input; zsr_lock_unlock() dismisses it (Enter key path). */
bool zsr_lock_active(void);
void zsr_lock_unlock(void);
/* Hybrid frame-cache policy: direct chrome for small damage, cached window
 * blits only after large damage persists (window drags). */
void zsr_toggle_window_cache(void);
/* Toggle the 9-slice shadow cache used by the direct path. */
void zsr_toggle_shadow_cache(void);
/* Kernel-only SIMD fill/copy microbenchmark (Ctrl+Alt+M). */
void zsr_simd_benchmark(void);
void zsr_toggle_maximize_active(zsr_compositor_t *compositor);

zsr_compositor_t *zsr_get_desktop_compositor(void);

void zsr_add_window(
    zsr_compositor_t *compositor,
    const char *title,
    int x, int y, int width, int height,
    uint32_t *buffer, int buffer_pitch
);

#ifdef __cplusplus
}
#endif

#endif /* GUI_ZML_SMART_RENDERER_H */