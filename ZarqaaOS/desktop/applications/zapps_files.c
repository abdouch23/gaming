#include "zapps.h"
#include "filesystem/vfs.h"
#include "desktop/desktop.h"

#define FILE_ROWS 64
typedef struct { char name[64]; char path[256]; int type; uint64_t size; } file_item;
typedef struct {
    char cwd[256]; char status[160]; file_item items[FILE_ROWS];
    int count; int selected; int scroll; bool armed; char armed_path[256];
} files_state;

static void files_close(zr_window_t *win);
static char g_files_path[256];

static void files_open(const char *path, int type) {
    if (type == VFS_DIRECTORY) return;
    const char *dot = strrchr(path, '.');
    if (dot && (!strcmp(dot, ".txt") || !strcmp(dot, ".md") || !strcmp(dot, ".c") || !strcmp(dot, ".h"))) {
        text_editor_load_path(path);
        desktop_launch_app(APP_TEXT_EDITOR);
        return;
    }
    image_viewer_load_path(path);
    desktop_launch_app(APP_IMAGE_VIEWER);
}

static void files_refresh(files_state *f) {
    vfs_node_t *dir = vfs_resolve_path(f->cwd);
    f->count = 0;
    if (dir && dir->type == VFS_DIRECTORY) {
        struct vfs_dirent entries[FILE_ROWS];
        int count = vfs_readdir(dir, entries, FILE_ROWS);
        for (int i = 0; i < count; i++) {
            file_item *item = &f->items[f->count++];
            za_copy_text(item->name, sizeof(item->name), entries[i].name);
            if (!strcmp(f->cwd, "/")) snprintf(item->path, sizeof(item->path), "/%s", item->name);
            else snprintf(item->path, sizeof(item->path), "%s/%s", f->cwd, item->name);
            item->type = entries[i].type; item->size = entries[i].size;
        }
    }
    if (f->selected >= f->count) f->selected = f->count - 1;
}

static void files_up(files_state *f) {
    if (!strcmp(f->cwd, "/")) return;
    char *slash = strrchr(f->cwd, '/');
    if (slash == f->cwd) f->cwd[1] = 0;
    else if (slash) *slash = 0;
    f->selected = -1; f->scroll = 0; files_refresh(f);
}

static void files_mouse(zr_window_t *win, int mx, int my, bool left, bool right) {
    (void)right; if (!left) return;
    files_state *f = wm_get_app_data(win);
    if (za_hit(mx, my, 24, 88, 90, 38)) { files_up(f); f->armed = false; }
    else if (za_hit(mx, my, 122, 88, 116, 38)) {
        vfs_node_t *dir = vfs_resolve_path(f->cwd);
        char name[32];
        for (int n = 1; n < 100; n++) {
            snprintf(name, sizeof(name), "Folder %d", n);
            bool exists = false;
            for (int i = 0; i < f->count; i++) if (!strcmp(f->items[i].name, name)) exists = true;
            if (!exists) break;
        }
        if (dir && vfs_create_dir(dir, name)) { files_refresh(f); za_copy_text(f->status, sizeof(f->status), "Folder created"); }
    } else if (za_hit(mx, my, 246, 88, 100, 38)) files_refresh(f);
    else if (mx >= 24 && my >= 164 && mx < win->width - 24) {
        int index = (my - 164) / 56 + f->scroll;
        if (index >= 0 && index < f->count) {
            file_item *item = &f->items[index];
            if (f->armed && !strcmp(f->armed_path, item->path)) {
                if (item->type == VFS_DIRECTORY) {
                    za_copy_text(f->cwd, sizeof(f->cwd), item->path);
                    f->selected = -1; f->scroll = 0; files_refresh(f);
                } else files_open(item->path, item->type);
                f->armed = false;
            } else {
                f->selected = index; f->armed = true;
                za_copy_text(f->armed_path, sizeof(f->armed_path), item->path);
            }
        }
    }
    wm_invalidate_rect(win, 0, 0, 0, 0);
}

static void files_key(zr_window_t *win, char key, uint8_t scancode) {
    (void)scancode; files_state *f = wm_get_app_data(win);
    if (key == '\r' && f->selected >= 0 && f->selected < f->count) {
        file_item *item = &f->items[f->selected];
        if (item->type == VFS_DIRECTORY) { za_copy_text(f->cwd, sizeof(f->cwd), item->path); files_refresh(f); }
        else files_open(item->path, item->type);
    } else if (key == 27) files_up(f);
    wm_invalidate_rect(win, 0, 0, 0, 0);
}

static void files_draw(zr_window_t *win) {
    files_state *f = wm_get_app_data(win);
    za_ui ui; za_begin(&ui, win);
    za_header(&ui, "Files", "A quiet, direct view of your Zarqaa filesystem");
    za_button(&ui, 24, 88, 90, 38, "Up", false);
    za_button(&ui, 122, 88, 116, 38, "New folder", false);
    za_button(&ui, 246, 88, 100, 38, "Refresh", false);
    za_text(&ui, 366, 100, f->cwd, ZA_MUTED, 13);
    za_rect(&ui, 24, 146, win->width - 48, 1, ZA_LINE);
    if (!f->count) { za_empty(&ui, "This folder is empty", "Create a folder or open another location."); return; }
    int rows = (win->height - 202) / 56;
    for (int row = 0; row < rows && row + f->scroll < f->count; row++) {
        int index = row + f->scroll, y = 164 + row * 56;
        file_item *item = &f->items[index];
        if (index == f->selected) za_rect(&ui, 20, y - 5, win->width - 40, 50, ZA_RAISED);
        za_rect(&ui, 32, y + 3, 30, 30, item->type == VFS_DIRECTORY ? ZA_ACCENT : ZA_LINE);
        za_text(&ui, 39, y + 10, item->type == VFS_DIRECTORY ? ">" : "#", ZA_TEXT, 15);
        za_text(&ui, 78, y + 7, item->name, ZA_TEXT, 15);
        char detail[96];
        if (item->type == VFS_DIRECTORY) za_copy_text(detail, sizeof(detail), "Folder");
        else snprintf(detail, sizeof(detail), "%llu KB", (unsigned long long)(item->size / 1024));
        za_text(&ui, 78, y + 28, detail, ZA_MUTED, 11);
    }
    za_text(&ui, 24, win->height - 25, f->status[0] ? f->status : "Click to select  •  double-click to open  •  Esc for parent", ZA_MUTED, 11);
}

void launch_file_manager(void) {
    files_state *f = zapps_alloc(sizeof(*f)); if (!f) return;
    za_copy_text(f->cwd, sizeof(f->cwd), g_files_path[0] ? g_files_path : "/");
    g_files_path[0] = 0; f->selected = -1;
    files_refresh(f);
    zr_window_t *win = za_window("Files", 95, 80, 800, 570, f);
    if (!win) { kfree(f); return; }
    win->on_draw = files_draw; win->on_mouse = files_mouse; win->on_key = files_key;
    win->on_close = files_close;
}

static void files_close(zr_window_t *win) { kfree(wm_get_app_data(win)); }

struct window *file_manager_open_path(const char *path) {
    za_copy_text(g_files_path, sizeof(g_files_path), path);
    launch_file_manager();
    return wm_get_focused();
}
