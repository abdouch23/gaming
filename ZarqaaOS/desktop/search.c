/*
 * Zarqaa OS 0.1 - Search Application (Spotlight / HUD)
 * Creator: Abdelhak Chabbi & AI
 */

#include "desktop/window_manager.h"
#include "desktop/desktop.h"
#include "kernel/heap.h"
#include "gui/graphics.h"
#include "drivers/gpu_renderer.h"
#include "drivers/framebuffer.h"
#include "drivers/font.h"

// Colors are provided by include/zarqaa/types.h
#include "zarqaa/string.h"
#include "filesystem/vfs.h"

#define MAX_SEARCH_LEN 64
#define MAX_RESULTS 10

#define HUD_W 500
#define HUD_H 500
#define BAR_X 16
#define BAR_Y 14
#define BAR_W (HUD_W - 32)
#define BAR_H 46
#define TEXT_X (BAR_X + 12)
#define TEXT_Y (BAR_Y + 15)
#define CHAR_W 8
#define RESULTS_Y 76
#define ITEM_H 38

struct search_result {
    char name[64];
    int type; // 0 = App, 1 = File
    int app_id;
};

struct search_state {
    char query[MAX_SEARCH_LEN];
    int query_len;
    int cursor_pos;
    int scroll;
    struct search_result results[MAX_RESULTS];
    int num_results;
    int selected_index;
    bool prev_left;
    uint32_t blink;
};

// Known Apps
static struct { const char *name; int id; } known_apps[] = {
    {"Terminal", APP_TERMINAL},
    {"File Manager", APP_FILE_MANAGER},
    {"Text Editor", APP_TEXT_EDITOR},
    {"Zarqaa Word", APP_WORD},
    {"Settings", APP_SETTINGS},
    {"Applications Hub", APP_LAUNCHPAD},
    {"Power Menu", APP_POWER},
    {"Ethernet Manager", APP_WIFI},
    {"Task Manager", APP_TASK_MANAGER},
    {"Calculator", APP_CALCULATOR},
    {"Zarqaa Browser", APP_HTML_VIEWER},
    {"Vector Browser", APP_VECTOR_BROWSER},
    {"Quantum Viewer", APP_QUANTUM_VIEWER},
    {"Python IDE", APP_PYTHON_IDE},
    {"Zarqaa Studio", APP_PAINT},
    {"Device Manager", APP_DEVICE_MANAGER},
    {"Storage Detector", APP_STORAGE_DETECTOR},
    {"Boot Logger", APP_BOOT_LOGGER},
    {"Debug Console", APP_DEBUG_CONSOLE},
    {"Zarqaa Gallery", APP_IMAGE_VIEWER},
    {"Physics Benchmark", APP_BENCHMARK},
    {"Z-Player", APP_AUDIO_PLAYER},
    {"MP4 & 3D Player Pro", APP_VIDEO_PLAYER},
    {"Clock", APP_CLOCK},
    {"Calendar", APP_CALENDAR},
    {"About Zarqaa OS", APP_SYSINFO},
    {"2048", APP_GAME2048},
    {"Minesweeper", APP_MINESWEEPER},
    {"Snake", APP_SNAKE},
    {NULL, 0}
};

static char lower_char(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + 32);
    return c;
}

static bool contains_ci(const char *haystack, const char *query) {
    if (!haystack || !query || !query[0]) return false;
    int hlen = (int)strlen(haystack);
    int qlen = (int)strlen(query);
    if (qlen > hlen) return false;

    for (int i = 0; i + qlen <= hlen; i++) {
        bool match = true;
        for (int j = 0; j < qlen; j++) {
            if (lower_char(haystack[i + j]) != lower_char(query[j])) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

static void ensure_cursor_visible(struct search_state *state) {
    int visible = (BAR_W - 24) / CHAR_W;
    int max_scroll = state->query_len - visible;

    if (max_scroll < 0) max_scroll = 0;
    if (state->cursor_pos < state->scroll) state->scroll = state->cursor_pos;
    if (state->cursor_pos >= state->scroll + visible) {
        state->scroll = state->cursor_pos - visible + 1;
    }
    if (state->scroll > max_scroll) state->scroll = max_scroll;
    if (state->scroll < 0) state->scroll = 0;
}

static void update_search_results(struct search_state *state) {
    state->num_results = 0;
    if (state->query_len == 0) {
        state->selected_index = -1;
        return;
    }

    for (int i = 0; known_apps[i].name != NULL; i++) {
        int id = known_apps[i].id;
        if (id != APP_TERMINAL && id != APP_FILE_MANAGER && id != APP_TEXT_EDITOR &&
            id != APP_PAINT && id != APP_CALCULATOR && id != APP_IMAGE_VIEWER &&
            id != APP_TASK_MANAGER && id != APP_LAUNCHPAD && id != APP_POWER) continue;
        if (contains_ci(known_apps[i].name, state->query)) {
            strcpy(state->results[state->num_results].name, known_apps[i].name);
            state->results[state->num_results].type = 0;
            state->results[state->num_results].app_id = known_apps[i].id;
            state->num_results++;
            if (state->num_results >= MAX_RESULTS) break;
        }
    }

    state->selected_index = state->num_results > 0 ? 0 : -1;
}

static void launch_selected(struct window *win, struct search_state *state) {
    if (state->selected_index < 0 ||
        state->selected_index >= state->num_results ||
        state->results[state->selected_index].type != 0) {
        return;
    }

    int app_id = state->results[state->selected_index].app_id;
    wm_destroy_window(win);
    desktop_launch_app(app_id);
}

static void search_on_key(struct window *win, char c, uint8_t scancode) {
    struct search_state *state = (struct search_state *)win->user_data;
    if (!state) return;

    if (c == '\b') { // Backspace
        if (state->cursor_pos > 0) {
            memmove(&state->query[state->cursor_pos - 1],
                    &state->query[state->cursor_pos],
                    state->query_len - state->cursor_pos + 1);
            state->cursor_pos--;
            state->query_len--;
            update_search_results(state);
            ensure_cursor_visible(state);
        }
    } else if (c == '\n' || c == '\r') { // Enter
        launch_selected(win, state);
        return;
    } else if (c == 27) { // Escape
        wm_destroy_window(win);
        return;
    } else if (scancode == 0x48) { // Up arrow
        if (state->num_results > 0) {
            state->selected_index = state->selected_index <= 0
                ? state->num_results - 1 : state->selected_index - 1;
        }
    } else if (scancode == 0x50) { // Down arrow
        if (state->num_results > 0) {
            state->selected_index = (state->selected_index + 1) %
                                    state->num_results;
        }
    } else if (c >= 32 && c <= 126) {
        if (state->query_len < MAX_SEARCH_LEN - 1) {
            memmove(&state->query[state->cursor_pos + 1],
                    &state->query[state->cursor_pos],
                    state->query_len - state->cursor_pos + 1);
            state->query[state->cursor_pos] = c;
            state->cursor_pos++;
            state->query_len++;
            update_search_results(state);
            ensure_cursor_visible(state);
        }
    } else {
        return;
    }

    win->needs_redraw = true;
    wm_invalidate_rect(win, 0, 0, 0, 0);
}

static void search_on_tick(struct window *win) {
    struct search_state *state = (struct search_state *)win->user_data;
    if (!state) return;

    state->blink++;
    if (win->focused && (state->blink % 15) == 0) {
        win->needs_redraw = true;
        wm_invalidate_rect(win, 0, 0, 0, 0);
    }
}

static int result_at(struct search_state *state, int mx, int my) {
    if (mx < BAR_X || mx >= HUD_W - BAR_X) return -1;
    if (my < RESULTS_Y) return -1;

    int index = (my - RESULTS_Y) / ITEM_H;
    if (index < 0 || index >= state->num_results) return -1;
    return index;
}

static void search_on_mouse(struct window *win, int mx, int my,
                            bool left, bool right) {
    (void)right;
    struct search_state *state = (struct search_state *)win->user_data;
    if (!state) return;

    if (left && !state->prev_left) {
        if (mx >= TEXT_X && mx < BAR_X + BAR_W && my >= BAR_Y && my < BAR_Y + BAR_H) {
            int index = state->scroll + (mx - TEXT_X) / CHAR_W;
            if (index < 0) index = 0;
            if (index > state->query_len) index = state->query_len;
            state->cursor_pos = index;
            ensure_cursor_visible(state);
            win->needs_redraw = true;
            wm_invalidate_rect(win, 0, 0, 0, 0);
        } else {
            int index = result_at(state, mx, my);
            if (index >= 0) {
                state->selected_index = index;
                launch_selected(win, state);
                return;
            }
        }
    }
    state->prev_left = left;
}

static void search_draw(struct window *win) {
    if (!win || !win->content_buffer || !win->user_data) return;

    struct search_state *state = (struct search_state *)win->user_data;
    int w = win->width;
    int h = win->height;

    fb_set_render_target(win->content_buffer, w, h, w * 4);

    // Dark HUD surface. All coordinates are local to the content buffer.
    gfx_draw_rounded_rect_filled(0, 0, w, h, 0, 0xFF141A22);
    fb_draw_line(0, BAR_Y + BAR_H + 10, w, BAR_Y + BAR_H + 10, 0x243B55);

    // Search field
    gfx_draw_rounded_rect_filled(BAR_X, BAR_Y, BAR_W, BAR_H, 10, 0xFF243447);
    fb_draw_line(BAR_X + 8, BAR_Y + BAR_H - 1,
                 BAR_X + BAR_W - 8, BAR_Y + BAR_H - 1, 0x3A86FF);

    if (state->query_len == 0) {
        fb_draw_string_transparent(TEXT_X, TEXT_Y,
                                   "Search applications...", 0x6F86A6);
    } else {
        int visible = (BAR_W - 24) / CHAR_W;
        for (int i = state->scroll;
             i < state->query_len && i < state->scroll + visible; i++) {
            char str[2] = { state->query[i], 0 };
            fb_draw_string_transparent(TEXT_X + (i - state->scroll) * CHAR_W,
                                       TEXT_Y, str, COLOR_WHITE);
        }
    }

    if (win->focused && (state->blink / 15) % 2 == 0) {
        int visible = (BAR_W - 24) / CHAR_W;
        int col = state->cursor_pos - state->scroll;
        if (col >= 0 && col <= visible) {
            fb_fill_rect(TEXT_X + col * CHAR_W, TEXT_Y - 2,
                         2, 18, 0x00F0FF);
        }
    }

    // Results
    int ry = RESULTS_Y;
    for (int i = 0; i < state->num_results; i++) {
        if (i == state->selected_index) {
            gfx_draw_rounded_rect_filled(BAR_X, ry, BAR_W, ITEM_H - 2,
                                         6, 0xFF0055AA);
        } else {
            fb_draw_line(BAR_X + 8, ry + ITEM_H - 3,
                         BAR_X + BAR_W - 8, ry + ITEM_H - 3, 0x1C2A3A);
        }

        fb_draw_string_transparent(BAR_X + 14, ry + 11, "APP", 0x7FA7C9);
        fb_draw_string_transparent(BAR_X + 58, ry + 11,
                                   state->results[i].name, COLOR_WHITE);
        ry += ITEM_H;
    }

    if (state->query_len > 0 && state->num_results == 0) {
        fb_draw_string_transparent(BAR_X + 14, RESULTS_Y + 12,
                                   "No results found", 0x7FA7C9);
    }

    fb_draw_string_transparent(BAR_X + 8, h - 30,
                               "Up/Down: select   Enter: open   Esc: close",
                               0x546E8C);

    fb_reset_render_target();
}

static void search_close(struct window *win) {
    if (win) {
        if (win->user_data) {
            kfree(win->user_data);
            win->user_data = NULL;
        }
    }
}

struct window *search_app_open(void) {
    // HUD style: center of screen
    int sw = fb_get_width();
    int sh = fb_get_height();
    int x = (sw > HUD_W) ? (sw - HUD_W) / 2 : 0;
    int y = (sh > HUD_H) ? (sh - HUD_H) / 3 : 0;
    if (y + HUD_H > sh) y = sh - HUD_H;
    if (y < 0) y = 0;

    struct window *win = wm_create_window("Search", x, y, HUD_W, HUD_H);
    if (!win) return NULL;

    struct search_state *state =
        (struct search_state *)kcalloc(1, sizeof(struct search_state));
    if (!state) { wm_destroy_window(win); return NULL; }
    state->selected_index = -1;

    win->user_data = state;
    win->on_draw = search_draw;
    win->on_key = search_on_key;
    win->on_mouse = search_on_mouse;
    win->on_tick = search_on_tick;
    win->on_close = search_close;

    return win;
}
