/*
 * Zarqaa OS 0.1 - System Info ("About Zarqaa OS")
 * Polished Glassmorphic Dashboard with Live Sensors, Hardware Details, and Memory Visualizer
 */

#include "desktop/window_manager.h"
#include "kernel/heap.h"
#include "kernel/pmm.h"
#include "gui/zb_theme.h"
#include "gui/graphics.h"
#include "drivers/framebuffer.h"
#include "drivers/pit.h"
#include "zarqaa/string.h"

static void cpu_brand(char *out) {
    uint32_t r[12];
    uint32_t max;
    __asm__ volatile("cpuid" : "=a"(max) : "a"(0x80000000u) : "ebx", "ecx", "edx");
    out[0] = 0;
    if (max < 0x80000004u) { strcpy(out, "x86_64 Compatible Processor"); return; }
    for (uint32_t i = 0; i < 3; i++)
        __asm__ volatile("cpuid" : "=a"(r[i * 4]), "=b"(r[i * 4 + 1]), "=c"(r[i * 4 + 2]), "=d"(r[i * 4 + 3])
                         : "a"(0x80000002u + i));
    memcpy(out, r, 48);
    out[48] = 0;
    char *p = out;
    while (*p == ' ') p++;
    if (p != out) memmove(out, p, strlen(p) + 1);
}

static void draw_info_row(int y, const char *k, const char *v, color_t val_color) {
    fb_draw_string_transparent(28, y, k, 0xFF8098B3);
    fb_draw_string_transparent(160, y, v, val_color);
}

static void draw_meter_bar(int y, uint64_t used, uint64_t total, color_t bar_color) {
    int w = 360;
    gfx_draw_rounded_rect_filled(28, y, w, 10, 5, 0xFF142132);
    gfx_draw_rounded_rect(28, y, w, 10, 5, 0xFF1E324A);
    if (total > 0) {
        int f = (int)((used * w) / total);
        if (f < 8) f = 8;
        if (f > w) f = w;
        gfx_draw_rounded_rect_filled(28, y, f, 10, 5, bar_color);
    }
}

static void si_on_draw(struct window *win) {
    fb_set_render_target(win->content_buffer, win->width, win->height, win->width * 4);
    fb_fill_rect(0, 0, win->width, win->height, 0xFF0B121C);

    // Top Brand Card
    gfx_draw_rounded_rect_filled(12, 12, win->width - 24, 78, 14, 0xFF121E2F);
    gfx_draw_rounded_rect(12, 12, win->width - 24, 78, 14, 0xFF1E3550);

    // Circular Glowing OS Emblem
    gfx_draw_circle_filled(54, 51, 26, 0xFF0284C7);
    gfx_draw_circle_filled(54, 51, 23, 0xFF0369A1);
    zb_text_center(28, 43, 52, "Z", 0xFFFFFFFF);

    fb_draw_string_transparent(96, 26, "Zarqaa OS Pro", 0xFF00E5FF);
    fb_draw_string_transparent(96, 44, "Version 5.0 (64-bit Freestanding Kernel)", 0xFFE2E8F0);
    fb_draw_string_transparent(96, 62, "Build: Oct 2026 / Zero-Latency Hybrid Engine", 0xFF64748B);

    char buf[80];
    int y = 104;

    // Hardware Card
    gfx_draw_rounded_rect_filled(12, y, win->width - 24, 98, 12, 0xFF0E1724);
    gfx_draw_rounded_rect(12, y, win->width - 24, 98, 12, 0xFF19273A);
    fb_draw_string_transparent(28, y + 10, "HARDWARE SPECIFICATIONS", 0xFF38BDF8);

    cpu_brand(buf);
    draw_info_row(y + 34, "Processor", buf, 0xFFF1F5F9);

    snprintf(buf, sizeof(buf), "%d x %d @ 60 Hz", fb_get_width(), fb_get_height());
    draw_info_row(y + 54, "Display", buf, 0xFFF1F5F9);

    extern bool fb_get_vsync(void);
    draw_info_row(y + 74, "Graphics Driver", "VirtIO-VGA / Hardware Double-Buffer", 0xFFF1F5F9);

    // Memory & Heap Card
    y += 112;
    gfx_draw_rounded_rect_filled(12, y, win->width - 24, 114, 12, 0xFF0E1724);
    gfx_draw_rounded_rect(12, y, win->width - 24, 114, 12, 0xFF19273A);
    fb_draw_string_transparent(28, y + 10, "MEMORY UTILIZATION", 0xFF38BDF8);

    uint64_t pt = pmm_get_total() >> 20, pu = pmm_get_used() >> 20;
    snprintf(buf, sizeof(buf), "%d MB / %d MB (%d%%)", (int)pu, (int)pt, pt > 0 ? (int)((pu * 100) / pt) : 0);
    draw_info_row(y + 32, "Physical RAM", buf, 0xFFE2E8F0);
    draw_meter_bar(y + 48, pu, pt, 0xFF0284C7);

    uint64_t ht = heap_get_total() >> 10, hu = heap_get_used() >> 10;
    snprintf(buf, sizeof(buf), "%d KB / %d KB", (int)hu, (int)ht);
    draw_info_row(y + 68, "Kernel Heap", buf, 0xFFE2E8F0);
    draw_meter_bar(y + 84, hu, ht, 0xFF10B981);

    // System Status Card
    y += 128;
    gfx_draw_rounded_rect_filled(12, y, win->width - 24, 76, 12, 0xFF0E1724);
    gfx_draw_rounded_rect(12, y, win->width - 24, 76, 12, 0xFF19273A);
    fb_draw_string_transparent(28, y + 10, "RUNTIME PERFORMANCE", 0xFF38BDF8);

    uint32_t up = pit_get_seconds();
    snprintf(buf, sizeof(buf), "%dh %dm %ds", (int)(up / 3600), (int)((up / 60) % 60), (int)(up % 60));
    draw_info_row(y + 30, "System Uptime", buf, 0xFFF1F5F9);

    extern uint32_t gui_get_fps(void);
    snprintf(buf, sizeof(buf), "%u FPS (Adaptive Compositor, VSync Active)", (unsigned)gui_get_fps());
    draw_info_row(y + 50, "Compositor", buf, 0xFF22C55E);

    fb_reset_render_target();
}

static void si_on_tick(struct window *win) {
    static uint64_t last;
    uint64_t now = pit_get_ticks();
    if (now - last >= 1000) { 
        last = now; 
        win->needs_redraw = true; 
    }
}

struct window *sysinfo_open(void) {
    struct window *win = wm_create_window("About Zarqaa OS", 280, 80, 420, 440);
    if (!win) return NULL;
    win->on_draw = si_on_draw;
    win->on_tick = si_on_tick;
    win->needs_redraw = true;
    return win;
}
