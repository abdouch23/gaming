#ifndef ZARQAA_ZAPPS_H
#define ZARQAA_ZAPPS_H

#include "desktop/window_manager.h"
#include "graphics/graphics_api.h"
#include "drivers/font.h"
#include "kernel/heap.h"
#include "compat/stdio.h"
#include "zarqaa/string.h"

typedef struct window zr_window_t;

#define ZA_BG       0xFF10151DU
#define ZA_PANEL    0xFF19212CU
#define ZA_RAISED   0xFF243043U
#define ZA_LINE     0xFF34445BU
#define ZA_TEXT     0xFFF1F5FBU
#define ZA_MUTED    0xFF93A4BCU
#define ZA_ACCENT   0xFF6C9CFFU
#define ZA_GREEN    0xFF54D6B0U
#define ZA_DANGER   0xFFFF7185U

typedef struct vfs_node vfs_node_t;
static inline void *zapps_alloc(size_t size) { return kcalloc(1, size); }
#define wm_get_app_data(win) ((win)->user_data)

typedef struct {
    zr_window_t *win;
    render_context_t ctx;
    int width;
    int height;
} za_ui;

void za_begin(za_ui *ui, zr_window_t *win);
void za_rect(za_ui *ui, int x, int y, int w, int h, uint32_t color);
void za_text(za_ui *ui, int x, int y, const char *text, uint32_t color, int size);
void za_button(za_ui *ui, int x, int y, int w, int h, const char *text, bool active);
void za_header(za_ui *ui, const char *title, const char *subtitle);
void za_empty(za_ui *ui, const char *title, const char *detail);
bool za_hit(int mx, int my, int x, int y, int w, int h);
void za_copy_text(char *dst, size_t size, const char *src);
zr_window_t *za_window(const char *title, int x, int y, int w, int h, void *state);

void launch_terminal(void);
void launch_file_manager(void);
void launch_text_editor(void);
void launch_calculator(void);
void launch_paint(void);
void launch_image_viewer(void);
void launch_task_manager(void);
void launch_word(void);
void launch_notepad(void);
void image_viewer_load_path(const char *path);
void text_editor_load_path(const char *path);

#endif
