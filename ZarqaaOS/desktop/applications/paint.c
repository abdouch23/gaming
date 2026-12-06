/*
 * Zarqaa Studio Pro - Next-Generation 2D Digital Painting System
 * Creator: Abdelhak Chabbi & AI
 *
 * Professional 2D Studio Suite:
 *   - Responsive dynamic layout engine with dynamic alignment across all resolutions & Full Screen
 *   - Zero-lag 60 FPS drawing pipeline with bitwise bit-shifted checkerboard & direct dirty-rect blits
 *   - Clean property inspectors: Size, Opacity, Flow, Spacing, Hardness sliders with dedicated readout rows
 *   - Non-overlapping tabbed docks: Color / 24-Swatch Palette, and Layers / History / Navigator
 *   - Dynamic 'Untitled' document tab expanding to 100% of available canvas workspace
 *   - 100% dynamic bounding-box hit testing (zero hardcoded click coordinates)
 */

#include "desktop/window_manager.h"
#include "kernel/heap.h"
#include "gui/graphics.h"
#include "drivers/framebuffer.h"
#include "filesystem/vfs.h"
#include "gui/dirty_rect.h"
#include "drivers/font.h"
#include "miniz.h"
#include "zarqaa/string.h"
#include "drivers/usb/usb_hid.h"

int snprintf(char *str, size_t size, const char *format, ...);
extern void zsr_toggle_maximize_active(void *compositor);
extern void *zsr_get_desktop_compositor(void);
#include "desktop/app_host.h"

static void paint_toggle_max_cb(void *unused) {
    (void)unused;
    zsr_toggle_maximize_active(zsr_get_desktop_compositor());
}

/* Maximize is a compositor operation: defer it when running on the app task. */
static void paint_toggle_maximize(void) {
    if (app_host_on_task()) app_host_defer(paint_toggle_max_cb, 0);
    else paint_toggle_max_cb(0);
}

/* Default Studio Dimensions */
#define WIN_DEFAULT_W   880
#define WIN_DEFAULT_H   540
#define TOP_BAR_H       40
#define STATUS_BAR_H    26

/* Maximum Supported Canvas Buffer Dimensions (allocated once) */
#define CANVAS_MAX_W    1024
#define CANVAS_MAX_H    800
#define CANVAS_STRIDE   1024

#define MAX_LAYERS      4
#define MAX_UNDO        4

/* Theme Colors */
/* ── Pro (AAA) dark theme ────────────────────────────────────────────────
 * Neutral near-black canvas chrome, hairline dividers, one saturated accent.
 * Values only: every surface in the app reads these, so the whole UI stays
 * consistent without touching any layout code. */
#define COLOR_BG_STUDIO     0xFF0B0D12
#define COLOR_PANEL_BG      0xFF14171F
#define COLOR_PANEL_BORDER  0xFF232833
#define COLOR_TEXT_WHITE    0xFFEDEFF3
#define COLOR_TEXT_MUTED    0xFF8B93A3
#define COLOR_ACCENT_BLUE   0xFF3B82F6
#define COLOR_ACCENT_HOVER  0xFF60A5FA
#define COLOR_BUTTON_BG     0xFF1B202A
#define COLOR_BUTTON_BORDER 0xFF2C333F

/* ── Shared UI tokens (4px grid) ── */
#define UI_GRID       4
#define UI_ROW_H      28
#define UI_PAD        8
#define UI_RADIUS     6
#define UI_HOVER      0xFF222834
#define UI_FOCUS_RING 0x803B82F6

/* One consistent chip primitive for every toolbar/toggle button: dark plate,
 * 1px hairline border, hover tint, and an accent focus ring when active. */
static void ui_chip(int x, int y, int w, int h, bool hover, bool active) {
    fb_fill_rect(x, y, w, h,
                 active ? COLOR_ACCENT_BLUE : (hover ? UI_HOVER : COLOR_BUTTON_BG));
    fb_fill_rect(x, y, w, 1, COLOR_BUTTON_BORDER);
    fb_fill_rect(x, y + h - 1, w, 1, COLOR_BUTTON_BORDER);
    fb_fill_rect(x, y, 1, h, COLOR_BUTTON_BORDER);
    fb_fill_rect(x + w - 1, y, 1, h, COLOR_BUTTON_BORDER);
    if (active) {
        fb_fill_rect(x, y, w, 1, UI_FOCUS_RING);
        fb_fill_rect(x, y + h - 1, w, 1, UI_FOCUS_RING);
    }
}

/* Bounding box helper */
struct rect {
    int x, y, w, h;
};

static inline bool point_in_rect(int px, int py, struct rect r) {
    return (px >= r.x && px < r.x + r.w && py >= r.y && py < r.y + r.h);
}

/* Tools Enum */
enum TOOL {
    TOOL_BRUSH = 0,
    TOOL_PENCIL,
    TOOL_MARKER,
    TOOL_SPRAY,
    TOOL_ERASER,
    TOOL_FILL,
    TOOL_GRADIENT,
    TOOL_LINE,
    TOOL_RECT,
    TOOL_CIRCLE,
    TOOL_ELLIPSE,
    TOOL_TRIANGLE,
    TOOL_SELECT,
    TOOL_MOVE,
    TOOL_TEXT,
    TOOL_COUNT
};

/* Layer Representation */
struct paint_layer {
    char name[16];
    uint32_t *pixels;
    bool visible;
    uint8_t opacity;
    uint8_t blend_mode; /* 0=normal,1=multiply,2=screen,3=overlay,4=add */
    bool locked;
};

/* Dynamic UI Layout Cache */
struct paint_layout {
    int win_w, win_h;
    int top_bar_h, status_bar_h;
    int content_y, content_h;

    /* Left dock */
    int tools_x, tools_w, tools_h;
    int brush_x, brush_w, brush_h;

    /* Right dock */
    int right_x, right_w, right_h;
    int color_y, color_h;
    int deck2_y, deck2_h;

    /* Workspace & Canvas */
    int ws_x, ws_y, ws_w, ws_h;
    int ruler_thick;
    int canvas_x, canvas_y, canvas_w, canvas_h;

    /* Top bar buttons */
    struct rect btn_new;
    struct rect btn_open;
    struct rect btn_save;
    struct rect btn_undo;
    struct rect btn_redo;
    struct rect btn_preset_full;
    struct rect btn_preset_1024;
    struct rect btn_preset_512;
    struct rect btn_preset_256;
    struct rect btn_zoom_out;
    struct rect btn_zoom_val;
    struct rect btn_zoom_in;
    struct rect btn_maximize;
    struct rect btn_export;

    /* Tools */
    struct rect btn_tools[TOOL_COUNT];

    /* Brush settings */
    struct rect slider_size;
    struct rect slider_opacity;
    struct rect slider_flow;
    struct rect slider_spacing;
    struct rect slider_hardness;
    struct rect btn_tips[5];
    struct rect btn_blend_mode;
    struct rect chk_size_pressure;
    struct rect chk_opacity_pressure;
    struct rect chk_angle_jitter;

    /* Color dock */
    struct rect tab_color;
    struct rect tab_palette;
    struct rect color_matrix;
    struct rect hue_bar;
    struct rect swatches[8];
    struct rect palette_grid[24];

    /* Deck 2 tabs (Layers, History, Navigator) */
    struct rect tab_layers;
    struct rect tab_history;
    struct rect tab_navigator;
    struct rect btn_layer_add;
    struct rect btn_layer_del;
    struct rect btn_layer_clear;
    struct rect layer_rows[MAX_LAYERS];
    struct rect layer_vis[MAX_LAYERS];
    struct rect hist_items[6];
};

/* State */
struct paint_state {
    struct paint_layer layers[MAX_LAYERS];
    int layer_count;
    int active_layer;

    int canvas_w;
    int canvas_h;

    uint32_t *composite_buffer;
    uint32_t *preview_buffer;

    uint32_t *undo_stack[MAX_UNDO];
    int undo_count;
    uint32_t *redo_stack[MAX_UNDO];
    int redo_count;

    enum TOOL current_tool;
    int brush_size;         /* 1..64 */
    int brush_opacity;      /* 10..100% */
    int brush_flow;         /* 10..100% */
    int brush_spacing;      /* 5..50% */
    int brush_hardness;     /* 0..100% */
    int brush_tip;          /* 0..4 */

    bool size_pressure;
    bool opacity_pressure;
    bool angle_jitter;

    int right_top_tab;      /* 0: Color, 1: Palette */
    int right_bottom_tab;   /* 0: Layers, 1: History, 2: Navigator */

    int hue;                /* 0..359 */
    int sat;                /* 0..100 */
    int val;                /* 0..100 */
    color_t current_color;
    color_t secondary_color;

    /* Caching for sat/val matrix to prevent frame drops */
    uint32_t sat_val_cache[120 * 74];
    int cached_hue;

    int zoom_percent;
    int canvas_preset;      /* 256, 512, 1024, or 0 (full/auto) */

    bool is_drawing;
    int start_x, start_y;
    int last_x, last_y;
    int mouse_cx, mouse_cy;

    /* Text tool state */
    bool text_active;
    int text_x, text_y;
    char text_buf[256];
    int text_len;

    /* Selection */
    bool has_selection;
    int sel_x, sel_y, sel_w, sel_h;
    uint32_t *clipboard;
    int clip_w, clip_h;

    /* Move tool */
    uint32_t *move_backup;
    int move_start_x, move_start_y;

    /* Symmetry & Grid */
    int symmetry_mode; /* 0=off,1=horiz,2=vert,3=radial4,4=radial8 */
    bool grid_enabled;
    int grid_size;
    bool snap_to_grid;

    uint32_t rng_seed;
    char status_toast[64];
    int active_history_idx;
};

/* Quick Color Palettes */
static const color_t quick_swatches[8] = {
    0xFFFFFFFF, 0xFFF43F5E, 0xFFEF4444, 0xFFF97316,
    0xFFEAB308, 0xFF22C55E, 0xFF06B6D4, 0xFF3B82F6
};

static const color_t artist_palette[24] = {
    0xFF000000, 0xFF1E293B, 0xFF475569, 0xFF94A3B8, 0xFFCBD5E1, 0xFFFFFFFF,
    0xFF7F1D1D, 0xFFDC2626, 0xFFEF4444, 0xFFF87171, 0xFFFCA5A5, 0xFFFEF2F2,
    0xFF78350F, 0xFFD97706, 0xFFF59E0B, 0xFFFBBF24, 0xFFFDE68A, 0xFFFFFBEB,
    0xFF14532D, 0xFF16A34A, 0xFF22C55E, 0xFF4ADE80, 0xFF86EFAC, 0xFFF0FDF4
};

/* Fast Integer Math */
static inline int int_sqrt(int n) {
    if (n <= 0) return 0;
    int x = n;
    int y = (x + 1) / 2;
    while (y < x) {
        x = y;
        y = (x + n / x) / 2;
    }
    return x;
}

static inline uint32_t fast_rand(uint32_t *seed) {
    *seed = (*seed * 1103515245 + 12345) & 0x7FFFFFFF;
    return *seed;
}

/* HSV to RGB conversion */
static color_t hsv_to_rgb(int h, int s, int v) {
    if (h < 0) h = 0; if (h >= 360) h = 359;
    if (s < 0) s = 0; if (s > 100) s = 100;
    if (v < 0) v = 0; if (v > 100) v = 100;

    if (s == 0) {
        int gray = (v * 255) / 100;
        return (gray << 16) | (gray << 8) | gray;
    }

    int c = (v * s * 255) / 10000;
    int rem = h % 120;
    int sub = (rem >= 60) ? (rem - 60) : (60 - rem);
    int x = (c * (60 - sub)) / 60;
    int m = (v * 255) / 100 - c;

    int r1 = 0, g1 = 0, b1 = 0;
    if (h < 60)       { r1 = c; g1 = x; b1 = 0; }
    else if (h < 120) { r1 = x; g1 = c; b1 = 0; }
    else if (h < 180) { r1 = 0; g1 = c; b1 = x; }
    else if (h < 240) { r1 = 0; g1 = x; b1 = c; }
    else if (h < 300) { r1 = x; g1 = 0; b1 = c; }
    else              { r1 = c; g1 = 0; b1 = x; }

    int r = r1 + m; if (r < 0) r = 0; if (r > 255) r = 255;
    int g = g1 + m; if (g < 0) g = 0; if (g > 255) g = 255;
    int b = b1 + m; if (b < 0) b = 0; if (b > 255) b = 255;

    return (r << 16) | (g << 8) | b;
}

static void update_sat_val_cache(struct paint_state *state) {
    if (state->cached_hue == state->hue) return;
    for (int py = 0; py < 74; py++) {
        int cur_v = 100 - (py * 100) / 74;
        int row = py * 120;
        for (int px = 0; px < 120; px++) {
            int cur_s = (px * 100) / 120;
            state->sat_val_cache[row + px] = hsv_to_rgb(state->hue, cur_s, cur_v) | 0xFF000000;
        }
    }
    state->cached_hue = state->hue;
}

static inline uint32_t blend_pixels(uint32_t src, uint32_t dst, uint8_t alpha) {
    if (alpha == 0) return dst;
    if (alpha == 255) return src | 0xFF000000;
    uint32_t inv_a = 255 - alpha;
    uint32_t r = (((src >> 16) & 0xFF) * alpha + ((dst >> 16) & 0xFF) * inv_a) >> 8;
    uint32_t g = (((src >> 8) & 0xFF) * alpha + ((dst >> 8) & 0xFF) * inv_a) >> 8;
    uint32_t b = ((src & 0xFF) * alpha + (dst & 0xFF) * inv_a) >> 8;
    return 0xFF000000 | (r << 16) | (g << 8) | b;
}

static inline uint32_t blend_pixels_mode(uint32_t src, uint32_t dst, uint8_t alpha, uint8_t mode) {
    if (alpha == 0) return dst;
    int sr = (src >> 16) & 0xFF, sg = (src >> 8) & 0xFF, sb = src & 0xFF;
    int dr = (dst >> 16) & 0xFF, dg = (dst >> 8) & 0xFF, db = dst & 0xFF;
    int r, g, b;
    switch (mode) {
        case 1: // multiply
            r = (sr * dr) / 255; g = (sg * dg) / 255; b = (sb * db) / 255; break;
        case 2: // screen
            r = 255 - ((255 - sr) * (255 - dr)) / 255;
            g = 255 - ((255 - sg) * (255 - dg)) / 255;
            b = 255 - ((255 - sb) * (255 - db)) / 255; break;
        case 3: { // overlay
            r = (dr < 128) ? (2 * sr * dr / 255) : (255 - 2 * (255 - sr) * (255 - dr) / 255);
            g = (dg < 128) ? (2 * sg * dg / 255) : (255 - 2 * (255 - sg) * (255 - dg) / 255);
            b = (db < 128) ? (2 * sb * db / 255) : (255 - 2 * (255 - sb) * (255 - db) / 255); break;
        }
        case 4: // add
            r = sr + dr; if (r > 255) r = 255;
            g = sg + dg; if (g > 255) g = 255;
            b = sb + db; if (b > 255) b = 255; break;
        default: // normal
            r = sr; g = sg; b = sb; break;
    }
    // Apply alpha
    if (alpha < 255) {
        r = (r * alpha + dr * (255 - alpha)) >> 8;
        g = (g * alpha + dg * (255 - alpha)) >> 8;
        b = (b * alpha + db * (255 - alpha)) >> 8;
    }
    return 0xFF000000 | (r << 16) | (g << 8) | b;
}

/* The active stroke is always composed from preview_buffer.  Committing copies
 * the exact same pixels into the active layer, so a stroke cannot change
 * appearance when the pointer is released and the window is repainted. */
static inline bool paint_tool_uses_preview(enum TOOL tool) {
    return tool == TOOL_BRUSH || tool == TOOL_PENCIL ||
           tool == TOOL_MARKER || tool == TOOL_SPRAY ||
           tool == TOOL_ERASER || tool == TOOL_LINE ||
           tool == TOOL_RECT || tool == TOOL_CIRCLE ||
           tool == TOOL_ELLIPSE || tool == TOOL_TRIANGLE;
}

/*
 * Ultra-fast Compositor using power-of-2 bitwise operations:
 * Replaces expensive idiv modulo operations with bitwise AND/XOR.
 */
static void composite_canvas(struct paint_state *state, int dx, int dy, int dw, int dh) {
    if (dx < 0) dx = 0;
    if (dy < 0) dy = 0;
    if (dx + dw > state->canvas_w) dw = state->canvas_w - dx;
    if (dy + dh > state->canvas_h) dh = state->canvas_h - dy;
    if (dw <= 0 || dh <= 0) return;

    bool is_preview = state->is_drawing && paint_tool_uses_preview(state->current_tool);

    for (int y = dy; y < dy + dh; y++) {
        int row_off = y * CANVAS_STRIDE;
        for (int x = dx; x < dx + dw; x++) {
            int idx = row_off + x;

            /* Checkered Canvas via bitwise shift & XOR (ZERO idiv instructions!) */
            uint32_t comp = (((x >> 4) ^ (y >> 4)) & 1) ? 0xFF141926 : 0xFF1A2234;
            if (((x & 15) == 0) || ((y & 15) == 0)) {
                comp = 0xFF1E283D;
            }

            for (int l = 0; l < state->layer_count; l++) {
                struct paint_layer *layer = &state->layers[l];
                if (!layer->visible) continue;

                uint32_t src = (l == state->active_layer && is_preview) ?
                    state->preview_buffer[idx] : layer->pixels[idx];
                uint32_t src_a = (src >> 24) & 0xFF;
                if (src_a == 0) continue;

                /* Fast path for opaque background layer */
                if (l == 0 && src_a == 255 && layer->opacity == 255) {
                    comp = src;
                    continue;
                }

                if (layer->opacity < 255) {
                    src_a = (src_a * layer->opacity) >> 8;
                }
                comp = blend_pixels_mode(src, comp, (uint8_t)src_a, layer->blend_mode);
            }
            state->composite_buffer[idx] = comp;
        }
    }
}

/* Undo / Redo */
static void clear_redo(struct paint_state *state) {
    for (int i = 0; i < state->redo_count; i++) {
        if (state->redo_stack[i]) {
            kfree(state->redo_stack[i]);
            state->redo_stack[i] = NULL;
        }
    }
    state->redo_count = 0;
}

static void save_undo(struct paint_state *state) {
    clear_redo(state);
    if (state->undo_count == MAX_UNDO) {
        if (state->undo_stack[MAX_UNDO - 1]) kfree(state->undo_stack[MAX_UNDO - 1]);
        for (int i = MAX_UNDO - 1; i > 0; i--) state->undo_stack[i] = state->undo_stack[i - 1];
    } else {
        for (int i = state->undo_count; i > 0; i--) state->undo_stack[i] = state->undo_stack[i - 1];
        state->undo_count++;
    }
    uint32_t *copy = kmalloc(CANVAS_STRIDE * state->canvas_h * 4);
    if (copy) {
        memcpy(copy, state->layers[state->active_layer].pixels, CANVAS_STRIDE * state->canvas_h * 4);
        state->undo_stack[0] = copy;
    }
    state->active_history_idx = 1;
}

static void undo(struct paint_state *state, struct window *win) {
    if (state->undo_count <= 0) return;
    if (state->redo_count < MAX_UNDO) {
        uint32_t *cur = kmalloc(CANVAS_STRIDE * state->canvas_h * 4);
        if (cur) {
            memcpy(cur, state->layers[state->active_layer].pixels, CANVAS_STRIDE * state->canvas_h * 4);
            state->redo_stack[state->redo_count++] = cur;
        }
    }
    uint32_t *top = state->undo_stack[0];
    memcpy(state->layers[state->active_layer].pixels, top, CANVAS_STRIDE * state->canvas_h * 4);
    kfree(top);
    for (int i = 0; i < state->undo_count - 1; i++) {
        state->undo_stack[i] = state->undo_stack[i + 1];
    }
    state->undo_stack[state->undo_count - 1] = NULL;
    state->undo_count--;
    composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
    snprintf(state->status_toast, sizeof(state->status_toast), "Undo Action");
    win->needs_redraw = true;
}

static void redo(struct paint_state *state, struct window *win) {
    if (state->redo_count <= 0) return;
    uint32_t *cur = kmalloc(CANVAS_STRIDE * state->canvas_h * 4);
    if (cur) {
        memcpy(cur, state->layers[state->active_layer].pixels, CANVAS_STRIDE * state->canvas_h * 4);
        if (state->undo_count == MAX_UNDO) {
            kfree(state->undo_stack[MAX_UNDO - 1]);
            for (int i = MAX_UNDO - 1; i > 0; i--) state->undo_stack[i] = state->undo_stack[i - 1];
        } else {
            for (int i = state->undo_count; i > 0; i--) state->undo_stack[i] = state->undo_stack[i - 1];
            state->undo_count++;
        }
        state->undo_stack[0] = cur;
    }
    uint32_t *top = state->redo_stack[state->redo_count - 1];
    state->redo_count--;
    memcpy(state->layers[state->active_layer].pixels, top, CANVAS_STRIDE * state->canvas_h * 4);
    kfree(top);
    composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
    snprintf(state->status_toast, sizeof(state->status_toast), "Redo Action");
    win->needs_redraw = true;
}

/* Layer Management */
static void layer_add(struct paint_state *state) {
    if (state->layer_count >= MAX_LAYERS) return;
    int idx = state->layer_count;
    state->layers[idx].pixels = kcalloc(CANVAS_STRIDE * CANVAS_MAX_H, 4);
    if (!state->layers[idx].pixels) return;
    state->layers[idx].visible = true;
    state->layers[idx].opacity = 255;
    state->layers[idx].locked = false;
    snprintf(state->layers[idx].name, sizeof(state->layers[idx].name), "Layer %d", idx + 1);
    state->layer_count++;
    state->active_layer = idx;
    composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
    snprintf(state->status_toast, sizeof(state->status_toast), "Created Layer %d", idx + 1);
}

static void layer_delete(struct paint_state *state) {
    if (state->layer_count <= 1) return;
    int del = state->active_layer;
    if (state->layers[del].pixels) kfree(state->layers[del].pixels);
    for (int i = del; i < state->layer_count - 1; i++) {
        state->layers[i] = state->layers[i + 1];
    }
    state->layer_count--;
    if (state->active_layer >= state->layer_count) {
        state->active_layer = state->layer_count - 1;
    }
    composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
    snprintf(state->status_toast, sizeof(state->status_toast), "Deleted Layer");
}

static void layer_clear(struct paint_state *state) {
    save_undo(state);
    uint32_t val = (state->active_layer == 0) ? 0xFFFFFFFF : 0x00000000;
    for (int y = 0; y < state->canvas_h; y++) {
        int off = y * CANVAS_STRIDE;
        for (int x = 0; x < state->canvas_w; x++) {
            state->layers[state->active_layer].pixels[off + x] = val;
        }
    }
    composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
    snprintf(state->status_toast, sizeof(state->status_toast), "Cleared Layer");
}

/* BMP Export */
#pragma pack(push, 1)
struct bmp_hdr {
    uint16_t type;
    uint32_t size;
    uint16_t res1, res2;
    uint32_t offset;
    uint32_t dib_size;
    int32_t width, height;
    uint16_t planes, bpp;
    uint32_t comp, img_size;
    int32_t x_res, y_res;
    uint32_t colors, imp_colors;
};
#pragma pack(pop)

static void export_bmp(struct paint_state *state) {
    int cw = state->canvas_w;
    int ch = state->canvas_h;
    uint32_t img_bytes = cw * ch * 4;

    struct bmp_hdr hdr;
    hdr.type = 0x4D42;
    hdr.offset = sizeof(struct bmp_hdr);
    hdr.size = hdr.offset + img_bytes;
    hdr.res1 = hdr.res2 = 0;
    hdr.dib_size = 40;
    hdr.width = cw;
    hdr.height = -ch; /* Top-down DIB */
    hdr.planes = 1;
    hdr.bpp = 32;
    hdr.comp = 0;
    hdr.img_size = img_bytes;
    hdr.x_res = 2835;
    hdr.y_res = 2835;
    hdr.colors = 0;
    hdr.imp_colors = 0;

    struct vfs_node *file = vfs_open("/artwork.bmp");
    if (!file) {
        file = vfs_create("/artwork.bmp", VFS_FILE);
    }
    if (file) {
        uint8_t *buf = kmalloc(hdr.size);
        if (buf) {
            memcpy(buf, &hdr, sizeof(hdr));
            uint32_t *pix = (uint32_t *)(buf + hdr.offset);
            for (int y = 0; y < ch; y++) {
                int src_row = y * CANVAS_STRIDE;
                int dst_row = y * cw;
                for (int x = 0; x < cw; x++) {
                    uint32_t p = state->composite_buffer[src_row + x];
                    uint8_t a = (p >> 24) & 0xFF;
                    uint8_t r = (p >> 16) & 0xFF;
                    uint8_t g = (p >> 8) & 0xFF;
                    uint8_t b = p & 0xFF;
                    pix[dst_row + x] = (a << 24) | (r << 16) | (g << 8) | b;
                }
            }
            vfs_write(file, buf, hdr.size);
            kfree(buf);
            snprintf(state->status_toast, sizeof(state->status_toast), "Exported %dx%d BMP", cw, ch);
        }
    }
}

/* PNG Export (using miniz DEFLATE) */
static void put_be32(uint8_t *p, uint32_t v) { p[0]=v>>24; p[1]=(v>>16)&0xFF; p[2]=(v>>8)&0xFF; p[3]=v&0xFF; }

static void export_png(struct paint_state *state) {
    int cw = state->canvas_w;
    int ch = state->canvas_h;
    int stride = cw * 4;
    int raw_size = ch * (1 + stride);
    uint8_t *raw = kmalloc(raw_size);
    if (!raw) return;
    for (int y = 0; y < ch; y++) {
        raw[y * (1 + stride)] = 0; // filter None
        uint32_t *dst = (uint32_t *)(raw + y * (1 + stride) + 1);
        for (int x = 0; x < cw; x++) {
            uint32_t p = state->composite_buffer[y * CANVAS_STRIDE + x];
            uint8_t a = (p >> 24) & 0xFF;
            uint8_t r = (p >> 16) & 0xFF;
            uint8_t g = (p >> 8) & 0xFF;
            uint8_t b = p & 0xFF;
            dst[x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }

    mz_ulong comp_cap = raw_size + raw_size / 10 + 1024;
    uint8_t *comp = kmalloc(comp_cap);
    if (!comp) { kfree(raw); return; }
    mz_ulong comp_len = comp_cap;
    if (mz_compress(comp, &comp_len, raw, raw_size) != MZ_OK) {
        kfree(raw); kfree(comp); return;
    }

    // Build PNG file
    // IHDR chunk
    uint8_t ihdr[13];
    put_be32(ihdr, cw);
    put_be32(ihdr + 4, ch);
    ihdr[8] = 8;  // bit depth
    ihdr[9] = 6;  // color type RGBA
    ihdr[10] = 0; // compression
    ihdr[11] = 0; // filter
    ihdr[12] = 0; // interlace

    // Total file size estimate
    int png_size = 8 + (12 + 13) + (12 + (int)comp_len) + 12;
    uint8_t *png = kmalloc(png_size);
    if (!png) { kfree(raw); kfree(comp); return; }
    int pos = 0;
    // Signature
    const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    memcpy(png + pos, sig, 8); pos += 8;

    // Helper to write chunk
    #define WRITE_CHUNK(type, data, dlen) do { \
        put_be32(png + pos, dlen); pos += 4; \
        memcpy(png + pos, type, 4); pos += 4; \
        if (dlen > 0) { memcpy(png + pos, data, dlen); pos += dlen; } \
        mz_ulong crc = mz_crc32(0, (const unsigned char *)type, 4); \
        crc = mz_crc32(crc, (const unsigned char *)data, dlen); \
        put_be32(png + pos, (uint32_t)crc); pos += 4; \
    } while(0)

    WRITE_CHUNK("IHDR", ihdr, 13);
    WRITE_CHUNK("IDAT", comp, (int)comp_len);
    WRITE_CHUNK("IEND", NULL, 0);

    #undef WRITE_CHUNK

    struct vfs_node *file = vfs_open("/artwork.png");
    if (!file) file = vfs_create("/artwork.png", VFS_FILE);
    if (file) {
        vfs_write(file, png, pos);
        snprintf(state->status_toast, sizeof(state->status_toast), "Exported %dx%d PNG", cw, ch);
    }
    kfree(png);
    kfree(comp);
    kfree(raw);
}

/* PNG Import */
static void import_png(struct paint_state *state) {
    struct vfs_node *file = vfs_open("/artwork.png");
    if (!file || file->type != VFS_FILE) {
        snprintf(state->status_toast, sizeof(state->status_toast), "No /artwork.png");
        return;
    }
    size_t fsize = file->size;
    if (fsize < 8 + 12 + 13 + 12) { snprintf(state->status_toast, sizeof(state->status_toast), "Bad PNG"); return; }
    uint8_t *buf = kmalloc(fsize);
    if (!buf) return;
    vfs_read(file, buf, fsize, 0);

    const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    if (memcmp(buf, sig, 8) != 0) {
        kfree(buf);
        snprintf(state->status_toast, sizeof(state->status_toast), "Not a PNG");
        return;
    }

    // Parse chunks
    uint32_t w = 0, h = 0;
    uint8_t bit_depth = 0, color_type = 0;
    // Collect IDAT data
    size_t idat_cap = fsize;
    uint8_t *idat = kmalloc(idat_cap);
    size_t idat_len = 0;
    size_t pos = 8;
    while (pos + 12 <= fsize) {
        uint32_t len = (buf[pos] << 24) | (buf[pos+1] << 16) | (buf[pos+2] << 8) | buf[pos+3];
        char type[5]; memcpy(type, buf + pos + 4, 4); type[4] = '\0';
        if (pos + 12 + len > fsize) break;
        if (strcmp(type, "IHDR") == 0 && len >= 13) {
            w = (buf[pos+8] << 24) | (buf[pos+9] << 16) | (buf[pos+10] << 8) | buf[pos+11];
            h = (buf[pos+12] << 24) | (buf[pos+13] << 16) | (buf[pos+14] << 8) | buf[pos+15];
            bit_depth = buf[pos+16];
            color_type = buf[pos+17];
        } else if (strcmp(type, "IDAT") == 0) {
            if (idat_len + len <= idat_cap) {
                memcpy(idat + idat_len, buf + pos + 8, len);
                idat_len += len;
            }
        } else if (strcmp(type, "IEND") == 0) {
            break;
        }
        pos += 12 + len;
    }

    if (w == 0 || h == 0 || bit_depth != 8 || (color_type != 6 && color_type != 2)) {
        kfree(buf); kfree(idat);
        snprintf(state->status_toast, sizeof(state->status_toast), "Unsupported PNG format");
        return;
    }

    int bpp = (color_type == 6) ? 4 : 3;
    int stride = w * bpp;
    int raw_size = h * (1 + stride);
    uint8_t *raw = kmalloc(raw_size);
    if (!raw) { kfree(buf); kfree(idat); return; }
    mz_ulong raw_len = raw_size;
    if (mz_uncompress(raw, &raw_len, idat, idat_len) != MZ_OK) {
        kfree(buf); kfree(idat); kfree(raw);
        snprintf(state->status_toast, sizeof(state->status_toast), "PNG inflate failed");
        return;
    }

    // Unapply filters
    uint8_t *prev = kmalloc(stride);
    uint8_t *cur = kmalloc(stride);
    memset(prev, 0, stride);
    for (int y = 0; y < (int)h; y++) {
        uint8_t filter = raw[y * (1 + stride)];
        uint8_t *row = raw + y * (1 + stride) + 1;
        // copy to cur
        memcpy(cur, row, stride);
        for (int x = 0; x < stride; x++) {
            uint8_t left = (x >= bpp) ? cur[x - bpp] : 0;
            uint8_t up = prev[x];
            uint8_t upleft = (x >= bpp) ? prev[x - bpp] : 0;
            uint8_t val = row[x];
            if (filter == 1) val = (uint8_t)(val + left);
            else if (filter == 2) val = (uint8_t)(val + up);
            else if (filter == 3) val = (uint8_t)(val + ((left + up) / 2));
            else if (filter == 4) {
                int p = left + up - upleft;
                int pa = p - left; if (pa < 0) pa = -pa;
                int pb = p - up; if (pb < 0) pb = -pb;
                int pc = p - upleft; if (pc < 0) pc = -pc;
                int pred = (pa <= pb && pa <= pc) ? left : (pb <= pc) ? up : upleft;
                val = (uint8_t)(val + pred);
            }
            cur[x] = val;
            row[x] = val;
        }
        memcpy(prev, cur, stride);
    }

    // Now raw contains unfiltered RGBA/RGB rows (with leading filter byte still, but we overwrote row in place)
    // Actually row points into raw, and we wrote filtered values back into row (raw). Good.

    // Convert to canvas: resize canvas if needed (clamp to max)
    int cw = state->canvas_w, ch = state->canvas_h;
    // If PNG larger than canvas, scale down (nearest)
    int dw = (int)w, dh = (int)h;
    if (dw > cw) dw = cw;
    if (dh > ch) dh = ch;

    uint32_t *act = state->layers[state->active_layer].pixels;
    for (int y = 0; y < dh; y++) {
        int sy = (dh == (int)h) ? y : (y * h) / dh;
        for (int x = 0; x < dw; x++) {
            int sx = (dw == (int)w) ? x : (x * w) / dw;
            uint8_t *p = raw + sy * (1 + stride) + 1 + sx * bpp;
            uint32_t color;
            if (bpp == 4) {
                color = (p[3] << 24) | (p[0] << 16) | (p[1] << 8) | p[2];
            } else {
                color = 0xFF000000 | (p[0] << 16) | (p[1] << 8) | p[2];
            }
            act[y * CANVAS_STRIDE + x] = color;
        }
    }

    composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
    snprintf(state->status_toast, sizeof(state->status_toast), "Imported %dx%d PNG", (int)w, (int)h);

    kfree(prev); kfree(cur); kfree(raw); kfree(idat); kfree(buf);
}

/* Drawing Primitives */
static inline void plot_pixel(uint32_t *target, int x, int y, uint32_t color, uint8_t alpha, int max_w, int max_h) {
    if (x < 0 || y < 0 || x >= max_w || y >= max_h || alpha == 0) return;
    int idx = y * CANVAS_STRIDE + x;
    if (alpha == 255) {
        target[idx] = 0xFF000000u | (color & 0x00FFFFFFu);
        return;
    }

    uint32_t dst = target[idx];
    uint32_t da = (dst >> 24) & 0xFFu;
    uint32_t inv = 255u - alpha;
    uint32_t out_a = alpha + (da * inv + 127u) / 255u;
    if (out_a == 0) { target[idx] = 0; return; }

    uint32_t sr = (color >> 16) & 0xFFu;
    uint32_t sg = (color >> 8) & 0xFFu;
    uint32_t sb = color & 0xFFu;
    uint32_t dr = (dst >> 16) & 0xFFu;
    uint32_t dg = (dst >> 8) & 0xFFu;
    uint32_t db = dst & 0xFFu;

    uint32_t dst_weight = (da * inv + 127u) / 255u;
    uint32_t r = (sr * alpha + dr * dst_weight + out_a / 2u) / out_a;
    uint32_t g = (sg * alpha + dg * dst_weight + out_a / 2u) / out_a;
    uint32_t b = (sb * alpha + db * dst_weight + out_a / 2u) / out_a;
    target[idx] = (out_a << 24) | (r << 16) | (g << 8) | b;
}

/* Antialiased circular tip. Hardness controls the solid core; the final
 * half-pixel transition is always antialiased to avoid flickering stair-steps. */
static void draw_brush_stroke(uint32_t *target, int cx, int cy, int r, uint32_t color,
                              uint8_t alpha, int hardness, int flow, int max_w, int max_h) {
    if (r < 1) r = 1;
    if (hardness < 0) hardness = 0; if (hardness > 100) hardness = 100;
    if (flow < 0) flow = 0; if (flow > 100) flow = 100;
    int base_alpha = (alpha * flow + 50) / 100;
    if (base_alpha <= 0) return;

    int outer_q = r * 16 + 8;
    int inner_q = (r * 16 * hardness) / 100;
    int min_y = cy - r - 1; if (min_y < 0) min_y = 0;
    int max_y = cy + r + 1; if (max_y >= max_h) max_y = max_h - 1;
    int min_x = cx - r - 1; if (min_x < 0) min_x = 0;
    int max_x = cx + r + 1; if (max_x >= max_w) max_x = max_w - 1;
    int span_q = outer_q - inner_q;
    if (span_q < 1) span_q = 1;

    for (int y = min_y; y <= max_y; y++) {
        int dy = y - cy;
        for (int x = min_x; x <= max_x; x++) {
            int dx = x - cx;
            int dist_q = int_sqrt((dx * dx + dy * dy) << 8);
            if (dist_q >= outer_q) continue;
            int coverage = (dist_q <= inner_q) ? 255 : ((outer_q - dist_q) * 255) / span_q;
            uint8_t a = (uint8_t)((base_alpha * coverage + 127) / 255);
            plot_pixel(target, x, y, color, a, max_w, max_h);
        }
    }
}

static void draw_eraser(struct paint_state *state, uint32_t *target, int cx, int cy, int r) {
    uint32_t erase_val = (state->active_layer == 0) ? 0xFFFFFFFF : 0x00000000;
    int r2 = r * r;
    int min_y = cy - r; if (min_y < 0) min_y = 0;
    int max_y = cy + r; if (max_y >= state->canvas_h) max_y = state->canvas_h - 1;
    int min_x = cx - r; if (min_x < 0) min_x = 0;
    int max_x = cx + r; if (max_x >= state->canvas_w) max_x = state->canvas_w - 1;

    for (int y = min_y; y <= max_y; y++) {
        int dy2 = (y - cy) * (y - cy);
        int row_off = y * CANVAS_STRIDE;
        for (int x = min_x; x <= max_x; x++) {
            int dx = x - cx;
            if (dx * dx + dy2 <= r2) {
                target[row_off + x] = erase_val;
            }
        }
    }
}

static void draw_line(uint32_t *target, int x0, int y0, int x1, int y1, uint32_t color, uint8_t alpha, int size, int max_w, int max_h) {
    int dx = (x1 >= x0) ? (x1 - x0) : (x0 - x1);
    int sx = (x0 < x1) ? 1 : -1;
    int dy = (y1 >= y0) ? -(y1 - y0) : (y1 - y0);
    int sy = (y0 < y1) ? 1 : -1;
    int err = dx + dy;

    while (1) {
        if (size <= 1) {
            plot_pixel(target, x0, y0, color, alpha, max_w, max_h);
        } else {
            draw_brush_stroke(target, x0, y0, size / 2, color, alpha, 100, 100, max_w, max_h);
        }
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void draw_brush_line(uint32_t *target, int x0, int y0, int x1, int y1, uint32_t color, uint8_t alpha, int size, int spacing_pct, int hardness, int flow, int max_w, int max_h) {
    int r = size / 2;
    if (r <= 0) {
        draw_line(target, x0, y0, x1, y1, color, alpha, 1, max_w, max_h);
        return;
    }

    int dx = x1 - x0;
    int dy = y1 - y0;
    int abs_dx = (dx >= 0) ? dx : -dx;
    int abs_dy = (dy >= 0) ? dy : -dy;
    int dist = (abs_dx > abs_dy) ? (abs_dx + (abs_dy >> 1)) : (abs_dy + (abs_dx >> 1));

    int step = (r * spacing_pct) / 100;
    if (step < 2) step = 2;
    if (step > r) step = r;

    if (dist <= step) {
        draw_brush_stroke(target, x1, y1, r, color, alpha, hardness, flow, max_w, max_h);
        return;
    }

    for (int d = 0; d < dist; d += step) {
        int cx = x0 + (dx * d) / dist;
        int cy = y0 + (dy * d) / dist;
        draw_brush_stroke(target, cx, cy, r, color, alpha, hardness, flow, max_w, max_h);
    }
    draw_brush_stroke(target, x1, y1, r, color, alpha, hardness, flow, max_w, max_h);
}

static void draw_spray(struct paint_state *state, uint32_t *target, int cx, int cy) {
    int rad = state->brush_size * 2 + 8;
    int count = 12 + state->brush_size * 3;
    for (int i = 0; i < count; i++) {
        int r_dist = (int)(fast_rand(&state->rng_seed) % rad);
        int angle = (int)(fast_rand(&state->rng_seed) % 360);
        int rx = cx + ((r_dist * ((angle % 90) - 45)) / 45);
        int ry = cy + ((r_dist * (((angle + 45) % 90) - 45)) / 45);
        plot_pixel(target, rx, ry, state->current_color, 140, state->canvas_w, state->canvas_h);
    }
}

static void filter_grayscale(struct paint_state *state) {
    uint32_t *act = state->layers[state->active_layer].pixels;
    for (int y = 0; y < state->canvas_h; y++)
        for (int x = 0; x < state->canvas_w; x++) {
            uint32_t c = act[y * CANVAS_STRIDE + x];
            if ((c >> 24) == 0) continue;
            int r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
            int gray = (r * 299 + g * 587 + b * 114) / 1000;
            act[y * CANVAS_STRIDE + x] = (c & 0xFF000000) | (gray << 16) | (gray << 8) | gray;
        }
}

static void filter_invert(struct paint_state *state) {
    uint32_t *act = state->layers[state->active_layer].pixels;
    for (int y = 0; y < state->canvas_h; y++)
        for (int x = 0; x < state->canvas_w; x++) {
            uint32_t c = act[y * CANVAS_STRIDE + x];
            if ((c >> 24) == 0) continue;
            act[y * CANVAS_STRIDE + x] = (c & 0xFF000000) | ((~c) & 0x00FFFFFF);
        }
}

static void filter_brightness_contrast(struct paint_state *state, int brightness, int contrast) {
    uint32_t *act = state->layers[state->active_layer].pixels;
    float cf = (100 + contrast) / 100.0f;
    for (int y = 0; y < state->canvas_h; y++)
        for (int x = 0; x < state->canvas_w; x++) {
            uint32_t c = act[y * CANVAS_STRIDE + x];
            if ((c >> 24) == 0) continue;
            int r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
            r = (int)((r - 128) * cf + 128 + brightness);
            g = (int)((g - 128) * cf + 128 + brightness);
            b = (int)((b - 128) * cf + 128 + brightness);
            if (r < 0) r = 0; if (r > 255) r = 255;
            if (g < 0) g = 0; if (g > 255) g = 255;
            if (b < 0) b = 0; if (b > 255) b = 255;
            act[y * CANVAS_STRIDE + x] = (c & 0xFF000000) | (r << 16) | (g << 8) | b;
        }
}

static void filter_hue_saturation(struct paint_state *state, int sat_delta) {
    uint32_t *act = state->layers[state->active_layer].pixels;
    float sat = 1.0f + sat_delta / 100.0f;
    for (int y = 0; y < state->canvas_h; y++)
        for (int x = 0; x < state->canvas_w; x++) {
            uint32_t c = act[y * CANVAS_STRIDE + x];
            if ((c >> 24) == 0) continue;
            int r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
            float gray = r * 0.299f + g * 0.587f + b * 0.114f;
            r = (int)(gray + (r - gray) * sat);
            g = (int)(gray + (g - gray) * sat);
            b = (int)(gray + (b - gray) * sat);
            if (r < 0) r = 0; if (r > 255) r = 255;
            if (g < 0) g = 0; if (g > 255) g = 255;
            if (b < 0) b = 0; if (b > 255) b = 255;
            act[y * CANVAS_STRIDE + x] = (c & 0xFF000000) | (r << 16) | (g << 8) | b;
        }
}

static void filter_blur(struct paint_state *state) {
    uint32_t *act = state->layers[state->active_layer].pixels;
    uint32_t *tmp = kmalloc(state->canvas_w * state->canvas_h * 4);
    if (!tmp) return;
    for (int y = 0; y < state->canvas_h; y++)
        for (int x = 0; x < state->canvas_w; x++)
            tmp[y * CANVAS_STRIDE + x] = act[y * CANVAS_STRIDE + x];
    for (int y = 1; y < state->canvas_h - 1; y++) {
        for (int x = 1; x < state->canvas_w - 1; x++) {
            uint32_t c0 = tmp[(y-1)*CANVAS_STRIDE + (x-1)];
            uint32_t c1 = tmp[(y-1)*CANVAS_STRIDE + x];
            uint32_t c2 = tmp[(y-1)*CANVAS_STRIDE + (x+1)];
            uint32_t c3 = tmp[y*CANVAS_STRIDE + (x-1)];
            uint32_t c4 = tmp[y*CANVAS_STRIDE + x];
            uint32_t c5 = tmp[y*CANVAS_STRIDE + (x+1)];
            uint32_t c6 = tmp[(y+1)*CANVAS_STRIDE + (x-1)];
            uint32_t c7 = tmp[(y+1)*CANVAS_STRIDE + x];
            uint32_t c8 = tmp[(y+1)*CANVAS_STRIDE + (x+1)];
            int a = (c0>>24)&0xFF;
            int r = (((c0>>16)&0xFF)+((c1>>16)&0xFF)+((c2>>16)&0xFF)+((c3>>16)&0xFF)+((c4>>16)&0xFF)+((c5>>16)&0xFF)+((c6>>16)&0xFF)+((c7>>16)&0xFF)+((c8>>16)&0xFF))/9;
            int g = (((c0>>8)&0xFF)+((c1>>8)&0xFF)+((c2>>8)&0xFF)+((c3>>8)&0xFF)+((c4>>8)&0xFF)+((c5>>8)&0xFF)+((c6>>8)&0xFF)+((c7>>8)&0xFF)+((c8>>8)&0xFF))/9;
            int b = ((c0&0xFF)+(c1&0xFF)+(c2&0xFF)+(c3&0xFF)+(c4&0xFF)+(c5&0xFF)+(c6&0xFF)+(c7&0xFF)+(c8&0xFF))/9;
            act[y*CANVAS_STRIDE + x] = (a<<24)|(r<<16)|(g<<8)|b;
        }
    }
    kfree(tmp);
}

static void filter_sharpen(struct paint_state *state) {
    uint32_t *act = state->layers[state->active_layer].pixels;
    uint32_t *tmp = kmalloc(state->canvas_w * state->canvas_h * 4);
    if (!tmp) return;
    for (int y = 0; y < state->canvas_h; y++)
        for (int x = 0; x < state->canvas_w; x++)
            tmp[y * CANVAS_STRIDE + x] = act[y * CANVAS_STRIDE + x];
    const int shk[9] = { 0, -1, 0, -1, 5, -1, 0, -1, 0 };
    for (int y = 1; y < state->canvas_h - 1; y++) {
        for (int x = 1; x < state->canvas_w - 1; x++) {
            int sr = 0, sg = 0, sb = 0;
            for (int ky = -1; ky <= 1; ky++)
                for (int kx = -1; kx <= 1; kx++) {
                    uint32_t c = tmp[(y+ky)*CANVAS_STRIDE + (x+kx)];
                    int w = shk[(ky+1)*3 + (kx+1)];
                    sr += ((c >> 16) & 0xFF) * w;
                    sg += ((c >> 8) & 0xFF) * w;
                    sb += (c & 0xFF) * w;
                }
            uint32_t oc = tmp[y*CANVAS_STRIDE + x];
            int fr = (int)(((oc >> 16) & 0xFF) * 0.5f + sr * 0.5f);
            int fg = (int)(((oc >> 8) & 0xFF) * 0.5f + sg * 0.5f);
            int fb = (int)((oc & 0xFF) * 0.5f + sb * 0.5f);
            int a = (oc >> 24) & 0xFF;
            if (fr < 0) fr = 0; if (fr > 255) fr = 255;
            if (fg < 0) fg = 0; if (fg > 255) fg = 255;
            if (fb < 0) fb = 0; if (fb > 255) fb = 255;
            act[y * CANVAS_STRIDE + x] = (a << 24) | (fr << 16) | (fg << 8) | fb;
        }
    }
    kfree(tmp);
}
static void draw_gradient(struct paint_state *state, uint32_t *target, int w, int h, color_t c1, color_t c2, bool horizontal) {
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float t = horizontal ? ((float)x / (w > 1 ? w - 1 : 1)) : ((float)y / (h > 1 ? h - 1 : 1));
            if (t < 0) t = 0; if (t > 1) t = 1;
            uint32_t r1 = (c1 >> 16) & 0xFF, g1 = (c1 >> 8) & 0xFF, b1 = c1 & 0xFF;
            uint32_t r2 = (c2 >> 16) & 0xFF, g2 = (c2 >> 8) & 0xFF, b2 = c2 & 0xFF;
            uint32_t r = (uint32_t)(r1 + (r2 - r1) * t);
            uint32_t g = (uint32_t)(g1 + (g2 - g1) * t);
            uint32_t b = (uint32_t)(b1 + (b2 - b1) * t);
            target[y * CANVAS_STRIDE + x] = 0xFF000000 | (r << 16) | (g << 8) | b;
        }
    }
}
static void flood_fill(struct paint_state *state, int sx, int sy, color_t color) {
    int cw = state->canvas_w;
    int ch = state->canvas_h;
    if (sx < 0 || sy < 0 || sx >= cw || sy >= ch) return;

    uint32_t *target = state->layers[state->active_layer].pixels;
    uint32_t target_col = target[sy * CANVAS_STRIDE + sx];
    uint32_t fill_col = 0xFF000000 | color;
    if (target_col == fill_col) return;

    save_undo(state);
    int max_q = cw * ch;
    short *qx = kmalloc(max_q * sizeof(short));
    short *qy = kmalloc(max_q * sizeof(short));
    if (!qx || !qy) {
        if (qx) kfree(qx); if (qy) kfree(qy);
        return;
    }

    int head = 0, tail = 0;
    qx[tail] = sx; qy[tail++] = sy;

    while (head < tail) {
        int cx = qx[head];
        int cy = qy[head++];
        if (cx < 0 || cx >= cw || cy < 0 || cy >= ch) continue;

        int idx = cy * CANVAS_STRIDE + cx;
        if (target[idx] == target_col) {
            target[idx] = fill_col;
            if (tail + 4 < max_q) {
                qx[tail] = cx + 1; qy[tail++] = cy;
                qx[tail] = cx - 1; qy[tail++] = cy;
                qx[tail] = cx;     qy[tail++] = cy + 1;
                qx[tail] = cx;     qy[tail++] = cy - 1;
            }
        }
    }
    kfree(qx); kfree(qy);
    composite_canvas(state, 0, 0, cw, ch);
}

static void draw_shape_preview(struct paint_state *state, uint32_t *target, int x0, int y0, int x1, int y1, enum TOOL tool) {
    color_t color = state->current_color;
    uint8_t alpha = (state->brush_opacity * 255) / 100;
    int bsize = state->brush_size;
    int cw = state->canvas_w;
    int ch = state->canvas_h;

    fb_set_render_target(target, cw, ch, CANVAS_STRIDE * 4);
    if (tool == TOOL_LINE) {
        draw_line(target, x0, y0, x1, y1, color, alpha, bsize, cw, ch);
    } else if (tool == TOOL_RECT) {
        int rx = (x0 < x1) ? x0 : x1;
        int ry = (y0 < y1) ? y0 : y1;
        int rw = (x0 > x1 ? x0 : x1) - rx;
        int rh = (y0 > y1 ? y0 : y1) - ry;
        for (int i = 0; i < bsize; i++) {
            fb_draw_rect(rx + i, ry + i, rw - 2*i, rh - 2*i, color);
        }
    } else if (tool == TOOL_CIRCLE || tool == TOOL_ELLIPSE) {
        int dx = x1 - x0;
        int dy = y1 - y0;
        int r = int_sqrt(dx * dx + dy * dy);
        gfx_draw_circle_aa(x0, y0, r, color);
    } else if (tool == TOOL_TRIANGLE) {
        int mid_x = (x0 + x1) / 2;
        gfx_draw_line_aa(mid_x, y0, x0, y1, color);
        gfx_draw_line_aa(x0, y1, x1, y1, color);
        gfx_draw_line_aa(x1, y1, mid_x, y0, color);
    }
    fb_reset_render_target();
}

/* -------------------------------------------------------------------------- */
/* Dynamic Responsive Layout Engine                                           */
/* -------------------------------------------------------------------------- */
static void paint_calc_layout(struct window *win, struct paint_layout *l) {
    l->win_w = win->width;
    l->win_h = win->height;
    l->top_bar_h = TOP_BAR_H;
    l->status_bar_h = STATUS_BAR_H;
    l->content_y = l->top_bar_h + 4;
    l->content_h = win->height - l->top_bar_h - l->status_bar_h - 8;
    if (l->content_h < 300) l->content_h = 300;

    /* 1. Left Dock: Tools column & Brush settings */
    l->tools_x = 6;
    l->tools_w = 46;
    l->tools_h = l->content_h;

    l->brush_x = l->tools_x + l->tools_w + 4;
    l->brush_w = 140;
    l->brush_h = l->content_h;

    /* 2. Right Dock: Single consolidated dock for maximum canvas workspace! */
    l->right_w = (win->width >= 1000) ? 220 : 206;
    l->right_x = win->width - l->right_w - 6;
    l->right_h = l->content_h;

    l->color_y = l->content_y;
    l->color_h = (l->content_h * 50) / 100;
    if (l->color_h > 240) l->color_h = 240;
    if (l->color_h < 190) l->color_h = 190;

    l->deck2_y = l->color_y + l->color_h + 6;
    l->deck2_h = l->content_h - (l->color_h + 6);

    /* 3. Center Workspace & 'Untitled' Canvas */
    l->ws_x = l->brush_x + l->brush_w + 6;
    l->ws_y = l->content_y;
    l->ws_w = l->right_x - 6 - l->ws_x;
    if (l->ws_w < 150) l->ws_w = 150;
    l->ws_h = l->content_h;

    l->ruler_thick = 14;

    struct paint_state *state = (struct paint_state *)win->user_data;
    int max_w = l->ws_w - l->ruler_thick - 6;
    int max_h = l->ws_h - 26 - l->ruler_thick - 6;
    if (max_w > CANVAS_MAX_W) max_w = CANVAS_MAX_W;
    if (max_h > CANVAS_MAX_H) max_h = CANVAS_MAX_H;

    if (state && state->canvas_preset > 0) {
        int preset = state->canvas_preset;
        l->canvas_w = (preset > max_w) ? max_w : preset;
        l->canvas_h = (preset > max_h) ? max_h : preset;
        l->canvas_x = l->ws_x + l->ruler_thick + 2 + (max_w - l->canvas_w) / 2;
        l->canvas_y = l->ws_y + 26 + l->ruler_thick + 2 + (max_h - l->canvas_h) / 2;
    } else {
        l->canvas_x = l->ws_x + l->ruler_thick + 2;
        l->canvas_y = l->ws_y + 26 + l->ruler_thick + 2;
        l->canvas_w = max_w;
        l->canvas_h = max_h;
    }

    if (l->canvas_w < 64) l->canvas_w = 64;
    if (l->canvas_h < 64) l->canvas_h = 64;

    /* 4. Top Bar Interactive Rectangles */
    int bx = 186;
    l->btn_new   = (struct rect){bx, 8, 34, 24}; bx += 38;
    l->btn_open  = (struct rect){bx, 8, 38, 24}; bx += 42;
    l->btn_save  = (struct rect){bx, 8, 38, 24}; bx += 42;
    l->btn_undo  = (struct rect){bx, 8, 38, 24}; bx += 42;
    l->btn_redo  = (struct rect){bx, 8, 38, 24}; bx += 48;

    /* Canvas Size Presets */
    bx += 40; /* Space for "Size:" label */
    l->btn_preset_full = (struct rect){bx, 8, 38, 24}; bx += 42;
    l->btn_preset_1024 = (struct rect){bx, 8, 36, 24}; bx += 40;
    l->btn_preset_512  = (struct rect){bx, 8, 32, 24}; bx += 36;
    l->btn_preset_256  = (struct rect){bx, 8, 32, 24}; bx += 44;

    /* Zoom Controls */
    bx += 42; /* Space for "Zoom:" label */
    l->btn_zoom_out = (struct rect){bx, 8, 20, 24}; bx += 24;
    l->btn_zoom_val = (struct rect){bx, 8, 44, 24}; bx += 48;
    l->btn_zoom_in  = (struct rect){bx, 8, 20, 24};

    /* Right-anchored buttons */
    int rx = win->width - 12;
    rx -= 66; l->btn_export   = (struct rect){rx, 8, 66, 24};
    rx -= 58; l->btn_maximize = (struct rect){rx, 8, 52, 24};

    /* 5. Tool Bar Buttons (1 column, 15 tools) */
    for (int t = 0; t < TOOL_COUNT; t++) {
        l->btn_tools[t] = (struct rect){l->tools_x + 4, l->content_y + 26 + t * 25, l->tools_w - 8, 22};
    }

    /* 6. Brush Settings Controls */
    int sy = l->content_y + 68;
    int track_w = l->brush_w - 16;
    l->slider_size     = (struct rect){l->brush_x + 8, sy + 14, track_w, 10}; sy += 30;
    l->slider_opacity  = (struct rect){l->brush_x + 8, sy + 14, track_w, 10}; sy += 30;
    l->slider_flow     = (struct rect){l->brush_x + 8, sy + 14, track_w, 10}; sy += 30;
    l->slider_spacing  = (struct rect){l->brush_x + 8, sy + 14, track_w, 10}; sy += 30;
    l->slider_hardness = (struct rect){l->brush_x + 8, sy + 14, track_w, 10}; sy += 32;

    for (int i = 0; i < 5; i++) {
        l->btn_tips[i] = (struct rect){l->brush_x + 8 + i * 25, sy, 22, 22};
    }
    sy += 28;
    l->btn_blend_mode = (struct rect){l->brush_x + 46, sy, l->brush_w - 54, 18};
    sy += 24;
    l->chk_size_pressure    = (struct rect){l->brush_x + 8, sy, l->brush_w - 16, 16}; sy += 18;
    l->chk_opacity_pressure = (struct rect){l->brush_x + 8, sy, l->brush_w - 16, 16}; sy += 18;
    l->chk_angle_jitter     = (struct rect){l->brush_x + 8, sy, l->brush_w - 16, 16};

    /* 7. Right Dock - Top Deck (Color / Palette) */
    l->tab_color   = (struct rect){l->right_x + 8, l->color_y + 4, 56, 20};
    l->tab_palette = (struct rect){l->right_x + 70, l->color_y + 4, 62, 20};

    int matrix_y = l->color_y + 28;
    int matrix_w = 120;
    int matrix_h = 74;
    l->color_matrix = (struct rect){l->right_x + 28, matrix_y, matrix_w, matrix_h};
    l->hue_bar      = (struct rect){l->right_x + l->right_w - 18, matrix_y, 10, matrix_h};

    int sw_y = matrix_y + matrix_h + 36;
    for (int i = 0; i < 8; i++) {
        l->swatches[i] = (struct rect){l->right_x + 8 + i * 23, sw_y, 18, 16};
    }

    /* Palette grid (24 swatches: 6 x 4) */
    int pal_y = l->color_y + 32;
    for (int row = 0; row < 4; row++) {
        for (int col = 0; col < 6; col++) {
            l->palette_grid[row * 6 + col] = (struct rect){
                l->right_x + 10 + col * 31,
                pal_y + row * 34,
                26, 26
            };
        }
    }

    /* 8. Right Dock - Bottom Deck (Layers / History / Nav) */
    l->tab_layers    = (struct rect){l->right_x + 6, l->deck2_y + 4, 48, 20};
    l->tab_history   = (struct rect){l->right_x + 58, l->deck2_y + 4, 44, 20};
    l->tab_navigator = (struct rect){l->right_x + 106, l->deck2_y + 4, 36, 20};

    l->btn_layer_add   = (struct rect){l->right_x + l->right_w - 44, l->deck2_y + 5, 16, 16};
    l->btn_layer_del   = (struct rect){l->right_x + l->right_w - 24, l->deck2_y + 5, 16, 16};
    l->btn_layer_clear = (struct rect){l->right_x + l->right_w - 64, l->deck2_y + 5, 16, 16};

    int lyr_y = l->deck2_y + 46;
    for (int i = 0; i < MAX_LAYERS; i++) {
        l->layer_rows[i] = (struct rect){l->right_x + 4, lyr_y + i * 36, l->right_w - 8, 32};
        l->layer_vis[i]  = (struct rect){l->right_x + 8, lyr_y + i * 36 + 6, 18, 20};
    }

    int hy = l->deck2_y + 28;
    for (int h = 0; h < 6; h++) {
        l->hist_items[h] = (struct rect){l->right_x + 6, hy + h * 24, l->right_w - 12, 20};
    }
}

static void paint_on_resize(struct window *win, int w, int h) {
    (void)w; (void)h;
    struct paint_state *state = (struct paint_state *)win->user_data;
    if (state) {
        struct paint_layout layout;
        paint_calc_layout(win, &layout);
        if (state->canvas_preset == 0) {
            if (state->canvas_w != layout.canvas_w || state->canvas_h != layout.canvas_h) {
                state->canvas_w = layout.canvas_w;
                state->canvas_h = layout.canvas_h;
                composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
            }
        }
    }
    win->needs_redraw = true;
}

/* -------------------------------------------------------------------------- */
/* Window Render Engine                                                       */
/* -------------------------------------------------------------------------- */
static void paint_on_draw(struct window *win) {
    struct paint_state *state = (struct paint_state *)win->user_data;
    if (!state || !app_host_pixels(win)) return;

    struct paint_layout layout;
    paint_calc_layout(win, &layout);

    /* Update canvas bounds if full workspace mode */
    if (state->canvas_preset == 0) {
        if (state->canvas_w != layout.canvas_w || state->canvas_h != layout.canvas_h) {
            state->canvas_w = layout.canvas_w;
            state->canvas_h = layout.canvas_h;
            composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
        }
    }

    fb_set_render_target(app_host_pixels(win), win->width, win->height, win->width * 4);

    /* 1. Global Window Canvas Background */
    fb_fill_rect(0, 0, win->width, win->height, COLOR_BG_STUDIO);

    /* ---------------------------------------------------------------------- */
    /* 2. Top Header Navigation Bar                                           */
    /* ---------------------------------------------------------------------- */
    fb_fill_rect(0, 0, win->width, TOP_BAR_H, 0xFF0E1420);
    fb_fill_rect(0, TOP_BAR_H - 1, win->width, 1, 0xFF1E283D);

    /* Brand Logo & Title */
    gfx_draw_rounded_rect_filled(8, 7, 26, 26, 5, COLOR_ACCENT_BLUE);
    fb_draw_string_transparent(16, 12, "Z", COLOR_TEXT_WHITE);
    fb_draw_string_transparent(40, 13, "Zarqaa Studio Pro", COLOR_TEXT_WHITE);
    fb_fill_rect(178, 9, 1, 22, 0xFF1E283D);

    /* Actions: [New] [Open] [Save] [Undo] [Redo] */
    struct rect r;

    r = layout.btn_new;
    gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, COLOR_BUTTON_BG);
    fb_draw_rect(r.x, r.y, r.w, r.h, COLOR_BUTTON_BORDER);
    fb_draw_string_transparent(r.x + 6, r.y + 5, "New", COLOR_TEXT_WHITE);

    r = layout.btn_open;
    gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, 0xFF142928);
    fb_draw_rect(r.x, r.y, r.w, r.h, 0xFF0D9488);
    fb_draw_string_transparent(r.x + 5, r.y + 5, "Open", 0xFF2DD4BF);

    r = layout.btn_save;
    gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, COLOR_BUTTON_BG);
    fb_draw_rect(r.x, r.y, r.w, r.h, COLOR_BUTTON_BORDER);
    fb_draw_string_transparent(r.x + 5, r.y + 5, "Save", COLOR_TEXT_WHITE);

    bool can_u = state->undo_count > 0;
    r = layout.btn_undo;
    gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, can_u ? COLOR_BUTTON_BG : 0xFF121722);
    fb_draw_rect(r.x, r.y, r.w, r.h, can_u ? COLOR_BUTTON_BORDER : 0xFF182030);
    fb_draw_string_transparent(r.x + 5, r.y + 5, "Undo", can_u ? COLOR_TEXT_WHITE : COLOR_TEXT_MUTED);

    bool can_r = state->redo_count > 0;
    r = layout.btn_redo;
    gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, can_r ? COLOR_BUTTON_BG : 0xFF121722);
    fb_draw_rect(r.x, r.y, r.w, r.h, can_r ? COLOR_BUTTON_BORDER : 0xFF182030);
    fb_draw_string_transparent(r.x + 5, r.y + 5, "Redo", can_r ? COLOR_TEXT_WHITE : COLOR_TEXT_MUTED);

    /* Canvas Size Presets: Size: [Full] [1024] [512] [256] */
    fb_draw_string_transparent(layout.btn_preset_full.x - 38, 13, "Size:", COLOR_TEXT_MUTED);

    r = layout.btn_preset_full;
    bool is_full = (state->canvas_preset == 0);
    gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, is_full ? COLOR_ACCENT_BLUE : COLOR_BUTTON_BG);
    fb_draw_rect(r.x, r.y, r.w, r.h, is_full ? 0xFFFFFFFF : COLOR_BUTTON_BORDER);
    fb_draw_string_transparent(r.x + 6, r.y + 5, "Full", COLOR_TEXT_WHITE);

    r = layout.btn_preset_1024;
    bool is_1024 = (state->canvas_preset == 1024);
    gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, is_1024 ? COLOR_ACCENT_BLUE : COLOR_BUTTON_BG);
    fb_draw_rect(r.x, r.y, r.w, r.h, is_1024 ? 0xFFFFFFFF : COLOR_BUTTON_BORDER);
    fb_draw_string_transparent(r.x + 4, r.y + 5, "1024", COLOR_TEXT_WHITE);

    r = layout.btn_preset_512;
    bool is_512 = (state->canvas_preset == 512);
    gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, is_512 ? COLOR_ACCENT_BLUE : COLOR_BUTTON_BG);
    fb_draw_rect(r.x, r.y, r.w, r.h, is_512 ? 0xFFFFFFFF : COLOR_BUTTON_BORDER);
    fb_draw_string_transparent(r.x + 4, r.y + 5, "512", COLOR_TEXT_WHITE);

    r = layout.btn_preset_256;
    bool is_256 = (state->canvas_preset == 256);
    gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, is_256 ? COLOR_ACCENT_BLUE : COLOR_BUTTON_BG);
    fb_draw_rect(r.x, r.y, r.w, r.h, is_256 ? 0xFFFFFFFF : COLOR_BUTTON_BORDER);
    fb_draw_string_transparent(r.x + 4, r.y + 5, "256", COLOR_TEXT_WHITE);

    /* Zoom Controls */
    fb_draw_string_transparent(layout.btn_zoom_out.x - 40, 13, "Zoom:", COLOR_TEXT_MUTED);

    r = layout.btn_zoom_out;
    gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, COLOR_BUTTON_BG);
    fb_draw_rect(r.x, r.y, r.w, r.h, COLOR_BUTTON_BORDER);
    fb_draw_string_transparent(r.x + 6, r.y + 5, "-", COLOR_TEXT_WHITE);

    r = layout.btn_zoom_val;
    gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, COLOR_BUTTON_BG);
    fb_draw_rect(r.x, r.y, r.w, r.h, COLOR_BUTTON_BORDER);
    char z_str[12];
    snprintf(z_str, sizeof(z_str), "%d%%", state->zoom_percent);
    fb_draw_string_transparent(r.x + 6, r.y + 5, z_str, COLOR_TEXT_WHITE);

    r = layout.btn_zoom_in;
    gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, COLOR_BUTTON_BG);
    fb_draw_rect(r.x, r.y, r.w, r.h, COLOR_BUTTON_BORDER);
    fb_draw_string_transparent(r.x + 6, r.y + 5, "+", COLOR_TEXT_WHITE);

    /* Right-aligned Top Bar items */
    r = layout.btn_maximize;
    gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, COLOR_BUTTON_BG);
    fb_draw_rect(r.x, r.y, r.w, r.h, COLOR_BUTTON_BORDER);
    fb_draw_string_transparent(r.x + 8, r.y + 5, win->maximized ? ">|<" : "[ ]", COLOR_TEXT_WHITE);

    r = layout.btn_export;
    gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, COLOR_ACCENT_BLUE);
    fb_draw_rect(r.x, r.y, r.w, r.h, 0xFF3B82F6);
    fb_draw_string_transparent(r.x + 10, r.y + 5, "Export", COLOR_TEXT_WHITE);

    /* ---------------------------------------------------------------------- */
    /* 3. Left Dock: Tools Sidebar (Single Sleek Column)                      */
    /* ---------------------------------------------------------------------- */
    gfx_draw_rounded_rect_filled(layout.tools_x, layout.content_y, layout.tools_w, layout.tools_h, 6, COLOR_PANEL_BG);
    fb_draw_rect(layout.tools_x, layout.content_y, layout.tools_w, layout.tools_h, COLOR_PANEL_BORDER);
    fb_draw_string_transparent(layout.tools_x + 6, layout.content_y + 6, "Tools", COLOR_TEXT_WHITE);
    fb_fill_rect(layout.tools_x + 4, layout.content_y + 22, layout.tools_w - 8, 1, COLOR_PANEL_BORDER);

    static const char *tool_labels[TOOL_COUNT] = {
        "Brsh", "Pen", "Mark", "Spry", "Eras", "Fill", "Grad",
        "Line", "Rect", "Circ", "Oval", "Tria", "Sele", "Move", "Text"
    };

    for (int t = 0; t < TOOL_COUNT; t++) {
        r = layout.btn_tools[t];
        bool act = (state->current_tool == (enum TOOL)t);
        if (act) {
            gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, COLOR_ACCENT_BLUE);
            fb_draw_string_transparent(r.x + 5, r.y + 4, tool_labels[t], COLOR_TEXT_WHITE);
        } else {
            fb_draw_string_transparent(r.x + 5, r.y + 4, tool_labels[t], COLOR_TEXT_MUTED);
        }
    }

    /* ---------------------------------------------------------------------- */
    /* 4. Left Dock: Brush Settings Panel                                     */
    /* ---------------------------------------------------------------------- */
    gfx_draw_rounded_rect_filled(layout.brush_x, layout.content_y, layout.brush_w, layout.brush_h, 6, COLOR_PANEL_BG);
    fb_draw_rect(layout.brush_x, layout.content_y, layout.brush_w, layout.brush_h, COLOR_PANEL_BORDER);
    fb_draw_string_transparent(layout.brush_x + 8, layout.content_y + 6, "Brush Settings", COLOR_TEXT_WHITE);
    fb_fill_rect(layout.brush_x + 4, layout.content_y + 22, layout.brush_w - 8, 1, COLOR_PANEL_BORDER);

    /* Stroke Wave Curve Preview */
    int sp_x = layout.brush_x + 8;
    int sp_y = layout.content_y + 26;
    int sp_w = layout.brush_w - 16;
    int sp_h = 32;
    gfx_draw_rounded_rect_filled(sp_x, sp_y, sp_w, sp_h, 4, 0xFF090D14);
    fb_draw_rect(sp_x, sp_y, sp_w, sp_h, COLOR_PANEL_BORDER);

    int mid_y = sp_y + sp_h / 2;
    int max_thick = state->brush_size / 3 + 2;
    if (max_thick > 10) max_thick = 10;

    for (int t = 8; t < sp_w - 8; t++) {
        int px = sp_x + t;
        int norm = ((t - 8) * 1000) / (sp_w - 16);
        int wave_off = (norm < 500) ?
            -((norm * (500 - norm)) * 5) / 62500 :
            (((norm - 500) * (1000 - norm)) * 5) / 62500;
        int py = mid_y + wave_off;
        int taper = (norm < 500) ? norm : (1000 - norm);
        int half_t = (max_thick * taper) / 500;
        if (half_t < 1) half_t = 1;
        for (int vy = py - half_t; vy <= py + half_t; vy++) {
            if (vy > sp_y + 1 && vy < sp_y + sp_h - 2) {
                app_host_pixels(win)[vy * win->width + px] = state->current_color | 0xFF000000;
            }
        }
    }

    /* Sliders: Size, Opacity, Flow, Spacing, Hardness */
    const char *slider_names[5] = {"Size", "Opacity", "Flow", "Spacing", "Hardness"};
    int slider_vals[5] = {state->brush_size, state->brush_opacity, state->brush_flow, state->brush_spacing, state->brush_hardness};
    bool slider_pct[5] = {false, true, true, true, true};
    struct rect s_rects[5] = {
        layout.slider_size, layout.slider_opacity, layout.slider_flow,
        layout.slider_spacing, layout.slider_hardness
    };

    for (int s = 0; s < 5; s++) {
        r = s_rects[s];
        int lbl_y = r.y - 14;
        fb_draw_string_transparent(layout.brush_x + 8, lbl_y, slider_names[s], COLOR_TEXT_MUTED);

        char val_buf[16];
        if (slider_pct[s]) snprintf(val_buf, sizeof(val_buf), "%d%%", slider_vals[s]);
        else snprintf(val_buf, sizeof(val_buf), "%d px", slider_vals[s]);
        fb_draw_string_transparent(layout.brush_x + layout.brush_w - 48, lbl_y, val_buf, COLOR_TEXT_WHITE);

        /* Slider track */
        gfx_draw_rounded_rect_filled(r.x, r.y + 2, r.w, 4, 2, 0xFF1E283D);
        int fill_w = (slider_vals[s] * r.w) / (slider_pct[s] ? 100 : 64);
        if (fill_w > r.w) fill_w = r.w;
        if (fill_w < 0) fill_w = 0;
        gfx_draw_rounded_rect_filled(r.x, r.y + 2, fill_w, 4, 2, COLOR_ACCENT_BLUE);
        gfx_draw_circle_filled(r.x + fill_w, r.y + 4, 4, 0xFFFFFFFF);
    }

    /* Tip Presets */
    for (int i = 0; i < 5; i++) {
        r = layout.btn_tips[i];
        bool act = (state->brush_tip == i);
        gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, act ? COLOR_ACCENT_BLUE : COLOR_BUTTON_BG);
        fb_draw_rect(r.x, r.y, r.w, r.h, act ? 0xFFFFFFFF : COLOR_BUTTON_BORDER);
        if (i == 0) gfx_draw_circle_filled(r.x + 11, r.y + 11, 4, COLOR_TEXT_WHITE);
        else if (i == 1) gfx_draw_circle_aa(r.x + 11, r.y + 11, 5, COLOR_TEXT_WHITE);
        else if (i == 2) fb_fill_rect(r.x + 6, r.y + 6, 10, 10, COLOR_TEXT_WHITE);
        else if (i == 3) { fb_fill_rect(r.x + 5, r.y + 5, 4, 4, COLOR_TEXT_WHITE); fb_fill_rect(r.x + 13, r.y + 13, 4, 4, COLOR_TEXT_WHITE); }
        else             { gfx_draw_circle_filled(r.x + 11, r.y + 11, 2, COLOR_TEXT_WHITE); }
    }

    /* Blend Mode */
    r = layout.btn_blend_mode;
    fb_draw_string_transparent(layout.brush_x + 8, r.y + 2, "Mode", COLOR_TEXT_MUTED);
    gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 3, COLOR_BUTTON_BG);
    fb_draw_rect(r.x, r.y, r.w, r.h, COLOR_BUTTON_BORDER);
    fb_draw_string_transparent(r.x + 6, r.y + 2, "Normal v", COLOR_TEXT_WHITE);

    /* Dynamics Checkboxes (Properly spaced with ZERO collision) */
    r = layout.chk_size_pressure;
    gfx_draw_rounded_rect_filled(r.x, r.y, 14, 14, 2, state->size_pressure ? COLOR_ACCENT_BLUE : COLOR_BUTTON_BG);
    fb_draw_rect(r.x, r.y, 14, 14, state->size_pressure ? COLOR_ACCENT_BLUE : COLOR_BUTTON_BORDER);
    if (state->size_pressure) fb_draw_string_transparent(r.x + 2, r.y - 1, "v", COLOR_TEXT_WHITE);
    fb_draw_string_transparent(r.x + 20, r.y + 1, "Size Pressure", COLOR_TEXT_WHITE);

    r = layout.chk_opacity_pressure;
    gfx_draw_rounded_rect_filled(r.x, r.y, 14, 14, 2, state->opacity_pressure ? COLOR_ACCENT_BLUE : COLOR_BUTTON_BG);
    fb_draw_rect(r.x, r.y, 14, 14, state->opacity_pressure ? COLOR_ACCENT_BLUE : COLOR_BUTTON_BORDER);
    if (state->opacity_pressure) fb_draw_string_transparent(r.x + 2, r.y - 1, "v", COLOR_TEXT_WHITE);
    fb_draw_string_transparent(r.x + 20, r.y + 1, "Opacity Dyn", COLOR_TEXT_WHITE);

    r = layout.chk_angle_jitter;
    gfx_draw_rounded_rect_filled(r.x, r.y, 14, 14, 2, state->angle_jitter ? COLOR_ACCENT_BLUE : COLOR_BUTTON_BG);
    fb_draw_rect(r.x, r.y, 14, 14, state->angle_jitter ? COLOR_ACCENT_BLUE : COLOR_BUTTON_BORDER);
    if (state->angle_jitter) fb_draw_string_transparent(r.x + 2, r.y - 1, "v", COLOR_TEXT_WHITE);
    fb_draw_string_transparent(r.x + 20, r.y + 1, "Angle Jitter", COLOR_TEXT_WHITE);

    /* ---------------------------------------------------------------------- */
    /* 5. Center Workspace & 'Untitled' Canvas                                */
    /* ---------------------------------------------------------------------- */
    /* Document Tab Bar Header */
    int tab_y = layout.ws_y;
    fb_fill_rect(layout.ws_x, tab_y, layout.ws_w, 24, 0xFF0E1420);
    fb_fill_rect(layout.ws_x, tab_y + 23, layout.ws_w, 1, 0xFF1E283D);

    /* Active Tab: Untitled */
    gfx_draw_rounded_rect_filled(layout.ws_x + 2, tab_y + 2, 96, 21, 4, COLOR_PANEL_BG);
    fb_fill_rect(layout.ws_x + 2, tab_y + 2, 96, 2, COLOR_ACCENT_BLUE);
    fb_draw_string_transparent(layout.ws_x + 8, tab_y + 5, "Untitled", COLOR_TEXT_WHITE);
    fb_draw_string_transparent(layout.ws_x + 82, tab_y + 5, "x", COLOR_TEXT_MUTED);

    /* Add Tab [+] */
    gfx_draw_rounded_rect_filled(layout.ws_x + 102, tab_y + 3, 20, 19, 3, COLOR_BUTTON_BG);
    fb_draw_string_transparent(layout.ws_x + 108, tab_y + 5, "+", COLOR_TEXT_MUTED);

    /* Resolution Readout */
    char doc_info[48];
    snprintf(doc_info, sizeof(doc_info), "%dx%d px  RGB/8", layout.canvas_w, layout.canvas_h);
    fb_draw_string_transparent(layout.ws_x + layout.ws_w - 140, tab_y + 5, doc_info, COLOR_TEXT_MUTED);

    /* Top Ruler spanning entire canvas */
    int rtop_y = tab_y + 24;
    fb_fill_rect(layout.canvas_x, rtop_y, layout.canvas_w, layout.ruler_thick, 0xFF101624);
    fb_fill_rect(layout.canvas_x, rtop_y + layout.ruler_thick - 1, layout.canvas_w, 1, 0xFF1E283D);
    for (int rx = 0; rx < layout.canvas_w; rx += 10) {
        int h_tick = (rx % 100 == 0) ? 7 : ((rx % 50 == 0) ? 4 : 2);
        fb_fill_rect(layout.canvas_x + rx, rtop_y + layout.ruler_thick - h_tick, 1, h_tick, 0xFF334155);
        if (rx % 100 == 0 && rx < layout.canvas_w - 24) {
            char r_txt[8];
            snprintf(r_txt, sizeof(r_txt), "%d", rx);
            fb_draw_string_transparent(layout.canvas_x + rx + 2, rtop_y + 1, r_txt, 0xFF64748B);
        }
    }

    /* Left Ruler spanning entire canvas */
    int rleft_x = layout.ws_x;
    fb_fill_rect(rleft_x, layout.canvas_y, layout.ruler_thick, layout.canvas_h, 0xFF101624);
    fb_fill_rect(rleft_x + layout.ruler_thick - 1, layout.canvas_y, 1, layout.canvas_h, 0xFF1E283D);
    for (int ry = 0; ry < layout.canvas_h; ry += 10) {
        int w_tick = (ry % 100 == 0) ? 7 : ((ry % 50 == 0) ? 4 : 2);
        fb_fill_rect(rleft_x + layout.ruler_thick - w_tick, layout.canvas_y + ry, w_tick, 1, 0xFF334155);
        if (ry % 100 == 0 && ry < layout.canvas_h - 10) {
            char r_txt[8];
            snprintf(r_txt, sizeof(r_txt), "%d", ry / 100);
            fb_draw_string_transparent(rleft_x + 3, layout.canvas_y + ry + 1, r_txt, 0xFF64748B);
        }
    }

    /* Canvas Outer Border & Fast Blit */
    fb_draw_rect(layout.canvas_x - 1, layout.canvas_y - 1, layout.canvas_w + 2, layout.canvas_h + 2, 0xFF1E283D);
    uint32_t *comp = state->composite_buffer;
    uint32_t *win_buf = app_host_pixels(win);

    for (int cy = 0; cy < layout.canvas_h; cy++) {
        memcpy(&win_buf[(layout.canvas_y + cy) * win->width + layout.canvas_x],
               &comp[cy * CANVAS_STRIDE],
               layout.canvas_w * 4);
    }

    /* Grid overlay */
    if (state->grid_enabled && state->grid_size > 0) {
        for (int gx = state->grid_size; gx < layout.canvas_w; gx += state->grid_size) {
            for (int gy = 0; gy < layout.canvas_h; gy++) {
                int idx = (layout.canvas_y + gy) * win->width + (layout.canvas_x + gx);
                if (idx >= 0 && idx < win->width * win->height)
                    win_buf[idx] = 0xFF2A374F;
            }
        }
        for (int gy = state->grid_size; gy < layout.canvas_h; gy += state->grid_size) {
            for (int gx = 0; gx < layout.canvas_w; gx++) {
                int idx = (layout.canvas_y + gy) * win->width + (layout.canvas_x + gx);
                if (idx >= 0 && idx < win->width * win->height)
                    win_buf[idx] = 0xFF2A374F;
            }
        }
        dirty_rect_add(win->x + layout.canvas_x, win->y + layout.canvas_y, layout.canvas_w, layout.canvas_h);
    }

    /* ---------------------------------------------------------------------- */
    /* 6. Right Dock: Top Deck (Color & Swatches)                             */
    /* ---------------------------------------------------------------------- */
    gfx_draw_rounded_rect_filled(layout.right_x, layout.color_y, layout.right_w, layout.color_h, 6, COLOR_PANEL_BG);
    fb_draw_rect(layout.right_x, layout.color_y, layout.right_w, layout.color_h, COLOR_PANEL_BORDER);

    /* Tabs: Color vs Palette */
    bool is_color_tab = (state->right_top_tab == 0);
    r = layout.tab_color;
    fb_draw_string_transparent(r.x + 6, r.y + 4, "Color", is_color_tab ? COLOR_TEXT_WHITE : COLOR_TEXT_MUTED);
    if (is_color_tab) fb_fill_rect(r.x + 4, r.y + 18, r.w - 8, 2, COLOR_ACCENT_BLUE);

    r = layout.tab_palette;
    fb_draw_string_transparent(r.x + 6, r.y + 4, "Palette", !is_color_tab ? COLOR_TEXT_WHITE : COLOR_TEXT_MUTED);
    if (!is_color_tab) fb_fill_rect(r.x + 4, r.y + 18, r.w - 8, 2, COLOR_ACCENT_BLUE);

    fb_fill_rect(layout.right_x + 4, layout.color_y + 24, layout.right_w - 8, 1, COLOR_PANEL_BORDER);

    if (is_color_tab) {
        /* Primary / Secondary chips */
        int chip_y = layout.color_y + 30;
        gfx_draw_rounded_rect_filled(layout.right_x + 14, chip_y + 6, 12, 12, 2, state->secondary_color);
        fb_draw_rect(layout.right_x + 14, chip_y + 6, 12, 12, COLOR_PANEL_BORDER);
        gfx_draw_rounded_rect_filled(layout.right_x + 8, chip_y, 12, 12, 2, state->current_color);
        fb_draw_rect(layout.right_x + 8, chip_y, 12, 12, 0xFFFFFFFF);

        /* 2D Sat / Val Matrix */
        update_sat_val_cache(state);
        r = layout.color_matrix;
        for (int py = 0; py < r.h; py++) {
            memcpy(&win_buf[(r.y + py) * win->width + r.x],
                   &state->sat_val_cache[py * 120],
                   r.w * 4);
        }
        fb_draw_rect(r.x - 1, r.y - 1, r.w + 2, r.h + 2, COLOR_PANEL_BORDER);

        int cur_cx = r.x + (state->sat * r.w) / 100;
        int cur_cy = r.y + ((100 - state->val) * r.h) / 100;
        gfx_draw_circle_aa(cur_cx, cur_cy, 3, 0xFFFFFFFF);

        /* Hue Rainbow Bar */
        r = layout.hue_bar;
        for (int hy = 0; hy < r.h; hy++) {
            int cur_h = (hy * 360) / r.h;
            color_t hcol = hsv_to_rgb(cur_h, 100, 100);
            for (int hx = 0; hx < r.w; hx++) {
                win_buf[(r.y + hy) * win->width + (r.x + hx)] = hcol | 0xFF000000;
            }
        }
        fb_draw_rect(r.x - 1, r.y - 1, r.w + 2, r.h + 2, COLOR_PANEL_BORDER);
        int thumb_y = r.y + (state->hue * r.h) / 360;
        fb_draw_rect(r.x - 1, thumb_y - 1, r.w + 2, 3, 0xFFFFFFFF);

        /* Numeric Readouts */
        int ro_y = layout.color_matrix.y + layout.color_matrix.h + 6;
        char hsv_buf[32], rgb_buf[32], hex_buf[16];
        snprintf(hsv_buf, sizeof(hsv_buf), "H:%d S:%d V:%d", state->hue, state->sat, state->val);
        uint32_t c = state->current_color;
        snprintf(rgb_buf, sizeof(rgb_buf), "R:%d G:%d B:%d", (c>>16)&0xFF, (c>>8)&0xFF, c&0xFF);
        snprintf(hex_buf, sizeof(hex_buf), "#%06X", (unsigned int)(c & 0x00FFFFFF));

        fb_draw_string_transparent(layout.right_x + 8, ro_y, hsv_buf, COLOR_TEXT_MUTED);
        fb_draw_string_transparent(layout.right_x + 8, ro_y + 12, rgb_buf, COLOR_TEXT_MUTED);
        fb_draw_string_transparent(layout.right_x + layout.right_w - 56, ro_y + 12, hex_buf, COLOR_TEXT_WHITE);

        /* Quick Swatches */
        for (int i = 0; i < 8; i++) {
            r = layout.swatches[i];
            gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 2, quick_swatches[i]);
            if (state->current_color == quick_swatches[i]) {
                fb_draw_rect(r.x - 1, r.y - 1, r.w + 2, r.h + 2, 0xFFFFFFFF);
            }
        }
    } else {
        /* Full 24-Color Artist Palette Grid */
        for (int p = 0; p < 24; p++) {
            r = layout.palette_grid[p];
            gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 3, artist_palette[p]);
            fb_draw_rect(r.x, r.y, r.w, r.h, COLOR_PANEL_BORDER);
            if (state->current_color == artist_palette[p]) {
                fb_draw_rect(r.x - 2, r.y - 2, r.w + 4, r.h + 4, 0xFFFFFFFF);
            }
        }
    }

    /* ---------------------------------------------------------------------- */
    /* 7. Right Dock: Bottom Deck (Layers / History / Nav)                    */
    /* ---------------------------------------------------------------------- */
    gfx_draw_rounded_rect_filled(layout.right_x, layout.deck2_y, layout.right_w, layout.deck2_h, 6, COLOR_PANEL_BG);
    fb_draw_rect(layout.right_x, layout.deck2_y, layout.right_w, layout.deck2_h, COLOR_PANEL_BORDER);

    /* Tabs */
    int btab = state->right_bottom_tab;

    r = layout.tab_layers;
    fb_draw_string_transparent(r.x + 4, r.y + 4, "Layers", btab == 0 ? COLOR_TEXT_WHITE : COLOR_TEXT_MUTED);
    if (btab == 0) fb_fill_rect(r.x + 2, r.y + 18, r.w - 4, 2, COLOR_ACCENT_BLUE);

    r = layout.tab_history;
    fb_draw_string_transparent(r.x + 4, r.y + 4, "Hist", btab == 1 ? COLOR_TEXT_WHITE : COLOR_TEXT_MUTED);
    if (btab == 1) fb_fill_rect(r.x + 2, r.y + 18, r.w - 4, 2, COLOR_ACCENT_BLUE);

    r = layout.tab_navigator;
    fb_draw_string_transparent(r.x + 4, r.y + 4, "Nav", btab == 2 ? COLOR_TEXT_WHITE : COLOR_TEXT_MUTED);
    if (btab == 2) fb_fill_rect(r.x + 2, r.y + 18, r.w - 4, 2, COLOR_ACCENT_BLUE);

    fb_fill_rect(layout.right_x + 4, layout.deck2_y + 24, layout.right_w - 8, 1, COLOR_PANEL_BORDER);

    if (btab == 0) {
        /* Layers Tab */
        r = layout.btn_layer_add;
        gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 2, COLOR_BUTTON_BG);
        fb_draw_string_transparent(r.x + 4, r.y + 2, "+", COLOR_TEXT_WHITE);

        r = layout.btn_layer_del;
        gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 2, COLOR_BUTTON_BG);
        fb_draw_string_transparent(r.x + 5, r.y + 2, "-", 0xFFF43F5E);

        /* Blend Mode & Opacity */
        int lm_y = layout.deck2_y + 28;
        gfx_draw_rounded_rect_filled(layout.right_x + 8, lm_y, 58, 16, 2, COLOR_BUTTON_BG);
        fb_draw_rect(layout.right_x + 8, lm_y, 58, 16, COLOR_BUTTON_BORDER);
        fb_draw_string_transparent(layout.right_x + 10, lm_y + 1, "Normal v", COLOR_TEXT_WHITE);
        fb_draw_string_transparent(layout.right_x + 72, lm_y + 1, "Op: 100%", COLOR_TEXT_MUTED);

        /* Layers Stack */
        for (int i = 3; i >= 0; i--) {
            int slot = 3 - i;
            r = layout.layer_rows[slot];
            if (i < state->layer_count) {
                struct paint_layer *l = &state->layers[i];
                bool act = (state->active_layer == i);
                if (act) {
                    gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, 0xFF1D3557);
                    fb_draw_rect(r.x, r.y, r.w, r.h, COLOR_ACCENT_BLUE);
                } else {
                    gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, 0xFF141A29);
                }

                /* Eye Toggle */
                if (i == 0) {
                    fb_draw_string_transparent(r.x + 8, r.y + 9, "L", COLOR_TEXT_MUTED);
                } else {
                    fb_draw_string_transparent(r.x + 8, r.y + 9, l->visible ? "O" : "-", l->visible ? 0xFF22C55E : COLOR_TEXT_MUTED);
                }

                /* Thumbnail */
                int th_x = r.x + 24;
                int th_y = r.y + 5;
                int th_w = 22, th_h = 22;
                if (!state->is_drawing) {
                    for (int thy = 0; thy < th_h; thy++) {
                        int sy_l = (thy * layout.canvas_h) / th_h;
                        int s_row = sy_l * CANVAS_STRIDE;
                        for (int thx = 0; thx < th_w; thx++) {
                            int sx_l = (thx * layout.canvas_w) / th_w;
                            uint32_t px = l->pixels[s_row + sx_l];
                            uint8_t a = (px >> 24) & 0xFF;
                            uint32_t bg_th = (((thx / 4) + (thy / 4)) & 1) ? 0xFF242E40 : 0xFF181E2E;
                            uint32_t tc = (a > 0) ? blend_pixels(px, bg_th, a) : bg_th;
                            win_buf[(th_y + thy) * win->width + (th_x + thx)] = tc | 0xFF000000;
                        }
                    }
                }
                fb_draw_rect(th_x - 1, th_y - 1, th_w + 2, th_h + 2, COLOR_PANEL_BORDER);

                /* Layer Name & readout */
                fb_draw_string_transparent(r.x + 52, r.y + 3, l->name, act ? COLOR_TEXT_WHITE : 0xFFCBD5E1);
                fb_draw_string_transparent(r.x + 52, r.y + 17, "100%", COLOR_TEXT_MUTED);
            } else {
                gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 4, 0xFF0E1320);
                fb_draw_string_transparent(r.x + 52, r.y + 9, "+ Empty", COLOR_TEXT_MUTED);
            }
        }
    } else if (btab == 1) {
        /* History Tab */
        static const char *hist_labels[6] = {
            "New Document", "Brush Stroke", "Eraser Action", "Flood Fill", "Merge Down", "Clear Canvas"
        };
        for (int h = 0; h < 6; h++) {
            r = layout.hist_items[h];
            bool act = (state->active_history_idx == h);
            if (act) {
                gfx_draw_rounded_rect_filled(r.x, r.y, r.w, r.h, 3, COLOR_ACCENT_BLUE);
                fb_draw_string_transparent(r.x + 8, r.y + 3, hist_labels[h], COLOR_TEXT_WHITE);
            } else {
                fb_draw_string_transparent(r.x + 8, r.y + 3, hist_labels[h], COLOR_TEXT_MUTED);
            }
        }
    } else {
        /* Navigator Tab */
        int nav_tx = layout.right_x + 10;
        int nav_ty = layout.deck2_y + 32;
        int nav_tw = layout.right_w - 20;
        int nav_th = layout.deck2_h - 44;
        if (nav_tw > 180) nav_tw = 180;
        if (nav_th > 140) nav_th = 140;

        if (!state->is_drawing && nav_tw > 10 && nav_th > 10) {
            for (int ty = 0; ty < nav_th; ty++) {
                int src_y = (ty * layout.canvas_h) / nav_th;
                int row_off = src_y * CANVAS_STRIDE;
                for (int tx = 0; tx < nav_tw; tx++) {
                    int src_x = (tx * layout.canvas_w) / nav_tw;
                    uint32_t px_col = comp[row_off + src_x];
                    win_buf[(nav_ty + ty) * win->width + (nav_tx + tx)] = px_col | 0xFF000000;
                }
            }
            fb_draw_rect(nav_tx - 1, nav_ty - 1, nav_tw + 2, nav_th + 2, COLOR_PANEL_BORDER);
            fb_draw_rect(nav_tx + 2, nav_ty + 2, nav_tw - 4, nav_th - 4, 0xFFEF4444);
        }
    }

    /* ---------------------------------------------------------------------- */
    /* 8. Status Bar Footer                                                   */
    /* ---------------------------------------------------------------------- */
    int foot_y = win->height - STATUS_BAR_H;
    fb_fill_rect(0, foot_y, win->width, STATUS_BAR_H, 0xFF0E1420);
    fb_fill_rect(0, foot_y, win->width, 1, 0xFF1E283D);

    char stat_l[128];
    snprintf(stat_l, sizeof(stat_l), "%dx%d px  |  Zoom: %d%%  |  Cursor: (%d, %d)  |  %s",
             state->canvas_w, state->canvas_h, state->zoom_percent,
             state->mouse_cx, state->mouse_cy, state->status_toast);
    fb_draw_string_transparent(12, foot_y + 7, stat_l, COLOR_TEXT_MUTED);

    fb_draw_string_transparent(win->width - 150, foot_y + 7, "Format: BMP (32-bit)", COLOR_TEXT_MUTED);
}

/* -------------------------------------------------------------------------- */
/* Mouse Interaction Handler with 100% Dynamic Rect Hit-Testing              */
/* -------------------------------------------------------------------------- */
static void paint_on_mouse(struct window *win, int mx, int my, bool left, bool right) {
    (void)right;
    struct paint_state *state = (struct paint_state *)win->user_data;
    if (!state) return;

    struct paint_layout layout;
    paint_calc_layout(win, &layout);

    int cx = mx - layout.canvas_x;
    int cy = my - layout.canvas_y;

    if (state->snap_to_grid && state->grid_size > 0) {
        cx = (cx / state->grid_size) * state->grid_size;
        cy = (cy / state->grid_size) * state->grid_size;
    }

    if (cx >= 0 && cx < state->canvas_w && cy >= 0 && cy < state->canvas_h) {
        state->mouse_cx = cx;
        state->mouse_cy = cy;
    }

    bool is_click = mouse_left_clicked();
    bool is_pressed = mouse_left_pressed() || left;

    /* Top Bar Hit Testing */
    if (is_click && my < TOP_BAR_H) {
        if (point_in_rect(mx, my, layout.btn_new)) {
            layer_clear(state);
            win->needs_redraw = true;
            return;
        }
        if (point_in_rect(mx, my, layout.btn_open)) {
            import_png(state);
            win->needs_redraw = true;
            return;
        }
        if (point_in_rect(mx, my, layout.btn_save)) {
            export_bmp(state);
            win->needs_redraw = true;
            return;
        }
        if (point_in_rect(mx, my, layout.btn_undo)) {
            undo(state, win);
            return;
        }
        if (point_in_rect(mx, my, layout.btn_redo)) {
            redo(state, win);
            return;
        }
        if (point_in_rect(mx, my, layout.btn_preset_full)) {
            state->canvas_preset = 0;
            snprintf(state->status_toast, sizeof(state->status_toast), "Preset: Auto/Full Workspace");
            paint_on_resize(win, win->width, win->height);
            return;
        }
        if (point_in_rect(mx, my, layout.btn_preset_1024)) {
            state->canvas_preset = 1024;
            snprintf(state->status_toast, sizeof(state->status_toast), "Preset: 1024x800");
            paint_on_resize(win, win->width, win->height);
            return;
        }
        if (point_in_rect(mx, my, layout.btn_preset_512)) {
            state->canvas_preset = 512;
            snprintf(state->status_toast, sizeof(state->status_toast), "Preset: 512x512");
            paint_on_resize(win, win->width, win->height);
            return;
        }
        if (point_in_rect(mx, my, layout.btn_preset_256)) {
            state->canvas_preset = 256;
            snprintf(state->status_toast, sizeof(state->status_toast), "Preset: 256x256");
            paint_on_resize(win, win->width, win->height);
            return;
        }
        if (point_in_rect(mx, my, layout.btn_zoom_out)) {
            if (state->zoom_percent > 25) state->zoom_percent -= 25;
            win->needs_redraw = true;
            return;
        }
        if (point_in_rect(mx, my, layout.btn_zoom_in)) {
            if (state->zoom_percent < 400) state->zoom_percent += 25;
            win->needs_redraw = true;
            return;
        }
        if (point_in_rect(mx, my, layout.btn_maximize)) {
            paint_toggle_maximize();
            return;
        }
        if (point_in_rect(mx, my, layout.btn_export)) {
            export_bmp(state);
            win->needs_redraw = true;
            return;
        }
    }

    /* Tools Sidebar */
    if (is_click && mx >= layout.tools_x && mx <= layout.tools_x + layout.tools_w) {
        for (int t = 0; t < TOOL_COUNT; t++) {
            if (point_in_rect(mx, my, layout.btn_tools[t])) {
                state->current_tool = (enum TOOL)t;
                win->needs_redraw = true;
                return;
            }
        }
    }

    /* Brush Settings Panel */
    if (mx >= layout.brush_x && mx <= layout.brush_x + layout.brush_w && my >= layout.content_y) {
        /* Sliders with continuous drag */
        struct rect s_rects[5] = {
            layout.slider_size, layout.slider_opacity, layout.slider_flow,
            layout.slider_spacing, layout.slider_hardness
        };
        for (int s = 0; s < 5; s++) {
            struct rect r = s_rects[s];
            if (is_pressed && my >= r.y - 12 && my <= r.y + 16 && mx >= r.x && mx <= r.x + r.w) {
                int ratio = ((mx - r.x) * 100) / r.w;
                if (ratio < 0) ratio = 0; if (ratio > 100) ratio = 100;
                if (s == 0) state->brush_size = 1 + (ratio * 63) / 100;
                else if (s == 1) state->brush_opacity = ratio;
                else if (s == 2) state->brush_flow = ratio;
                else if (s == 3) state->brush_spacing = 5 + (ratio * 45) / 100;
                else if (s == 4) state->brush_hardness = ratio;
                win->needs_redraw = true;
                return;
            }
        }

        /* Tips */
        for (int i = 0; i < 5; i++) {
            if (is_click && point_in_rect(mx, my, layout.btn_tips[i])) {
                state->brush_tip = i;
                win->needs_redraw = true;
                return;
            }
        }

        /* Dynamics Checkboxes */
        if (is_click && point_in_rect(mx, my, layout.chk_size_pressure)) {
            state->size_pressure = !state->size_pressure;
            win->needs_redraw = true;
            return;
        }
        if (is_click && point_in_rect(mx, my, layout.chk_opacity_pressure)) {
            state->opacity_pressure = !state->opacity_pressure;
            win->needs_redraw = true;
            return;
        }
        if (is_click && point_in_rect(mx, my, layout.chk_angle_jitter)) {
            state->angle_jitter = !state->angle_jitter;
            win->needs_redraw = true;
            return;
        }
        return;
    }

    /* Right Dock - Top Deck (Color / Palette) */
    if (mx >= layout.right_x && mx <= layout.right_x + layout.right_w && my >= layout.color_y && my < layout.deck2_y) {
        if (is_click && point_in_rect(mx, my, layout.tab_color)) {
            state->right_top_tab = 0;
            win->needs_redraw = true;
            return;
        }
        if (is_click && point_in_rect(mx, my, layout.tab_palette)) {
            state->right_top_tab = 1;
            win->needs_redraw = true;
            return;
        }

        if (state->right_top_tab == 0) {
            /* 2D Sat / Val Matrix */
            struct rect r = layout.color_matrix;
            if (is_pressed && point_in_rect(mx, my, r)) {
                state->sat = ((mx - r.x) * 100) / r.w;
                state->val = 100 - ((my - r.y) * 100) / r.h;
                state->current_color = hsv_to_rgb(state->hue, state->sat, state->val);
                win->needs_redraw = true;
                return;
            }

            /* Hue Rainbow Slider */
            r = layout.hue_bar;
            if (is_pressed && mx >= r.x - 4 && mx <= r.x + r.w + 4 && my >= r.y && my <= r.y + r.h) {
                state->hue = ((my - r.y) * 360) / r.h;
                state->cached_hue = -1;
                state->current_color = hsv_to_rgb(state->hue, state->sat, state->val);
                win->needs_redraw = true;
                return;
            }

            /* Swatches */
            if (is_click) {
                for (int i = 0; i < 8; i++) {
                    if (point_in_rect(mx, my, layout.swatches[i])) {
                        state->current_color = quick_swatches[i];
                        win->needs_redraw = true;
                        return;
                    }
                }
            }
        } else {
            /* Palette grid click */
            if (is_click) {
                for (int p = 0; p < 24; p++) {
                    if (point_in_rect(mx, my, layout.palette_grid[p])) {
                        state->current_color = artist_palette[p];
                        win->needs_redraw = true;
                        return;
                    }
                }
            }
        }
        return;
    }

    /* Right Dock - Bottom Deck (Layers / History / Nav) */
    if (mx >= layout.right_x && mx <= layout.right_x + layout.right_w && my >= layout.deck2_y) {
        if (is_click && point_in_rect(mx, my, layout.tab_layers)) {
            state->right_bottom_tab = 0;
            win->needs_redraw = true;
            return;
        }
        if (is_click && point_in_rect(mx, my, layout.tab_history)) {
            state->right_bottom_tab = 1;
            win->needs_redraw = true;
            return;
        }
        if (is_click && point_in_rect(mx, my, layout.tab_navigator)) {
            state->right_bottom_tab = 2;
            win->needs_redraw = true;
            return;
        }

        if (state->right_bottom_tab == 0) {
            if (is_click && point_in_rect(mx, my, layout.btn_layer_add)) {
                layer_add(state);
                win->needs_redraw = true;
                return;
            }
            if (is_click && point_in_rect(mx, my, layout.btn_layer_del)) {
                layer_delete(state);
                win->needs_redraw = true;
                return;
            }
            for (int i = 3; i >= 0; i--) {
                int slot = 3 - i;
                if (is_click && i < state->layer_count) {
                    if (point_in_rect(mx, my, layout.layer_vis[slot]) && i > 0) {
                        state->layers[i].visible = !state->layers[i].visible;
                        composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
                        win->needs_redraw = true;
                        return;
                    }
                    if (point_in_rect(mx, my, layout.layer_rows[slot])) {
                        state->active_layer = i;
                        win->needs_redraw = true;
                        return;
                    }
                }
            }
        }
        return;
    }

    if (state->current_tool == TOOL_SELECT) {
        if (is_pressed && cx >= 0 && cy >= 0 && cx < state->canvas_w && cy < state->canvas_h) {
            if (!state->is_drawing) {
                state->is_drawing = true;
                state->start_x = cx; state->start_y = cy;
                state->sel_x = cx; state->sel_y = cy;
                state->sel_w = 0; state->sel_h = 0;
                state->has_selection = false;
            } else {
                int x0 = state->start_x, y0 = state->start_y;
                state->sel_x = (cx < x0) ? cx : x0;
                state->sel_y = (cy < y0) ? cy : y0;
                state->sel_w = (cx < x0) ? (x0 - cx) : (cx - x0);
                state->sel_h = (cy < y0) ? (y0 - cy) : (cy - y0);
                if (state->sel_w < 1) state->sel_w = 1;
                if (state->sel_h < 1) state->sel_h = 1;
            }
            win->needs_redraw = true;
        } else if (!is_pressed && state->is_drawing) {
            state->is_drawing = false;
            if (state->sel_w > 1 && state->sel_h > 1) state->has_selection = true;
            win->needs_redraw = true;
        }
        // Draw selection outline (marching ants) - simple rect
        if (state->has_selection || state->is_drawing) {
            composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
            // draw dashed rect on composite (we'll just draw on content buffer)
            int sx = layout.canvas_x + state->sel_x;
            int sy = layout.canvas_y + state->sel_y;
            // top/bottom
            for (int x = 0; x < state->sel_w; x++) {
                if (sx + x < win->width) {
                    app_host_pixels(win)[(sy) * win->width + (sx + x)] = 0xFFFFFFFF;
                    if (sy + state->sel_h - 1 < win->height)
                        app_host_pixels(win)[(sy + state->sel_h - 1) * win->width + (sx + x)] = 0xFFFFFFFF;
                }
            }
            for (int y = 0; y < state->sel_h; y++) {
                if (sy + y < win->height) {
                    app_host_pixels(win)[(sy + y) * win->width + sx] = 0xFFFFFFFF;
                    if (sx + state->sel_w - 1 < win->width)
                        app_host_pixels(win)[(sy + y) * win->width + (sx + state->sel_w - 1)] = 0xFFFFFFFF;
                }
            }
            dirty_rect_add(win->x + sx, win->y + sy, state->sel_w, state->sel_h);
        }
        return;
    }

    if (state->current_tool == TOOL_SELECT) {
        if (is_pressed && cx >= 0 && cy >= 0 && cx < state->canvas_w && cy < state->canvas_h) {
            if (!state->is_drawing) {
                state->is_drawing = true;
                state->start_x = cx; state->start_y = cy;
                state->sel_x = cx; state->sel_y = cy;
                state->sel_w = 1; state->sel_h = 1;
                state->has_selection = false;
            } else {
                int x0 = state->start_x, y0 = state->start_y;
                state->sel_x = (cx < x0) ? cx : x0;
                state->sel_y = (cy < y0) ? cy : y0;
                state->sel_w = (cx < x0) ? (x0 - cx) : (cx - x0);
                state->sel_h = (cy < y0) ? (y0 - cy) : (cy - y0);
                if (state->sel_w < 1) state->sel_w = 1;
                if (state->sel_h < 1) state->sel_h = 1;
            }
            win->needs_redraw = true;
        } else if (!is_pressed && state->is_drawing) {
            state->is_drawing = false;
            if (state->sel_w > 2 && state->sel_h > 2) state->has_selection = true;
            win->needs_redraw = true;
        }
        // Draw selection outline
        if (state->is_drawing || state->has_selection) {
            composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
            int sx = layout.canvas_x + state->sel_x;
            int sy = layout.canvas_y + state->sel_y;
            for (int x = 0; x < state->sel_w && sx + x < win->width; x++) {
                if (sy >= 0 && sy < win->height) app_host_pixels(win)[sy * win->width + sx + x] = 0xFFFFFFFF;
                if (sy + state->sel_h - 1 >= 0 && sy + state->sel_h - 1 < win->height)
                    app_host_pixels(win)[(sy + state->sel_h - 1) * win->width + sx + x] = 0xFFFFFFFF;
            }
            for (int y = 0; y < state->sel_h && sy + y < win->height; y++) {
                if (sx >= 0 && sx < win->width) app_host_pixels(win)[(sy + y) * win->width + sx] = 0xFFFFFFFF;
                if (sx + state->sel_w - 1 >= 0 && sx + state->sel_w - 1 < win->width)
                    app_host_pixels(win)[(sy + y) * win->width + (sx + state->sel_w - 1)] = 0xFFFFFFFF;
            }
            dirty_rect_add(win->x + sx, win->y + sy, state->sel_w, state->sel_h);
        }
        return;
    }

    if (state->current_tool == TOOL_MOVE) {
        uint32_t *act = state->layers[state->active_layer].pixels;
        if (is_pressed && cx >= 0 && cy >= 0 && cx < state->canvas_w && cy < state->canvas_h) {
            if (!state->is_drawing) {
                state->is_drawing = true;
                state->move_start_x = cx;
                state->move_start_y = cy;
                if (state->move_backup) kfree(state->move_backup);
                state->move_backup = kmalloc(CANVAS_STRIDE * state->canvas_h * 4);
                if (state->move_backup) memcpy(state->move_backup, act, CANVAS_STRIDE * state->canvas_h * 4);
            } else {
                int dx = cx - state->move_start_x;
                int dy = cy - state->move_start_y;
                if (state->move_backup) {
                    for (int i = 0; i < state->canvas_w * state->canvas_h; i++) act[i] = 0;
                    for (int y = 0; y < state->canvas_h; y++) {
                        for (int x = 0; x < state->canvas_w; x++) {
                            uint32_t c = state->move_backup[y * CANVAS_STRIDE + x];
                            int nx = x + dx, ny = y + dy;
                            if (nx >= 0 && nx < state->canvas_w && ny >= 0 && ny < state->canvas_h)
                                act[ny * CANVAS_STRIDE + nx] = c;
                        }
                    }
                }
                composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
                win->needs_redraw = true;
            }
        } else if (!is_pressed && state->is_drawing) {
            state->is_drawing = false;
            if (state->move_backup) { kfree(state->move_backup); state->move_backup = NULL; }
            win->needs_redraw = true;
        }
        return;
    }

    if (state->current_tool == TOOL_FILL) {
        if (is_click && cx >= 0 && cy >= 0 && cx < state->canvas_w && cy < state->canvas_h) {
            flood_fill(state, cx, cy, state->current_color);
            win->needs_redraw = true;
        }
        return;
    }

    if (state->current_tool == TOOL_TEXT) {
        if (is_click && cx >= 0 && cy >= 0 && cx < state->canvas_w && cy < state->canvas_h) {
            save_undo(state);
            state->text_active = true;
            state->text_x = cx;
            state->text_y = cy;
            state->text_buf[0] = '\0';
            state->text_len = 0;
            win->needs_redraw = true;
        }
        return;
    }

    if (state->current_tool == TOOL_GRADIENT) {
        if (is_click && cx >= 0 && cy >= 0 && cx < state->canvas_w && cy < state->canvas_h) {
            save_undo(state);
            draw_gradient(state, state->layers[state->active_layer].pixels, state->canvas_w, state->canvas_h,
                          state->current_color, state->secondary_color, false);
            composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
            win->needs_redraw = true;
        }
        return;
    }

    bool is_shape = (state->current_tool == TOOL_LINE ||
                     state->current_tool == TOOL_RECT ||
                     state->current_tool == TOOL_CIRCLE ||
                     state->current_tool == TOOL_ELLIPSE ||
                     state->current_tool == TOOL_TRIANGLE);

    if (is_pressed) {
        if (!state->is_drawing && cx >= 0 && cy >= 0 && cx < state->canvas_w && cy < state->canvas_h) {
            save_undo(state);
            state->is_drawing = true;
            state->start_x = cx; state->start_y = cy;
            state->last_x = cx;  state->last_y = cy;

            uint32_t *act = state->layers[state->active_layer].pixels;
            uint32_t *stroke_target = state->preview_buffer;
            uint8_t alpha = (uint8_t)((state->brush_opacity * 255) / 100);
            memcpy(stroke_target, act, (size_t)CANVAS_STRIDE * state->canvas_h * 4);

            if (is_shape) {
                draw_shape_preview(state, stroke_target, cx, cy, cx, cy, state->current_tool);
                composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
                win->needs_redraw = true;
            } else {
                int r = state->brush_size / 2;
                if (r < 1) r = 1;
                // Build symmetric positions
                int sx[8], sy[8], npos = 1;
                sx[0] = cx; sy[0] = cy;
                if (state->symmetry_mode >= 1) { // horizontal
                    sx[npos] = state->canvas_w - 1 - cx; sy[npos] = cy; npos++;
                }
                if (state->symmetry_mode >= 2) { // vertical
                    sx[npos] = cx; sy[npos] = state->canvas_h - 1 - cy; npos++;
                }
                if (state->symmetry_mode >= 3) { // radial4: both mirrors
                    sx[npos] = state->canvas_w - 1 - cx; sy[npos] = state->canvas_h - 1 - cy; npos++;
                }
                if (state->symmetry_mode >= 4) { // radial8: diagonals
                    sx[npos] = cy; sy[npos] = cx; npos++;
                    sx[npos] = state->canvas_w - 1 - cy; sy[npos] = cx; npos++;
                    sx[npos] = cy; sy[npos] = state->canvas_h - 1 - cx; npos++;
                    sx[npos] = state->canvas_w - 1 - cy; sy[npos] = state->canvas_h - 1 - cx; npos++;
                }
                for (int si = 0; si < npos; si++) {
                    int px = sx[si], py = sy[si];
                    if (px < 0 || px >= state->canvas_w || py < 0 || py >= state->canvas_h) continue;
                    if (state->current_tool == TOOL_BRUSH || state->current_tool == TOOL_PENCIL) {
                        draw_brush_stroke(stroke_target, px, py, r, state->current_color, alpha,
                                          state->brush_hardness, state->brush_flow, state->canvas_w, state->canvas_h);
                    } else if (state->current_tool == TOOL_MARKER) {
                        draw_brush_stroke(stroke_target, px, py, r + 2, state->current_color, 80,
                                          55, state->brush_flow, state->canvas_w, state->canvas_h);
                    } else if (state->current_tool == TOOL_SPRAY) {
                        draw_spray(state, stroke_target, px, py);
                    } else if (state->current_tool == TOOL_ERASER) {
                        draw_eraser(state, stroke_target, px, py, state->brush_size);
                    }
                }

                int pad = r + 4;
                int min_x = cx - pad; if (min_x < 0) min_x = 0;
                int max_x = cx + pad; if (max_x >= state->canvas_w) max_x = state->canvas_w - 1;
                int min_y = cy - pad; if (min_y < 0) min_y = 0;
                int max_y = cy + pad; if (max_y >= state->canvas_h) max_y = state->canvas_h - 1;

                composite_canvas(state, min_x, min_y, max_x - min_x + 1, max_y - min_y + 1);

                for (int y = min_y; y <= max_y; y++) {
                    memcpy(&app_host_pixels(win)[(layout.canvas_y + y) * win->width + (layout.canvas_x + min_x)],
                           &state->composite_buffer[y * CANVAS_STRIDE + min_x],
                           (max_x - min_x + 1) * 4);
                }
                dirty_rect_add(win->x + layout.canvas_x + min_x, win->y + layout.canvas_y + min_y,
                               max_x - min_x + 1, max_y - min_y + 1);
            }
        } else if (state->is_drawing) {
            uint32_t *act = state->layers[state->active_layer].pixels;
            uint32_t *stroke_target = state->preview_buffer;
            uint8_t alpha = (uint8_t)((state->brush_opacity * 255) / 100);

            if (is_shape) {
                memcpy(state->preview_buffer, act, CANVAS_STRIDE * state->canvas_h * 4);
                draw_shape_preview(state, state->preview_buffer, state->start_x, state->start_y, cx, cy, state->current_tool);
                composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
                win->needs_redraw = true;
            } else {
                int r = state->brush_size / 2;
                if (r < 1) r = 1;

                int min_x = (cx < state->last_x ? cx : state->last_x) - r - 4;
                int min_y = (cy < state->last_y ? cy : state->last_y) - r - 4;
                int max_x = (cx > state->last_x ? cx : state->last_x) + r + 4;
                int max_y = (cy > state->last_y ? cy : state->last_y) + r + 4;

                if (min_x < 0) min_x = 0;
                if (min_y < 0) min_y = 0;
                if (max_x >= state->canvas_w) max_x = state->canvas_w - 1;
                if (max_y >= state->canvas_h) max_y = state->canvas_h - 1;

                // Symmetry: draw at mirrored positions
                int npos = 1;
                // We'll collect mirrored (last, current) pairs
                int lx[8], ly[8], cx2[8], cy2[8];
                lx[0]=state->last_x; ly[0]=state->last_y; cx2[0]=cx; cy2[0]=cy; 
                if (state->symmetry_mode >= 1) { // horizontal
                    lx[npos]=state->canvas_w-1-state->last_x; ly[npos]=state->last_y; cx2[npos]=state->canvas_w-1-cx; cy2[npos]=cy; npos++;
                }
                if (state->symmetry_mode >= 2) { // vertical
                    lx[npos]=state->last_x; ly[npos]=state->canvas_h-1-state->last_y; cx2[npos]=cx; cy2[npos]=state->canvas_h-1-cy; npos++;
                }
                if (state->symmetry_mode >= 3) { // radial4
                    lx[npos]=state->canvas_w-1-state->last_x; ly[npos]=state->canvas_h-1-state->last_y; cx2[npos]=state->canvas_w-1-cx; cy2[npos]=state->canvas_h-1-cy; npos++;
                }
                if (state->symmetry_mode >= 4) { // radial8: diagonals
                    lx[npos]=state->last_y; ly[npos]=state->last_x; cx2[npos]=cy; cy2[npos]=cx; npos++;
                    lx[npos]=state->canvas_w-1-state->last_y; ly[npos]=state->last_x; cx2[npos]=state->canvas_w-1-cy; cy2[npos]=cx; npos++;
                    lx[npos]=state->last_y; ly[npos]=state->canvas_h-1-state->last_x; cx2[npos]=cy; cy2[npos]=state->canvas_h-1-cx; npos++;
                    lx[npos]=state->canvas_w-1-state->last_y; ly[npos]=state->canvas_h-1-state->last_x; cx2[npos]=state->canvas_w-1-cy; cy2[npos]=state->canvas_h-1-cx; npos++;
                }
                for (int si = 0; si < npos; si++) {
                    int lxi = lx[si], lyi = ly[si], cxi = cx2[si], cyi = cy2[si];
                    if (lxi < 0 || lxi >= state->canvas_w || lyi < 0 || lyi >= state->canvas_h) continue;
                    if (cxi < 0 || cxi >= state->canvas_w || cyi < 0 || cyi >= state->canvas_h) continue;
                    if (state->current_tool == TOOL_BRUSH || state->current_tool == TOOL_PENCIL) {
                        draw_brush_line(stroke_target, lxi, lyi, cxi, cyi, state->current_color, alpha,
                                        state->brush_size, state->brush_spacing, state->brush_hardness,
                                        state->brush_flow, state->canvas_w, state->canvas_h);
                    } else if (state->current_tool == TOOL_MARKER) {
                        draw_line(stroke_target, lxi, lyi, cxi, cyi, state->current_color, 80, state->brush_size * 2, state->canvas_w, state->canvas_h);
                    } else if (state->current_tool == TOOL_SPRAY) {
                        draw_spray(state, stroke_target, cxi, cyi);
                    } else if (state->current_tool == TOOL_ERASER) {
                        int steps = 4;
                        for (int s = 0; s <= steps; s++) {
                            int ix = lxi + ((cxi - lxi) * s) / steps;
                            int iy = lyi + ((cyi - lyi) * s) / steps;
                            draw_eraser(state, stroke_target, ix, iy, state->brush_size);
                        }
                    }
                }

                state->last_x = cx;
                state->last_y = cy;

                composite_canvas(state, min_x, min_y, max_x - min_x + 1, max_y - min_y + 1);

                /* Ultra-fast direct copy of the stroke bounding box to app_host_pixels(win) without redrawing whole UI */
                for (int y = min_y; y <= max_y; y++) {
                    memcpy(&app_host_pixels(win)[(layout.canvas_y + y) * win->width + (layout.canvas_x + min_x)],
                           &state->composite_buffer[y * CANVAS_STRIDE + min_x],
                           (max_x - min_x + 1) * 4);
                }
                dirty_rect_add(win->x + layout.canvas_x + min_x,
                               win->y + layout.canvas_y + min_y,
                               max_x - min_x + 1,
                               max_y - min_y + 1);
            }
        }
    } else {
        if (state->is_drawing && paint_tool_uses_preview(state->current_tool)) {
            uint32_t *act = state->layers[state->active_layer].pixels;
            size_t layer_bytes = (size_t)CANVAS_STRIDE * state->canvas_h * 4;

            /* Finalize geometry into the same preview raster that was shown live. */
            if (is_shape) {
                memcpy(state->preview_buffer, act, layer_bytes);
                draw_shape_preview(state, state->preview_buffer, state->start_x, state->start_y,
                                   cx, cy, state->current_tool);
            }

            memcpy(act, state->preview_buffer, layer_bytes);
            state->is_drawing = false;
            composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
            win->needs_redraw = true;
            dirty_rect_add(win->x + layout.canvas_x - 2, win->y + layout.canvas_y - 2,
                           layout.canvas_w + 4, layout.canvas_h + 4);
        } else if (state->is_drawing) {
            state->is_drawing = false;
            win->needs_redraw = true;
            dirty_rect_add(win->x, win->y, win->width, win->height);
        }
    }
}

static void paint_on_key(struct window *win, char key, uint8_t scancode) {
    (void)scancode;
    struct paint_state *state = (struct paint_state *)win->user_data;
    if (!state) return;

    if (key == 'f' || key == 'F') {
        paint_toggle_maximize();
        return;
    }

    // Symmetry mode cycle
    if (key == 'y' || key == 'Y') {
        state->symmetry_mode = (state->symmetry_mode + 1) % 5;
        const char *names[] = {"Off", "Horizontal", "Vertical", "Radial4", "Radial8"};
        snprintf(state->status_toast, sizeof(state->status_toast), "Symmetry: %s", names[state->symmetry_mode]);
        win->needs_redraw = true;
        return;
    }
    // Grid toggle
    if (key == 'r' || key == 'R') {
        state->grid_enabled = !state->grid_enabled;
        snprintf(state->status_toast, sizeof(state->status_toast), "Grid: %s", state->grid_enabled ? "On" : "Off");
        win->needs_redraw = true;
        return;
    }
    // Grid size adjust
    if (key == '[') { if (state->grid_size > 4) state->grid_size -= 4; win->needs_redraw = true; return; }
    if (key == ']') { if (state->grid_size < 128) state->grid_size += 4; win->needs_redraw = true; return; }
    // Snap to grid toggle
    if (key == 'n' || key == 'N') { state->snap_to_grid = !state->snap_to_grid; snprintf(state->status_toast, sizeof(state->status_toast), "Snap: %s", state->snap_to_grid ? "On" : "Off"); win->needs_redraw = true; return; }

    // Blend mode cycle for active layer
    if (key == 'm' || key == 'M') {
        state->layers[state->active_layer].blend_mode = (state->layers[state->active_layer].blend_mode + 1) % 5;
        const char *names[] = {"Normal", "Multiply", "Screen", "Overlay", "Add"};
        snprintf(state->status_toast, sizeof(state->status_toast), "Blend: %s", names[state->layers[state->active_layer].blend_mode]);
        composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
        win->needs_redraw = true;
        return;
    }

    if (key == 'e' || key == 'E') { save_undo(state); export_png(state); composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h); win->needs_redraw = true; return; }

    // PNG import
    if (key == 'o' || key == 'O') { import_png(state); win->needs_redraw = true; return; }
    if (scancode == 0x1D || scancode == 0x9D) { // Ctrl pressed? We'll just use plain keys for simplicity
    }

    if (key == 'g' || key == 'G') { save_undo(state); filter_grayscale(state); composite_canvas(state,0,0,state->canvas_w,state->canvas_h); snprintf(state->status_toast,sizeof(state->status_toast),"Filter: Grayscale"); win->needs_redraw=true; return; }
    if (key == 'i' || key == 'I') { save_undo(state); filter_invert(state); composite_canvas(state,0,0,state->canvas_w,state->canvas_h); snprintf(state->status_toast,sizeof(state->status_toast),"Filter: Invert"); win->needs_redraw=true; return; }
    if (key == 'b' || key == 'B') { save_undo(state); filter_blur(state); composite_canvas(state,0,0,state->canvas_w,state->canvas_h); snprintf(state->status_toast,sizeof(state->status_toast),"Filter: Blur"); win->needs_redraw=true; return; }
    if (key == 'h' || key == 'H') { save_undo(state); filter_hue_saturation(state, 30); composite_canvas(state,0,0,state->canvas_w,state->canvas_h); snprintf(state->status_toast,sizeof(state->status_toast),"Filter: Saturation +30"); win->needs_redraw=true; return; }
    if (key == 'k' || key == 'K') { save_undo(state); filter_brightness_contrast(state, 20, 20); composite_canvas(state,0,0,state->canvas_w,state->canvas_h); snprintf(state->status_toast,sizeof(state->status_toast),"Filter: Brightness/Contrast"); win->needs_redraw=true; return; }
    if (key == 'j' || key == 'J') { save_undo(state); filter_sharpen(state); composite_canvas(state,0,0,state->canvas_w,state->canvas_h); snprintf(state->status_toast,sizeof(state->status_toast),"Filter: Sharpen"); win->needs_redraw=true; return; }

    if (state->has_selection) {
        if (key == 'c' || key == 'C') {
            // Copy
            if (state->clipboard) kfree(state->clipboard);
            state->clip_w = state->sel_w;
            state->clip_h = state->sel_h;
            state->clipboard = kmalloc(state->sel_w * state->sel_h * 4);
            if (state->clipboard) {
                uint32_t *act = state->layers[state->active_layer].pixels;
                for (int y = 0; y < state->sel_h; y++)
                    for (int x = 0; x < state->sel_w; x++)
                        state->clipboard[y * state->sel_w + x] = act[(state->sel_y + y) * CANVAS_STRIDE + (state->sel_x + x)];
            }
            snprintf(state->status_toast, sizeof(state->status_toast), "Copied %dx%d", state->sel_w, state->sel_h);
            win->needs_redraw = true;
            return;
        }
        if (key == 'x' || key == 'X') {
            // Cut
            if (state->clipboard) kfree(state->clipboard);
            state->clip_w = state->sel_w;
            state->clip_h = state->sel_h;
            state->clipboard = kmalloc(state->sel_w * state->sel_h * 4);
            if (state->clipboard) {
                uint32_t *act = state->layers[state->active_layer].pixels;
                for (int y = 0; y < state->sel_h; y++)
                    for (int x = 0; x < state->sel_w; x++) {
                        state->clipboard[y * state->sel_w + x] = act[(state->sel_y + y) * CANVAS_STRIDE + (state->sel_x + x)];
                        act[(state->sel_y + y) * CANVAS_STRIDE + (state->sel_x + x)] = 0x00000000;
                    }
            }
            save_undo(state);
            state->has_selection = false;
            composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
            snprintf(state->status_toast, sizeof(state->status_toast), "Cut");
            win->needs_redraw = true;
            return;
        }
        if (key == 'v' || key == 'V') {
            // Paste at mouse cursor (or text position)
            if (state->clipboard && state->clip_w > 0 && state->clip_h > 0) {
                save_undo(state);
                uint32_t *act = state->layers[state->active_layer].pixels;
                int px = state->mouse_cx, py = state->mouse_cy;
                if (px + state->clip_w > state->canvas_w) px = state->canvas_w - state->clip_w;
                if (py + state->clip_h > state->canvas_h) py = state->canvas_h - state->clip_h;
                if (px < 0) px = 0; if (py < 0) py = 0;
                for (int y = 0; y < state->clip_h; y++)
                    for (int x = 0; x < state->clip_w; x++)
                        if (px + x < state->canvas_w && py + y < state->canvas_h)
                            act[(py + y) * CANVAS_STRIDE + (px + x)] = state->clipboard[y * state->clip_w + x];
                composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
                snprintf(state->status_toast, sizeof(state->status_toast), "Pasted");
                win->needs_redraw = true;
            }
            return;
        }
    }

    if (state->text_active) {
        uint32_t *act = state->layers[state->active_layer].pixels;
        if (key == '\b' || key == 127) {
            // Backspace: remove last char (re-render whole text_buf without last char)
            if (state->text_len > 0) {
                state->text_len--;
                state->text_buf[state->text_len] = '\0';
                // Re-render: clear text region and redraw
                // Simple: redraw from text_x,text_y
                int cx = state->text_x;
                int cy = state->text_y;
                // clear a region
                for (int y = 0; y < FONT_HEIGHT + 2; y++)
                    for (int x = 0; x < (state->text_len + 1) * FONT_WIDTH + 2; x++)
                        if (cx + x < state->canvas_w && cy + y < state->canvas_h)
                            act[(cy + y) * CANVAS_STRIDE + (cx + x)] = 0x00000000;
                // redraw text
                int px = cx;
                for (int i = 0; i < state->text_len; i++) {
                    const uint8_t *glyph = font_get_glyph(state->text_buf[i]);
                    for (int gy = 0; gy < FONT_HEIGHT; gy++) {
                        uint8_t row = glyph[gy];
                        for (int gx = 0; gx < FONT_WIDTH; gx++) {
                            if (row & (1 << (FONT_WIDTH - 1 - gx))) {
                                if (px + gx < state->canvas_w && cy + gy < state->canvas_h)
                                    act[(cy + gy) * CANVAS_STRIDE + (px + gx)] = state->current_color;
                            }
                        }
                    }
                    px += FONT_WIDTH;
                }
                composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
                win->needs_redraw = true;
            }
            return;
        }
        if (key == '\n' || key == '\r') {
            state->text_active = false;
            win->needs_redraw = true;
            return;
        }
        if (key >= 32 && key < 127 && state->text_len < 255) {
            state->text_buf[state->text_len++] = key;
            state->text_buf[state->text_len] = '\0';
            // draw char at cursor
            int px = state->text_x + (state->text_len - 1) * FONT_WIDTH;
            int py = state->text_y;
            const uint8_t *glyph = font_get_glyph(key);
            for (int gy = 0; gy < FONT_HEIGHT; gy++) {
                uint8_t row = glyph[gy];
                for (int gx = 0; gx < FONT_WIDTH; gx++) {
                    if (row & (1 << (FONT_WIDTH - 1 - gx))) {
                        if (px + gx < state->canvas_w && py + gy < state->canvas_h)
                            act[(py + gy) * CANVAS_STRIDE + (px + gx)] = state->current_color;
                    }
                }
            }
            composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);
            win->needs_redraw = true;
        }
        return;
    }
}

static void paint_on_close(struct window *win) {
    struct paint_state *state = (struct paint_state *)win->user_data;
    if (state) {
        for (int i = 0; i < state->layer_count; i++) {
            if (state->layers[i].pixels) kfree(state->layers[i].pixels);
        }
        if (state->composite_buffer) kfree(state->composite_buffer);
        if (state->preview_buffer)   kfree(state->preview_buffer);
        if (state->move_backup) kfree(state->move_backup);
        if (state->clipboard) kfree(state->clipboard);
        for (int i = 0; i < state->undo_count; i++) {
            if (state->undo_stack[i]) kfree(state->undo_stack[i]);
        }
        for (int i = 0; i < state->redo_count; i++) {
            if (state->redo_stack[i]) kfree(state->redo_stack[i]);
        }
        kfree(state);
        win->user_data = NULL;
    }
}

/* -------------------------------------------------------------------------- */
/* Public Entry Point                                                         */
/* -------------------------------------------------------------------------- */
struct window *paint_open(void) {
    int sw = fb_get_width();
    int sh = fb_get_height();
    if (sw <= 0) sw = 1024;
    if (sh <= 0) sh = 768;

    int wx = (sw - WIN_DEFAULT_W) / 2;
    if (wx < 10) wx = 10;
    int wy = (sh > WIN_DEFAULT_H + 80) ? 25 : 15;

    struct window *win = wm_create_window("Zarqaa Studio", wx, wy, WIN_DEFAULT_W, WIN_DEFAULT_H);
    if (!win) return NULL;

    struct paint_state *state = kcalloc(1, sizeof(struct paint_state));
    if (!state) {
        wm_destroy_window(win);
        return NULL;
    }

    state->composite_buffer = kmalloc(CANVAS_STRIDE * CANVAS_MAX_H * 4);
    state->preview_buffer   = kmalloc(CANVAS_STRIDE * CANVAS_MAX_H * 4);
    if (!state->composite_buffer || !state->preview_buffer) {
        if (state->composite_buffer) kfree(state->composite_buffer);
        if (state->preview_buffer)   kfree(state->preview_buffer);
        kfree(state);
        wm_destroy_window(win);
        return NULL;
    }

    state->layers[0].pixels = kmalloc(CANVAS_STRIDE * CANVAS_MAX_H * 4);
    state->layers[1].pixels = kcalloc(CANVAS_STRIDE * CANVAS_MAX_H, 4);
    if (!state->layers[0].pixels || !state->layers[1].pixels) {
        if (state->layers[0].pixels) kfree(state->layers[0].pixels);
        if (state->layers[1].pixels) kfree(state->layers[1].pixels);
        kfree(state->composite_buffer);
        kfree(state->preview_buffer);
        kfree(state);
        wm_destroy_window(win);
        return NULL;
    }

    for (int i = 0; i < CANVAS_STRIDE * CANVAS_MAX_H; i++) {
        state->layers[0].pixels[i] = 0x00000000;
    }
    state->layers[0].visible = true;
    state->layers[0].opacity = 255;
    state->layers[0].locked = true;
    snprintf(state->layers[0].name, sizeof(state->layers[0].name), "Background");

    state->layers[1].visible = true;
    state->layers[1].opacity = 255;
    state->layers[1].locked = false;
    snprintf(state->layers[1].name, sizeof(state->layers[1].name), "Layer 1");

    state->layer_count = 2;
    state->active_layer = 1;

    /* Defaults */
    state->current_tool = TOOL_BRUSH;
    state->brush_size = 24;
    state->brush_opacity = 100;
    state->brush_flow = 100;
    state->brush_spacing = 10;
    state->brush_hardness = 92;
    state->brush_tip = 0;
    state->size_pressure = true;
    state->opacity_pressure = true;
    state->angle_jitter = false;

    state->symmetry_mode = 0;
    state->grid_enabled = false;
    state->grid_size = 16;
    state->snap_to_grid = false;

    state->right_top_tab = 0;    /* 0: Color, 1: Palette */
    state->right_bottom_tab = 0; /* 0: Layers, 1: History, 2: Navigator */

    state->hue = 0;
    state->sat = 0;
    state->val = 100;
    state->cached_hue = -1;
    state->current_color = 0xFFFFFFFF;
    state->secondary_color = 0xFF000000;
    state->zoom_percent = 100;
    state->canvas_preset = 0; /* Auto / Full workspace */
    state->rng_seed = 123456789;
    state->active_history_idx = 1;

    struct paint_layout layout;
    paint_calc_layout(win, &layout);
    state->canvas_w = layout.canvas_w;
    state->canvas_h = layout.canvas_h;

    snprintf(state->status_toast, sizeof(state->status_toast), "Ready");
    composite_canvas(state, 0, 0, state->canvas_w, state->canvas_h);

    win->user_data = state;
    win->on_draw = paint_on_draw;
    win->on_mouse = paint_on_mouse;
    win->on_resize = paint_on_resize;
    win->on_key = paint_on_key;
    win->on_close = paint_on_close;

    return win;
}
