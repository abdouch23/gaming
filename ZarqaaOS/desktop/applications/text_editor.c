/*

Zarqaa OS 0.1 - Notepad Reimagined (Enhanced Version)

Creator: Abdelhak Chabbi

Enhanced with Line Numbers, Mouse Positioning, Scrollbar, and Adv. Navigation.
*/

#include "desktop/window_manager.h"
#include "drivers/framebuffer.h"
#include "gui/graphics.h"
#include "filesystem/vfs.h"
#include "zarqaa/string.h"
#include "kernel/heap.h"
#include "drivers/pit.h"
#include "drivers/font.h"

#define MARGIN_LEFT 40
#define TOP_BAR_HEIGHT 40
#define MARGIN_TOP 10

enum font_style {
STYLE_NORMAL,
STYLE_BOLD,
STYLE_SHADOWED
};

struct editor_state {
char text_buffer[8192];
int text_length;
int cursor_pos;
char filename[64];
bool modified;
bool show_saved_msg;
int saved_msg_timer;

int sel_start;
int sel_end;
bool is_selecting;

int zoom_level;
enum font_style style;

bool search_active;
char search_buffer[64];
int search_length;

/* Rich text formatting per character */
uint8_t fmt_bold[8192];
uint8_t fmt_italic[8192];
uint8_t fmt_underline[8192];
uint8_t fmt_color[8192];   /* 0=default,1=red,2=green,3=blue,4=yellow */
uint8_t fmt_size[8192];    /* 0=normal,1=large,2=small */

/* Find & Replace */
bool replace_active;
bool replace_focus;
char replace_buffer[64];
int replace_length;

/* Inline images */
uint32_t *inline_img;
int inline_w, inline_h;

/* Headers/footers */
char header_text[64];
char footer_text[64];
bool show_header, show_footer;

/* Spell check */
bool spell_check;
char spell_dict[2048]; /* space-separated words */

int scroll_y;
int total_height;

    bool show_context_menu;
    int context_menu_x;
    int context_menu_y;
};

// Helper function to draw integers (like line numbers)
static const char *SPELL_WORDS[] = {
    "the","be","to","of","and","a","in","that","have","i","it","for","not","on","with","he","as","you","do","at",
    "this","but","his","by","from","they","we","say","her","she","or","an","will","my","one","all","would","there","their","what",
    "so","up","out","if","about","who","get","which","go","me","when","make","can","like","time","no","just","him","know","take",
    "people","into","year","your","good","some","could","them","see","other","than","then","now","look","only","come","its","over",
    "think","also","back","after","use","two","how","our","work","first","well","way","even","new","want","because","any","these",
    "give","day","most","us","is","are","was","were","been","being","has","had","does","did","done","am","an","the","a",
    "hello","world","text","editor","file","save","open","close","word","page","line","char","font","bold","italic","color",
    "red","green","blue","black","white","yellow","orange","purple","pink","gray","grey",
    "number","letter","space","enter","delete","back","copy","paste","cut","undo","redo","find","replace","search",
    "line","word","paragraph","sentence","document","text","editor","window","menu","button","click","type","keyboard",
    NULL
};

static bool is_word_in_dict(const char *w, int len) {
    char buf[32];
    if (len <= 0 || len >= 31) return true; // skip very long/short
    for (int i = 0; i < len; i++) buf[i] = (w[i] >= 'A' && w[i] <= 'Z') ? (w[i] + 32) : w[i];
    buf[len] = '\0';
    for (int i = 0; SPELL_WORDS[i]; i++) {
        if (strcmp(SPELL_WORDS[i], buf) == 0) return true;
    }
    return false;
}

static void draw_number(int num, int x, int y, color_t color) {
    char buf[16];
int idx = 14;
buf[15] = '\0';
if (num == 0) {
buf[idx--] = '0';
} else {
while (num > 0 && idx >= 0) {
buf[idx--] = '0' + (num % 10);
num /= 10;
}
}
fb_draw_string_transparent(x, y, &buf[idx + 1], color);
}

static void editor_recalculate_scroll(struct window *win, struct editor_state *state) {
int cx = MARGIN_LEFT + 10;
int cy = TOP_BAR_HEIGHT + MARGIN_TOP;

int char_w = FONT_WIDTH * state->zoom_level;
int char_h = FONT_HEIGHT * state->zoom_level;

int cursor_y = cy;

for (int i = 0; i < state->text_length; i++) {
    if (i == state->cursor_pos) cursor_y = cy;
    
    if (state->text_buffer[i] == '\n') {
        cy += char_h;
        cx = MARGIN_LEFT + 10;
    } else {
        cx += char_w;
        if (cx + char_w > win->width - 20) { // Keep 20px padding for scrollbar
            cy += char_h;
            cx = MARGIN_LEFT + 10;
        }
    }
}
if (state->cursor_pos == state->text_length) cursor_y = cy;

// Save total height for scrollbar calculation
state->total_height = (cy - TOP_BAR_HEIGHT) + char_h + 20;

int actual_y = cursor_y - state->scroll_y;
int visible_start = TOP_BAR_HEIGHT + MARGIN_TOP;

if (actual_y < visible_start) {
    state->scroll_y -= (visible_start - actual_y);
}
if (actual_y + char_h > win->height - 10) {
    state->scroll_y += (actual_y + char_h - (win->height - 10));
}
if (state->scroll_y < 0) state->scroll_y = 0;


}

static void editor_draw(struct window *win) {
struct editor_state *state = (struct editor_state *)win->user_data;

// Main Background (Modern Dark Slate)
fb_fill_rect(0, 0, win->width, win->height, 0xFF0E131F);

// Line Numbers Margin Background
fb_fill_rect(0, TOP_BAR_HEIGHT, MARGIN_LEFT, win->height - TOP_BAR_HEIGHT - 22, 0xFF080C14);
fb_draw_line(MARGIN_LEFT, TOP_BAR_HEIGHT, MARGIN_LEFT, win->height - 22, 0xFF1E283D);

// Text rendering
int cx = MARGIN_LEFT + 10;
int cy = TOP_BAR_HEIGHT + MARGIN_TOP - state->scroll_y;
int cursor_draw_x = cx;
int cursor_draw_y = cy;

int char_w = FONT_WIDTH * state->zoom_level;
int char_h = FONT_HEIGHT * state->zoom_level;

// Header
if (state->show_header && state->header_text[0]) {
    int hx = (win->width - (int)strlen(state->header_text) * 8) / 2;
    if (hx < MARGIN_LEFT + 10) hx = MARGIN_LEFT + 10;
    fb_draw_string_transparent(hx, TOP_BAR_HEIGHT + 2, state->header_text, 0xFF94A3B8);
    cy += char_h; // skip a line
}

int line_num = 1;
bool draw_ln = true;

for (int i = 0; i <= state->text_length; i++) {
    if (i == state->cursor_pos) {
        cursor_draw_x = cx;
        cursor_draw_y = cy;
    }
    
    if (i == state->text_length) break;

    // Draw Line Number if it's visible
    if (draw_ln && cy > TOP_BAR_HEIGHT && cy < win->height - 22) {
        draw_number(line_num, 6, cy + (char_h/2 - FONT_HEIGHT/2), 0xFF475569);
        draw_ln = false;
    }
    
    char c = state->text_buffer[i];
    
    bool is_misspelled = false;
    if (state->spell_check) {
        int ws = i, we = i;
        while (ws > 0 && ((state->text_buffer[ws-1] >= 'a' && state->text_buffer[ws-1] <= 'z') || (state->text_buffer[ws-1] >= 'A' && state->text_buffer[ws-1] <= 'Z'))) ws--;
        while (we < state->text_length && ((state->text_buffer[we] >= 'a' && state->text_buffer[we] <= 'z') || (state->text_buffer[we] >= 'A' && state->text_buffer[we] <= 'Z'))) we++;
        if (we - ws >= 2 && !is_word_in_dict(&state->text_buffer[ws], we - ws)) is_misspelled = true;
    }
    
    bool is_highlighted = false;
    if (state->search_active && state->search_length > 0) {
        for (int offset = 0; offset < state->search_length; offset++) {
            int start = i - offset;
            if (start >= 0 && start + state->search_length <= state->text_length) {
                bool match = true;
                for (int j = 0; j < state->search_length; j++) {
                    if (state->text_buffer[start + j] != state->search_buffer[j]) {
                        match = false;
                        break;
                    }
                }
                if (match) {
                    is_highlighted = true;
                    break;
                }
            }
        }
    }
    
    int sel_min = state->sel_start;
    int sel_max = state->sel_end;
    if (sel_min > sel_max) { int t = sel_min; sel_min = sel_max; sel_max = t; }
    bool is_selected = (i >= sel_min && i < sel_max);
    
    if (c == '\n') {
        cy += char_h;
        cx = MARGIN_LEFT + 10;
        line_num++;
        draw_ln = true;
    } else if (c == '\f') {
        // Page break: draw horizontal line
        if (cy > TOP_BAR_HEIGHT && cy < win->height - 22) {
            fb_fill_rect(MARGIN_LEFT + 10, cy + char_h / 2, win->width - MARGIN_LEFT - 30, 2, 0xFF38BDF8);
            fb_draw_string_transparent(MARGIN_LEFT + 10, cy + char_h / 2 - 12, "--- Page Break ---", 0xFF38BDF8);
        }
        cy += char_h * 2;
        cx = MARGIN_LEFT + 10;
        line_num++;
        draw_ln = true;
    } else if (c == '\x01') {
        // Inline image
        if (state->inline_img && state->inline_w > 0 && state->inline_h > 0) {
            int iw = state->inline_w, ih = state->inline_h;
            if (iw > win->width - cx) iw = win->width - cx;
            if (ih > win->height - cy) ih = win->height - cy;
            if (iw < 1) iw = 1; if (ih < 1) ih = 1;
            for (int iy = 0; iy < ih; iy++) {
                for (int ix = 0; ix < iw; ix++) {
                    int sx = (state->inline_w * ix) / iw;
                    int sy = (state->inline_h * iy) / ih;
                    if (sx >= state->inline_w) sx = state->inline_w - 1;
                    if (sy >= state->inline_h) sy = state->inline_h - 1;
                    uint32_t col = state->inline_img[sy * state->inline_w + sx];
                    fb_fill_rect(cx + ix, cy + iy, 1, 1, col);
                }
            }
            cx += (state->inline_w < (win->width - cx)) ? state->inline_w : (win->width - cx);
            if (cx < MARGIN_LEFT + 10) cx = MARGIN_LEFT + 10;
        }
    } else {
        if (cy + char_h > TOP_BAR_HEIGHT && cy < win->height) {
            if (is_selected) {
                fb_fill_rect(cx, cy, char_w, char_h, 0xFF1D4ED8);
            } else if (is_highlighted) {
                fb_fill_rect(cx, cy, char_w, char_h, COLOR_WARNING);
            }
            
            int char_zoom = state->zoom_level;
            if (state->fmt_size[i] == 1) char_zoom = state->zoom_level * 2;

            color_t fg = (is_highlighted || is_selected) ? 0xFFFFFFFF : 0xFFE2E8F0;
            switch (state->fmt_color[i]) {
                case 1: fg = 0xFFF43F5E; break;
                case 2: fg = 0xFF22C55E; break;
                case 3: fg = 0xFF3B82F6; break;
                case 4: fg = 0xFFFBBF24; break;
            }
            if (is_highlighted || is_selected) fg = 0xFFFFFFFF;

            /* Enhanced unified glyph: AA + gamma-correct + bevel + style */
            font_draw_glyph(cx, cy, c, fg, char_zoom,
                            state->fmt_bold[i] || state->style == STYLE_BOLD,
                            state->fmt_italic[i] != 0);
            if (state->fmt_underline[i]) {
                fb_fill_rect(cx, cy + char_h - 2, char_w, 2, fg);
            }
        }
        if (is_misspelled) {
            fb_fill_rect(cx, cy + char_h - 2, char_w, 2, 0xFFF43F5E);
        }
        
        cx += char_w;
        if (cx + char_w > win->width - 20) {
            cy += char_h;
            cx = MARGIN_LEFT + 10;
        }
    }
}

// Draw cursor
if (win->focused && (pit_get_ticks() % 100) < 50 && !state->search_active) {
    if (cursor_draw_y >= TOP_BAR_HEIGHT && cursor_draw_y < win->height - 22) {
        fb_fill_rect(cursor_draw_x, cursor_draw_y, 2, char_h, 0xFF38BDF8);
    }
}

// Draw Visual Scrollbar
int visible_height = win->height - TOP_BAR_HEIGHT - 22;
if (state->total_height > visible_height && state->total_height > 0) {
    int scrollbar_h = (visible_height * visible_height) / state->total_height;
    if (scrollbar_h < 20) scrollbar_h = 20;
    int scrollbar_y = TOP_BAR_HEIGHT + (state->scroll_y * visible_height) / state->total_height;
    
    if (scrollbar_y + scrollbar_h > win->height - 24) {
        scrollbar_y = win->height - scrollbar_h - 24;
    }
    
    gfx_draw_rounded_rect_filled(win->width - 12, scrollbar_y, 8, scrollbar_h, 4, 0xFF334155);
}

// Modern Dark Glass Toolbar
gfx_draw_glass_panel(0, 0, win->width, TOP_BAR_HEIGHT, 0, 0xFF111726, 0xFF1E283D, 240);
fb_draw_line(0, TOP_BAR_HEIGHT, win->width, TOP_BAR_HEIGHT, 0xFF1E283D);

// Save Button
gfx_draw_rounded_rect_filled(10, 8, 60, 24, 6, state->modified ? 0xFF1D68EE : 0xFF0D9488);
fb_draw_string_transparent(22, 12, "Save", 0xFFFFFFFF);

// Zoom Buttons
gfx_draw_rounded_rect_filled(80, 8, 30, 24, 6, 0xFF1B2436);
fb_draw_rect(80, 8, 30, 24, 0xFF2D3A52);
fb_draw_string_transparent(91, 12, "-", 0xFFFFFFFF);

gfx_draw_rounded_rect_filled(115, 8, 30, 24, 6, 0xFF1B2436);
fb_draw_rect(115, 8, 30, 24, 0xFF2D3A52);
fb_draw_string_transparent(126, 12, "+", 0xFFFFFFFF);

// Style Button
gfx_draw_rounded_rect_filled(155, 8, 70, 24, 6, 0xFF1B2436);
fb_draw_rect(155, 8, 70, 24, 0xFF2D3A52);
const char *s_text = state->style == STYLE_NORMAL ? "Normal" : (state->style == STYLE_BOLD ? "Bold" : "Shadow");
fb_draw_string_transparent(165, 12, s_text, 0xFFFFFFFF);

// Search Button
gfx_draw_rounded_rect_filled(235, 8, 70, 24, 6, state->search_active ? COLOR_WARNING : 0xFF1B2436);
fb_draw_rect(235, 8, 70, 24, 0xFF2D3A52);
fb_draw_string_transparent(245, 12, "Search", 0xFFFFFFFF);

// Status Bar at bottom
int sb_y = win->height - 22;
fb_fill_rect(0, sb_y, win->width, 22, 0xFF080C14);
fb_draw_line(0, sb_y, win->width, sb_y, 0xFF1E283D);
char stat_str[64];
if (state->show_footer && state->footer_text[0]) {
    /* Footer text is user data: expand only a "%d" page token, never pass it as a format. */
    char page[12];
    snprintf(page, sizeof(page), "%d", line_num / 50 + 1);
    const char *tok = strstr(state->footer_text, "%d");
    if (tok) {
        int pre = (int)(tok - state->footer_text);
        char head[64];
        memcpy(head, state->footer_text, (size_t)pre);
        head[pre] = '\0';
        snprintf(stat_str, sizeof(stat_str), "%s%s%s", head, page, tok + 2);
    } else {
        snprintf(stat_str, sizeof(stat_str), "%s", state->footer_text);
    }
} else {
    snprintf(stat_str, sizeof(stat_str), "UTF-8  |  Ln %d  |  %d Chars  |  %s", line_num, state->text_length, state->modified ? "Modified" : "Saved");
}
fb_draw_string_transparent(10, sb_y + 4, stat_str, 0xFF64748B);

// Search Bar Overlay
if (state->search_active) {
    int sb_x = win->width - (state->replace_active ? 320 : 160);
    if (sb_x < 315) sb_x = 315;
    gfx_draw_rounded_rect_filled(sb_x, 8, state->replace_active ? 310 : 150, 24, 6, 0xFFFFFFFF);
    gfx_draw_rounded_rect(sb_x, 8, state->replace_active ? 310 : 150, 24, 6, COLOR_ACCENT);
    if (state->replace_active) {
        fb_draw_string_transparent(sb_x + 5, 12, "F:", 0xFF000000);
        fb_draw_string_transparent(sb_x + 25, 12, state->search_buffer, 0xFF000000);
        fb_draw_string_transparent(sb_x + 160, 12, "R:", 0xFF000000);
        fb_draw_string_transparent(sb_x + 180, 12, state->replace_buffer, 0xFF000000);
        if (win->focused && (pit_get_ticks() % 100) < 50) {
            int cx = state->replace_focus ? (sb_x + 180 + state->replace_length * 8) : (sb_x + 25 + state->search_length * 8);
            fb_fill_rect(cx, 10, 2, 20, 0xFF000000);
        }
    } else {
        fb_draw_string_transparent(sb_x + 10, 12, state->search_buffer, 0xFF000000);
        if (win->focused && (pit_get_ticks() % 100) < 50) {
            int sw = state->search_length * 8;
            fb_fill_rect(sb_x + 10 + sw, 10, 2, 20, 0xFF000000);
        }
    }
}

    // Saved message popup
    if (state->show_saved_msg) {
        if (pit_get_ticks() - state->saved_msg_timer > 200) {
            state->show_saved_msg = false;
        } else {
            gfx_draw_rounded_rect_filled(win->width / 2 - 60, win->height - 40, 120, 30, 15, 0xDD000000);
            fb_draw_string_transparent(win->width / 2 - 40, win->height - 33, "File Saved", 0xFFFFFFFF);
        }
        win->needs_redraw = true; // keep animating popup
    }

    // Draw context menu if active
    if (state->show_context_menu) {
        int mw = 120;
        int mh = 100;
        int mx = state->context_menu_x;
        int my = state->context_menu_y;
        if (mx + mw > win->width) mx = win->width - mw;
        if (my + mh > win->height) my = win->height - mh;
        
        // Draw Glassmorphism-style background
        gfx_draw_rounded_rect_filled(mx, my, mw, mh, 6, 0xF2F9FAFC);
        
        // Draw items
        fb_draw_string_transparent(mx + 15, my + 15, "Copy", 0xFF000000);
        fb_draw_string_transparent(mx + 15, my + 45, "Paste", 0xFF000000);
        fb_draw_string_transparent(mx + 15, my + 75, "Delete", 0xFF000000);
        
        // Draw simple line dividers
        fb_fill_rect(mx + 5, my + 35, mw - 10, 1, 0xFFE2E8F0);
        fb_fill_rect(mx + 5, my + 65, mw - 10, 1, 0xFFE2E8F0);
        
        // Draw border last
        gfx_draw_rounded_rect(mx, my, mw, mh, 6, 0xFFCBD5E1);
    }
}

static void editor_on_key(struct window *win, char key, uint8_t scancode) {
struct editor_state *state = (struct editor_state *)win->user_data;
extern bool keyboard_key_pressed(uint8_t scancode);
bool shift = keyboard_key_pressed(0x2A) || keyboard_key_pressed(0x36);
bool ctrl = keyboard_key_pressed(0x1D);
int sel_min = state->sel_start;
int sel_max = state->sel_end;

if (sel_min > sel_max) { int t = sel_min; sel_min = sel_max; sel_max = t; }

// Inline image insert (Ctrl+G) - uses /artwork.png
if (ctrl && (key == 'g' || key == 'G')) {
    struct vfs_node *f = vfs_open("/artwork.png");
    if (f && f->type == VFS_FILE) {
        if (!state->inline_img) state->inline_img = kmalloc(64 * 64 * 4);
        if (state->inline_img) {
            for (int i = 0; i < 64 * 64; i++) state->inline_img[i] = 0xFF3B82F6;
            state->inline_w = 64; state->inline_h = 64;
            if (state->text_length < 8191) {
                for (int i = state->text_length; i > state->cursor_pos; i--) state->text_buffer[i] = state->text_buffer[i-1];
                state->text_buffer[state->cursor_pos] = '\x01';
                state->cursor_pos++;
                state->text_length++;
                state->text_buffer[state->text_length] = '\0';
                state->modified = true;
            }
            kprintf("Image inserted\n");
        }
    } else {
        kprintf("No /artwork.png\n");
    }
    win->needs_redraw = true;
    return;
}
// Header toggle (Ctrl+H)
if (ctrl && (key == 'h' || key == 'H')) {
    state->show_header = !state->show_header;
    if (state->show_header && !state->header_text[0]) strcpy(state->header_text, "Document Header");
    win->needs_redraw = true;
    return;
}
// Footer toggle (Ctrl+L)
if (ctrl && (key == 'l' || key == 'L')) {
    state->show_footer = !state->show_footer;
    win->needs_redraw = true;
    return;
}
// Spell check toggle (K)
if (key == 'k' || key == 'K') {
    state->spell_check = !state->spell_check;
    kprintf("Spell check: %s\n", state->spell_check ? "On" : "Off");
    win->needs_redraw = true;
    return;
}

if (state->search_active) {
    if (key == '\t') {
        state->replace_focus = !state->replace_focus;
        state->replace_active = true;
        win->needs_redraw = true;
        return;
    }
    if (key == '\b') {
        if (state->replace_focus) {
            if (state->replace_length > 0) { state->replace_length--; state->replace_buffer[state->replace_length] = '\0'; }
        } else {
            if (state->search_length > 0) { state->search_length--; state->search_buffer[state->search_length] = '\0'; }
        }
    } else if (key >= 32 && key <= 126) {
        if (state->replace_focus) {
            if (state->replace_length < 63) { state->replace_buffer[state->replace_length++] = key; state->replace_buffer[state->replace_length] = '\0'; }
        } else {
            if (state->search_length < 63) { state->search_buffer[state->search_length++] = key; state->search_buffer[state->search_length] = '\0'; }
        }
    } else if (key == '\n' || key == '\r') {
        // Replace all
        if (state->replace_length > 0 && state->search_length > 0) {
            // simple replace all
            int i = 0;
            while (i <= state->text_length - state->search_length) {
                bool match = true;
                for (int j = 0; j < state->search_length; j++) {
                    if (state->text_buffer[i + j] != state->search_buffer[j]) { match = false; break; }
                }
                if (match) {
                    // remove search_length, insert replace_length
                    int diff = state->replace_length - state->search_length;
                    if (state->text_length + diff < 8191) {
                        memmove(&state->text_buffer[i + state->replace_length], &state->text_buffer[i + state->search_length], state->text_length - (i + state->search_length) + 1);
                        memcpy(&state->text_buffer[i], state->replace_buffer, state->replace_length);
                        state->text_length += diff;
                        // shift fmt arrays
                        memmove(&state->fmt_bold[i + state->replace_length], &state->fmt_bold[i + state->search_length], state->text_length - (i + state->replace_length) + 1);
                        memmove(&state->fmt_italic[i + state->replace_length], &state->fmt_italic[i + state->search_length], state->text_length - (i + state->replace_length) + 1);
                        memmove(&state->fmt_underline[i + state->replace_length], &state->fmt_underline[i + state->search_length], state->text_length - (i + state->replace_length) + 1);
                        memmove(&state->fmt_color[i + state->replace_length], &state->fmt_color[i + state->search_length], state->text_length - (i + state->replace_length) + 1);
                        memmove(&state->fmt_size[i + state->replace_length], &state->fmt_size[i + state->search_length], state->text_length - (i + state->replace_length) + 1);
                        memset(&state->fmt_bold[i], 0, state->replace_length);
                        memset(&state->fmt_italic[i], 0, state->replace_length);
                        memset(&state->fmt_underline[i], 0, state->replace_length);
                        memset(&state->fmt_color[i], 0, state->replace_length);
                        memset(&state->fmt_size[i], 0, state->replace_length);
                        i += state->replace_length;
                    } else break;
                } else {
                    i++;
                }
            }
            state->modified = true;
        }
    }
    win->needs_redraw = true;
    return;
}

if (ctrl && (key == 'p' || key == 'P')) {
    // Insert page break marker
    if (state->text_length < 8191) {
        for (int i = state->text_length; i > state->cursor_pos; i--) {
            state->text_buffer[i] = state->text_buffer[i - 1];
            state->fmt_bold[i] = state->fmt_bold[i - 1];
            state->fmt_italic[i] = state->fmt_italic[i - 1];
            state->fmt_underline[i] = state->fmt_underline[i - 1];
            state->fmt_color[i] = state->fmt_color[i - 1];
            state->fmt_size[i] = state->fmt_size[i - 1];
        }
        state->text_buffer[state->cursor_pos] = '\f';
        state->fmt_bold[state->cursor_pos] = 0;
        state->fmt_italic[state->cursor_pos] = 0;
        state->fmt_underline[state->cursor_pos] = 0;
        state->fmt_color[state->cursor_pos] = 0;
        state->fmt_size[state->cursor_pos] = 0;
        state->cursor_pos++;
        state->text_length++;
        state->text_buffer[state->text_length] = '\0';
        state->sel_start = state->cursor_pos;
        state->sel_end = state->cursor_pos;
        state->modified = true;
    }
    win->needs_redraw = true;
    return;
}

if (ctrl && (key == 't' || key == 'T')) {
    // Insert a 3x3 table as tab-separated grid
    const char *tbl = "\n\t\t\t\n\t\t\t\n\t\t\t\n";
    int tlen = strlen(tbl);
    if (state->text_length + tlen < 8191) {
        memmove(&state->text_buffer[state->cursor_pos + tlen], &state->text_buffer[state->cursor_pos], state->text_length - state->cursor_pos + 1);
        memcpy(&state->text_buffer[state->cursor_pos], tbl, tlen);
        memmove(&state->fmt_bold[state->cursor_pos + tlen], &state->fmt_bold[state->cursor_pos], state->text_length - state->cursor_pos + 1);
        memmove(&state->fmt_italic[state->cursor_pos + tlen], &state->fmt_italic[state->cursor_pos], state->text_length - state->cursor_pos + 1);
        memmove(&state->fmt_underline[state->cursor_pos + tlen], &state->fmt_underline[state->cursor_pos], state->text_length - state->cursor_pos + 1);
        memmove(&state->fmt_color[state->cursor_pos + tlen], &state->fmt_color[state->cursor_pos], state->text_length - state->cursor_pos + 1);
        memmove(&state->fmt_size[state->cursor_pos + tlen], &state->fmt_size[state->cursor_pos], state->text_length - state->cursor_pos + 1);
        memset(&state->fmt_bold[state->cursor_pos], 0, tlen);
        memset(&state->fmt_italic[state->cursor_pos], 0, tlen);
        memset(&state->fmt_underline[state->cursor_pos], 0, tlen);
        memset(&state->fmt_color[state->cursor_pos], 0, tlen);
        memset(&state->fmt_size[state->cursor_pos], 0, tlen);
        state->cursor_pos += tlen;
        state->text_length += tlen;
        state->sel_start = state->cursor_pos;
        state->sel_end = state->cursor_pos;
        state->modified = true;
    }
    win->needs_redraw = true;
    return;
}

if (ctrl && (key == 'a' || key == 'A')) {
    state->sel_start = 0;
    state->sel_end = state->text_length;
    state->cursor_pos = state->text_length;
    win->needs_redraw = true;
    return;
}

if (ctrl && (key == 'c' || key == 'C')) {
    if (sel_min != sel_max) {
        int len = sel_max - sel_min;
        if (len > 8190) len = 8190;
        char *clip = kmalloc(len + 1);
        memcpy(clip, &state->text_buffer[sel_min], len);
        clip[len] = '\0';
        wm_set_clipboard(clip);
        kfree(clip);
    }
    return;
}

if (ctrl && (key == 'v' || key == 'V')) {
    const char *clip = wm_get_clipboard();
    if (clip && strlen(clip) > 0) {
        if (sel_min != sel_max) {
            int remove_len = sel_max - sel_min;
            memmove(&state->text_buffer[sel_min], &state->text_buffer[sel_max], state->text_length - sel_max + 1);
            state->text_length -= remove_len;
            state->cursor_pos = sel_min;
            state->sel_start = state->cursor_pos;
            state->sel_end = state->cursor_pos;
        }
        
        int insert_len = strlen(clip);
        if (state->text_length + insert_len < 8191) {
            memmove(&state->text_buffer[state->cursor_pos + insert_len], &state->text_buffer[state->cursor_pos], state->text_length - state->cursor_pos + 1);
            memmove(&state->fmt_bold[state->cursor_pos + insert_len], &state->fmt_bold[state->cursor_pos], state->text_length - state->cursor_pos + 1);
            memmove(&state->fmt_italic[state->cursor_pos + insert_len], &state->fmt_italic[state->cursor_pos], state->text_length - state->cursor_pos + 1);
            memmove(&state->fmt_underline[state->cursor_pos + insert_len], &state->fmt_underline[state->cursor_pos], state->text_length - state->cursor_pos + 1);
            memmove(&state->fmt_color[state->cursor_pos + insert_len], &state->fmt_color[state->cursor_pos], state->text_length - state->cursor_pos + 1);
            memmove(&state->fmt_size[state->cursor_pos + insert_len], &state->fmt_size[state->cursor_pos], state->text_length - state->cursor_pos + 1);
            memcpy(&state->text_buffer[state->cursor_pos], clip, insert_len);
            memset(&state->fmt_bold[state->cursor_pos], 0, insert_len);
            memset(&state->fmt_italic[state->cursor_pos], 0, insert_len);
            memset(&state->fmt_underline[state->cursor_pos], 0, insert_len);
            memset(&state->fmt_color[state->cursor_pos], 0, insert_len);
            memset(&state->fmt_size[state->cursor_pos], 0, insert_len);
            state->cursor_pos += insert_len;
            state->text_length += insert_len;
            state->sel_start = state->cursor_pos;
            state->sel_end = state->cursor_pos;
            state->modified = true;
        }
    }
    editor_recalculate_scroll(win, state);
    win->needs_redraw = true;
    return;
}

if (ctrl && (key == 'b' || key == 'B')) {
    int s = sel_min, e = sel_max;
    if (s == e) { s = state->cursor_pos; e = s + 1; if (e > state->text_length) e = state->text_length; }
    for (int i = s; i < e && i < 8192; i++) state->fmt_bold[i] = !state->fmt_bold[i];
    win->needs_redraw = true;
    return;
}
if (ctrl && (key == 'i' || key == 'I')) {
    int s = sel_min, e = sel_max;
    if (s == e) { s = state->cursor_pos; e = s + 1; if (e > state->text_length) e = state->text_length; }
    for (int i = s; i < e && i < 8192; i++) state->fmt_italic[i] = !state->fmt_italic[i];
    win->needs_redraw = true;
    return;
}
if (ctrl && (key == 'u' || key == 'U')) {
    int s = sel_min, e = sel_max;
    if (s == e) { s = state->cursor_pos; e = s + 1; if (e > state->text_length) e = state->text_length; }
    for (int i = s; i < e && i < 8192; i++) state->fmt_underline[i] = !state->fmt_underline[i];
    win->needs_redraw = true;
    return;
}
/* Color cycle: Ctrl+1..5 */
if (ctrl && key >= '1' && key <= '5') {
    int s = sel_min, e = sel_max;
    if (s == e) { s = state->cursor_pos; e = s + 1; if (e > state->text_length) e = state->text_length; }
    uint8_t col = key - '0';
    if (col > 4) col = 0;
    for (int i = s; i < e && i < 8192; i++) state->fmt_color[i] = col;
    win->needs_redraw = true;
    return;
}

if (key == '\b') { // Backspace
    if (sel_min != sel_max) {
        int remove_len = sel_max - sel_min;
        memmove(&state->text_buffer[sel_min], &state->text_buffer[sel_max], state->text_length - sel_max + 1);
        state->text_length -= remove_len;
        state->cursor_pos = sel_min;
        state->sel_start = state->cursor_pos;
        state->sel_end = state->cursor_pos;
        state->modified = true;
    } else if (state->cursor_pos > 0) {
        for (int i = state->cursor_pos - 1; i < state->text_length; i++) {
            state->text_buffer[i] = state->text_buffer[i + 1];
            state->fmt_bold[i] = state->fmt_bold[i + 1];
            state->fmt_italic[i] = state->fmt_italic[i + 1];
            state->fmt_underline[i] = state->fmt_underline[i + 1];
            state->fmt_color[i] = state->fmt_color[i + 1];
            state->fmt_size[i] = state->fmt_size[i + 1];
        }
        state->cursor_pos--;
        state->text_length--;
        state->sel_start = state->cursor_pos;
        state->sel_end = state->cursor_pos;
        state->modified = true;
    }
} else if ((key >= 32 && key <= 126) || key == '\n') { // Typing chars
    if (sel_min != sel_max) {
        int remove_len = sel_max - sel_min;
        memmove(&state->text_buffer[sel_min], &state->text_buffer[sel_max], state->text_length - sel_max + 1);
        // shift fmt arrays
        memmove(&state->fmt_bold[sel_min], &state->fmt_bold[sel_max], (state->text_length - sel_max + 1));
        memmove(&state->fmt_italic[sel_min], &state->fmt_italic[sel_max], (state->text_length - sel_max + 1));
        memmove(&state->fmt_underline[sel_min], &state->fmt_underline[sel_max], (state->text_length - sel_max + 1));
        memmove(&state->fmt_color[sel_min], &state->fmt_color[sel_max], (state->text_length - sel_max + 1));
        memmove(&state->fmt_size[sel_min], &state->fmt_size[sel_max], (state->text_length - sel_max + 1));
        state->text_length -= remove_len;
        state->cursor_pos = sel_min;
    }

    if (state->text_length < 8191) {
        for (int i = state->text_length; i > state->cursor_pos; i--) {
            state->text_buffer[i] = state->text_buffer[i - 1];
            state->fmt_bold[i] = state->fmt_bold[i - 1];
            state->fmt_italic[i] = state->fmt_italic[i - 1];
            state->fmt_underline[i] = state->fmt_underline[i - 1];
            state->fmt_color[i] = state->fmt_color[i - 1];
            state->fmt_size[i] = state->fmt_size[i - 1];
        }
        state->text_buffer[state->cursor_pos] = key;
        state->fmt_bold[state->cursor_pos] = 0;
        state->fmt_italic[state->cursor_pos] = 0;
        state->fmt_underline[state->cursor_pos] = 0;
        state->fmt_color[state->cursor_pos] = 0;
        state->fmt_size[state->cursor_pos] = 0;
        state->cursor_pos++;
        state->text_length++;
        state->text_buffer[state->text_length] = '\0';
        state->sel_start = state->cursor_pos;
        state->sel_end = state->cursor_pos;
        state->modified = true;
    }
} else if (key == '\0') {
    if (scancode == 0x4B) { // Left arrow
        if (state->cursor_pos > 0) state->cursor_pos--;
    } else if (scancode == 0x4D) { // Right arrow
        if (state->cursor_pos < state->text_length) state->cursor_pos++;
    } else if (scancode == 0x48) { // Up arrow
        int col = 0;
        int p = state->cursor_pos - 1;
        while (p >= 0 && state->text_buffer[p] != '\n') { col++; p--; }
        if (p >= 0) {
            int prev_start = p - 1;
            while (prev_start >= 0 && state->text_buffer[prev_start] != '\n') { prev_start--; }
            prev_start++;
            int prev_len = p - prev_start;
            state->cursor_pos = prev_start + (col > prev_len ? prev_len : col);
        }
    } else if (scancode == 0x50) { // Down arrow
        int col = 0;
        int p = state->cursor_pos - 1;
        while (p >= 0 && state->text_buffer[p] != '\n') { col++; p--; }
        int next_start = state->cursor_pos;
        while (next_start < state->text_length && state->text_buffer[next_start] != '\n') { next_start++; }
        if (next_start < state->text_length) {
            next_start++;
            int next_end = next_start;
            while (next_end < state->text_length && state->text_buffer[next_end] != '\n') { next_end++; }
            int next_len = next_end - next_start;
            state->cursor_pos = next_start + (col > next_len ? next_len : col);
        }
    } else if (scancode == 0x47) { // Home key
        int p = state->cursor_pos;
        while (p > 0 && state->text_buffer[p - 1] != '\n') p--;
        state->cursor_pos = p;
    } else if (scancode == 0x4F) { // End key
        int p = state->cursor_pos;
        while (p < state->text_length && state->text_buffer[p] != '\n') p++;
        state->cursor_pos = p;
    } else if (scancode == 0x53) { // Delete key
        if (sel_min != sel_max) {
            int remove_len = sel_max - sel_min;
            memmove(&state->text_buffer[sel_min], &state->text_buffer[sel_max], state->text_length - sel_max + 1);
            state->text_length -= remove_len;
            state->cursor_pos = sel_min;
            state->sel_start = state->cursor_pos;
            state->sel_end = state->cursor_pos;
            state->modified = true;
        } else if (state->cursor_pos < state->text_length) {
            for (int i = state->cursor_pos; i < state->text_length; i++) {
                state->text_buffer[i] = state->text_buffer[i + 1];
            }
            state->text_length--;
            state->modified = true;
        }
    }
    
    if (scancode >= 0x47 && scancode <= 0x53) { // Arrow keys etc
        if (shift) {
            state->sel_end = state->cursor_pos;
        } else {
            state->sel_start = state->cursor_pos;
            state->sel_end = state->cursor_pos;
        }
    }
}

editor_recalculate_scroll(win, state);
win->needs_redraw = true;


}

static void editor_on_mouse(struct window *win, int mx, int my, bool left_clicked, bool left_pressed, bool right) {
(void)right;
if (!left_clicked && !left_pressed) return;
struct editor_state *state = (struct editor_state *)win->user_data;

// Toolbar clicks
if (left_clicked && my >= 8 && my <= 32) {
    if (mx >= 10 && mx <= 70) {
        struct vfs_node *file = vfs_open(state->filename);
        if (!file) file = vfs_create(state->filename, VFS_FILE);
        if (file) {
            vfs_write(file, state->text_buffer, state->text_length);
            state->modified = false;
            state->show_saved_msg = true;
            state->saved_msg_timer = pit_get_ticks();
        }
    } else if (mx >= 80 && mx <= 110) {
        if (state->zoom_level > 1) {
            state->zoom_level--;
            editor_recalculate_scroll(win, state);
        }
    } else if (mx >= 115 && mx <= 145) {
        if (state->zoom_level < 4) {
            state->zoom_level++;
            editor_recalculate_scroll(win, state);
        }
    } else if (mx >= 155 && mx <= 225) {
        state->style = (state->style + 1) % 3;
    } else if (mx >= 235 && mx <= 305) {
        state->search_active = !state->search_active;
        if (!state->search_active) state->search_length = 0;
    }
    win->needs_redraw = true;
} 
// Editor Text Area Clicks (Move Cursor)
else if ((left_clicked || left_pressed) && my > TOP_BAR_HEIGHT) {
    // Check if clicking on the scrollbar track
    if (mx >= win->width - 20) {
        int visible_height = win->height - TOP_BAR_HEIGHT;
        if (state->total_height > visible_height) {
            int max_scroll = state->total_height - visible_height;
            // Center the scrollbar thumb on the mouse cursor
            int new_scroll = ((my - TOP_BAR_HEIGHT) * state->total_height) / visible_height - (visible_height / 2);
            if (new_scroll < 0) new_scroll = 0;
            if (new_scroll > max_scroll) new_scroll = max_scroll;
            state->scroll_y = new_scroll;
            win->needs_redraw = true;
        }
        return; // Don't trigger text selection
    }

    int cx = MARGIN_LEFT + 10;
    int cy = TOP_BAR_HEIGHT + MARGIN_TOP - state->scroll_y;
    int char_w = FONT_WIDTH * state->zoom_level;
    int char_h = FONT_HEIGHT * state->zoom_level;
    
    int best_pos = state->text_length;
    
    if (my < cy) {
        best_pos = 0; // dragged above the text
    } else {
        int best_diff = 10000;
        bool found_line = false;
        
        for (int i = 0; i <= state->text_length; i++) {
            // If the mouse's Y coordinate falls within this line
            if (my >= cy && my < cy + char_h) {
                found_line = true;
                int diff = mx - cx;
                if (diff < 0) diff = -diff;
                
                // Track closest horizontal character
                if (diff < best_diff) {
                    best_diff = diff;
                    best_pos = i;
                }
            } else if (found_line) {
                // We've passed the line we clicked on
                break; 
            }
            
            if (i < state->text_length) {
                if (state->text_buffer[i] == '\n') {
                    cy += char_h;
                    cx = MARGIN_LEFT + 10;
                } else {
                    cx += char_w;
                    if (cx + char_w > win->width - 20) {
                        cy += char_h;
                        cx = MARGIN_LEFT + 10;
                    }
                }
            }
        }
        
        // If we didn't find a line (dragged below text), use the last character position
        if (!found_line) {
            best_pos = state->text_length;
        }
    }
    
    state->cursor_pos = best_pos;
    if (!state->is_selecting) {
        state->sel_start = best_pos;
        state->is_selecting = true;
    }
    state->sel_end = best_pos;
    
    editor_recalculate_scroll(win, state);
    win->needs_redraw = true;
}
}

extern bool mouse_left_pressed(void);
static void editor_on_mouse_wrapper(struct window *win, int mx, int my, bool left, bool right) {
    struct editor_state *state = (struct editor_state *)win->user_data;
    
    if (right && !left) {
        state->show_context_menu = true;
        state->context_menu_x = mx;
        state->context_menu_y = my;
        win->needs_redraw = true;
        return;
    }
    
    bool is_left_down = left || mouse_left_pressed();
    if (is_left_down) {
        if (state->show_context_menu) {
            if (left) { // only handle clicks on context menu, not drags
                int mw = 120;
                int mh = 100;
                int cx = state->context_menu_x;
                int cy = state->context_menu_y;
                if (cx + mw > win->width) cx = win->width - mw;
                if (cy + mh > win->height) cy = win->height - mh;
                
                if (mx >= cx && mx <= cx + mw && my >= cy && my <= cy + mh) {
                    int item_y = my - cy;
                    int sel_min = state->sel_start;
                    int sel_max = state->sel_end;
                    if (sel_min > sel_max) { int t = sel_min; sel_min = sel_max; sel_max = t; }
                    
                    if (item_y < 35) {
                        // Copy
                        if (sel_min != sel_max) {
                            int len = sel_max - sel_min;
                            if (len > 8190) len = 8190;
                            char *clip = kmalloc(len + 1);
                            memcpy(clip, &state->text_buffer[sel_min], len);
                            clip[len] = '\0';
                            wm_set_clipboard(clip);
                            kfree(clip);
                        }
                    } else if (item_y < 65) {
                        // Paste
                        const char *clip = wm_get_clipboard();
                        if (clip && strlen(clip) > 0) {
                            if (sel_min != sel_max) {
                                int remove_len = sel_max - sel_min;
                                memmove(&state->text_buffer[sel_min], &state->text_buffer[sel_max], state->text_length - sel_max + 1);
                                state->text_length -= remove_len;
                                state->cursor_pos = sel_min;
                            }
                            int insert_len = strlen(clip);
                            if (state->text_length + insert_len < 8191) {
                                memmove(&state->text_buffer[state->cursor_pos + insert_len], &state->text_buffer[state->cursor_pos], state->text_length - state->cursor_pos + 1);
                                memcpy(&state->text_buffer[state->cursor_pos], clip, insert_len);
                                state->cursor_pos += insert_len;
                                state->text_length += insert_len;
                                state->modified = true;
                            }
                            state->sel_start = state->cursor_pos;
                            state->sel_end = state->cursor_pos;
                        }
                    } else {
                        // Delete
                        if (sel_min != sel_max) {
                            int remove_len = sel_max - sel_min;
                            memmove(&state->text_buffer[sel_min], &state->text_buffer[sel_max], state->text_length - sel_max + 1);
                            state->text_length -= remove_len;
                            state->cursor_pos = sel_min;
                            state->sel_start = state->cursor_pos;
                            state->sel_end = state->cursor_pos;
                            state->modified = true;
                        }
                    }
                    editor_recalculate_scroll(win, state);
                    state->show_context_menu = false;
                    win->needs_redraw = true;
                    return;
                }
                state->show_context_menu = false;
                win->needs_redraw = true;
            }
        } else {
            editor_on_mouse(win, mx, my, left, mouse_left_pressed(), right);
        }
    } else {
        if (!mouse_left_pressed()) {
            state->is_selecting = false;
        }
    }
}

static void editor_on_close(struct window *win) {
    if (win && win->user_data) {
        kfree(win->user_data);
    }
}

struct window *text_editor_open_file(const char *path) {
    int sw = fb_get_width(), sh = fb_get_height();
    int w = 620, h = 460;
    int wx = (sw > w) ? (sw - w) / 2 : 50;
    int wy = (sh > h) ? (sh - h) / 2 : 40;
    struct window *win = wm_create_window("Notepad+", wx, wy, w, h);
    if (!win) return NULL;

    struct editor_state *state = kmalloc(sizeof(struct editor_state));
    if (!state) {
        wm_destroy_window(win);
        return NULL;
    }
    memset(state, 0, sizeof(struct editor_state));
    state->zoom_level = 1;
    state->style = STYLE_NORMAL;
    state->show_header = false;
    state->show_footer = false;   /* the Ln/Chars/Saved status line is the useful default */
    strcpy(state->footer_text, "Page %d");
    if (path && path[0] != '\0') {
        strncpy(state->filename, path, sizeof(state->filename) - 1);
    } else {
        strcpy(state->filename, "/documents/notes.txt");
    }

    // Set title based on filename
    const char *fname = strrchr(state->filename, '/');
    fname = fname ? (fname + 1) : state->filename;
    char title_buf[64] = "Notepad+ - ";
    strncat(title_buf, fname, 48);
    strncpy(win->title, title_buf, 63);
    win->title[63] = '\0';

    struct vfs_node *file = vfs_open(state->filename);
    if (file && file->type == VFS_FILE) {
        size_t to_read = file->size;
        if (to_read >= sizeof(state->text_buffer)) {
            to_read = sizeof(state->text_buffer) - 1;
        }
        int rd = vfs_read(file, state->text_buffer, to_read, 0);
        if (rd > 0) {
            state->text_length = rd;
            state->text_buffer[state->text_length] = '\0';
        }
        state->cursor_pos = state->text_length;
    }

    win->user_data = state;
    win->on_draw = editor_draw;
    win->on_key = editor_on_key;
    win->on_mouse = editor_on_mouse_wrapper;
    win->on_close = editor_on_close;

    return win;
}

struct window *text_editor_open(void) {
    return text_editor_open_file(NULL);
}
