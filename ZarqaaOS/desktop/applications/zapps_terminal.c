#include "zapps.h"
#include "filesystem/vfs.h"
#include <vterm.h>

#define TERM_COLS 100
#define TERM_ROWS 28
#define CELL_W 9
#define CELL_H 18

typedef struct {
    zr_window_t *win;
    VTerm *vt;
    VTermScreen *screen;
    char cwd[256];
    char line[256];
    int len;
    int cell_w;
    int cell_h;
} terminal_state;

static int term_damage(VTermRect rect, void *user) {
    terminal_state *t = user;
    wm_invalidate_rect(t->win, rect.start_col * t->cell_w,
                       72 + rect.start_row * t->cell_h,
                       (rect.end_col - rect.start_col) * t->cell_w,
                       (rect.end_row - rect.start_row) * t->cell_h);
    return 1;
}

static void term_write(terminal_state *t, const char *text) {
    kprintf("[Terminal] input begin %p %u\n", text, (unsigned)strlen(text));
    vterm_input_write(t->vt, text, strlen(text));
    kprintf("[Terminal] input flush\n");
    vterm_screen_flush_damage(t->screen);
    kprintf("[Terminal] input end\n");
}

static void term_prompt(terminal_state *t) {
    term_write(t, "\r\nzarqaa:");
    term_write(t, t->cwd);
    term_write(t, "$ ");
}

static void term_resolve(terminal_state *t, char *out, const char *arg) {
    if (!arg || !*arg) { za_copy_text(out, 256, t->cwd); return; }
    if (arg[0] == '/') { za_copy_text(out, 256, arg); return; }
    if (!strcmp(t->cwd, "/")) snprintf(out, 256, "/%s", arg);
    else snprintf(out, 256, "%s/%s", t->cwd, arg);
}

static void term_execute(terminal_state *t) {
    char *line = t->line;
    while (*line == ' ') line++;
    char *arg = line;
    while (*arg && *arg != ' ') arg++;
    if (*arg) *arg++ = 0;
    while (*arg == ' ') arg++;
    char path[256];
    term_resolve(t, path, arg);

    if (!*line || !strcmp(line, "clear")) {
        if (!strcmp(line, "clear")) vterm_screen_reset(t->screen, 1);
    } else if (!strcmp(line, "help")) {
        term_write(t, "\r\nCommands: ls cd pwd cat echo touch mkdir clear help about\r\n"
                      "Paths use /, for example: cat /documents/notes.txt");
    } else if (!strcmp(line, "about")) {
        term_write(t, "\r\nZarqaa Terminal 2.0 | VT engine: libvterm (MIT)");
    } else if (!strcmp(line, "pwd")) {
        term_write(t, "\r\n"); term_write(t, t->cwd);
    } else if (!strcmp(line, "cd")) {
        vfs_node_t *dir = vfs_resolve_path(path);
        if (dir && dir->type == VFS_DIRECTORY) za_copy_text(t->cwd, sizeof(t->cwd), path);
        else term_write(t, "\r\ncd: directory not found");
    } else if (!strcmp(line, "ls")) {
        vfs_node_t *node = vfs_resolve_path(path);
        if (!node || node->type != VFS_DIRECTORY) term_write(t, "\r\nls: directory not found");
        else {
            struct vfs_dirent entries[64];
            int count = vfs_readdir(node, entries, 64);
            for (int i = 0; i < count; i++) {
                term_write(t, "\r\n"); term_write(t, entries[i].name);
                if (entries[i].type == VFS_DIRECTORY) term_write(t, "/");
            }
        }
    } else if (!strcmp(line, "cat")) {
        vfs_node_t *file = vfs_open(path);
        if (!file || file->type != VFS_FILE) {
            term_write(t, "\r\ncat: cannot read file");
        } else {
            char data[256]; int size;
            term_write(t, "\r\n");
            size_t offset = 0;
            while ((size = vfs_read(file, data, sizeof(data), offset)) > 0) {
                for (int i = 0; i < size; i++) {
                    char ch = data[i];
                    if (ch == '\n') vterm_input_write(t->vt, "\r\n", 2);
                    else if ((unsigned char)ch >= 32 || ch == '\t') vterm_input_write(t->vt, &ch, 1);
                }
                offset += (size_t)size;
            }
        }
    } else if (!strcmp(line, "echo")) {
        term_write(t, "\r\n"); term_write(t, arg);
    } else if (!strcmp(line, "touch")) {
        vfs_node_t *dir = vfs_resolve_path(t->cwd);
        if (!dir || !vfs_create_file(dir, arg, 0)) term_write(t, "\r\ntouch: cannot create file");
    } else if (!strcmp(line, "mkdir")) {
        vfs_node_t *dir = vfs_resolve_path(t->cwd);
        if (!dir || !vfs_create_dir(dir, arg)) term_write(t, "\r\nmkdir: cannot create directory");
    } else {
        term_write(t, "\r\nUnknown command. Type 'help'.");
    }
    t->len = 0; t->line[0] = 0;
    term_prompt(t);
}

static void term_key(zr_window_t *win, char key, uint8_t scancode) {
    (void)scancode;
    terminal_state *t = wm_get_app_data(win);
    if (!t || !key) return;
    kprintf("[Terminal] key=%d win=%p state=%p vt=%p screen=%p\n", key, win, t, t->vt, t->screen);
    if (key == '\r' || key == '\n') {
        term_write(t, "\r\n"); term_execute(t);
    } else if (key == '\b') {
        if (t->len > 0) {
            t->line[--t->len] = 0;
            vterm_input_write(t->vt, "\b \b", 3);
        }
    } else if ((unsigned char)key >= 32 && (unsigned char)key < 127 && t->len < 255) {
        t->line[t->len++] = key; t->line[t->len] = 0;
        term_write(t, &key);
    }
    kprintf("[Terminal] key flush\n");
    vterm_screen_flush_damage(t->screen);
    kprintf("[Terminal] key end\n");
}

static void term_draw(zr_window_t *win) {
    terminal_state *t = wm_get_app_data(win);
    if (!t) return;
    za_ui ui; za_begin(&ui, win);
    za_header(&ui, "Terminal", "Local shell  •  libvterm  •  type help for commands");
    za_rect(&ui, 16, 88, win->width - 32, win->height - 104, 0xFF0B1119U);
    VTermPos pos;
    for (int row = 0; row < t->cell_h; row++) {
        char line[TERM_COLS + 1];
        for (int col = 0; col < t->cell_w; col++) {
            VTermScreenCell cell;
            pos.row = row; pos.col = col;
            vterm_screen_get_cell(t->screen, pos, &cell);
            uint32_t c = cell.chars[0];
            line[col] = c >= 32 && c < 127 ? (char)c : ' ';
        }
        line[t->cell_w] = 0;
        za_text(&ui, 26, 98 + row * CELL_H, line, 0xFFB9D4CDU, 14);
    }
    vterm_state_get_cursorpos(vterm_obtain_state(t->vt), &pos);
    za_rect(&ui, 26 + pos.col * CELL_W, 98 + pos.row * CELL_H + 13, CELL_W, 2, ZA_GREEN);
}

static void term_close(zr_window_t *win) {
    terminal_state *t = wm_get_app_data(win);
    if (t) { vterm_free(t->vt); kfree(t); }
}

void launch_terminal(void) {
    terminal_state *t = zapps_alloc(sizeof(*t));
    if (!t) return;
    za_copy_text(t->cwd, sizeof(t->cwd), "/");
    t->vt = vterm_new(TERM_ROWS, TERM_COLS);
    if (!t->vt) { kfree(t); return; }
    t->screen = vterm_obtain_screen(t->vt);
    VTermScreenCallbacks callbacks = {0};
    callbacks.damage = term_damage;
    vterm_screen_set_callbacks(t->screen, &callbacks, t);
    vterm_screen_reset(t->screen, 1);
    zr_window_t *win = za_window("Terminal", 100, 65, 936, 650, t);
    if (!win) { vterm_free(t->vt); kfree(t); return; }
    t->win = win; t->cell_w = TERM_COLS;
    t->cell_h = (win->height - 120) / CELL_H;
    if (t->cell_h > TERM_ROWS) t->cell_h = TERM_ROWS;
    if (t->cell_h < 4) t->cell_h = 4;
    vterm_set_size(t->vt, t->cell_h, t->cell_w);
    win->on_draw = term_draw; win->on_key = term_key; win->on_close = term_close;
    term_write(t, "Zarqaa Terminal 2.0\r\nReady. Type 'help' to begin.");
    term_prompt(t);
}
