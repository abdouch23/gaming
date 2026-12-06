#include "zapps.h"
#include "kernel/scheduler.h"
#include "kernel/pmm.h"

typedef struct { int selected; } system_state;
static void system_close(zr_window_t *win);

static void system_draw(zr_window_t *win) {
    za_ui ui; za_begin(&ui, win);
    za_header(&ui, "System", "Live tasks, scheduling and memory at a glance");
    struct task_stat tasks[32];
    int count = 0;
    for (int slot = 0; slot < 64 && count < 32; slot++)
        if (scheduler_get_task_stat(slot, &tasks[count])) count++;
    uint64_t uptime = kernel_uptime_ms() / 1000;
    char value[160];
    za_rect(&ui, 20, 92, (win->width - 56) / 3, 88, ZA_PANEL);
    za_rect(&ui, 28 + (win->width - 56) / 3, 92, (win->width - 56) / 3, 88, ZA_PANEL);
    za_rect(&ui, 36 + 2 * (win->width - 56) / 3, 92, (win->width - 56) / 3, 88, ZA_PANEL);
    snprintf(value, sizeof(value), "%u", scheduler_online_cpus());
    za_text(&ui, 36, 106, value, ZA_GREEN, 27); za_text(&ui, 36, 148, "online CPUs", ZA_MUTED, 12);
    snprintf(value, sizeof(value), "%llu MiB", (unsigned long long)(pmm_get_free() / 1024));
    za_text(&ui, 44 + (win->width - 56) / 3, 106, value, ZA_ACCENT, 24); za_text(&ui, 44 + (win->width - 56) / 3, 148, "free memory", ZA_MUTED, 12);
    snprintf(value, sizeof(value), "%llu:%02llu:%02llu", (unsigned long long)(uptime / 3600), (unsigned long long)((uptime / 60) % 60), (unsigned long long)(uptime % 60));
    za_text(&ui, 52 + 2 * (win->width - 56) / 3, 106, value, ZA_TEXT, 24); za_text(&ui, 52 + 2 * (win->width - 56) / 3, 148, "uptime", ZA_MUTED, 12);
    za_text(&ui, 24, 205, "TASK", ZA_MUTED, 11); za_text(&ui, 310, 205, "STATE", ZA_MUTED, 11); za_text(&ui, 450, 205, "CPU", ZA_MUTED, 11);
    int rows = (win->height - 254) / 38;
    for (int i = 0; i < count && i < rows; i++) {
        int y = 232 + i * 38;
        if (i % 2 == 0) za_rect(&ui, 18, y - 6, win->width - 36, 34, ZA_PANEL);
        za_text(&ui, 28, y, tasks[i].name, ZA_TEXT, 13);
        za_text(&ui, 310, y, tasks[i].state == 1 ? "Ready" : tasks[i].state == 2 ? "Running" : "Waiting", tasks[i].state == 2 ? ZA_GREEN : ZA_MUTED, 12);
        snprintf(value, sizeof(value), "%d", tasks[i].cpu);
        za_text(&ui, 450, y, value, ZA_MUTED, 12);
    }
}

static void system_tick(zr_window_t *win) { wm_invalidate_rect(win, 0, 0, 0, 0); }

void launch_task_manager(void) {
    system_state *s = zapps_alloc(sizeof(*s)); if (!s) return;
    zr_window_t *win = za_window("System", 190, 90, 650, 570, s);
    if (!win) { kfree(s); return; }
    win->on_draw = system_draw; win->on_tick = system_tick;
    win->on_close = system_close;
}

static void system_close(zr_window_t *win) { kfree(wm_get_app_data(win)); }
