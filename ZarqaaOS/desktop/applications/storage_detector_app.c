/*
 * Zarqaa OS 0.1 - Storage Detector & Hardware Disk Diagnostics GUI
 * Creator: Abdelhak Chabbi & AI
 *
 * Professional Storage Diagnostics & Partition Inspector:
 *   - Live PCI and AHCI storage controller discovery
 *   - Real hardware model, serial, and firmware readouts
 *   - Visual partition map and disk layout visualization
 *   - Complete partition table breakdown (MBR & GPT)
 *   - Real-time disk read benchmark (throughput in MB/s & latency in us)
 */

#include "desktop/window_manager.h"
#include "kernel/heap.h"
#include "gui/graphics.h"
#include "drivers/framebuffer.h"
#include "drivers/storage_detector.h"
#include "zarqaa/string.h"

#define WIN_W 840
#define WIN_H 530

/* Theme Colors */
#define COLOR_BG_MAIN        0xFF0D141C
#define COLOR_BG_SIDEBAR     0xFF121B26
#define COLOR_PANEL_BG       0xFF182230
#define COLOR_PANEL_BORDER   0xFF26374A
#define COLOR_TEXT_WHITE     0xFFFFFFFF
#define COLOR_TEXT_MUTED     0xFF8098B3
#define COLOR_CYAN           0xFF00E5FF
#define COLOR_ACCENT_BLUE    0xFF1D68EE
#define COLOR_GREEN          0xFF22C55E
#define COLOR_PURPLE         0xFFA855F7
#define COLOR_ORANGE         0xFFF97316

struct storage_app_state {
    int selected_dev_idx;
    int hover_dev_idx;
    bool hover_scan_btn;
    bool hover_bench_btn;
    bool is_benchmarking;
    char status_toast[64];
    bool prev_left;
};

/* Format bytes into human readable string (GB, MB, KB) */
static void format_capacity(uint64_t bytes, char *out, size_t out_sz) {
    if (bytes >= (uint64_t)1024 * 1024 * 1024) {
        uint32_t gb_whole = (uint32_t)(bytes / ((uint64_t)1024 * 1024 * 1024));
        uint32_t gb_frac  = (uint32_t)((bytes % ((uint64_t)1024 * 1024 * 1024)) * 10 / ((uint64_t)1024 * 1024 * 1024));
        snprintf(out, out_sz, "%u.%u GB", gb_whole, gb_frac);
    } else if (bytes >= 1024 * 1024) {
        uint32_t mb_whole = (uint32_t)(bytes / (1024 * 1024));
        uint32_t mb_frac  = (uint32_t)((bytes % (1024 * 1024)) * 10 / (1024 * 1024));
        snprintf(out, out_sz, "%u.%u MB", mb_whole, mb_frac);
    } else if (bytes >= 1024) {
        snprintf(out, out_sz, "%u KB", (uint32_t)(bytes / 1024));
    } else {
        snprintf(out, out_sz, "%u Bytes", (uint32_t)bytes);
    }
}

/* Vector Glyph: Storage Disk Icon */
static void draw_storage_icon(int x, int y, color_t color) {
    /* 3 stacked disk platters */
    for (int i = 0; i < 3; i++) {
        int py = y + i * 6;
        gfx_draw_rounded_rect_filled(x + 2, py, 20, 5, 2, color);
        fb_draw_rect(x + 2, py, 20, 5, 0xFF0D141C);
        gfx_draw_circle_filled(x + 18, py + 2, 1, 0xFFFFFFFF);
    }
}

static void storage_app_on_draw(struct window *win) {
    struct storage_app_state *state = (struct storage_app_state *)win->user_data;
    if (!state) return;

    fb_set_render_target(win->content_buffer, win->width, win->height, win->width * 4);
    fb_fill_rect(0, 0, win->width, win->height, COLOR_BG_MAIN);

    int dev_count = storage_detector_get_device_count();
    if (state->selected_dev_idx >= dev_count) state->selected_dev_idx = 0;
    const struct storage_device_info *sidebar_dev =
        dev_count > 0 ? storage_detector_get_device(state->selected_dev_idx) : NULL;

    /* ---------------------------------------------------------------------- */
    /* 1. Top Header Bar                                                      */
    /* ---------------------------------------------------------------------- */
    int head_h = 56;
    fb_fill_rect(0, 0, win->width, head_h, 0xFF0E1622);
    fb_fill_rect(0, head_h - 1, win->width, 1, COLOR_PANEL_BORDER);

    /* Storage Glyph Badge */
    gfx_draw_rounded_rect_filled(14, 10, 36, 36, 8, COLOR_PANEL_BG);
    gfx_draw_rounded_rect(14, 10, 36, 36, 8, COLOR_CYAN);
    draw_storage_icon(20, 19, COLOR_CYAN);

    /* Title & Subtitle */
    fb_draw_string_transparent(58, 13, "Storage Detector & Disk Director", COLOR_TEXT_WHITE);
    fb_draw_string_transparent(58, 31, "Real Hardware Block Storage, AHCI Controllers & Partition Map", COLOR_TEXT_MUTED);

    /* Action Buttons: [Scan Disks] [Benchmark] */
    int btn_h = 28;
    int b1_w = 110;
    int b1_x = win->width - 240;
    int b1_y = 14;

    gfx_draw_rounded_rect_filled(b1_x, b1_y, b1_w, btn_h, 6, state->hover_scan_btn ? 0xFF0E7490 : 0xFF14293E);
    gfx_draw_rounded_rect(b1_x, b1_y, b1_w, btn_h, 6, COLOR_CYAN);
    fb_draw_string_transparent(b1_x + 12, b1_y + 7, "Scan Disks", COLOR_CYAN);

    int b2_w = 110;
    int b2_x = win->width - 120;
    int b2_y = 14;

    color_t b2_bg = state->is_benchmarking ? 0xFF0284C7 : (state->hover_bench_btn ? 0xFF0E7490 : COLOR_ACCENT_BLUE);
    gfx_draw_rounded_rect_filled(b2_x, b2_y, b2_w, btn_h, 6, b2_bg);
    gfx_draw_rounded_rect(b2_x, b2_y, b2_w, btn_h, 6, 0xFF38BDF8);
    fb_draw_string_transparent(b2_x + 14, b2_y + 7, state->is_benchmarking ? "Testing..." : "Benchmark", COLOR_TEXT_WHITE);

    /* ---------------------------------------------------------------------- */
    /* 2. Left Sidebar - Physical Drives List                                 */
    /* ---------------------------------------------------------------------- */
    int side_w = 260;
    int side_y = head_h;
    int side_h = win->height - head_h;

    fb_fill_rect(0, side_y, side_w, side_h, COLOR_BG_SIDEBAR);
    fb_fill_rect(side_w - 1, side_y, 1, side_h, COLOR_PANEL_BORDER);

    char side_hdr[32];
    snprintf(side_hdr, sizeof(side_hdr), "STORAGE DEVICES (%d)", dev_count);
    fb_draw_string_transparent(14, side_y + 14, side_hdr, COLOR_TEXT_MUTED);

    for (int i = 0; i < dev_count; i++) {
        const struct storage_device_info *d = storage_detector_get_device(i);
        if (!d) continue;

        int card_y = side_y + 36 + i * 68;
        int card_w = side_w - 24;
        int card_h = 60;
        int card_x = 12;

        bool is_sel = (state->selected_dev_idx == i);
        bool is_hov = (state->hover_dev_idx == i);

        color_t bg = is_sel ? 0xFF18293D : (is_hov ? 0xFF141F2C : 0xFF101722);
        color_t bdr = is_sel ? COLOR_CYAN : (is_hov ? 0xFF2E445E : COLOR_PANEL_BORDER);

        gfx_draw_rounded_rect_filled(card_x, card_y, card_w, card_h, 8, bg);
        gfx_draw_rounded_rect(card_x, card_y, card_w, card_h, 8, bdr);

        /* Bus badge */
        color_t badge_col = COLOR_CYAN;
        const char *b_lbl = "SATA";
        if (d->bus_type == STORAGE_BUS_ATA_IDE) { badge_col = COLOR_ORANGE; b_lbl = "IDE"; }
        else if (d->bus_type == STORAGE_BUS_ATAPI_CDROM) { badge_col = COLOR_PURPLE; b_lbl = "CDROM"; }
        else if (d->bus_type == STORAGE_BUS_RAMDISK) { badge_col = COLOR_GREEN; b_lbl = "RAM"; }
        else if (d->bus_type == STORAGE_BUS_NVME) { badge_col = COLOR_PURPLE; b_lbl = "NVMe"; }

        gfx_draw_rounded_rect_filled(card_x + 8, card_y + 10, 36, 18, 3, 0xFF0D141C);
        fb_draw_rect(card_x + 8, card_y + 10, 36, 18, badge_col);
        fb_draw_string_transparent(card_x + 11, card_y + 12, b_lbl, badge_col);

        /* Device Model (Truncated if long) */
        char m_disp[22];
        strncpy(m_disp, d->model, 20);
        m_disp[20] = '\0';
        fb_draw_string_transparent(card_x + 50, card_y + 11, m_disp, is_sel ? COLOR_TEXT_WHITE : 0xFFCBD5E1);

        /* Capacity & Partition count */
        char cap_str[24];
        format_capacity(d->capacity_bytes, cap_str, sizeof(cap_str));

        char sub_str[48];
        snprintf(sub_str, sizeof(sub_str), "%s  |  %d Part%s", cap_str, d->partition_count, d->partition_count == 1 ? "" : "s");
        fb_draw_string_transparent(card_x + 50, card_y + 30, sub_str, COLOR_TEXT_MUTED);
    }

    /* Bottom Controller Info Card in Sidebar */
    int ctrl_y = win->height - 76;
    gfx_draw_rounded_rect_filled(12, ctrl_y, side_w - 24, 64, 6, 0xFF0C131D);
    fb_draw_rect(12, ctrl_y, side_w - 24, 64, COLOR_PANEL_BORDER);
    fb_draw_string_transparent(20, ctrl_y + 8, "Detected Hardware:", COLOR_CYAN);
    if (sidebar_dev && sidebar_dev->hardware_identified) {
        char controller_line[40];
        snprintf(controller_line, sizeof(controller_line), "%s",
                 sidebar_dev->bus_name[0] ? sidebar_dev->bus_name : "Storage Controller");
        fb_draw_string_transparent(20, ctrl_y + 24, controller_line, COLOR_TEXT_WHITE);
        char pci_line[40];
        snprintf(pci_line, sizeof(pci_line), "PCI %02X:%02X.%u %04X:%04X",
                 sidebar_dev->pci_bus, sidebar_dev->pci_device, sidebar_dev->pci_function,
                 sidebar_dev->pci_vendor, sidebar_dev->pci_dev_id);
        fb_draw_string_transparent(20, ctrl_y + 40, pci_line, COLOR_TEXT_MUTED);
    } else if (sidebar_dev) {
        fb_draw_string_transparent(20, ctrl_y + 24, "Virtual RAM disk", COLOR_TEXT_WHITE);
        fb_draw_string_transparent(20, ctrl_y + 40, "Not a physical SSD/HDD", COLOR_TEXT_MUTED);
    } else {
        fb_draw_string_transparent(20, ctrl_y + 24, "No verified disk", COLOR_TEXT_WHITE);
        fb_draw_string_transparent(20, ctrl_y + 40, "No ATA IDENTIFY result", COLOR_TEXT_MUTED);
    }

    /* ---------------------------------------------------------------------- */
    /* 3. Right Details Panel                                                 */
    /* ---------------------------------------------------------------------- */
    int cont_x = side_w + 14;
    int cont_y = head_h + 12;
    int cont_w = win->width - side_w - 28;

    const struct storage_device_info *sel_dev = storage_detector_get_device(state->selected_dev_idx);
    if (!sel_dev) {
        fb_draw_string_transparent(cont_x + 20, cont_y + 40, "No storage device selected.", COLOR_TEXT_MUTED);
        fb_reset_render_target();
        return;
    }

    /* 3A. Device Overview Card */
    int card_h = 130;
    gfx_draw_rounded_rect_filled(cont_x, cont_y, cont_w, card_h, 10, COLOR_PANEL_BG);
    gfx_draw_rounded_rect(cont_x, cont_y, cont_w, card_h, 10, COLOR_PANEL_BORDER);

    /* Model Title */
    fb_draw_string_transparent(cont_x + 18, cont_y + 14, sel_dev->model, COLOR_TEXT_WHITE);
    fb_draw_string_transparent(cont_x + 18, cont_y + 52,
        sel_dev->hardware_identified ? "IDENTIFIED BY DEVICE DATA" : "VIRTUAL / NOT HARDWARE IDENTIFIED",
        sel_dev->hardware_identified ? COLOR_GREEN : COLOR_ORANGE);

    /* Interface Badge */
    gfx_draw_rounded_rect_filled(cont_x + cont_w - 180, cont_y + 12, 164, 22, 4, 0xFF14293E);
    fb_draw_rect(cont_x + cont_w - 180, cont_y + 12, 164, 22, COLOR_CYAN);
    fb_draw_string_transparent(cont_x + cont_w - 172, cont_y + 15, sel_dev->bus_name, COLOR_CYAN);

    /* Feature Pills */
    int pill_x = cont_x + 18;
    int pill_y = cont_y + 36;

    /* Pill 1: Physical media classification from ATA IDENTIFY word 217. */
    const char *media_label = sel_dev->media_type == STORAGE_MEDIA_SSD ? "SSD" :
                              sel_dev->media_type == STORAGE_MEDIA_HDD ? "HDD" :
                              sel_dev->media_type == STORAGE_MEDIA_VIRTUAL ? "VIRTUAL" :
                              sel_dev->media_type == STORAGE_MEDIA_OPTICAL ? "OPTICAL" : "UNKNOWN";
    color_t media_color = sel_dev->hardware_identified ? COLOR_GREEN : COLOR_ORANGE;
    gfx_draw_rounded_rect_filled(pill_x, pill_y, 90, 18, 3, 0xFF143322);
    fb_draw_rect(pill_x, pill_y, 90, 18, media_color);
    fb_draw_string_transparent(pill_x + 6, pill_y + 2, media_label, media_color);
    pill_x += 96;

    /* Pill 2: Scheme */
    gfx_draw_rounded_rect_filled(pill_x, pill_y, 140, 18, 3, 0xFF1C283A);
    fb_draw_rect(pill_x, pill_y, 140, 18, COLOR_CYAN);
    fb_draw_string_transparent(pill_x + 6, pill_y + 2, sel_dev->part_scheme, COLOR_CYAN);
    pill_x += 146;

    /* Pill 3: Access Mode */
    bool ro = sel_dev->is_read_only;
    gfx_draw_rounded_rect_filled(pill_x, pill_y, 80, 18, 3, ro ? 0xFF2E1C2E : 0xFF143322);
    fb_draw_rect(pill_x, pill_y, 80, 18, ro ? COLOR_PURPLE : COLOR_GREEN);
    fb_draw_string_transparent(pill_x + 6, pill_y + 2, ro ? "Read-Only" : "Read/Write", ro ? COLOR_PURPLE : COLOR_GREEN);

    /* Divider */
    fb_fill_rect(cont_x + 18, cont_y + 60, cont_w - 36, 1, COLOR_PANEL_BORDER);

    /* Hardware Specifications Grid */
    int spec_y = cont_y + 68;
    char cap_full[32];
    format_capacity(sel_dev->capacity_bytes, cap_full, sizeof(cap_full));

    char s1[48], s2[48], s3[48], s4[48];
    snprintf(s1, sizeof(s1), "Capacity: %s (%u Sectors)", cap_full, (uint32_t)sel_dev->total_sectors);
    snprintf(s2, sizeof(s2), "Sector Size: %u Bytes / Block", sel_dev->sector_size);
    snprintf(s3, sizeof(s3), "Serial: %s", sel_dev->serial[0] ? sel_dev->serial : "N/A");
    snprintf(s4, sizeof(s4), "Firmware: %s", sel_dev->firmware[0] ? sel_dev->firmware : "1.0");

    fb_draw_string_transparent(cont_x + 18, spec_y, s1, COLOR_TEXT_WHITE);
    fb_draw_string_transparent(cont_x + 18, spec_y + 18, s2, COLOR_TEXT_MUTED);

    fb_draw_string_transparent(cont_x + 290, spec_y, s3, COLOR_TEXT_WHITE);
    fb_draw_string_transparent(cont_x + 290, spec_y + 18, s4, COLOR_TEXT_MUTED);

    /* 3B. Visual Partition Map Bar */
    int map_y = cont_y + card_h + 12;
    fb_draw_string_transparent(cont_x, map_y, "VISUAL PARTITION & SECTOR LAYOUT", COLOR_TEXT_MUTED);

    int bar_y = map_y + 18;
    int bar_h = 24;
    gfx_draw_rounded_rect_filled(cont_x, bar_y, cont_w, bar_h, 6, 0xFF0F1722);
    fb_draw_rect(cont_x, bar_y, cont_w, bar_h, COLOR_PANEL_BORDER);

    if (sel_dev->partition_count == 0) {
        fb_draw_string_transparent(cont_x + 16, bar_y + 5, "Unpartitioned Raw Storage", COLOR_TEXT_MUTED);
    } else {
        int cur_x = cont_x + 2;
        int avail_w = cont_w - 4;

        for (int p = 0; p < sel_dev->partition_count; p++) {
            const struct storage_partition_info *part = &sel_dev->partitions[p];
            int p_w = (int)((part->size_bytes * avail_w) / sel_dev->capacity_bytes);
            if (p_w < 60) p_w = 60;
            if (cur_x + p_w > cont_x + cont_w - 2) p_w = (cont_x + cont_w - 2) - cur_x;
            if (p_w <= 0) break;

            color_t p_col = (p == 0) ? COLOR_CYAN : COLOR_ACCENT_BLUE;
            gfx_draw_rounded_rect_filled(cur_x, bar_y + 2, p_w, bar_h - 4, 4, p_col);

            char p_lbl[32];
            snprintf(p_lbl, sizeof(p_lbl), "%s: %s", part->fs_name, part->mount_point);
            fb_draw_string_transparent(cur_x + 6, bar_y + 5, p_lbl, 0xFF000000);

            cur_x += p_w + 2;
        }

        /* Remainder free space */
        if (cur_x < cont_x + cont_w - 4) {
            int free_w = (cont_x + cont_w - 2) - cur_x;
            gfx_draw_rounded_rect_filled(cur_x, bar_y + 2, free_w, bar_h - 4, 4, 0xFF1A2636);
            if (free_w > 80) {
                fb_draw_string_transparent(cur_x + 6, bar_y + 5, "Free Space", COLOR_TEXT_MUTED);
            }
        }
    }

    /* 3C. Partitions Detailed Table */
    int tbl_y = bar_y + bar_h + 14;
    fb_draw_string_transparent(cont_x, tbl_y, "DETECTED PARTITIONS & VOLUMES", COLOR_TEXT_MUTED);

    int th_y = tbl_y + 18;
    gfx_draw_rounded_rect_filled(cont_x, th_y, cont_w, 24, 4, 0xFF141E2A);
    fb_draw_rect(cont_x, th_y, cont_w, 24, COLOR_PANEL_BORDER);

    fb_draw_string_transparent(cont_x + 8,   th_y + 5, "Part #", COLOR_TEXT_MUTED);
    fb_draw_string_transparent(cont_x + 55,  th_y + 5, "File System", COLOR_TEXT_MUTED);
    fb_draw_string_transparent(cont_x + 140, th_y + 5, "Volume Label", COLOR_TEXT_MUTED);
    fb_draw_string_transparent(cont_x + 230, th_y + 5, "Mount", COLOR_TEXT_MUTED);
    fb_draw_string_transparent(cont_x + 300, th_y + 5, "Start LBA", COLOR_TEXT_MUTED);
    fb_draw_string_transparent(cont_x + 390, th_y + 5, "Size", COLOR_TEXT_MUTED);
    fb_draw_string_transparent(cont_x + 460, th_y + 5, "Status", COLOR_TEXT_MUTED);

    int row_base_y = th_y + 28;
    for (int p = 0; p < sel_dev->partition_count && p < 3; p++) {
        const struct storage_partition_info *part = &sel_dev->partitions[p];
        int ry = row_base_y + p * 26;

        gfx_draw_rounded_rect_filled(cont_x, ry, cont_w, 24, 4, (p % 2 == 0) ? 0xFF121B26 : 0xFF101722);
        fb_draw_rect(cont_x, ry, cont_w, 24, COLOR_PANEL_BORDER);

        char p_no[8];
        snprintf(p_no, sizeof(p_no), "P%d", part->part_num);
        fb_draw_string_transparent(cont_x + 8, ry + 5, p_no, COLOR_TEXT_WHITE);

        fb_draw_string_transparent(cont_x + 55, ry + 5, part->fs_name, COLOR_CYAN);
        fb_draw_string_transparent(cont_x + 140, ry + 5, part->label, COLOR_TEXT_WHITE);
        fb_draw_string_transparent(cont_x + 230, ry + 5, part->mount_point, COLOR_GREEN);

        char lba_s[16];
        snprintf(lba_s, sizeof(lba_s), "%u", (uint32_t)part->start_lba);
        fb_draw_string_transparent(cont_x + 300, ry + 5, lba_s, COLOR_TEXT_MUTED);

        char sz_s[16];
        format_capacity(part->size_bytes, sz_s, sizeof(sz_s));
        fb_draw_string_transparent(cont_x + 390, ry + 5, sz_s, COLOR_TEXT_WHITE);

        if (part->is_mounted) {
            gfx_draw_rounded_rect_filled(cont_x + 460, ry + 3, 76, 17, 3, 0xFF143322);
            fb_draw_string_transparent(cont_x + 464, ry + 4, "Active", COLOR_GREEN);
        } else {
            fb_draw_string_transparent(cont_x + 464, ry + 5, "Unmounted", COLOR_TEXT_MUTED);
        }
    }

    /* 3D. Real-time Storage Benchmark & Diagnostics */
    int bmark_y = row_base_y + (sel_dev->partition_count > 0 ? sel_dev->partition_count : 1) * 26 + 10;
    int bmark_h = win->height - bmark_y - 12;
    if (bmark_h > 40) {
        gfx_draw_rounded_rect_filled(cont_x, bmark_y, cont_w, bmark_h, 8, COLOR_PANEL_BG);
        gfx_draw_rounded_rect(cont_x, bmark_y, cont_w, bmark_h, 8, COLOR_PANEL_BORDER);

        fb_draw_string_transparent(cont_x + 14, bmark_y + 10, "LIVE READ BENCHMARK & HARDWARE HEALTH", COLOR_CYAN);

        if (sel_dev->has_benchmark) {
            char bench_str[64];
            snprintf(bench_str, sizeof(bench_str), "Sequential Read: %u MB/s  |  Sector Latency: %u us",
                     sel_dev->read_speed_mb_s, sel_dev->latency_us);
            fb_draw_string_transparent(cont_x + 14, bmark_y + 28, bench_str, COLOR_TEXT_WHITE);

            /* Visual Speed Meter */
            int meter_w = cont_w - 28;
            int meter_h = 10;
            gfx_draw_rounded_rect_filled(cont_x + 14, bmark_y + 46, meter_w, meter_h, 3, 0xFF101722);

            int fill_w = (sel_dev->read_speed_mb_s * meter_w) / 300;
            if (fill_w > meter_w) fill_w = meter_w;
            if (fill_w > 0) {
                gfx_draw_rounded_rect_filled(cont_x + 14, bmark_y + 46, fill_w, meter_h, 3, COLOR_GREEN);
            }
        } else {
            fb_draw_string_transparent(cont_x + 14, bmark_y + 28, "No active benchmark. Click '[ Benchmark ]' above to measure DMA read speed.", COLOR_TEXT_MUTED);
        }
    }

    fb_reset_render_target();
}

static void storage_app_on_mouse(struct window *win, int mx, int my, bool left, bool right) {
    (void)right;
    struct storage_app_state *state = (struct storage_app_state *)win->user_data;
    if (!state) return;

    bool is_click = left && !state->prev_left;
    state->prev_left = left;

    int dev_count = storage_detector_get_device_count();

    /* 1. Header Buttons */
    int b1_w = 110;
    int b1_x = win->width - 240;
    int b1_y = 14;
    state->hover_scan_btn = (mx >= b1_x && mx <= b1_x + b1_w && my >= b1_y && my <= b1_y + 28);
    if (is_click && state->hover_scan_btn) {
        storage_detector_scan_all();
        snprintf(state->status_toast, sizeof(state->status_toast), "Scanned Storage Devices");
        win->needs_redraw = true;
        return;
    }

    int b2_w = 110;
    int b2_x = win->width - 120;
    int b2_y = 14;
    state->hover_bench_btn = (mx >= b2_x && mx <= b2_x + b2_w && my >= b2_y && my <= b2_y + 28);
    if (is_click && state->hover_bench_btn) {
        state->is_benchmarking = true;
        win->needs_redraw = true;
        storage_detector_benchmark(state->selected_dev_idx, NULL, NULL);
        state->is_benchmarking = false;
        win->needs_redraw = true;
        return;
    }

    /* 2. Left Sidebar Selection */
    state->hover_dev_idx = -1;
    int side_w = 260;
    int side_y = 56;

    if (mx >= 12 && mx <= side_w - 12 && my >= side_y + 36) {
        for (int i = 0; i < dev_count; i++) {
            int card_y = side_y + 36 + i * 68;
            if (my >= card_y && my <= card_y + 60) {
                state->hover_dev_idx = i;
                if (is_click && state->selected_dev_idx != i) {
                    state->selected_dev_idx = i;
                    win->needs_redraw = true;
                }
                break;
            }
        }
    }
}

static void storage_app_on_close(struct window *win) {
    if (win && win->user_data) {
        kfree(win->user_data);
        win->user_data = NULL;
    }
}

struct window *storage_detector_open(void) {
    int sw = fb_get_width();
    int sh = fb_get_height();
    int wx = (sw > WIN_W) ? (sw - WIN_W) / 2 : 20;
    int wy = (sh > WIN_H + 80) ? 60 : 30;

    struct window *win = wm_create_window("Storage Detector", wx, wy, WIN_W, WIN_H);
    if (!win) return NULL;

    struct storage_app_state *state = (struct storage_app_state *)kcalloc(1, sizeof(struct storage_app_state));
    if (!state) {
        wm_destroy_window(win);
        return NULL;
    }

    storage_detector_init();

    state->selected_dev_idx = 0;
    state->hover_dev_idx = -1;
    snprintf(state->status_toast, sizeof(state->status_toast), "Storage Diagnostics Ready");

    win->user_data = state;
    win->on_draw = storage_app_on_draw;
    win->on_mouse = storage_app_on_mouse;
    win->on_close = storage_app_on_close;

    return win;
}
