/*
 * Zarqaa OS 0.1 - Smart Boot Logger
 * Creator: Abdelhak Chabbi
 */

#include "desktop/window_manager.h"
#include "gui/graphics.h"
#include "gui/renderer.h"
#include "drivers/gpu_renderer.h"
#include "drivers/font.h"
#include "kernel/syslog.h"
#include "kernel/heap.h"
#include "zarqaa/string.h"
#include "desktop/app_host.h"
#include "drivers/framebuffer.h"

// Define colors matching QuantumPeak
#define QP_BG_DARK    0xFF070B12
#define QP_BG_PANEL   0xFF141F30
#define QP_TEXT_MAIN  0xFFFFFFFF
#define QP_TEXT_MUTED 0xFF80A0C4
#define QP_ERROR      0xFFFF4A4A
#define QP_WARN       0xFFFFAE00
#define QP_SUCCESS    0xFF00FF7F
#define QP_CYAN       0xFF00F0FF

#define SCROLLBAR_WIDTH 16
#define BOOT_LOG_CAP    65536
#define BOOT_VIEW_CAP   (BOOT_LOG_CAP + 8192)
#define SUMMARY_CATS    23
#define SUMMARY_TEXT    79
#define GEN7_TAIL_LINES 8

/* Gen7 test button bar under the header. Each button runs the same test as
 * its keyboard shortcut and turns green on PASS or red on FAIL. */
#define GEN7_BTN_TOP    44
#define GEN7_BTN_H      24
#define GEN7_BTN_GAP    4
#define GEN7_BTN_COLS   6
#define GEN7_BTN_ROWS   2
#define LOG_TOP         (GEN7_BTN_TOP + GEN7_BTN_ROWS * (GEN7_BTN_H + GEN7_BTN_GAP) + 6)

enum {
    G7_PROBE, G7_BATCH, G7_3D, G7_RECT, G7_TARGET, G7_SHADERS,
    G7_DUMP, G7_TRI, G7_TRIP, G7_SPIN, G7_VS, G7_PS, G7_COUNT
};

static const char *const gen7_button_labels[G7_COUNT] = {
    "7 Probe", "8 Batch", "9 3D", "0 Rect", "1 Target", "2 Shaders",
    "3 Dump", "4 Tri", "4 Tri+P", "S5 Spin", "5 VS", "6 PS",
};

struct boot_logger_state {
    int scroll_y;
    int last_z;

    int sel_start_line;
    int sel_end_line;
    bool is_selecting;
    bool is_dragging_sb;

    /* Persistent 64 KiB copy of the kernel log and the organised view
     * (summary first, full log after).  No per-frame allocation. */
    char *log;
    int log_cap;
    char *view;
    int view_cap;
    int view_len;
    bool view_dirty;
    int last_klog_len;
    bool jump_bottom;
    /* Latest [Gen7 ...] lines, pinned at the top of the view so manual GPU
     * test output is visible without scrolling. */
    uint32_t gen7_sig;
    bool gen7_sig_valid;
    bool jump_top;
    /* 0 = not run, 1 = PASS, 2 = FAIL, per Gen7 test button. */
    uint8_t test_status[G7_COUNT];
};

extern int klog_read(char *out_buf, int max_len);

/* One summary slot per important subsystem; later lines replace earlier ones
 * so the summary reflects the final boot state. */
static int summary_category(const char *line)
{
    /* Periodic renderer statistics are noise for a boot summary. */
    if (strstr(line, "ZR stats") || strstr(line, "ZR comp") ||
        strstr(line, "ZR perf") || strstr(line, "ZR frame"))
        return -1;

    if (strstr(line, "PANIC")) return 0;
    if (strstr(line, "EXCEPTION")) return 1;
    if (strstr(line, "[ERROR]") || strstr(line, "FAILED") || strstr(line, "failed")) {
        if (!strstr(line, "0 errors") && !strstr(line, "0 error") &&
            !strstr(line, "no errors") && !strstr(line, "failed=0"))
            return 2;
    }
    if (strstr(line, "[WARN]") || strstr(line, "WARNING") ||
        strstr(line, "Stub") || strstr(line, "timed out") ||
        strstr(line, "timeout!") || strstr(line, "timeout ("))
        return 3;
    if (strstr(line, "uACPI Fully Initialized")) return 4;
    if (strstr(line, "[SMP] Found")) return 5;
    if (strstr(line, "[APIC] LAPIC and IOAPIC")) return 6;
    if (strstr(line, "Intel GMA: HD Graphics")) return 7;
    if (strstr(line, "Graphics HAL:")) return 8;
    if (strstr(line, "FB: Non-default mode")) return 9;
    if (strstr(line, "[Gen7")) return 10;
    if (strstr(line, "[AHCI] HBA MMIO")) return 11;
    if (strstr(line, "[FAT] Mounted successfully")) return 12;
    if (strstr(line, "[HDA] Driver initialization complete")) return 13;
    if (strstr(line, "[xHCI] Found Controller")) return 14;
    if (strstr(line, "HID keyboard")) return 15;
    if (strstr(line, "HID relative pointer") ||
        strstr(line, "HID tablet") || strstr(line, "HID boot mouse")) return 16;
    if (strstr(line, "mouse layout:")) return 17;
    if (strstr(line, "[INPUT] Native Input Core ready")) return 18;
    if (strstr(line, "[TAR] Initializing Ramdisk")) return 19;
    if (strstr(line, "calibrated")) return 20;
    if (strstr(line, "All subsystems initialized")) return 21;
    if (strstr(line, "[Desktop] Launching 'Boot Logger'")) return 22;
    return -1;
}

static const char *summary_tag(int cat, const char *text)
{
    if (cat <= 2) return "[!!]";
    if (cat == 3) return "[! ]";
    if (cat == 22) return "[--]";
    if (strstr(text, "pending") || strstr(text, "skipped") ||
        strstr(text, "disabled"))
        return "[! ]";
    if (strstr(text, "not active") || strstr(text, "not advertised"))
        return "[--]";
    return "[OK]";
}

/* Present hardware/driver status first, then platform core, then boot tail. */
static const uint8_t summary_order[] = {
    0, 1, 2, 3,                 /* panic, exception, error, warning */
    7, 8, 9, 10,                /* GPU, graphics HAL, display mode, Gen7 */
    11, 12, 13,                 /* AHCI, FAT, HDA */
    14, 15, 16, 17, 18,         /* xHCI, keyboard, pointer, layout, input core */
    4, 5, 6,                    /* ACPI, SMP, APIC */
    19, 20, 21, 22              /* initrd, timer, subsystem finish, desktop */
};

static void copy_trimmed(char *dst, int cap, const char *src)
{
    while (*src == ' ' || *src == '\t') src++;
    int n = 0;
    while (*src && *src != '\r' && n < cap - 1)
        dst[n++] = *src++;
    bool cut = (*src && *src != '\r');
    while (n > 0 && (dst[n - 1] == ' ' || dst[n - 1] == '\t')) n--;
    if (cut) {
        if (n > cap - 4) n = cap - 4;
        dst[n++] = '.';
        dst[n++] = '.';
        dst[n++] = '.';
    }
    dst[n] = '\0';
}

static int view_appendf(char *buf, int cap, int pos, const char *fmt, ...)
{
    if (pos >= cap - 1) return cap - 1;
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    int n = vsnprintf(buf + pos, (size_t)(cap - pos), fmt, ap);
    __builtin_va_end(ap);
    if (n < 0) return pos;
    if (n >= cap - pos) return cap - 1;
    return pos + n;
}

/* Rebuild the presented text: a short status board first, then the full log. */
static void boot_logger_build_view(struct boot_logger_state *state)
{
    if (!state || !state->log || !state->view) return;

    int raw_len = klog_read(state->log, state->log_cap);

    char summary[SUMMARY_CATS][SUMMARY_TEXT];
    bool have[SUMMARY_CATS];
    memset(have, 0, sizeof(have));

    /* Rolling tail of the newest [Gen7 ...] lines (manual GPU test output). */
    char gen7_tail[GEN7_TAIL_LINES][SUMMARY_TEXT];
    int gen7_count = 0;

    int start = 0;
    char line[256];
    for (int i = 0; i <= raw_len; i++) {
        if (i == raw_len || state->log[i] == '\n') {
            int n = i - start;
            if (n > 0) {
                int m = n < (int)sizeof(line) - 1 ? n : (int)sizeof(line) - 1;
                memcpy(line, state->log + start, (size_t)m);
                line[m] = '\0';
                int cat = summary_category(line);
                if (cat >= 0) {
                    copy_trimmed(summary[cat], SUMMARY_TEXT, line);
                    have[cat] = true;
                }
                if (strstr(line, "[Gen7")) {
                    /* A new manual test starts a fresh block, so the pinned
                     * section never mixes output from earlier tests. */
                    if (strstr(line, "[Gen7 TEST] manual"))
                        gen7_count = 0;
                    copy_trimmed(gen7_tail[gen7_count % GEN7_TAIL_LINES],
                                 SUMMARY_TEXT, line);
                    gen7_count++;
                }
            }
            start = i + 1;
        }
    }

    /* If the Gen7 tail changed (a test just ran), bring the window back to the
     * top where the block is pinned. Periodic stats lines do not change it. */
    int gen7_slots = gen7_count < GEN7_TAIL_LINES ? gen7_count : GEN7_TAIL_LINES;
    uint32_t gen7_sig = 2166136261u;
    for (int i = 0; i < gen7_slots; i++) {
        for (const char *s = gen7_tail[i]; *s; s++) {
            gen7_sig ^= (uint8_t)*s;
            gen7_sig *= 16777619u;
        }
        gen7_sig ^= (uint8_t)'\n';
        gen7_sig *= 16777619u;
    }
    if (state->gen7_sig_valid && gen7_sig != state->gen7_sig)
        state->jump_top = true;
    state->gen7_sig = gen7_sig;
    state->gen7_sig_valid = true;

    int p = 0;
    if (gen7_count > 0) {
        p = view_appendf(state->view, state->view_cap, p,
                         "================ GEN7 TEST ================\n");
        int first = gen7_count > GEN7_TAIL_LINES ? gen7_count - GEN7_TAIL_LINES : 0;
        for (int i = 0; i < gen7_slots; i++)
            p = view_appendf(state->view, state->view_cap, p, "%s\n",
                             gen7_tail[(first + i) % GEN7_TAIL_LINES]);
        p = view_appendf(state->view, state->view_cap, p, "\n");
    }
    p = view_appendf(state->view, state->view_cap, p,
                     "================ SYSTEM SUMMARY ================\n");
    int summary_start = p;
    for (unsigned o = 0; o < sizeof(summary_order) / sizeof(summary_order[0]); o++) {
        int c = summary_order[o];
        if (c < 0 || c >= SUMMARY_CATS || !have[c]) continue;
        p = view_appendf(state->view, state->view_cap, p, "%s %s\n",
                         summary_tag(c, summary[c]), summary[c]);
    }
    if (p == summary_start)
        p = view_appendf(state->view, state->view_cap, p,
                         "[--] No key boot lines found.\n");

    p = view_appendf(state->view, state->view_cap, p,
                     "\n---------------- FULL BOOT LOG ----------------\n\n");

    int room = state->view_cap - p - 1;
    if (raw_len > room) raw_len = room;
    if (raw_len > 0) {
        memcpy(state->view + p, state->log, (size_t)raw_len);
        p += raw_len;
    }
    state->view[p] = '\0';
    state->view_len = p;
    state->view_dirty = false;
    state->last_klog_len = klog_length();
}

static int boot_logger_total_lines(struct boot_logger_state *state)
{
    if (!state || !state->view) return 0;
    int total = 0;
    for (int i = 0; i < state->view_len; i++)
        if (state->view[i] == '\n') total++;
    return total;
}

/* Run the same manual test as the matching keyboard shortcut. */
static bool run_gen7_test(int idx)
{
    extern bool intel_gen7_selftest_probe(void);
    extern bool intel_gen7_selftest_batch(void);
    extern bool intel_gen7_selftest_3d_select(void);
    extern bool intel_gen7_selftest_3d_rect(void);
    extern bool intel_gen7_selftest_3d_target(void);
    extern bool intel_gen7_selftest_3d_shaders(void);
    extern bool intel_gen7_selftest_3d_state_stage(unsigned stage, bool submit);
    extern bool intel_gen7_selftest_3d_triangle(bool present);
    extern bool intel_gen7_selftest_3d_spin(void);

    switch (idx) {
    case G7_PROBE:   return intel_gen7_selftest_probe();
    case G7_BATCH:   return intel_gen7_selftest_batch();
    case G7_3D:      return intel_gen7_selftest_3d_select();
    case G7_RECT:    return intel_gen7_selftest_3d_rect();
    case G7_TARGET:  return intel_gen7_selftest_3d_target();
    case G7_SHADERS: return intel_gen7_selftest_3d_shaders();
    case G7_DUMP:    return intel_gen7_selftest_3d_state_stage(3, false);
    case G7_TRI:     return intel_gen7_selftest_3d_triangle(false);
    case G7_TRIP:    return intel_gen7_selftest_3d_triangle(true);
    case G7_SPIN:    return intel_gen7_selftest_3d_spin();
    case G7_VS:      return intel_gen7_selftest_3d_state_stage(1, true);
    case G7_PS:      return intel_gen7_selftest_3d_state_stage(2, true);
    }
    return false;
}

static int gen7_button_width(int w)
{
    return (w - 20 - (GEN7_BTN_COLS - 1) * GEN7_BTN_GAP) / GEN7_BTN_COLS;
}

static int gen7_button_at(int w, int mx, int my)
{
    if (my < GEN7_BTN_TOP) return -1;
    int bw = gen7_button_width(w);
    for (int i = 0; i < G7_COUNT; i++) {
        int x = 10 + (i % GEN7_BTN_COLS) * (bw + GEN7_BTN_GAP);
        int y = GEN7_BTN_TOP + (i / GEN7_BTN_COLS) * (GEN7_BTN_H + GEN7_BTN_GAP);
        if (mx >= x && mx < x + bw && my >= y && my < y + GEN7_BTN_H)
            return i;
    }
    return -1;
}

static void draw_gen7_buttons(surface_t *surf, struct boot_logger_state *state, int w)
{
    int bw = gen7_button_width(w);
    for (int i = 0; i < G7_COUNT; i++) {
        int x = 10 + (i % GEN7_BTN_COLS) * (bw + GEN7_BTN_GAP);
        int y = GEN7_BTN_TOP + (i / GEN7_BTN_COLS) * (GEN7_BTN_H + GEN7_BTN_GAP);

        uint32_t bg = 0xFF1B2A3E;
        uint32_t fg = QP_TEXT_MUTED;
        uint8_t st = state ? state->test_status[i] : 0;
        if (st == 1) { bg = 0xFF0E3B24; fg = QP_SUCCESS; }
        else if (st == 2) { bg = 0xFF3B0E14; fg = QP_ERROR; }

        renderer_execute_fill_rect(surf, x, y, bw, GEN7_BTN_H, bg);
        renderer_execute_fill_rect(surf, x, y, bw, 1, fg);
        renderer_execute_fill_rect(surf, x, y + GEN7_BTN_H - 1, bw, 1, fg);
        renderer_execute_draw_text(surf, x + 6, y + 8, gen7_button_labels[i],
                                   fg, 0, true);
    }
}

static void boot_logger_on_draw(struct window *win) {
    if (!win || !app_host_pixels(win)) return;
    struct boot_logger_state *state = (struct boot_logger_state *)win->user_data;

    surface_t surf = {0};
    surf.width = win->width;
    surf.height = win->height;
    surf.pitch = win->width * 4;
    surf.format = PIXEL_FORMAT_ARGB32;
    surf.cpu_pointer = app_host_pixels(win);

    // Draw Background
    renderer_execute_fill_rect(&surf, 0, 0, win->width, win->height, QP_BG_DARK);

    // Draw Top Header
    renderer_execute_fill_rect(&surf, 0, 0, win->width, 40, QP_BG_PANEL);

    renderer_execute_draw_text(&surf, 20, 15, "Boot Logger - Summary + Full Details", QP_CYAN, 0, true);

    if (!state || !state->log || !state->view) {
        renderer_execute_draw_text(&surf, 20, LOG_TOP, "Log buffer unavailable.", QP_ERROR, 0, true);
        return;
    }

    draw_gen7_buttons(&surf, state, win->width);

    if (state->view_dirty || klog_length() != state->last_klog_len)
        boot_logger_build_view(state);

    if (state->view_len <= 0) {
        renderer_execute_draw_text(&surf, 20, LOG_TOP, "No logs available.", QP_TEXT_MUTED, 0, true);
        return;
    }

    char *log_buffer = state->view;
    int log_length = state->view_len;

    int total_lines = 0;
    int y_pos = LOG_TOP - (state ? state->scroll_y : 0);
    char line_buf[256];
    int l_idx = 0;

    for (int i = 0; i < log_length; i++) {
        char c = log_buffer[i];
        if (c == '\n' || l_idx >= 255) {
            line_buf[l_idx] = '\0';
            
            // Only draw if visible
            if (y_pos >= LOG_TOP && y_pos < win->height) {
                int sel_min = state ? state->sel_start_line : -1;
                int sel_max = state ? state->sel_end_line : -1;
                if (sel_min > sel_max) { int t = sel_min; sel_min = sel_max; sel_max = t; }
                
                bool is_selected = (sel_min >= 0 && total_lines >= sel_min && total_lines <= sel_max);
                
                if (is_selected) {
                    renderer_execute_fill_rect(&surf, 10, y_pos, win->width - SCROLLBAR_WIDTH - 20, 16, 0xFF0078D7);
                }
                
                uint32_t color = is_selected ? 0xFFFFFFFF : QP_TEXT_MUTED;
                
                // Smart Highlighting (override if not selected)
                if (!is_selected) {
                    if (!strncmp(line_buf, "[!!]", 4)) {
                        color = QP_ERROR;
                    } else if (!strncmp(line_buf, "[! ]", 4)) {
                        color = QP_WARN;
                    } else if (!strncmp(line_buf, "[OK]", 4)) {
                        color = QP_SUCCESS;
                    } else if (!strncmp(line_buf, "[--]", 4)) {
                        color = QP_TEXT_MUTED;
                    } else if (!strncmp(line_buf, "====", 4) || !strncmp(line_buf, "----", 4)) {
                        color = QP_CYAN;
                    } else if (strstr(line_buf, "[ERROR]") || strstr(line_buf, "Panic") || strstr(line_buf, "failed") || strstr(line_buf, "FAIL")) {
                        color = QP_ERROR;
                    } else if (strstr(line_buf, "[WARN]") || strstr(line_buf, "Stub") || strstr(line_buf, "Invalid") || strstr(line_buf, "WARNING")) {
                        color = QP_WARN;
                    } else if (strstr(line_buf, "Success") || strstr(line_buf, "complete") || strstr(line_buf, "SUCCESS") || strstr(line_buf, "Found") || strstr(line_buf, "PASS")) {
                        color = QP_SUCCESS;
                    } else if (strstr(line_buf, "[HDA]") || strstr(line_buf, "[AC97]") || strstr(line_buf, "[RTL8139]") || strstr(line_buf, "[ACPI]")) {
                        color = QP_CYAN;
                    }
                }

                renderer_execute_draw_text(&surf, 10, y_pos, line_buf, color, 0, true);
            }

            y_pos += 16; // Line height
            total_lines++;
            l_idx = 0;
        } else {
            line_buf[l_idx++] = c;
        }
    }
    
    if (state) {
        int max_scroll = (total_lines * 16) - (win->height - LOG_TOP);
        if (max_scroll < 0) max_scroll = 0;
        if (state->scroll_y < 0) state->scroll_y = 0;
        if (state->scroll_y > max_scroll) state->scroll_y = max_scroll;
        if (state->jump_top) {
            state->jump_top = false;
            state->scroll_y = 0;
            win->needs_redraw = true;
        }
        if (state->jump_bottom) {
            state->jump_bottom = false;
            state->scroll_y = max_scroll;
            win->needs_redraw = true;
        }
        if (max_scroll > 0) {
            int sb_w = SCROLLBAR_WIDTH;
            int sb_x = win->width - sb_w;
            int sb_y = LOG_TOP;
            int sb_h = win->height - LOG_TOP;
            
            // Track
            renderer_execute_fill_rect(&surf, sb_x, sb_y, sb_w, sb_h, 0xFF101926);
            
            // Thumb
            int thumb_h = (win->height * win->height) / ((total_lines * 16) + win->height);
            if (thumb_h < 24) thumb_h = 24;
            
            int thumb_y = sb_y + (state->scroll_y * (sb_h - thumb_h)) / max_scroll;
            renderer_execute_fill_rect(&surf, sb_x + 3, thumb_y, sb_w - 6, thumb_h, 0xFF3A86FF);
        }
    }
}

static void boot_logger_on_mouse_impl(struct window *win, int mx, int my, bool left_clicked, bool left_pressed, bool right) {
    (void)right;
    struct boot_logger_state *state = (struct boot_logger_state *)win->user_data;
    if (!state) return;

    /* Test buttons live under the header; a click runs the test once and
     * records PASS/FAIL for the button colour. */
    if (left_clicked && my < LOG_TOP) {
        int btn = gen7_button_at(win->width, mx, my);
        if (btn >= 0) {
            bool ok = run_gen7_test(btn);
            state->test_status[btn] = ok ? 1 : 2;
            state->view_dirty = true;
            win->needs_redraw = true;
        }
        return;
    }
    
    // Count total lines from the presented summary + detail view.
    int total_lines = boot_logger_total_lines(state);

    int max_scroll = (total_lines * 16) - (win->height - LOG_TOP);
    if (max_scroll < 0) max_scroll = 0;
    
    int sb_x = win->width - SCROLLBAR_WIDTH - 6; // Expanded hit area for scrollbar
    int sb_h = win->height - LOG_TOP;
    int thumb_h = (win->height * win->height) / ((total_lines * 16) + win->height);
    if (thumb_h < 24) thumb_h = 24;

    // ── SCROLLBAR DRAG / CLICK HANDLING ──
    if (left_clicked && mx >= sb_x && my >= LOG_TOP) {
        state->is_dragging_sb = true;
        state->is_selecting = false; // Never select text while clicking scrollbar
    }

    if (state->is_dragging_sb) {
        if (left_pressed || left_clicked) {
            int click_y = my - LOG_TOP;
            if (sb_h > thumb_h && max_scroll > 0) {
                int new_scroll = ((click_y - thumb_h / 2) * max_scroll) / (sb_h - thumb_h);
                if (new_scroll < 0) new_scroll = 0;
                if (new_scroll > max_scroll) new_scroll = max_scroll;
                if (state->scroll_y != new_scroll) {
                    state->scroll_y = new_scroll;
                    win->needs_redraw = true;
                }
            }
        }
        return; // CRITICAL: Skip line selection completely while interacting with scrollbar!
    }

    // ── TEXT SELECTION HANDLING (ONLY IN CONTENT AREA) ──
    if (mx < sb_x && my >= LOG_TOP) {
        int click_y = my - LOG_TOP + state->scroll_y;
        int line_idx = click_y / 16;
        if (line_idx < 0) line_idx = 0;
        if (line_idx > total_lines) line_idx = total_lines;
        
        if (left_clicked) {
            state->sel_start_line = line_idx;
            state->sel_end_line = line_idx;
            state->is_selecting = true;
            win->needs_redraw = true;
        } else if (left_pressed && state->is_selecting) {
            if (state->sel_end_line != line_idx) {
                state->sel_end_line = line_idx;
                win->needs_redraw = true;
            }
        }
    }
}

static void boot_logger_on_key(struct window *win, char key, uint8_t scancode) {
    struct boot_logger_state *state = (struct boot_logger_state *)win->user_data;
    if (!state || !state->view) return;

    extern bool keyboard_key_pressed(uint8_t scancode);
    bool ctrl = keyboard_key_pressed(0x1D);
    int total_lines = boot_logger_total_lines(state);

    if (scancode == 0x47) {            /* Home: back to the summary */
        state->scroll_y = 0;
        win->needs_redraw = true;
        return;
    }
    if (scancode == 0x4F) {            /* End: jump to the newest details */
        state->jump_bottom = true;
        win->needs_redraw = true;
        return;
    }
    if (scancode == 0x49 || scancode == 0x51) { /* Page Up / Page Down */
        int page = (win->height - LOG_TOP) - 32;
        if (page < 16) page = 16;
        state->scroll_y += (scancode == 0x49) ? -page : page;
        if (state->scroll_y < 0) state->scroll_y = 0;
        win->needs_redraw = true;
        return;
    }

    int sel_min = state->sel_start_line;
    int sel_max = state->sel_end_line;
    if (sel_min > sel_max) { int t = sel_min; sel_min = sel_max; sel_max = t; }

    if (ctrl && (key == 'c' || key == 'C')) {
        int view_len = state->view_len;
        if (view_len > 0 && ((sel_min != sel_max) || (sel_min == sel_max && sel_min >= 0))) {
            char *clip = (char *)kmalloc(state->view_cap);
            if (clip) {
                int clip_len = 0;
                int curr_line = 0;
                for (int i = 0; i < view_len && clip_len < state->view_cap - 1; i++) {
                    if (curr_line >= sel_min && curr_line <= sel_max)
                        clip[clip_len++] = state->view[i];
                    if (state->view[i] == '\n') curr_line++;
                }
                clip[clip_len] = '\0';
                extern void wm_set_clipboard(const char *text);
                wm_set_clipboard(clip);
                kfree(clip);
            }
        }
    } else if (ctrl && (key == 'a' || key == 'A')) {
        state->sel_start_line = 0;
        state->sel_end_line = total_lines;
        win->needs_redraw = true;
    }
}

extern bool mouse_left_pressed(void);
static void boot_logger_on_mouse(struct window *win, int mx, int my, bool left, bool right) {
    struct boot_logger_state *state = (struct boot_logger_state *)win->user_data;
    if (!state) return;

    // Mouse wheel scrolling
    extern int mouse_get_z(void);
    int current_z = mouse_get_z();
    int dz = current_z - state->last_z;
    state->last_z = current_z;
    
    if (dz != 0) {
        state->scroll_y -= dz * 32;
        if (state->scroll_y < 0) state->scroll_y = 0;
        win->needs_redraw = true;
    }

    bool is_left_down = left || mouse_left_pressed();
    if (is_left_down) {
        boot_logger_on_mouse_impl(win, mx, my, left, mouse_left_pressed(), right);
    } else {
        state->is_dragging_sb = false;
        state->is_selecting = false;
    }
}

static void boot_logger_on_tick(struct window *win) {
    struct boot_logger_state *state = (struct boot_logger_state *)win->user_data;
    if (!state) return;
    int len = klog_length();
    if (len != state->last_klog_len) {
        state->view_dirty = true;
        win->needs_redraw = true;
    }
}

static void boot_logger_on_close(struct window *win) {
    if (win && win->user_data) {
        struct boot_logger_state *state = (struct boot_logger_state *)win->user_data;
        if (state->log) kfree(state->log);
        if (state->view) kfree(state->view);
        kfree(state);
        win->user_data = NULL;
    }
}

struct window *boot_logger_open(void) {
    int w = 700;
    int h = 500;
    int screen_w = fb_get_width();
    int screen_h = fb_get_height();
    int x = (screen_w - w) / 2;
    int y = (screen_h - h) / 2;

    struct window *win = wm_create_window("Boot Logger", x, y, w, h);
    if (!win) return NULL;

    struct boot_logger_state *state = (struct boot_logger_state *)kmalloc(sizeof(struct boot_logger_state));
    if (state) {
        memset(state, 0, sizeof(struct boot_logger_state));
        state->scroll_y = 0;
        extern int mouse_get_z(void);
        state->last_z = mouse_get_z();
        state->sel_start_line = -1;
        state->sel_end_line = -1;
        state->is_selecting = false;
        state->is_dragging_sb = false;
        state->log_cap = BOOT_LOG_CAP;
        state->log = (char *)kmalloc(state->log_cap);
        state->view_cap = BOOT_VIEW_CAP;
        state->view = (char *)kmalloc(state->view_cap);
        state->view_len = 0;
        state->view_dirty = true;
        state->last_klog_len = klog_length();
        state->jump_bottom = false;  /* summary first; End jumps to details */
        if (!state->log || !state->view) {
            if (state->log) kfree(state->log);
            if (state->view) kfree(state->view);
            state->log = NULL;
            state->view = NULL;
        }
        win->user_data = state;
    }

    win->on_draw = boot_logger_on_draw;
    win->on_mouse = boot_logger_on_mouse;
    win->on_key = boot_logger_on_key;
    win->on_tick = boot_logger_on_tick;
    win->on_close = boot_logger_on_close;

    return win;
}
