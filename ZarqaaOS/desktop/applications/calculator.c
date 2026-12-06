/*
 * Zarqaa OS 0.1 - Premium Calculator App
 * Redesigned for High Precision, Modern Aesthetics, and Zero-Lag
 */

#include "desktop/window_manager.h"
#include "desktop/desktop.h"
#include "kernel/heap.h"
#include "gui/graphics.h"
#include "drivers/framebuffer.h"
#include "zarqaa/string.h"

#define CALC_W 310
#define CALC_H 420

struct calc_btn {
    int x, y, w, h;
    const char *label;
    color_t bg;
    color_t bg_hover;
    color_t fg;
    char key_code;
};

struct calc_state {
    char display_buf[32];     // Current number entered
    char expr_buf[64];        // Full expression, e.g. "125 + 50 ="
    int64_t val1;             // First operand (fixed point x1000)
    int64_t val2;             // Second operand
    char pending_op;          // '+', '-', '*', '/'
    bool new_input;           // True if next digit replaces current display
    bool has_decimal;         // True if user typed decimal point
    bool error;               // Display is an error message until cleared
    int decimal_digits;       // Number of digits after decimal point
    int hover_idx;            // Currently hovered button
    bool prev_left;           // Previous mouse button state for edge trigger
};

// Helper: Format fixed point value (x1000) to string
static void format_calc_val(int64_t val, char *out, int max_len) {
    bool neg = false;
    if (val < 0) {
        neg = true;
        val = -val;
    }
    int64_t whole = val / 1000;
    int64_t frac = val % 1000;

    char whole_str[24];
    itoa((int)whole, whole_str, 10);

    int pos = 0;
    if (neg) out[pos++] = '-';
    for (int i = 0; whole_str[i] && pos < max_len - 1; i++) {
        out[pos++] = whole_str[i];
    }

    if (frac > 0) {
        if (pos < max_len - 2) out[pos++] = '.';
        // Print up to 3 decimals, trimming trailing zeros
        int d1 = (frac / 100) % 10;
        int d2 = (frac / 10) % 10;
        int d3 = frac % 10;
        if (pos < max_len - 1) out[pos++] = '0' + d1;
        if ((d2 > 0 || d3 > 0) && pos < max_len - 1) out[pos++] = '0' + d2;
        if (d3 > 0 && pos < max_len - 1) out[pos++] = '0' + d3;
    }
    out[pos] = '\0';
}

// Convert current display string to fixed-point x1000
static int64_t parse_display_val(const char *str) {
    int64_t result = 0;
    bool neg = false;
    int i = 0;
    if (str[0] == '-') {
        neg = true;
        i = 1;
    }
    int64_t whole = 0;
    while (str[i] >= '0' && str[i] <= '9') {
        whole = whole * 10 + (str[i] - '0');
        i++;
    }
    int64_t frac = 0;
    if (str[i] == '.') {
        i++;
        int mult = 100;
        while (str[i] >= '0' && str[i] <= '9' && mult >= 1) {
            frac += (str[i] - '0') * mult;
            mult /= 10;
            i++;
        }
    }
    result = whole * 1000 + frac;
    return neg ? -result : result;
}

static void calc_execute_op(struct calc_state *st) {
    if (!st->pending_op) return;
    st->val2 = parse_display_val(st->display_buf);
    if (st->pending_op == '/' && st->val2 == 0) {
        strcpy(st->display_buf, "Cannot divide by zero");
        st->expr_buf[0] = '\0';
        st->pending_op = 0;
        st->new_input = true;
        st->has_decimal = false;
        st->error = true;
        return;
    }
    int64_t res = 0;
    if (st->pending_op == '+') res = st->val1 + st->val2;
    else if (st->pending_op == '-') res = st->val1 - st->val2;
    else if (st->pending_op == '*') res = (st->val1 * st->val2) / 1000;
    else if (st->pending_op == '/') {
        if (st->val2 != 0) res = (st->val1 * 1000) / st->val2;
        else res = 0;
    }

    // Update expression display
    char v2_str[24];
    format_calc_val(st->val2, v2_str, sizeof(v2_str));
    int len = strlen(st->expr_buf);
    if (len < (int)sizeof(st->expr_buf) - 20) {
        strcat(st->expr_buf, " ");
        strcat(st->expr_buf, v2_str);
        strcat(st->expr_buf, " =");
    }

    format_calc_val(res, st->display_buf, sizeof(st->display_buf));
    st->val1 = res;
    st->pending_op = 0;
    st->new_input = true;
    st->has_decimal = false;
}

static void calc_handle_key(struct calc_state *st, char c) {
    if (st->error && c != 'c' && c != 'C' && c != 'e' && c != 'E') return;
    if (c >= '0' && c <= '9') {
        if (st->new_input || (strcmp(st->display_buf, "0") == 0)) {
            st->display_buf[0] = c;
            st->display_buf[1] = '\0';
            st->new_input = false;
            st->has_decimal = false;
        } else {
            int len = strlen(st->display_buf);
            if (len < 14) {
                st->display_buf[len] = c;
                st->display_buf[len + 1] = '\0';
            }
        }
    } else if (c == '.') {
        if (st->new_input) {
            strcpy(st->display_buf, "0.");
            st->new_input = false;
            st->has_decimal = true;
        } else if (!st->has_decimal) {
            int len = strlen(st->display_buf);
            if (len < 13) {
                st->display_buf[len] = '.';
                st->display_buf[len + 1] = '\0';
                st->has_decimal = true;
            }
        }
    } else if (c == 'c' || c == 'C') { // All Clear
        st->error = false;
        strcpy(st->display_buf, "0");
        st->expr_buf[0] = '\0';
        st->val1 = 0;
        st->val2 = 0;
        st->pending_op = 0;
        st->new_input = true;
        st->has_decimal = false;
    } else if (c == 'e' || c == 'E') { // Clear Entry
        st->error = false;
        strcpy(st->display_buf, "0");
        st->new_input = true;
        st->has_decimal = false;
    } else if (st->error) {
        return;
    } else if (c == 8) { // Backspace
        if (!st->new_input) {
            int len = strlen(st->display_buf);
            if (len > 0) {
                if (st->display_buf[len - 1] == '.') st->has_decimal = false;
                st->display_buf[len - 1] = '\0';
            }
            if (st->display_buf[0] == '\0' || strcmp(st->display_buf, "-") == 0) {
                strcpy(st->display_buf, "0");
                st->new_input = true;
            }
        }
    } else if (c == 'n' || c == 'N') { // Negate +/-
        if (strcmp(st->display_buf, "0") != 0) {
            if (st->display_buf[0] == '-') {
                memmove(st->display_buf, st->display_buf + 1, strlen(st->display_buf));
            } else {
                int len = strlen(st->display_buf);
                if (len < 15) {
                    memmove(st->display_buf + 1, st->display_buf, len + 1);
                    st->display_buf[0] = '-';
                }
            }
        }
    } else if (c == '+' || c == '-' || c == '*' || c == '/') {
        if (st->pending_op && !st->new_input) {
            calc_execute_op(st);
        } else {
            st->val1 = parse_display_val(st->display_buf);
        }
        st->pending_op = c;
        char v1_str[24];
        format_calc_val(st->val1, v1_str, sizeof(v1_str));
        strcpy(st->expr_buf, v1_str);
        int elen = strlen(st->expr_buf);
        st->expr_buf[elen] = ' ';
        st->expr_buf[elen + 1] = c;
        st->expr_buf[elen + 2] = '\0';
        st->new_input = true;
        st->has_decimal = false;
    } else if (c == '=' || c == '\n' || c == '\r') {
        calc_execute_op(st);
    }
}

#define NUM_CALC_BTNS 20
static struct calc_btn g_calc_buttons[NUM_CALC_BTNS] = {
    // Row 0
    { 14, 110, 64, 52, "C",   0xFF3F1424, 0xFF581C32, 0xFFF87171, 'C' },
    { 86, 110, 64, 52, "CE",  0xFF262C38, 0xFF353D4E, 0xFF94A3B8, 'E' },
    { 158,110, 64, 52, "<-",  0xFF262C38, 0xFF353D4E, 0xFF94A3B8, 8   },
    { 230,110, 66, 52, "/",   0xFF164E63, 0xFF0E7490, 0xFF38BDF8, '/' },
    // Row 1
    { 14, 170, 64, 52, "7",   0xFF1B2433, 0xFF2A374D, 0xFFF1F5F9, '7' },
    { 86, 170, 64, 52, "8",   0xFF1B2433, 0xFF2A374D, 0xFFF1F5F9, '8' },
    { 158,170, 64, 52, "9",   0xFF1B2433, 0xFF2A374D, 0xFFF1F5F9, '9' },
    { 230,170, 66, 52, "*",   0xFF164E63, 0xFF0E7490, 0xFF38BDF8, '*' },
    // Row 2
    { 14, 230, 64, 52, "4",   0xFF1B2433, 0xFF2A374D, 0xFFF1F5F9, '4' },
    { 86, 230, 64, 52, "5",   0xFF1B2433, 0xFF2A374D, 0xFFF1F5F9, '5' },
    { 158,230, 64, 52, "6",   0xFF1B2433, 0xFF2A374D, 0xFFF1F5F9, '6' },
    { 230,230, 66, 52, "-",   0xFF164E63, 0xFF0E7490, 0xFF38BDF8, '-' },
    // Row 3
    { 14, 290, 64, 52, "1",   0xFF1B2433, 0xFF2A374D, 0xFFF1F5F9, '1' },
    { 86, 290, 64, 52, "2",   0xFF1B2433, 0xFF2A374D, 0xFFF1F5F9, '2' },
    { 158,290, 64, 52, "3",   0xFF1B2433, 0xFF2A374D, 0xFFF1F5F9, '3' },
    { 230,290, 66, 52, "+",   0xFF164E63, 0xFF0E7490, 0xFF38BDF8, '+' },
    // Row 4
    { 14, 350, 64, 52, "+/-", 0xFF1B2433, 0xFF2A374D, 0xFFCBD5E1, 'N' },
    { 86, 350, 64, 52, "0",   0xFF1B2433, 0xFF2A374D, 0xFFF1F5F9, '0' },
    { 158,350, 64, 52, ".",   0xFF1B2433, 0xFF2A374D, 0xFFF1F5F9, '.' },
    { 230,350, 66, 52, "=",   0xFF0284C7, 0xFF0369A1, 0xFFFFFFFF, '=' }
};

static void calc_on_draw(struct window *win) {
    struct calc_state *st = (struct calc_state *)win->user_data;
    if (!st) return;

    fb_set_render_target(win->content_buffer, win->width, win->height, win->width * 4);

    // Main dark glass background
    fb_fill_rect(0, 0, win->width, win->height, 0xFF0C131F);

    // Digital Readout Screen Plate
    gfx_draw_rounded_rect_filled(12, 12, win->width - 24, 84, 14, 0xFF060B12);
    gfx_draw_rounded_rect(12, 12, win->width - 24, 84, 14, 0xFF1E2D42);

    // Expression line (top of readout, smaller font/color)
    if (st->expr_buf[0]) {
        int elen = strlen(st->expr_buf);
        int ex = win->width - 28 - elen * 8;
        if (ex < 24) ex = 24;
        fb_draw_string_transparent(ex, 24, st->expr_buf, 0xFF64748B);
    }

    // Primary result line (bottom of readout, bold bright color)
    int dlen = strlen(st->display_buf);
    int dx = win->width - 28 - dlen * 8;
    if (dx < 24) dx = 24;
    fb_draw_string_transparent(dx, 54, st->display_buf, 0xFF00E5FF);

    // Draw Buttons
    for (int i = 0; i < NUM_CALC_BTNS; i++) {
        struct calc_btn *b = &g_calc_buttons[i];
        bool is_hover = (st->hover_idx == i);

        color_t bg = is_hover ? b->bg_hover : b->bg;
        gfx_draw_rounded_rect_filled(b->x, b->y, b->w, b->h, 12, bg);
        gfx_draw_rounded_rect(b->x, b->y, b->w, b->h, 12, is_hover ? 0xFF38BDF8 : 0xFF1E293B);

        int lbl_len = strlen(b->label);
        int lx = b->x + (b->w - lbl_len * 8) / 2;
        int ly = b->y + (b->h - 14) / 2;
        fb_draw_string_transparent(lx, ly, b->label, b->fg);
    }

    fb_reset_render_target();
}

static void calc_on_mouse(struct window *win, int mx, int my, bool left, bool right) {
    (void)right;
    struct calc_state *st = (struct calc_state *)win->user_data;
    if (!st) return;

    int new_hover = -1;
    for (int i = 0; i < NUM_CALC_BTNS; i++) {
        struct calc_btn *b = &g_calc_buttons[i];
        if (mx >= b->x && mx < b->x + b->w && my >= b->y && my < b->y + b->h) {
            new_hover = i;
            break;
        }
    }

    if (new_hover != st->hover_idx) {
        st->hover_idx = new_hover;
        win->needs_redraw = true;
    }

    // Edge trigger click
    if (left && !st->prev_left) {
        if (st->hover_idx >= 0 && st->hover_idx < NUM_CALC_BTNS) {
            calc_handle_key(st, g_calc_buttons[st->hover_idx].key_code);
            win->needs_redraw = true;
        }
    }
    st->prev_left = left;
}

static void calc_on_key(struct window *win, char key, uint8_t scancode) {
    struct calc_state *st = (struct calc_state *)win->user_data;
    if (!st) return;

    if (scancode == 0x01) { // Escape -> Clear
        calc_handle_key(st, 'C');
        win->needs_redraw = true;
        return;
    }
    if (scancode == 0x1C) { // Enter -> Equals
        calc_handle_key(st, '=');
        win->needs_redraw = true;
        return;
    }
    if (scancode == 0x0E) { // Backspace
        calc_handle_key(st, 8);
        win->needs_redraw = true;
        return;
    }

    if (key != 0) {
        calc_handle_key(st, key);
        win->needs_redraw = true;
    }
}

static void calc_on_close(struct window *win) {
    if (win && win->user_data) {
        kfree(win->user_data);
        win->user_data = NULL;
    }
}

struct window *calculator_open(void) {
    struct window *win = wm_create_window("Calculator", 260, 100, CALC_W, CALC_H);
    if (!win) return NULL;
    win->app_id = APP_CALCULATOR;

    struct calc_state *st = kcalloc(1, sizeof(struct calc_state));
    if (!st) return NULL;

    strcpy(st->display_buf, "0");
    st->new_input = true;
    st->hover_idx = -1;
    st->error = false;

    win->user_data = st;
    win->on_draw = calc_on_draw;
    win->on_mouse = calc_on_mouse;
    win->on_key = calc_on_key;
    win->on_close = calc_on_close;

    win->needs_redraw = true;
    return win;
}
