#include "zapps.h"
#include "filesystem/vfs.h"

#define TEXT_CAPACITY (64 * 1024)
typedef struct { char path[256]; char *text; size_t len; size_t cursor; int scroll; char status[100]; } editor_state;
static char g_open_path[256];

static void editor_load(editor_state *e, const char *path) {
    za_copy_text(e->path, sizeof(e->path), path);
    vfs_node_t *node = vfs_open(path);
    if (!node) { e->len = 0; e->text[0] = 0; return; }
    size_t amount = node->size < TEXT_CAPACITY - 1 ? node->size : TEXT_CAPACITY - 1;
    int got = vfs_read(node, e->text, amount, 0);
    e->len = got > 0 ? (size_t)got : 0; e->text[e->len] = 0; e->cursor = e->len;
}

static void editor_save(editor_state *e) {
    char *slash = strrchr(e->path, '/');
    char parent[256]; za_copy_text(parent, sizeof(parent), e->path);
    if (slash == e->path) parent[1] = 0;
    else if (slash) parent[slash - e->path] = 0;
    vfs_node_t *dir = vfs_resolve_path(parent);
    if (!dir) { za_copy_text(e->status, sizeof(e->status), "Folder does not exist"); return; }
    vfs_node_t *file = vfs_open(e->path);
    if (!file) file = vfs_create_file(dir, slash ? slash + 1 : e->path, e->len);
    if (!file || vfs_write(file, e->text, e->len) < 0) za_copy_text(e->status, sizeof(e->status), "Save failed");
    else snprintf(e->status, sizeof(e->status), "Saved %u bytes", (unsigned)e->len);
}

static void editor_key(zr_window_t *win, char key, uint8_t scancode) {
    (void)scancode; editor_state *e = wm_get_app_data(win);
    if (key == 19) { editor_save(e); }
    else if (key == '\b') {
        if (e->cursor > 0) { memmove(e->text + e->cursor - 1, e->text + e->cursor, e->len - e->cursor + 1); e->cursor--; e->len--; }
    } else if (key == 127) {
        if (e->cursor < e->len) { memmove(e->text + e->cursor, e->text + e->cursor + 1, e->len - e->cursor); e->len--; }
    } else if (key == 27) { e->cursor = e->len; }
    else if ((key >= 32 || key == '\r' || key == '\n' || key == '\t') && e->len < TEXT_CAPACITY - 1) {
        if (key == '\r') key = '\n';
        memmove(e->text + e->cursor + 1, e->text + e->cursor, e->len - e->cursor + 1);
        e->text[e->cursor++] = key; e->len++;
    }
    wm_invalidate_rect(win, 0, 0, 0, 0);
}

static void editor_mouse(zr_window_t *win, int mx, int my, bool left, bool right) {
    (void)mx; (void)my; (void)right;
    editor_state *e = wm_get_app_data(win);
    if (left) { e->cursor = e->len; if (my >= 92 && my < 132) editor_save(e); }
    wm_invalidate_rect(win, 0, 0, 0, 0);
}

static void editor_draw(zr_window_t *win) {
    editor_state *e = wm_get_app_data(win);
    za_ui ui; za_begin(&ui, win);
    za_header(&ui, "Text", "Plain text, fast editing, local files");
    za_button(&ui, 20, 88, 94, 36, "Save", true);
    za_text(&ui, 128, 99, e->path, ZA_MUTED, 12);
    za_rect(&ui, 20, 142, win->width - 40, win->height - 184, 0xFF0D131BU);
    ui.ctx.clip = (rect_t){32, 154, win->width - 64, win->height - 208};
    char line[160]; int row = 0, col = 0; size_t start = 0;
    for (size_t i = 0; i <= e->len; i++) {
        if (e->text[i] == '\n' || e->text[i] == 0 || col >= 145) {
            int n = (int)(i - start); if (n > 159) n = 159;
            memcpy(line, e->text + start, n); line[n] = 0;
            if (row >= e->scroll && row < e->scroll + (win->height - 218) / 20)
                za_text(&ui, 34, 158 + (row - e->scroll) * 20, line, ZA_TEXT, 14);
            row++; col = 0; start = i + 1;
        } else col++;
    }
    ui.ctx.clip = (rect_t){0, 0, win->width, win->height};
    char info[140]; snprintf(info, sizeof(info), "%s  •  %u characters", e->status, (unsigned)e->len);
    za_text(&ui, 24, win->height - 25, info, ZA_MUTED, 11);
}

static void editor_close(zr_window_t *win) { editor_state *e = wm_get_app_data(win); if (e) { kfree(e->text); kfree(e); } }

void launch_text_editor(void) {
    editor_state *e = zapps_alloc(sizeof(*e)); if (!e) return;
    e->text = zapps_alloc(TEXT_CAPACITY); if (!e->text) { kfree(e); return; }
    editor_load(e, g_open_path[0] ? g_open_path : "/documents/untitled.txt"); g_open_path[0] = 0;
    if (!e->len) za_copy_text(e->text, TEXT_CAPACITY, "Welcome to Text.\n\nWrite something and choose Save.\n");
    e->len = strlen(e->text); e->cursor = e->len;
    zr_window_t *win = za_window("Text", 145, 75, 820, 590, e);
    if (!win) { kfree(e->text); kfree(e); return; }
    win->on_draw = editor_draw; win->on_key = editor_key; win->on_mouse = editor_mouse; win->on_close = editor_close;
}

void launch_word(void) { launch_text_editor(); }
void launch_notepad(void) { launch_text_editor(); }

void text_editor_load_path(const char *path) { za_copy_text(g_open_path, sizeof(g_open_path), path); }
