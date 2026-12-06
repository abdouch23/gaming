/*
 * Zarqaa OS 0.1 - System Launchpad & Application Hub
 * Elegantly organizes and showcases all built-in tools and programs.
 */

#include "desktop/window_manager.h"
#include "desktop/desktop.h"
#include "desktop/icons.h"
#include "kernel/heap.h"
#include "gui/graphics.h"
#include "gui/dirty_rect.h"
#include "drivers/framebuffer.h"
#include "drivers/font.h"
#include "zarqaa/string.h"

#define LP_W 780
#define LP_H 520

#define CAT_ALL          0
#define CAT_PRODUCTIVITY 1
#define CAT_SYSTEM       2
#define CAT_MEDIA_GAMES  3
#define NUM_CATS         4

struct app_entry {
    int app_id;
    const char *name;
    const char *desc;
    const char *badge;
    color_t accent;
    int category;
};

static struct app_entry g_all_apps[] = {
    // Productivity & Creative
    { APP_PAINT,         "Zarqaa Studio",       "2D Digital Painting & Canvas Engine",   "CREATIVE",  0xFFEC4899, CAT_PRODUCTIVITY },
    { APP_TEXT_EDITOR,   "Notepad+",            "Code & Text Editor with line numbers",  "PROD",      0xFF38BDF8, CAT_PRODUCTIVITY },
    { APP_PYTHON_IDE,    "Python IDE",          "MicroPython Scripting & Interactive REPL","DEV",     0xFFFBBF24, CAT_PRODUCTIVITY },
    { APP_HTML_VIEWER,   "Zarqaa Browser",      "Quantum Web & HTML Rendering Engine",   "NETWORK",   0xFF06B6D4, CAT_PRODUCTIVITY },

    // System & Administration
    { APP_FILE_MANAGER,  "File Manager",        "VFS Explorer with Smart File Associations","SYSTEM", 0xFF3B82F6, CAT_SYSTEM },
    { APP_TERMINAL,      "Terminal",            "UNIX-like Shell & ELF Process Executable","CLI",     0xFF10B981, CAT_SYSTEM },
    { APP_TASK_MANAGER,  "Task Manager",        "CPU Gauges, RAM Usage & Process Monitor", "MONITOR", 0xFF8B5CF6, CAT_SYSTEM },
    { APP_SETTINGS,      "System Settings",     "Display, Sound, Wallpapers & Control",    "SETTINGS",0xFF64748B, CAT_SYSTEM },
    { APP_WIFI,          "Ethernet Manager",     "PCI Ethernet, DHCP, IPv4 status and link control", "NETWORK", 0xFF22C55E, CAT_SYSTEM },
    { APP_DEVICE_MANAGER,"Device Manager",      "PCI Bus Hardware, USB & Storage Devices", "HARDWARE",0xFFF97316, CAT_SYSTEM },
    { APP_STORAGE_DETECTOR, "Storage Detector",   "Block Storage, AHCI & Partition Inspector", "STORAGE", 0xFF00E5FF, CAT_SYSTEM },
    { APP_BOOT_LOGGER,   "Boot Logger",         "Kernel Subsystems Startup Log Viewer",    "LOG",     0xFF6366F1, CAT_SYSTEM },
    { APP_SYSINFO,       "About ZarqaaOS",      "Operating System Specs, Uptime & Memory", "ABOUT",   0xFF0EA5E9, CAT_SYSTEM },

    // Utilities & Media
    { APP_CALCULATOR,    "Calculator",          "Fixed-point Arithmetic Engine & Memory",  "MATH",    0xFF14B8A6, CAT_MEDIA_GAMES },
    { APP_CLOCK,         "Clock & Timer",       "Analog Clock, Stopwatch & Countdown",     "TIME",    0xFFEAB308, CAT_MEDIA_GAMES },
    { APP_CALENDAR,      "Calendar",            "Interactive Month View & Date Selector",  "DATE",    0xFFA855F7, CAT_MEDIA_GAMES },
    { APP_IMAGE_VIEWER,  "Zarqaa Gallery",      "HD Wallpaper Viewer & Background Switcher","GALLERY", 0xFFEC4899, CAT_MEDIA_GAMES },
    { APP_AUDIO_PLAYER,  "Z-Player Music",      "WAV Audio Playback & Spectrum Visualizer", "AUDIO",   0xFF22C55E, CAT_MEDIA_GAMES },
    { APP_VIDEO_PLAYER,  "MP4 & 3D Player Pro",      "MP4 / H.264 Video & Smart Processing",     "VIDEO",   0xFF06B6D4, CAT_MEDIA_GAMES },
    { APP_DEBUG_CONSOLE, "Debug Console",       "Kernel Log & System Diagnostics",          "DEBUG",   0xFFA3E635, CAT_SYSTEM },
    { APP_POWER,         "Power Menu",          "Shutdown, Reboot & Sleep",                 "POWER",   0xFFF43F5E, CAT_SYSTEM },

    // Games
    { APP_GAME2048,      "2048 Puzzle",         "Number Tile Merging Puzzle Game",         "GAME",    0xFFF59E0B, CAT_MEDIA_GAMES },
    { APP_MINESWEEPER,   "Minesweeper",         "Classic Grid Mine Clearance Game",        "GAME",    0xFFEF4444, CAT_MEDIA_GAMES },
    { APP_BENCHMARK,     "Physics Benchmark",   "3D rendering and timing benchmark",       "BENCH",   0xFFD946EF, CAT_MEDIA_GAMES },
    { APP_WORD,          "Zarqaa Word",          "Simple document editor",                 "DOCS",    0xFF38BDF8, CAT_PRODUCTIVITY },
    { APP_QUANTUM_VIEWER,"Quantum Viewer",       "Built-in HTML layout preview",            "PREVIEW", 0xFF06B6D4, CAT_PRODUCTIVITY },
    { APP_VECTOR_BROWSER,"Vector Browser",       "HTML and vector scene viewer",            "WEB",     0xFF06B6D4, CAT_PRODUCTIVITY },
    { APP_SEARCH,        "Application Search",   "Find and launch installed apps",          "SEARCH",  0xFF22D3EE, CAT_PRODUCTIVITY },
    { APP_SNAKE,         "Snake",                "Ring-3 user-mode game",                   "GAME",    0xFFF59E0B, CAT_MEDIA_GAMES }
};
#define TOTAL_APPS_COUNT (sizeof(g_all_apps) / sizeof(g_all_apps[0]))

struct launchpad_state {
    int active_cat;
    char search_text[32];
    int hover_card;
    int hover_cat;
    int scroll_row;
    bool prev_left;
};

static int app_icon_id(int app_id) {
    switch (app_id) {
        case APP_PAINT: return ICON_PAINT;
        case APP_TEXT_EDITOR: return ICON_TEXT_EDITOR;
        case APP_PYTHON_IDE: return ICON_TEXT_EDITOR;
        case APP_HTML_VIEWER: return ICON_COMPUTER;
        case APP_VECTOR_BROWSER: return ICON_COMPUTER;
        case APP_QUANTUM_VIEWER: return ICON_HUD_CUBE;
        case APP_SEARCH: return ICON_HUD_SEARCH;
        case APP_FILE_MANAGER: return ICON_FOLDER;
        case APP_TERMINAL: return ICON_TERMINAL;
        case APP_TASK_MANAGER: return ICON_HUD_MONITOR;
        case APP_SETTINGS: return ICON_SETTINGS;
        case APP_WIFI: return ICON_HUD_WIFI;
        case APP_DEVICE_MANAGER: return ICON_HUD_CHIP;
        case APP_STORAGE_DETECTOR: return ICON_HUD_DATABASE;
        case APP_BOOT_LOGGER: return ICON_FILE;
        case APP_SYSINFO: return ICON_COMPUTER;
        case APP_CALCULATOR: return ICON_CALCULATOR;
        case APP_CLOCK: return ICON_HUD_UPDATE;
        case APP_CALENDAR: return ICON_CALENDAR;
        case APP_IMAGE_VIEWER: return ICON_IMAGE;
        case APP_AUDIO_PLAYER: return ICON_AUDIO;
        case APP_GAME2048: return ICON_GAME;
        case APP_MINESWEEPER: return ICON_GAME;
        case APP_BENCHMARK: return ICON_HUD_CUBE;
        case APP_DEBUG_CONSOLE: return ICON_HUD_MONITOR;
        case APP_WORD: return ICON_TEXT_EDITOR;
        case APP_POWER: return ICON_HUD_POWER;
        default: return ICON_APP;
    }
}

static bool app_matches_filter(struct app_entry *app, int cat, const char *search) {
    bool supported = !strcmp(app->name, "Terminal") || !strcmp(app->name, "Files") ||
                     !strcmp(app->name, "Notepad+") || !strcmp(app->name, "Zarqaa Studio") ||
                     !strcmp(app->name, "Calculator") || !strcmp(app->name, "Gallery") ||
                     !strcmp(app->name, "Task Manager");
    if (!supported) return false;
    if (cat != CAT_ALL && app->category != cat) return false;
    if (search && search[0] != '\0') {
        // Simple case-insensitive search
        char s_lower[32];
        int i = 0;
        for (; search[i] && i < 31; i++) {
            char c = search[i];
            if (c >= 'A' && c <= 'Z') c += 32;
            s_lower[i] = c;
        }
        s_lower[i] = '\0';

        char n_lower[64];
        i = 0;
        for (; app->name[i] && i < 63; i++) {
            char c = app->name[i];
            if (c >= 'A' && c <= 'Z') c += 32;
            n_lower[i] = c;
        }
        n_lower[i] = '\0';

        if (!strstr(n_lower, s_lower)) return false;
    }
    return true;
}

static int lp_filtered_count(const struct launchpad_state *st) {
    int count = 0;
    for (int i = 0; i < (int)TOTAL_APPS_COUNT; ++i) {
        if (app_matches_filter(&g_all_apps[i], st->active_cat, st->search_text)) count++;
    }
    return count;
}

static int lp_visible_rows(const struct window *win) {
    const int grid_y = 126, card_h = 76, gap = 12;
    int usable = win->height - grid_y - 42;
    if (usable < card_h) return 1;
    return (usable + gap) / (card_h + gap);
}

static void lp_clamp_scroll(struct window *win, struct launchpad_state *st) {
    const int cols = 3;
    int total_rows = (lp_filtered_count(st) + cols - 1) / cols;
    int visible_rows = lp_visible_rows(win);
    int max_scroll = total_rows > visible_rows ? total_rows - visible_rows : 0;
    if (st->scroll_row < 0) st->scroll_row = 0;
    if (st->scroll_row > max_scroll) st->scroll_row = max_scroll;
}

static void lp_on_draw(struct window *win) {
    struct launchpad_state *st = (struct launchpad_state *)win->user_data;
    if (!st) return;

    lp_clamp_scroll(win, st);
    fb_set_render_target(win->content_buffer, win->width, win->height, win->width * 4);
    fb_fill_rect(0, 0, win->width, win->height, 0xFF0A0F1A);

    gfx_draw_glass_panel(0, 0, win->width, 68, 0, 0xFF10192A, 0xFF1E2D48, 240);
    fb_draw_string_transparent(24, 18, "Zarqaa Applications Hub", 0xFF00E5FF);
    fb_draw_string_transparent(24, 38, "Installed applications and system tools", 0xFF8098B3);

    const char *cat_names[] = { "All Programs", "Productivity & Dev", "System & Tools", "Media & Utilities" };
    int tab_x = 24, tab_y = 80, tab_h = 32;
    for (int c = 0; c < NUM_CATS; ++c) {
        int tw = fb_text_width(cat_names[c]) + 24;
        bool active = st->active_cat == c;
        bool hover = st->hover_cat == c;
        color_t bg = active ? 0xFF0284C7 : (hover ? 0xFF1E2E42 : 0xFF131F30);
        gfx_draw_rounded_rect_filled(tab_x, tab_y, tw, tab_h, 8, bg);
        gfx_draw_rounded_rect(tab_x, tab_y, tw, tab_h, 8, active ? 0xFF38BDF8 : 0xFF23354E);
        fb_draw_string_transparent(tab_x + 12, tab_y + 6, cat_names[c],
                                   active ? 0xFFFFFFFF : 0xFF94A3B8);
        tab_x += tw + 10;
    }

    const int grid_y = 126, cols = 3, card_h = 76, gap = 12;
    int card_w = (win->width - 48 - (cols - 1) * gap) / cols;
    int start_idx = st->scroll_row * cols;
    int visible_rows = lp_visible_rows(win);
    int match_idx = 0;
    for (int i = 0; i < (int)TOTAL_APPS_COUNT; ++i) {
        struct app_entry *app = &g_all_apps[i];
        if (!app_matches_filter(app, st->active_cat, st->search_text)) continue;
        if (match_idx < start_idx) { match_idx++; continue; }
        int local_idx = match_idx - start_idx;
        int row = local_idx / cols;
        int col = local_idx % cols;
        if (row >= visible_rows) break;
        int cx = 24 + col * (card_w + gap);
        int cy = grid_y + row * (card_h + gap);
        bool hover = st->hover_card == i;

        gfx_draw_rounded_rect_filled(cx, cy, card_w, card_h, 10,
                                     hover ? 0xFF16253A : 0xFF0F1A28);
        gfx_draw_rounded_rect(cx, cy, card_w, card_h, 10,
                              hover ? app->accent : 0xFF1E2D42);
        icon_draw(cx + 10, cy + (card_h - ICON_SIZE) / 2, app_icon_id(app->app_id));

        /* Name and description get the full width; the category badge sits
         * bottom-right so it never truncates the name. */
        int text_w = card_w - 48 - 12;
        char line[64];
        fb_text_fit(app->name, text_w, line, sizeof(line));
        fb_draw_string_transparent(cx + 48, cy + 8, line,
                                   hover ? 0xFFFFFFFF : 0xFFE2E8F0);
        fb_text_fit(app->desc, text_w, line, sizeof(line));
        fb_draw_string_transparent(cx + 48, cy + 28, line, 0xFF8098B3);
        int badge_w = fb_text_width(app->badge) + 12;
        int badge_x = cx + card_w - badge_w - 10;
        gfx_draw_rounded_rect_filled(badge_x, cy + 50, badge_w, 18, 4, 0xFF1A2638);
        fb_draw_string_transparent(badge_x + 6, cy + 50, app->badge, app->accent);
        if (hover) fb_draw_string_transparent(cx + 48, cy + 50, "Open ->", 0xFF38BDF8);
        match_idx++;
    }

    int total_rows = (lp_filtered_count(st) + cols - 1) / cols;
    int pages = (total_rows + visible_rows - 1) / visible_rows;
    int page = pages > 0 ? st->scroll_row / visible_rows + 1 : 0;
    char footer[48] = "PgUp/PgDn to browse";
    if (pages > 1) {
        char a[8], b[8];
        itoa(page, a, 10); itoa(pages, b, 10);
        strcpy(footer, "Page "); strcat(footer, a); strcat(footer, "/"); strcat(footer, b);
        strcat(footer, "  PgUp/PgDn");
    }
    fb_draw_string_transparent(24, win->height - 22, footer, 0xFF64748B);
    fb_reset_render_target();
}

static void lp_on_mouse(struct window *win, int mx, int my, bool left, bool right) {
    (void)right;
    struct launchpad_state *st = (struct launchpad_state *)win->user_data;
    if (!st) return;
    bool redraw = false;

    const char *cat_names[] = { "All Programs", "Productivity & Dev", "System & Tools", "Media & Utilities" };
    int tab_x = 24;
    int new_hover_cat = -1;
    for (int c = 0; c < NUM_CATS; ++c) {
        int tw = fb_text_width(cat_names[c]) + 24;
        if (mx >= tab_x && mx <= tab_x + tw && my >= 80 && my <= 112) {
            new_hover_cat = c;
            if (left && !st->prev_left) {
                st->active_cat = c;
                st->scroll_row = 0;
                redraw = true;
            }
            break;
        }
        tab_x += tw + 10;
    }
    if (st->hover_cat != new_hover_cat) {
        st->hover_cat = new_hover_cat;
        redraw = true;
    }

    lp_clamp_scroll(win, st);
    const int grid_y = 126, cols = 3, card_h = 76, gap = 12;
    int card_w = (win->width - 48 - (cols - 1) * gap) / cols;
    int start_idx = st->scroll_row * cols;
    int visible_rows = lp_visible_rows(win);
    int match_idx = 0;
    int new_hover_card = -1;
    for (int i = 0; i < (int)TOTAL_APPS_COUNT; ++i) {
        struct app_entry *app = &g_all_apps[i];
        if (!app_matches_filter(app, st->active_cat, st->search_text)) continue;
        if (match_idx < start_idx) { match_idx++; continue; }
        int local_idx = match_idx - start_idx;
        int row = local_idx / cols;
        int col = local_idx % cols;
        if (row >= visible_rows) break;
        int cx = 24 + col * (card_w + gap);
        int cy = grid_y + row * (card_h + gap);
        if (mx >= cx && mx <= cx + card_w && my >= cy && my <= cy + card_h) {
            new_hover_card = i;
            if (left && !st->prev_left) {
                desktop_launch_app(app->app_id);
                wm_destroy_window(win);
                return;
            }
            break;
        }
        match_idx++;
    }
    if (st->hover_card != new_hover_card) {
        st->hover_card = new_hover_card;
        redraw = true;
    }
    st->prev_left = left;
    if (redraw) win->needs_redraw = true;
}

static void lp_on_key(struct window *win, char key, uint8_t scancode) {
    struct launchpad_state *st = (struct launchpad_state *)win->user_data;
    if (!st) return;
    if (scancode == 0x01) {
        wm_destroy_window(win);
        return;
    }
    if (key >= '1' && key <= '4') {
        st->active_cat = key - '1';
        st->scroll_row = 0;
        win->needs_redraw = true;
    } else if (scancode == 0x51) { /* Page Down */
        st->scroll_row++;
        lp_clamp_scroll(win, st);
        win->needs_redraw = true;
    } else if (scancode == 0x49) { /* Page Up */
        if (st->scroll_row > 0) st->scroll_row--;
        win->needs_redraw = true;
    }
}

static void lp_on_close(struct window *win) {
    if (win && win->user_data) {
        kfree(win->user_data);
        win->user_data = NULL;
    }
}

struct window *launchpad_open(void) {
    struct window *win = wm_create_window("Zarqaa Applications Hub", 250, 90, LP_W, LP_H);
    if (!win) return NULL;

    struct launchpad_state *st = kcalloc(1, sizeof(struct launchpad_state));
    if (!st) { wm_destroy_window(win); return NULL; }
    st->hover_card = -1;
    st->hover_cat = -1;

    win->user_data = st;
    win->on_draw = lp_on_draw;
    win->on_mouse = lp_on_mouse;
    win->on_key = lp_on_key;
    win->on_close = lp_on_close;
    win->needs_redraw = true;

    return win;
}
