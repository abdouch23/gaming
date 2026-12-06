/*
 * Zarqaa Word - a practical text/word processor for ZarqaaOS.
 *
 * Editing core: stb_textedit.h v1.16 (Sean Barrett, public domain / MIT),
 * vendored in libs/stb_textedit. ZarqaaOS supplies the document buffer,
 * word-wrapped row layout and drawing; stb supplies cursor/selection,
 * click-drag, undo/redo and keyboard editing behavior.
 */

#include "desktop/window_manager.h"
#include "drivers/framebuffer.h"
#include "drivers/font.h"
#include "drivers/pit.h"
#include "drivers/usb/usb_hid.h"
#include "graphics/graphics_api.h"
#include "kernel/heap.h"
#include "kernel/clipboard.h"
#include "filesystem/vfs.h"
#include "zarqaa/string.h"

#define WORD_MAX_TEXT   65536
#define WORD_PATH_MAX   128
#define WORD_FILES_MAX  10
#define TOOLBAR_H       46
#define STATUS_H        22
#define PAGE_MARGIN     28
#define PAGE_TOP        16
#define LINE_H          16

struct word_doc {
    char text[WORD_MAX_TEXT];
    int length;
};

static int g_word_wrap_px = 640;

static int word_char_width(char c) {
    if (c == '\n') return 0;
    if (c == '\t') return fb_text_width("    ");
    char s[2] = { c, 0 };
    return fb_text_width(s);
}

static int word_row_chars(struct word_doc *doc, int start, int wrap_px) {
    if (!doc || start < 0 || start >= doc->length) return 0;
    if (wrap_px < word_char_width('M')) wrap_px = word_char_width('M');

    int count = 0;
    int width = 0;
    int last_space = -1;

    while (start + count < doc->length) {
        char c = doc->text[start + count];
        if (c == '\n') {
            count++;
            break;
        }

        int cw = word_char_width(c);
        if (count > 0 && width + cw > wrap_px) {
            if (last_space > 0) count = last_space;
            break;
        }

        width += cw;
        count++;
        if (c == ' ') last_space = count;
    }
    return count;
}

static int word_get_width(struct word_doc *doc, int row_start, int index) {
    (void)row_start;
    if (!doc || index < 0 || index >= doc->length) return 0;
    return word_char_width(doc->text[index]);
}

static int word_insert_chars(struct word_doc *doc, int at,
                             const char *chars, int count) {
    if (!doc || !chars || count <= 0) return 0;
    if (at < 0) at = 0;
    if (at > doc->length) at = doc->length;
    if (doc->length + count >= WORD_MAX_TEXT) return 0;

    memmove(doc->text + at + count, doc->text + at,
            (size_t)(doc->length - at));
    memcpy(doc->text + at, chars, (size_t)count);
    doc->length += count;
    doc->text[doc->length] = '\0';
    return 1;
}

static void word_delete_chars(struct word_doc *doc, int at, int count) {
    if (!doc || at < 0 || count <= 0 || at >= doc->length) return;
    if (at + count > doc->length) count = doc->length - at;
    memmove(doc->text + at, doc->text + at + count,
            (size_t)(doc->length - at - count));
    doc->length -= count;
    doc->text[doc->length] = '\0';
}

struct word_state;

static void word_layout_row(void *row_ptr, struct word_doc *doc, int start);
static void word_begin_saveas(struct word_state *s);

/* -- stb_textedit configuration ------------------------------------------ */

#define STB_TEXTEDIT_CHARTYPE      char
#define STB_TEXTEDIT_POSITIONTYPE  int
#define STB_TEXTEDIT_UNDOSTATECOUNT 64
#define STB_TEXTEDIT_UNDOCHARCOUNT  512
#define STB_TEXTEDIT_KEYTYPE       int

#define STB_TEXTEDIT_STRING        struct word_doc
#define STB_TEXTEDIT_STRINGLEN(o)  ((o)->length)
#define STB_TEXTEDIT_GETCHAR(o,i)  (((i) >= 0 && (i) < (o)->length) ? (o)->text[(i)] : 0)
#define STB_TEXTEDIT_NEWLINE       '\n'
#define STB_TEXTEDIT_LAYOUTROW(r,o,n) word_layout_row((void *)(r), (o), (n))
#define STB_TEXTEDIT_GETWIDTH(o,n,i) word_get_width((o), (n), (i))
#define STB_TEXTEDIT_DELETECHARS(o,i,n) word_delete_chars((o), (i), (n))
#define STB_TEXTEDIT_INSERTCHARS(o,i,c,n) \
    word_insert_chars((o), (i), (const char *)(c), (n))
#define STB_TEXTEDIT_IS_SPACE(c) \
    ((c) == ' ' || (c) == '\t' || (c) == '\n')
#define STB_TEXTEDIT_memmove       memmove

#define STB_TEXTEDIT_K_SHIFT       0x00100000
#define STB_TEXTEDIT_K_LEFT        0x00200001
#define STB_TEXTEDIT_K_RIGHT       0x00200002
#define STB_TEXTEDIT_K_UP          0x00200003
#define STB_TEXTEDIT_K_DOWN        0x00200004
#define STB_TEXTEDIT_K_PGUP        0x00200005
#define STB_TEXTEDIT_K_PGDOWN      0x00200006
#define STB_TEXTEDIT_K_LINESTART   0x00200007
#define STB_TEXTEDIT_K_LINEEND     0x00200008
#define STB_TEXTEDIT_K_TEXTSTART   0x00200009
#define STB_TEXTEDIT_K_TEXTEND     0x0020000A
#define STB_TEXTEDIT_K_DELETE      0x0020000B
#define STB_TEXTEDIT_K_BACKSPACE   0x0020000C
#define STB_TEXTEDIT_K_UNDO        0x0020000D
#define STB_TEXTEDIT_K_REDO        0x0020000E
#define STB_TEXTEDIT_K_WORDLEFT    0x0020000F
#define STB_TEXTEDIT_K_WORDRIGHT   0x00200010

#define STB_TEXTEDIT_IMPLEMENTATION
#include "stb_textedit.h"

enum {
    WORD_EDIT = 0,
    WORD_OPEN,
    WORD_SAVEAS,
    WORD_FIND
};

enum {
    BTN_NEW = 0,
    BTN_OPEN,
    BTN_SAVE,
    BTN_SAVEAS,
    BTN_FIND,
    BTN_UNDO,
    BTN_REDO,
    BTN_COUNT
};

struct word_state {
    struct word_doc doc;
    STB_TexteditState edit;
    struct window *win;

    int scroll_row;
    bool selecting;
    bool prev_left;
    bool scroll_drag;
    bool follow_caret;
    uint32_t last_click_ticks;
    uint32_t last_press_ticks;
    int last_click_x, last_click_y;

    int blink_phase;

    char path[WORD_PATH_MAX];
    bool dirty;
    int mode;

    char input[WORD_PATH_MAX];
    int input_len;

    struct vfs_dirent files[WORD_FILES_MAX];
    int file_count;
    int file_sel;

    char find[64];
    int find_len;
    int find_pos;

    char notice[64];
    int notice_ticks;
    bool notice_bad;

    /* Geometry captured by the last draw, used by mouse hit-testing. */
    int page_x, page_y, page_w, page_h;
    int text_x, text_y, text_w, text_h;
    int visible_rows, total_rows;
    int last_caret_pos, last_visible_rows;
    int sb_x, sb_y, sb_w, sb_h;
    int btn_x[BTN_COUNT], btn_y, btn_w, btn_h;

    int dlg_x, dlg_y, dlg_w, dlg_h;
    int list_y, row_h;
};

static const uint32_t W_BG      = 0xFF0B0D12;
static const uint32_t W_PAGE    = 0xFFF7F8FA;
static const uint32_t W_INK     = 0xFF15181F;
static const uint32_t W_MUTED   = 0xFF8B93A3;
static const uint32_t W_BAR     = 0xFF14171F;
static const uint32_t W_ACCENT  = 0xFF3B82F6;
static const uint32_t W_PANEL   = 0xFF111827;
static const uint32_t W_FIELD   = 0xFF0B1220;
static const uint32_t W_BORDER  = 0xFF334155;
static const uint32_t W_SEL     = 0x553B82F6;
static const uint32_t W_GREEN   = 0xFF22C55E;
static const uint32_t W_RED     = 0xFFF87171;

static void word_layout_row(void *row_ptr, struct word_doc *doc, int start) {
    StbTexteditRow *row = (StbTexteditRow *)row_ptr;
    int count = word_row_chars(doc, start, g_word_wrap_px);
    int width = 0;

    for (int i = 0; i < count; i++) {
        width += word_char_width(doc->text[start + i]);
    }

    row->x0 = 0.0f;
    row->x1 = (float)width;
    row->baseline_y_delta = (float)LINE_H;
    row->ymin = 0.0f;
    row->ymax = (float)LINE_H;
    row->num_chars = count;
}

static int word_total_rows(struct word_doc *doc, int cursor,
                           int *cursor_row, int *cursor_col) {
    int i = 0;
    int row = 0;
    int found_row = -1;
    int found_col = 0;

    if (cursor < 0) cursor = 0;
    if (cursor > doc->length) cursor = doc->length;

    for (;;) {
        int count = word_row_chars(doc, i, g_word_wrap_px);
        bool has_newline = count > 0 && doc->text[i + count - 1] == '\n';

        if (found_row < 0 && cursor >= i &&
            (cursor < i + count || (cursor == i + count && !has_newline))) {
            found_row = row;
            found_col = cursor - i;
        }

        if (count == 0) {
            if (found_row < 0) {
                found_row = row;
                found_col = 0;
            }
            row++;
            break;
        }

        i += count;
        row++;
        if (i >= doc->length) {
            if (has_newline && cursor == doc->length && found_row < 0) {
                found_row = row;
                found_col = 0;
                row++;
            }
            break;
        }
    }

    if (cursor_row) *cursor_row = found_row >= 0 ? found_row : 0;
    if (cursor_col) *cursor_col = found_col;
    return row;
}

static int word_count_words(struct word_doc *doc) {
    int words = 0;
    bool in_word = false;
    for (int i = 0; i < doc->length; i++) {
        char c = doc->text[i];
        if (c == ' ' || c == '\t' || c == '\n') {
            in_word = false;
        } else if (!in_word) {
            in_word = true;
            words++;
        }
    }
    return words;
}

/* -- helpers ------------------------------------------------------------- */

static char word_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static bool word_is_word_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

static const char *word_basename(const char *path) {
    if (!path) return "";
    const char *base = path;
    for (const char *p = path; *p; ++p)
        if (*p == '/') base = p + 1;
    return base;
}

static void word_copy_str(char *dst, int cap, const char *src) {
    if (!dst || cap <= 0) return;
    int i = 0;
    if (src) {
        while (src[i] && i < cap - 1) { dst[i] = src[i]; i++; }
    }
    dst[i] = '\0';
}

static void word_notice(struct word_state *s, const char *msg, bool bad) {
    if (!s) return;
    word_copy_str(s->notice, (int)sizeof(s->notice), msg);
    s->notice_ticks = 120;
    s->notice_bad = bad;
}

static bool word_is_text_name(const char *name) {
    if (!name || !name[0]) return false;
    const char *dot = NULL;
    for (const char *p = name; *p; ++p) if (*p == '.') dot = p;
    if (!dot || !dot[1]) return false;

    static const char *exts[] = {
        "txt", "text", "md", "log", "csv", "ini", "cfg",
        "c", "h", "cpp", "py", "sh", "json", "xml", "html"
    };
    char ext[8];
    word_copy_str(ext, sizeof(ext), dot + 1);
    for (int i = 0; ext[i]; ++i) ext[i] = word_lower(ext[i]);
    for (unsigned i = 0; i < sizeof(exts) / sizeof(exts[0]); ++i) {
        const char *e = exts[i];
        int j = 0;
        while (e[j] && ext[j] && e[j] == ext[j]) j++;
        if (!e[j] && !ext[j]) return true;
    }
    return false;
}

static void word_make_path(const char *name, char *out, int cap) {
    if (!out || cap <= 0) return;
    while (*name == ' ') name++;

    char tmp[WORD_PATH_MAX];
    word_copy_str(tmp, sizeof(tmp), name);
    int len = (int)strlen(tmp);
    while (len > 0 && tmp[len - 1] == ' ') tmp[--len] = '\0';
    if (len == 0) word_copy_str(tmp, sizeof(tmp), "untitled.txt");

    /* Add .txt when the file has no extension at all. */
    bool has_dot = false;
    for (const char *p = tmp; *p; ++p) if (*p == '.') has_dot = true;
    if (!has_dot && len + 4 < (int)sizeof(tmp)) {
        tmp[len++] = '.';
        tmp[len++] = 't';
        tmp[len++] = 'x';
        tmp[len++] = 't';
        tmp[len] = '\0';
    }

    if (tmp[0] == '/') {
        word_copy_str(out, cap, tmp);
    } else {
        snprintf(out, (size_t)cap, "/hd0/%s", tmp);
    }
}

static void word_set_edit(struct word_state *s, int cursor) {
    stb_textedit_initialize_state(&s->edit, 0);
    if (cursor < 0) cursor = 0;
    if (cursor > s->doc.length) cursor = s->doc.length;
    s->edit.cursor = cursor;
    s->edit.select_start = cursor;
    s->edit.select_end = cursor;
    s->edit.row_count_per_page = s->visible_rows > 0 ? s->visible_rows : 20;
    s->follow_caret = true;
}

static void word_dirty(struct word_state *s) {
    if (s) s->dirty = true;
}

/* -- files --------------------------------------------------------------- */

static bool word_write_file(struct word_state *s, const char *path) {
    if (!s || !path || !path[0]) return false;

    struct vfs_node *f = vfs_open(path);
    if (!f) f = vfs_create(path, VFS_FILE);
    if (!f) {
        word_notice(s, "Save failed: cannot create file", true);
        return false;
    }

    int written = vfs_write(f, s->doc.text, (size_t)s->doc.length);
    bool ok = written >= 0;
    if (ok) {
        char msg[64];
        snprintf(msg, sizeof(msg), "Saved %s", word_basename(path));
        word_notice(s, msg, false);
        s->dirty = false;
        kprintf("[Word] saved %d bytes to %s\n", s->doc.length, path);
    } else {
        word_notice(s, "Save failed: disk write error", true);
    }
    return ok;
}

static void word_untitled_path(char *out, int cap) {
    for (int i = 1; i < 100; ++i) {
        if (i == 1) snprintf(out, (size_t)cap, "/hd0/untitled.txt");
        else snprintf(out, (size_t)cap, "/hd0/untitled-%d.txt", i);
        if (!vfs_open(out)) return;
    }
    word_copy_str(out, cap, "/hd0/untitled.txt");
}

/* Save without any UI. Used when a document must not be lost (New/Open/close). */
static bool word_autosave(struct word_state *s) {
    if (!s) return false;
    if (!s->path[0]) word_untitled_path(s->path, (int)sizeof(s->path));
    return word_write_file(s, s->path);
}

static bool word_save(struct word_state *s) {
    if (!s) return false;
    if (!s->path[0]) {
        /* Unsaved document: ask for a name instead of silently overwriting. */
        word_begin_saveas(s);
        return true;
    }
    return word_write_file(s, s->path);
}

static bool word_load_file(struct word_state *s, const char *path) {
    if (!s || !path) return false;

    struct vfs_node *f = vfs_open(path);
    if (!f) {
        word_notice(s, "Open failed: file not found", true);
        return false;
    }

    bool truncated = f->size > WORD_MAX_TEXT - 1;
    int n = vfs_read(f, s->doc.text, WORD_MAX_TEXT - 1, 0);
    if (n < 0) {
        word_notice(s, "Open failed: read error", true);
        return false;
    }
    if (n > WORD_MAX_TEXT - 1) n = WORD_MAX_TEXT - 1;

    /* Normalize line endings and make the buffer safe for the editor, in
     * place (a 64 KiB stack staging buffer would overflow the kernel stack). */
    int out = 0;
    for (int i = 0; i < n; ++i) {
        char c = s->doc.text[i];
        if (c == '\r') {
            if (i + 1 < n && s->doc.text[i + 1] == '\n') continue;
            c = '\n';
        }
        if (c == 0) continue;
        if ((unsigned char)c < 32 && c != '\n' && c != '\t') c = ' ';
        s->doc.text[out++] = c;
    }
    s->doc.length = out;
    s->doc.text[out] = '\0';

    word_copy_str(s->path, sizeof(s->path), path);
    s->dirty = false;
    s->scroll_row = 0;
    word_set_edit(s, 0);
    word_notice(s, truncated ? "Opened (truncated)" : "Opened", truncated);
    if (s->win) s->win->needs_redraw = true;
    kprintf("[Word] opened %s (%d bytes)\n", path, out);
    return true;
}

static void word_new(struct word_state *s) {
    if (!s) return;
    if (s->dirty && !word_autosave(s)) return;

    s->doc.length = 0;
    s->doc.text[0] = '\0';
    s->path[0] = '\0';
    s->dirty = false;
    s->scroll_row = 0;
    s->mode = WORD_EDIT;
    s->find_len = 0;
    s->find_pos = 0;
    word_set_edit(s, 0);
    word_notice(s, "New document", false);
    if (s->win) s->win->needs_redraw = true;
}

static void word_scan_files(struct word_state *s) {
    s->file_count = 0;
    struct vfs_node *dir = vfs_open("/hd0");
    if (!dir) return;

    struct vfs_dirent ents[32];
    int n = vfs_readdir(dir, ents, 32);
    if (n < 0) return;

    for (int i = 0; i < n && s->file_count < WORD_FILES_MAX; ++i) {
        if (ents[i].type != VFS_FILE) continue;
        if (!word_is_text_name(ents[i].name)) continue;
        if (ents[i].size > WORD_MAX_TEXT - 1) continue;
        s->files[s->file_count++] = ents[i];
    }

    /* Alphabetical order for a predictable picker. */
    for (int i = 1; i < s->file_count; ++i) {
        struct vfs_dirent key = s->files[i];
        int j = i - 1;
        while (j >= 0 && strcmp(s->files[j].name, key.name) > 0) {
            s->files[j + 1] = s->files[j];
            j--;
        }
        s->files[j + 1] = key;
    }
}

/* -- drawing ------------------------------------------------------------- */

static void word_layout_toolbar(struct word_state *s, struct window *win) {
    int gap = 3;
    int bw = 58;
    int total = BTN_COUNT * (bw + gap) - gap;
    int x = win->width - 12 - total;

    if (x < 140) {
        /* Keep every action reachable on narrow windows; the title yields. */
        int avail = win->width - 20;
        bw = (avail - (BTN_COUNT - 1) * gap) / BTN_COUNT;
        if (bw > 58) bw = 58;
        if (bw < 34) bw = 34;
        total = BTN_COUNT * (bw + gap) - gap;
        x = win->width - 8 - total;
        if (x < 8) x = 8;
    }

    s->btn_y = 9;
    s->btn_h = 28;
    s->btn_w = bw;
    for (int i = 0; i < BTN_COUNT; ++i)
        s->btn_x[i] = x + i * (bw + gap);
}

static void word_layout_page(struct word_state *s, struct window *win) {
    s->page_x = 16;
    s->page_y = TOOLBAR_H + 8;
    s->page_w = win->width - 32;
    s->page_h = win->height - s->page_y - STATUS_H - 4;
    if (s->page_w < 120) s->page_w = 120;
    if (s->page_h < 80) s->page_h = 80;

    s->text_x = s->page_x + PAGE_MARGIN;
    s->text_y = s->page_y + PAGE_TOP;
    s->text_w = s->page_w - 2 * PAGE_MARGIN - 10;
    s->text_h = s->page_h - 2 * PAGE_TOP;
    if (s->text_w < 80) s->text_w = 80;
    if (s->text_h < 40) s->text_h = 40;

    g_word_wrap_px = s->text_w;
    if (g_word_wrap_px < word_char_width('M') * 10)
        g_word_wrap_px = word_char_width('M') * 10;

    s->visible_rows = s->text_h / LINE_H;
    if (s->visible_rows < 1) s->visible_rows = 1;

    s->sb_x = s->page_x + s->page_w - 9;
    s->sb_y = s->page_y + 6;
    s->sb_w = 5;
    s->sb_h = s->page_h - 12;
}

static void word_draw_button(struct word_state *s, int i) {
    int x = s->btn_x[i], y = s->btn_y, w = s->btn_w, h = s->btn_h;
    static const char *full[BTN_COUNT]  = { "New", "Open", "Save", "Save As",
                                            "Find", "Undo", "Redo" };
    static const char *shortn[BTN_COUNT] = { "New", "Opn", "Sav", "As",
                                             "Fnd", "Und", "Red" };
    const char *label = s->btn_w >= 58 ? full[i] : shortn[i];
    uint32_t fill = (i == BTN_SAVE) ? 0xFF2563EB : 0xFF1E2532;
    uint32_t text = (i == BTN_SAVE) ? 0xFFFFFFFF : 0xFFD7DEEA;

    fb_fill_rect(x, y, w, h, fill);
    fb_draw_rect(x, y, w, h, 0xFF2B3445);
    int tw = fb_text_width(label);
    fb_draw_string_transparent(x + (w - tw) / 2, y + 7, label, text);
}

static void word_draw_dialog(struct word_state *s, struct window *win) {
    int w = win->width, h = win->height;
    int dw = w - 80;
    if (dw > 500) dw = 500;
    if (dw < 280) dw = 280;
    int dh = (s->mode == WORD_OPEN) ? 320 : 170;
    int dx = (w - dw) / 2;
    int dy = s->page_y + (s->page_h - dh) / 2;
    if (dy < s->page_y + 4) dy = s->page_y + 4;

    s->dlg_x = dx; s->dlg_y = dy; s->dlg_w = dw; s->dlg_h = dh;

    fb_fill_rect_alpha(s->page_x, s->page_y, s->page_w, s->page_h,
                       0x000000, 135);
    fb_fill_rect(dx + 3, dy + 4, dw, dh, 0x66000000);
    fb_fill_rect(dx, dy, dw, dh, W_PANEL);
    fb_draw_rect(dx, dy, dw, dh, W_BORDER);

    const char *title = s->mode == WORD_OPEN ? "Open document" :
                        s->mode == WORD_SAVEAS ? "Save as" : "Find";
    fb_draw_string_transparent(dx + 18, dy + 13, title, 0xFFE8EEF8);
    fb_fill_rect(dx + 18, dy + 34, dw - 36, 1, 0xFF273244);

    if (s->mode == WORD_OPEN) {
        s->list_y = dy + 48;
        s->row_h = 24;
        int maxrows = (dh - 76) / s->row_h;
        if (maxrows < 1) maxrows = 1;

        if (s->file_count == 0) {
            fb_draw_string_transparent(dx + 20, s->list_y + 8,
                                       "No text files in /hd0", W_MUTED);
        }

        for (int i = 0; i < s->file_count && i < maxrows; ++i) {
            int ry = s->list_y + i * s->row_h;
            if (i == s->file_sel)
                fb_fill_rect(dx + 12, ry - 2, dw - 24, s->row_h,
                             0xFF1E293B);
            char line[96];
            snprintf(line, sizeof(line), "%s", s->files[i].name);
            fb_draw_string_transparent(dx + 20, ry + 4, line,
                                       i == s->file_sel ? 0xFFFFFFFF : 0xFFCBD5E1);

            char sz[24];
            uint64_t bytes = s->files[i].size;
            if (bytes >= 1024)
                snprintf(sz, sizeof(sz), "%llu KB",
                         (unsigned long long)((bytes + 1023) / 1024));
            else
                snprintf(sz, sizeof(sz), "%llu B", (unsigned long long)bytes);
            int sw = fb_text_width(sz);
            fb_draw_string_transparent(dx + dw - 20 - sw, ry + 4, sz, W_MUTED);
        }

        fb_draw_string_transparent(dx + 18, dy + dh - 24,
                                   "Enter = Open   Up/Down = Select   Esc = Cancel",
                                   W_MUTED);
    } else {
        const char *label = s->mode == WORD_SAVEAS ? "File name" : "Find text";
        fb_draw_string_transparent(dx + 18, dy + 48, label, W_MUTED);
        int fx = dx + 18, fy = dy + 68, fw = dw - 36, fh = 30;
        fb_fill_rect(fx, fy, fw, fh, W_FIELD);
        fb_draw_rect(fx, fy, fw, fh, W_BORDER);

        const char *text = s->mode == WORD_SAVEAS ? s->input : s->find;
        int len = s->mode == WORD_SAVEAS ? s->input_len : s->find_len;
        char shown[96];
        word_copy_str(shown, sizeof(shown), text);
        fb_draw_string_transparent(fx + 8, fy + 7, shown, 0xFFE8EEF8);
        if ((pit_get_ticks() / 20) & 1) {
            int tw = fb_text_width(shown);
            if (fx + 8 + tw < fx + fw - 4)
                fb_fill_rect(fx + 8 + tw, fy + 6, 1, 17, W_ACCENT);
        }

        const char *hint = s->mode == WORD_SAVEAS
            ? "Enter = Save   Esc = Cancel"
            : "Enter = Find next   Esc = Close";
        fb_draw_string_transparent(dx + 18, dy + dh - 24, hint, W_MUTED);
    }
}

static void word_draw(struct window *win) {
    if (!win || !win->content_buffer) return;
    struct word_state *s = (struct word_state *)win->user_data;
    if (!s) return;

    fb_set_render_target(win->content_buffer, win->width, win->height,
                         win->width * 4);
    gapi_set_immediate(true);

    word_layout_toolbar(s, win);
    word_layout_page(s, win);

    /* Chrome */
    fb_fill_rect(0, 0, win->width, TOOLBAR_H, W_BAR);
    fb_fill_rect(0, TOOLBAR_H - 1, win->width, 1, 0xFF232833);
    fb_fill_rect(0, TOOLBAR_H, win->width, win->height - TOOLBAR_H, W_BG);

    if (s->btn_x[0] >= 140) {
        fb_fill_rect(12, 14, 3, 18, W_ACCENT);
        char title[72];
        const char *base = word_basename(s->path);
        snprintf(title, sizeof(title), "%s%s", base[0] ? base : "Untitled",
                 s->dirty ? " *" : "");
        int title_max = s->btn_x[0] - 30;
        int title_len = (int)strlen(title);
        while (title_len > 0 && fb_text_width(title) > title_max)
            title[--title_len] = '\0';
        fb_draw_string_transparent(22, 15, title, 0xFFEDEFF3);
    }

    for (int i = 0; i < BTN_COUNT; ++i)
        word_draw_button(s, i);

    /* Page */
    fb_fill_rect(s->page_x + 2, s->page_y + 3, s->page_w, s->page_h,
                 0x66000000);
    fb_fill_rect(s->page_x, s->page_y, s->page_w, s->page_h, W_PAGE);

    int caret_row = 0, caret_col = 0;
    int total_rows = word_total_rows(&s->doc, s->edit.cursor,
                                     &caret_row, &caret_col);
    s->total_rows = total_rows;

    /* Follow the caret only when it moved (or the viewport was resized), not
     * when the user scrolled away with the scrollbar. */
    bool caret_moved = s->follow_caret ||
                       s->edit.cursor != s->last_caret_pos ||
                       s->visible_rows != s->last_visible_rows;
    if (!s->scroll_drag && caret_moved) {
        if (caret_row < s->scroll_row) s->scroll_row = caret_row;
        if (caret_row >= s->scroll_row + s->visible_rows)
            s->scroll_row = caret_row - s->visible_rows + 1;
        s->follow_caret = false;
    }
    s->last_caret_pos = s->edit.cursor;
    s->last_visible_rows = s->visible_rows;

    int max_scroll = total_rows - s->visible_rows;
    if (max_scroll < 0) max_scroll = 0;
    if (s->scroll_row > max_scroll) s->scroll_row = max_scroll;
    if (s->scroll_row < 0) s->scroll_row = 0;
    s->edit.row_count_per_page = s->visible_rows;

    int sel_start = s->edit.select_start;
    int sel_end = s->edit.select_end;
    if (sel_start > sel_end) { int t = sel_start; sel_start = sel_end; sel_end = t; }

    int row = 0;
    int index = 0;
    int caret_x = s->text_x;
    while (row < total_rows) {
        int count = word_row_chars(&s->doc, index, g_word_wrap_px);
        int ry = s->text_y + (row - s->scroll_row) * LINE_H;

        if (row >= s->scroll_row && row < s->scroll_row + s->visible_rows) {
            if (s->doc.length == 0 && row == 0) {
                fb_draw_string_transparent(s->text_x, ry, "Start typing...",
                                           W_MUTED);
            } else {
                int cx = s->text_x;
                for (int j = 0; j < count; j++) {
                    char c = s->doc.text[index + j];
                    int cw = word_char_width(c);
                    int at = index + j;

                    if (row == caret_row && j == caret_col) caret_x = cx;
                    if (c == '\n') continue;

                    if (at >= sel_start && at < sel_end) {
                        fb_fill_rect(cx, ry - 1, cw, LINE_H - 1, W_SEL);
                    }
                    if (c != '\t') {
                        char str[2] = { c, 0 };
                        fb_draw_string_transparent(cx, ry, str, W_INK);
                    }
                    cx += cw;
                }
                if (row == caret_row && caret_col >= count) caret_x = cx;
            }
        } else if (row == caret_row) {
            int cx = s->text_x;
            for (int j = 0; j < count && j < caret_col; j++)
                cx += word_char_width(s->doc.text[index + j]);
            caret_x = cx;
        }

        if (count == 0) break;
        index += count;
        row++;
    }

    /* Scrollbar */
    fb_fill_rect(s->sb_x, s->sb_y, s->sb_w, s->sb_h, 0xFFE2E6EE);
    int thumb_y = s->sb_y, thumb_h = s->sb_h;
    if (total_rows > s->visible_rows && total_rows > 0) {
        thumb_h = s->sb_h * s->visible_rows / total_rows;
        if (thumb_h < 18) thumb_h = 18;
        if (thumb_h > s->sb_h) thumb_h = s->sb_h;
        int max_scroll2 = total_rows - s->visible_rows;
        int pos = max_scroll2 > 0
            ? (s->scroll_row * (s->sb_h - thumb_h)) / max_scroll2 : 0;
        thumb_y = s->sb_y + pos;
    }
    fb_fill_rect(s->sb_x, thumb_y, s->sb_w, thumb_h,
                 total_rows > s->visible_rows ? 0xFF94A3B8 : 0xFFCBD5E1);

    /* Caret */
    if (s->mode == WORD_EDIT && win->focused && ((pit_get_ticks() / 20) & 1)) {
        int cy = s->text_y + (caret_row - s->scroll_row) * LINE_H;
        if (cy >= s->text_y && cy < s->text_y + s->text_h)
            fb_fill_rect(caret_x, cy, 1, LINE_H - 2, W_ACCENT);
    }

    if (s->mode != WORD_EDIT)
        word_draw_dialog(s, win);

    /* Status bar */
    fb_fill_rect(0, win->height - STATUS_H, win->width, STATUS_H, W_BAR);
    fb_fill_rect(0, win->height - STATUS_H, win->width, 1, 0xFF232833);

    int pages = (total_rows + s->visible_rows - 1) / s->visible_rows;
    if (pages < 1) pages = 1;
    /* Report the page the reader is looking at, not an off-screen caret. */
    int page = s->scroll_row / s->visible_rows + 1;
    if (page > pages) page = pages;
    char status[160];
    if (win->width >= 620) {
        snprintf(status, sizeof(status),
                 "Ln %d, Col %d   %d words   %d chars   Page %d/%d",
                 caret_row + 1, caret_col + 1, word_count_words(&s->doc),
                 s->doc.length, page, pages);
    } else {
        snprintf(status, sizeof(status), "Ln %d, Col %d   %d words",
                 caret_row + 1, caret_col + 1, word_count_words(&s->doc));
    }

    const char *right;
    if (s->notice_ticks > 0) {
        right = s->notice;
    } else if (win->width >= 900) {
        right = "Ctrl+S Save   Ctrl+Shift+S Save As   Ctrl+F Find";
    } else if (win->width >= 560) {
        right = "Ctrl+S Save   Ctrl+F Find";
    } else {
        right = "Ctrl+S";
    }
    uint32_t right_color = s->notice_ticks > 0
        ? (s->notice_bad ? W_RED : W_GREEN) : W_MUTED;

    char right_text[80];
    int right_x = win->width;
    if (s->notice_ticks > 0) {
        int cap = (win->width - 40) / 8;
        if (cap > (int)sizeof(right_text) - 1) cap = (int)sizeof(right_text) - 1;
        if (cap < 4) cap = 4;
        word_copy_str(right_text, cap + 1, s->notice);
        right = right_text;
    }
    int rw = fb_text_width(right);
    right_x = win->width - rw - 16;
    if (right_x < 160 && s->notice_ticks == 0) right_x = win->width;

    if (right_x < win->width && rw > 0)
        fb_draw_string_transparent(right_x, win->height - 17,
                                   right, right_color);

    int status_cap = ((right_x > 24 ? right_x : win->width) - 24) / 8;
    if (status_cap < 1) status_cap = 1;
    char status_shown[160];
    word_copy_str(status_shown, status_cap + 1, status);
    fb_draw_string_transparent(16, win->height - 17, status_shown, W_MUTED);

    gapi_set_immediate(false);
    fb_reset_render_target();
}

/* -- input --------------------------------------------------------------- */

static int word_button_at(struct word_state *s, int x, int y) {
    if (y < s->btn_y || y >= s->btn_y + s->btn_h) return -1;
    for (int i = 0; i < BTN_COUNT; ++i) {
        if (x >= s->btn_x[i] && x < s->btn_x[i] + s->btn_w)
            return i;
    }
    return -1;
}

static void word_copy_selection(struct word_state *s) {
    int a = s->edit.select_start;
    int b = s->edit.select_end;
    if (a > b) { int t = a; a = b; b = t; }
    if (b <= a) return;

    int n = b - a;
    char *tmp = (char *)kmalloc((size_t)n + 1);
    if (!tmp) return;
    memcpy(tmp, s->doc.text + a, (size_t)n);
    tmp[n] = '\0';
    clipboard_set_text(tmp);
    kfree(tmp);
    word_notice(s, "Copied", false);
}

static void word_paste(struct word_state *s) {
    const char *clip = clipboard_get_text();
    if (!clip || !clip[0]) return;
    stb_textedit_paste(&s->doc, &s->edit, clip, (int)strlen(clip));
    word_dirty(s);
    word_notice(s, "Pasted", false);
}

static bool word_find_next(struct word_state *s, bool from_cursor) {
    if (!s || s->find_len <= 0) return false;
    int len = s->doc.length;
    int n = s->find_len;
    if (n > len) return false;

    int start = from_cursor ? s->edit.cursor : s->find_pos;
    if (start < 0 || start + n > len) start = 0;
    if (start < 0) start = 0;

    for (int pass = 0; pass < 2; ++pass) {
        for (int i = start; i + n <= len; ++i) {
            bool match = true;
            for (int j = 0; j < n; ++j) {
                if (word_lower(s->doc.text[i + j]) != word_lower(s->find[j])) {
                    match = false;
                    break;
                }
            }
            if (match) {
                s->edit.select_start = i;
                s->edit.select_end = i + n;
                s->edit.cursor = i + n;
                s->find_pos = i + n;
                return true;
            }
        }
        start = 0;
    }
    return false;
}

static void word_find_commit(struct word_state *s) {
    s->mode = WORD_EDIT;
    if (word_find_next(s, true)) {
        word_notice(s, "Match found", false);
        if (s->win) s->win->needs_redraw = true;
    } else {
        word_notice(s, "Not found", true);
    }
}

static void word_begin_find(struct word_state *s) {
    s->mode = WORD_FIND;
    s->input_len = 0;
    s->input[0] = '\0';
    if (s->find_len == 0) s->find[0] = '\0';
    if (s->win) s->win->needs_redraw = true;
}

static void word_begin_saveas(struct word_state *s) {
    s->mode = WORD_SAVEAS;
    word_copy_str(s->input, sizeof(s->input), word_basename(s->path));
    if (!s->input[0]) word_copy_str(s->input, sizeof(s->input), "untitled.txt");
    s->input_len = (int)strlen(s->input);
    if (s->win) s->win->needs_redraw = true;
}

static void word_begin_open(struct word_state *s) {
    if (s->dirty && !word_autosave(s)) return;
    word_scan_files(s);
    s->file_sel = 0;
    s->mode = WORD_OPEN;
    if (s->win) s->win->needs_redraw = true;
}

static void word_save_as_commit(struct word_state *s) {
    char path[WORD_PATH_MAX];
    word_make_path(s->input, path, sizeof(path));
    if (!word_write_file(s, path)) return;
    word_copy_str(s->path, sizeof(s->path), path);
    s->mode = WORD_EDIT;
    if (s->win) s->win->needs_redraw = true;
}

static void word_open_selected(struct word_state *s) {
    if (s->file_sel < 0 || s->file_sel >= s->file_count) return;
    char path[WORD_PATH_MAX];
    snprintf(path, sizeof(path), "/hd0/%s", s->files[s->file_sel].name);
    if (word_load_file(s, path)) s->mode = WORD_EDIT;
}

static void word_action(struct word_state *s, int action) {
    switch (action) {
    case BTN_NEW: word_new(s); break;
    case BTN_OPEN: word_begin_open(s); break;
    case BTN_SAVE: word_save(s); break;
    case BTN_SAVEAS: word_begin_saveas(s); break;
    case BTN_FIND: word_begin_find(s); break;
    case BTN_UNDO:
        stb_textedit_key(&s->doc, &s->edit, STB_TEXTEDIT_K_UNDO);
        word_dirty(s);
        break;
    case BTN_REDO:
        stb_textedit_key(&s->doc, &s->edit, STB_TEXTEDIT_K_REDO);
        word_dirty(s);
        break;
    }
    if (s->win) s->win->needs_redraw = true;
}

static void word_insert_enter(struct word_state *s) {
    int pos = s->edit.cursor;
    int line = pos;
    while (line > 0 && s->doc.text[line - 1] != '\n') line--;

    int indent = 0;
    while (line + indent < pos &&
           (s->doc.text[line + indent] == ' ' || s->doc.text[line + indent] == '\t') &&
           indent < 32) indent++;

    char buf[40];
    int n = 0;
    buf[n++] = '\n';
    for (int i = 0; i < indent; ++i) buf[n++] = ' ';
    stb_textedit_text(&s->doc, &s->edit, buf, n);
    word_dirty(s);
}

static void word_on_key(struct window *win, char key, uint8_t scancode) {
    struct word_state *s = (struct word_state *)win->user_data;
    if (!s) return;

    bool ctrl = keyboard_event_ctrl_pressed();
    bool shift = keyboard_event_shift_pressed();

    if (s->mode == WORD_OPEN) {
        if (scancode == 0x01) {
            s->mode = WORD_EDIT;
        } else if (scancode == 0x48) {
            if (s->file_sel > 0) s->file_sel--;
        } else if (scancode == 0x50) {
            if (s->file_sel + 1 < s->file_count) s->file_sel++;
        } else if (key == '\n' || key == '\r' || scancode == 0x1C) {
            word_open_selected(s);
        }
        win->needs_redraw = true;
        return;
    }

    if (s->mode == WORD_SAVEAS || s->mode == WORD_FIND) {
        char *buf = s->mode == WORD_SAVEAS ? s->input : s->find;
        int *len = s->mode == WORD_SAVEAS ? &s->input_len : &s->find_len;
        int cap = s->mode == WORD_SAVEAS ? (int)sizeof(s->input) : (int)sizeof(s->find);

        if (scancode == 0x01) {
            s->mode = WORD_EDIT;
        } else if (key == '\n' || key == '\r' || scancode == 0x1C) {
            if (s->mode == WORD_SAVEAS) word_save_as_commit(s);
            else word_find_commit(s);
        } else if (key == '\b') {
            if (*len > 0) { buf[--(*len)] = '\0'; }
        } else if (key >= 32 && key <= 126 && *len < cap - 1) {
            buf[(*len)++] = key;
            buf[*len] = '\0';
        }
        win->needs_redraw = true;
        return;
    }

    /* A keyboard action always acts on the caret, so bring it back on screen
     * even when the cursor position itself did not change (e.g. Ctrl+Home
     * after scrolling with the mouse). */
    s->follow_caret = true;

    if (ctrl) {
        if (key == 'n' || key == 'N' || key == 0x0E) {
            word_new(s);
            return;
        }
        if (key == 'o' || key == 'O' || key == 0x0F) {
            word_begin_open(s);
            return;
        }
        if ((key == 's' || key == 'S' || key == 0x13) && shift) {
            word_begin_saveas(s);
            return;
        }
        if (key == 's' || key == 'S' || key == 0x13) {
            word_save(s);
            return;
        }
        if (key == 'f' || key == 'F' || key == 0x06) {
            word_begin_find(s);
            return;
        }
        if (key == 'a' || key == 'A' || key == 0x01) {
            s->edit.select_start = 0;
            s->edit.select_end = s->doc.length;
            s->edit.cursor = s->doc.length;
            s->edit.has_preferred_x = 0;
            win->needs_redraw = true;
            return;
        }
        if (key == 'c' || key == 'C' || key == 0x03) {
            word_copy_selection(s);
            return;
        }
        if (key == 'x' || key == 'X' || key == 0x18) {
            word_copy_selection(s);
            stb_textedit_cut(&s->doc, &s->edit);
            word_dirty(s);
            return;
        }
        if (key == 'v' || key == 'V' || key == 0x16) {
            word_paste(s);
            return;
        }
        if (key == 'z' || key == 'Z' || key == 0x1A) {
            stb_textedit_key(&s->doc, &s->edit, STB_TEXTEDIT_K_UNDO);
            word_dirty(s);
            win->needs_redraw = true;
            return;
        }
        if (key == 'y' || key == 'Y' || key == 0x19) {
            stb_textedit_key(&s->doc, &s->edit, STB_TEXTEDIT_K_REDO);
            word_dirty(s);
            win->needs_redraw = true;
            return;
        }
        if (key == '\b') {
            stb_textedit_key(&s->doc, &s->edit,
                             STB_TEXTEDIT_K_WORDLEFT | STB_TEXTEDIT_K_SHIFT);
            stb_textedit_cut(&s->doc, &s->edit);
            word_dirty(s);
            win->needs_redraw = true;
            return;
        }
        if (scancode == 0x53) {
            stb_textedit_key(&s->doc, &s->edit,
                             STB_TEXTEDIT_K_WORDRIGHT | STB_TEXTEDIT_K_SHIFT);
            stb_textedit_cut(&s->doc, &s->edit);
            word_dirty(s);
            win->needs_redraw = true;
            return;
        }
        if (scancode == 0x4B) {
            stb_textedit_key(&s->doc, &s->edit,
                             STB_TEXTEDIT_K_WORDLEFT |
                             (shift ? STB_TEXTEDIT_K_SHIFT : 0));
            win->needs_redraw = true;
            return;
        }
        if (scancode == 0x4D) {
            stb_textedit_key(&s->doc, &s->edit,
                             STB_TEXTEDIT_K_WORDRIGHT |
                             (shift ? STB_TEXTEDIT_K_SHIFT : 0));
            win->needs_redraw = true;
            return;
        }
        if (scancode == 0x47) {
            stb_textedit_key(&s->doc, &s->edit,
                             STB_TEXTEDIT_K_TEXTSTART |
                             (shift ? STB_TEXTEDIT_K_SHIFT : 0));
            win->needs_redraw = true;
            return;
        }
        if (scancode == 0x4F) {
            stb_textedit_key(&s->doc, &s->edit,
                             STB_TEXTEDIT_K_TEXTEND |
                             (shift ? STB_TEXTEDIT_K_SHIFT : 0));
            win->needs_redraw = true;
            return;
        }
        return;
    }

    /* F3: find next. */
    if (scancode == 0x3D && s->find_len > 0) {
        if (word_find_next(s, false)) word_notice(s, "Match found", false);
        else word_notice(s, "Not found", true);
        win->needs_redraw = true;
        return;
    }

    if (scancode == 0x01) {
        if (s->edit.select_start != s->edit.select_end) {
            s->edit.select_start = s->edit.select_end = s->edit.cursor;
        }
        win->needs_redraw = true;
        return;
    }

    int k = 0;
    switch (scancode) {
        case 0x4B: k = STB_TEXTEDIT_K_LEFT; break;
        case 0x4D: k = STB_TEXTEDIT_K_RIGHT; break;
        case 0x48: k = STB_TEXTEDIT_K_UP; break;
        case 0x50: k = STB_TEXTEDIT_K_DOWN; break;
        case 0x49: k = STB_TEXTEDIT_K_PGUP; break;
        case 0x51: k = STB_TEXTEDIT_K_PGDOWN; break;
        case 0x47: k = STB_TEXTEDIT_K_LINESTART; break;
        case 0x4F: k = STB_TEXTEDIT_K_LINEEND; break;
        case 0x53: k = STB_TEXTEDIT_K_DELETE; break;
        default: break;
    }
    if (k) {
        if (shift) k |= STB_TEXTEDIT_K_SHIFT;
        stb_textedit_key(&s->doc, &s->edit, k);
        win->needs_redraw = true;
        return;
    }

    if (key == '\b') {
        stb_textedit_key(&s->doc, &s->edit, STB_TEXTEDIT_K_BACKSPACE);
        word_dirty(s);
    } else if (key == '\n' || key == '\r') {
        word_insert_enter(s);
    } else if (key == '\t') {
        char spaces[4] = { ' ', ' ', ' ', ' ' };
        stb_textedit_text(&s->doc, &s->edit, spaces, 4);
        word_dirty(s);
    } else if (key >= 32 && key <= 126) {
        stb_textedit_text(&s->doc, &s->edit, &key, 1);
        word_dirty(s);
    } else {
        return;
    }
    win->needs_redraw = true;
}

static void word_scroll_from_mouse(struct word_state *s, int my) {
    if (s->total_rows <= s->visible_rows) return;
    int track = s->sb_h;
    int thumb = track * s->visible_rows / s->total_rows;
    if (thumb < 18) thumb = 18;
    int span = track - thumb;
    if (span <= 0) return;
    int y = my - s->sb_y - thumb / 2;
    if (y < 0) y = 0;
    if (y > span) y = span;
    int max_scroll = s->total_rows - s->visible_rows;
    s->scroll_row = (y * max_scroll) / span;
    s->follow_caret = false;
    if (s->win) s->win->needs_redraw = true;
}

static void word_on_mouse(struct window *win, int mx, int my,
                          bool left, bool right) {
    (void)right;
    struct word_state *s = (struct word_state *)win->user_data;
    if (!s) return;

    uint32_t now = (uint32_t)pit_get_ticks();
    if (left && !s->prev_left) {
        /* Two input devices may deliver the same press twice; ignore a
         * duplicate edge that is too close to be a real double click. */
        if (s->last_press_ticks != 0 && now - s->last_press_ticks < 3) {
            s->prev_left = left;
            return;
        }
        s->last_press_ticks = now;
    }

    if (s->mode == WORD_OPEN) {
        if (left && !s->prev_left) {
            int row = (my - s->list_y) / (s->row_h > 0 ? s->row_h : 1);
            if (my >= s->list_y && row >= 0 && row < s->file_count) {
                s->file_sel = row;
                word_open_selected(s);
            } else if (mx < s->dlg_x || mx >= s->dlg_x + s->dlg_w ||
                       my < s->dlg_y || my >= s->dlg_y + s->dlg_h) {
                s->mode = WORD_EDIT;
            }
            win->needs_redraw = true;
        }
        s->prev_left = left;
        return;
    }

    if (s->mode == WORD_SAVEAS || s->mode == WORD_FIND) {
        if (left && !s->prev_left &&
            (mx < s->dlg_x || mx >= s->dlg_x + s->dlg_w ||
             my < s->dlg_y || my >= s->dlg_y + s->dlg_h)) {
            s->mode = WORD_EDIT;
            win->needs_redraw = true;
        }
        s->prev_left = left;
        return;
    }

    if (left && !s->prev_left) {
        int b = word_button_at(s, mx, my);
        if (b >= 0) {
            word_action(s, b);
            s->prev_left = left;
            return;
        }
    }

    if (left && (s->scroll_drag ||
        (mx >= s->sb_x - 5 && mx <= s->sb_x + s->sb_w + 5 &&
         my >= s->sb_y && my <= s->sb_y + s->sb_h))) {
        s->scroll_drag = true;
        word_scroll_from_mouse(s, my);
        s->prev_left = left;
        return;
    }
    if (!left) s->scroll_drag = false;

    /* Only the page area moves the caret; status bar and side gutters do not. */
    if (mx < s->page_x || mx >= s->page_x + s->page_w ||
        my < s->page_y || my >= s->page_y + s->page_h) {
        if (!left) s->selecting = false;
        s->prev_left = left;
        return;
    }

    int tx = mx - s->text_x;
    int ty = my - s->text_y + s->scroll_row * LINE_H;
    if (tx < 0) tx = 0;
    if (ty < 0) ty = 0;

    if (left && !s->prev_left) {
        int dx = mx - s->last_click_x;
        int dy = my - s->last_click_y;
        if (dx < 0) dx = -dx;
        if (dy < 0) dy = -dy;
        bool double_click = now - s->last_click_ticks <= 45 && dx <= 5 && dy <= 5;

        stb_textedit_click(&s->doc, &s->edit, (float)tx, (float)ty);
        if (double_click) {
            int at = s->edit.cursor;
            if (at > 0 && !word_is_word_char(s->doc.text[at]) &&
                word_is_word_char(s->doc.text[at - 1])) {
                at--;
            }
            if (word_is_word_char(s->doc.text[at])) {
                int a = at, b = at;
                while (a > 0 && word_is_word_char(s->doc.text[a - 1])) a--;
                while (b < s->doc.length &&
                       word_is_word_char(s->doc.text[b])) b++;
                s->edit.select_start = a;
                s->edit.select_end = b;
                s->edit.cursor = b;
                s->edit.has_preferred_x = 0;
            }
        }
        s->last_click_ticks = now;
        s->last_click_x = mx;
        s->last_click_y = my;
        s->selecting = true;
        s->follow_caret = true;
        win->needs_redraw = true;
    } else if (left && s->selecting) {
        stb_textedit_drag(&s->doc, &s->edit, (float)tx, (float)ty);
        s->follow_caret = true;
        win->needs_redraw = true;
    }
    if (!left) s->selecting = false;

    s->prev_left = left;
}

static void word_on_tick(struct window *win) {
    struct word_state *s = (struct word_state *)win->user_data;
    if (!s) return;

    if (s->notice_ticks > 0) {
        s->notice_ticks--;
        if (s->notice_ticks == 0) win->needs_redraw = true;
    }

    /* Repaint only when the caret blink phase actually flips. */
    int phase = (int)((pit_get_ticks() / 20) & 1);
    if (win->focused) {
        if (phase != s->blink_phase) {
            s->blink_phase = phase;
            win->needs_redraw = true;
        }
    } else {
        s->blink_phase = -1;
    }
}

static void word_on_close(struct window *win) {
    if (!win) return;
    struct word_state *s = (struct word_state *)win->user_data;
    if (s) {
        if (s->dirty) word_autosave(s);
        kfree(s);
        win->user_data = NULL;
    }
}

struct window *word_open(void) {
    struct window *win = wm_create_window("Zarqaa Word", 100, 70, 760, 560);
    if (!win) return NULL;

    struct word_state *s =
        (struct word_state *)kcalloc(1, sizeof(struct word_state));
    if (!s) {
        wm_destroy_window(win);
        return NULL;
    }

    s->win = win;
    word_copy_str(s->path, sizeof(s->path), "/hd0/word.txt");
    s->visible_rows = 20;
    s->last_caret_pos = -1;
    s->last_visible_rows = -1;
    word_set_edit(s, 0);

    struct vfs_node *existing = vfs_open(s->path);
    if (existing) word_load_file(s, s->path);
    else s->dirty = false;

    win->user_data = s;
    win->on_draw = word_draw;
    win->on_key = word_on_key;
    win->on_mouse = word_on_mouse;
    win->on_tick = word_on_tick;
    win->on_close = word_on_close;
    win->text_input = true;
    win->needs_redraw = true;

    kprintf("[Word] opened (%d bytes, path=%s)\n", s->doc.length, s->path);
    return win;
}
