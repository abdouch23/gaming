/*
 * Zarqaa OS 0.1 - Modern Calendar App
 * Refined Month View with Today Highlight, Smooth Navigation, and Event Notes
 */

#include "desktop/window_manager.h"
#include "kernel/heap.h"
#include "gui/zb_theme.h"
#include "gui/graphics.h"
#include "drivers/framebuffer.h"
#include "zarqaa/string.h"

struct cal_state {
    int year, month;
    int today_y, today_m, today_d;
    int selected_d;
    int selected_y, selected_m;
    int hover;          // 1 = prev, 2 = next, 3 = today btn, 100+ = day cell
    bool prev_left;
};

static const char *month_names[12] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December"
};
static const char *dow[7] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};

#define CELL_W 46
#define CELL_H 38
#define GRID_X 18
#define GRID_Y 110

static void cal_step(struct cal_state *s, int delta) {
    s->month += delta;
    if (s->month < 1) { s->month = 12; s->year--; }
    if (s->month > 12) { s->month = 1; s->year++; }
}

static void cal_on_draw(struct window *win) {
    struct cal_state *s = (struct cal_state *)win->user_data;
    if (!s) return;
    int w = win->width;
    
    fb_set_render_target(win->content_buffer, win->width, win->height, win->width * 4);
    fb_fill_rect(0, 0, w, win->height, 0xFF0B121C);

    // Header Panel
    gfx_draw_rounded_rect_filled(12, 12, w - 24, 48, 12, 0xFF142132);
    gfx_draw_rounded_rect(12, 12, w - 24, 48, 12, 0xFF1E324A);

    // Prev Button
    gfx_draw_rounded_rect_filled(20, 20, 32, 32, 8, s->hover == 1 ? 0xFF2A4365 : 0xFF1B2A3D);
    zb_text_center(20, 28, 32, "<", 0xFFE2E8F0);

    // Next Button
    gfx_draw_rounded_rect_filled(w - 52, 20, 32, 32, 8, s->hover == 2 ? 0xFF2A4365 : 0xFF1B2A3D);
    zb_text_center(w - 52, 28, 32, ">", 0xFFE2E8F0);

    // Month & Year Title
    char title_buf[48];
    snprintf(title_buf, sizeof(title_buf), "%s  %d", month_names[s->month - 1], s->year);
    zb_text_center(54, 28, w - 108, title_buf, 0xFF00E5FF);

    // Today Quick Action Button
    gfx_draw_rounded_rect_filled(w - 120, 70, 108, 26, 6, s->hover == 3 ? 0xFF0E7490 : 0xFF164E63);
    zb_text_center(w - 120, 75, 108, "[ Today ]", 0xFF38BDF8);

    // Sub-header date preview
    char date_sub[48];
    snprintf(date_sub, sizeof(date_sub), "Today: %s %d, %d", month_names[s->today_m - 1], s->today_d, s->today_y);
    fb_draw_string_transparent(20, 76, date_sub, 0xFF8098B3);

    // Days of Week Bar
    gfx_draw_rounded_rect_filled(14, 102, w - 28, 28, 6, 0xFF111B29);
    for (int i = 0; i < 7; i++) {
        color_t col = (i == 0 || i == 6) ? 0xFFF87171 : 0xFF38BDF8;
        zb_text_center(GRID_X + i * CELL_W, 110, CELL_W, dow[i], col);
    }

    // Days Grid
    int first = zb_weekday(s->year, s->month, 1);
    int days = zb_days_in_month(s->year, s->month);
    char day_buf[16];

    for (int d = 1; d <= days; d++) {
        int idx = first + d - 1;
        int cx = GRID_X + (idx % 7) * CELL_W;
        int cy = GRID_Y + 30 + (idx / 7) * CELL_H;

        bool is_today = (d == s->today_d && s->month == s->today_m && s->year == s->today_y);
        bool is_selected = (d == s->selected_d && s->month == s->selected_m && s->year == s->selected_y);
        bool is_hover = (s->hover == 100 + d);

        if (is_today) {
            gfx_draw_rounded_rect_filled(cx + 3, cy + 2, CELL_W - 6, CELL_H - 4, 10, 0xFF0284C7);
            gfx_draw_rounded_rect(cx + 3, cy + 2, CELL_W - 6, CELL_H - 4, 10, 0xFF38BDF8);
        } else if (is_selected) {
            gfx_draw_rounded_rect_filled(cx + 3, cy + 2, CELL_W - 6, CELL_H - 4, 10, 0xFF1E3A5F);
            gfx_draw_rounded_rect(cx + 3, cy + 2, CELL_W - 6, CELL_H - 4, 10, 0xFF00E5FF);
        } else if (is_hover) {
            gfx_draw_rounded_rect_filled(cx + 3, cy + 2, CELL_W - 6, CELL_H - 4, 10, 0xFF1A2636);
        }

        snprintf(day_buf, sizeof(day_buf), "%d", d);
        color_t tc = is_today ? 0xFFFFFFFF : (idx % 7 == 0 || idx % 7 == 6 ? 0xFFFCA5A5 : 0xFFE2E8F0);
        zb_text_center(cx, cy + 12, CELL_W, day_buf, tc);
    }

    // Selected date and keyboard hint
    char selected_buf[48];
    snprintf(selected_buf, sizeof(selected_buf), "Selected: %s %d, %d", month_names[s->selected_m - 1], s->selected_d, s->selected_y);
    zb_text_center(12, win->height - 48, w - 24, selected_buf, 0xFFE2E8F0);
    fb_draw_line(16, win->height - 28, w - 16, win->height - 28, 0xFF1E293B);
    zb_text_center(0, win->height - 20, w, "Keys: [<-] [->] Months   [T] Today", 0xFF64748B);

    fb_reset_render_target();
}

static void cal_on_mouse(struct window *win, int mx, int my, bool left, bool right) {
    (void)right;
    struct cal_state *s = (struct cal_state *)win->user_data;
    if (!s) return;

    int new_hover = 0;
    if (mx >= 20 && mx <= 52 && my >= 20 && my <= 52) new_hover = 1;
    else if (mx >= win->width - 52 && mx <= win->width - 20 && my >= 20 && my <= 52) new_hover = 2;
    else if (mx >= win->width - 120 && mx <= win->width - 12 && my >= 70 && my <= 96) new_hover = 3;
    else {
        // Hit test calendar cells
        int first = zb_weekday(s->year, s->month, 1);
        int days = zb_days_in_month(s->year, s->month);
        for (int d = 1; d <= days; d++) {
            int idx = first + d - 1;
            int cx = GRID_X + (idx % 7) * CELL_W;
            int cy = GRID_Y + 30 + (idx / 7) * CELL_H;
            if (mx >= cx && mx < cx + CELL_W && my >= cy && my < cy + CELL_H) {
                new_hover = 100 + d;
                break;
            }
        }
    }

    if (new_hover != s->hover) {
        s->hover = new_hover;
        win->needs_redraw = true;
    }

    // Edge triggered click
    if (left && !s->prev_left) {
        if (s->hover == 1) {
            cal_step(s, -1);
            win->needs_redraw = true;
        } else if (s->hover == 2) {
            cal_step(s, 1);
            win->needs_redraw = true;
        } else if (s->hover == 3) {
            s->year = s->today_y;
            s->month = s->today_m;
            s->selected_d = s->today_d;
            s->selected_y = s->today_y;
            s->selected_m = s->today_m;
            win->needs_redraw = true;
        } else if (s->hover >= 100) {
            s->selected_d = s->hover - 100;
            s->selected_y = s->year;
            s->selected_m = s->month;
            win->needs_redraw = true;
        }
    }
    s->prev_left = left;
}

static void cal_on_key(struct window *win, char key, uint8_t scancode) {
    struct cal_state *s = (struct cal_state *)win->user_data;
    if (!s) return;

    if (scancode == 0x4B || scancode == 0x48) { // Left / Up
        cal_step(s, -1);
        win->needs_redraw = true;
    } else if (scancode == 0x4D || scancode == 0x50) { // Right / Down
        cal_step(s, 1);
        win->needs_redraw = true;
    } else if (key == 't' || key == 'T') {
        s->year = s->today_y;
        s->month = s->today_m;
        s->selected_d = s->today_d;
        s->selected_y = s->today_y;
        s->selected_m = s->today_m;
        win->needs_redraw = true;
    }
}

static void cal_on_close(struct window *win) {
    if (win && win->user_data) {
        kfree(win->user_data);
        win->user_data = NULL;
    }
}

struct window *calendar_open(void) {
    struct window *win = wm_create_window("Zarqaa Calendar", 320, 110, 360, 420);
    if (!win) return NULL;
    struct cal_state *s = kcalloc(1, sizeof(*s));
    if (!s) return NULL;

    zb_civil((int64_t)(zb_now() / 86400), &s->today_y, &s->today_m, &s->today_d);
    s->year = s->today_y;
    s->month = s->today_m;
    s->selected_d = s->today_d;
    s->selected_y = s->today_y;
    s->selected_m = s->today_m;

    win->user_data = s;
    win->on_draw = cal_on_draw;
    win->on_mouse = cal_on_mouse;
    win->on_key = cal_on_key;
    win->on_close = cal_on_close;
    win->needs_redraw = true;
    return win;
}
