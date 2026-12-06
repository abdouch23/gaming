/*
 * Zarqaa OS 0.1 - Desktop Icons
 * Creator: Abdelhak Chabbi
 */

#include "desktop/icons.h"
#include "drivers/framebuffer.h"
#include "gui/graphics.h"

/* Modern icon foundation: soft shadow, glass tile, top highlight, crisp border */
static void icon_tile(int x, int y, color_t accent) {
    /* drop shadow */
    gfx_draw_rounded_rect_filled(x + 1, y + 2, ICON_SIZE, ICON_SIZE, 7, 0x99000000);
    /* body */
    gfx_draw_rounded_rect_filled(x, y, ICON_SIZE, ICON_SIZE, 7, 0xFF17233A);
    gfx_draw_rounded_rect_filled(x + 1, y + 1, ICON_SIZE - 2, ICON_SIZE - 2, 6, accent);
    /* top gloss */
    gfx_draw_rounded_rect_filled(x + 2, y + 2, ICON_SIZE - 4, 10, 5, 0x33FFFFFF);
    /* border */
    gfx_draw_rounded_rect(x, y, ICON_SIZE, ICON_SIZE, 7, 0xFF6B8CC8);
}

void icon_draw(int x, int y, int icon_id) {
    int cx = x + ICON_SIZE / 2;
    int cy = y + ICON_SIZE / 2;

    switch (icon_id) {
        case ICON_FOLDER: {
            icon_tile(x, y, 0xFFB45309);
            gfx_draw_rounded_rect_filled(x + 5, y + 11, 22, 15, 3, 0xFFFCD34D);
            gfx_draw_rounded_rect_filled(x + 7, y + 7, 11, 6, 2, 0xFFFBBF24);
            gfx_draw_line_aa(x + 6, y + 12, x + 26, y + 12, 0xFFFFF7D6);
            break;
        }
        case ICON_FILE: {
            icon_tile(x, y, 0xFF2563EB);
            gfx_draw_rounded_rect_filled(x + 8, y + 5, 16, 22, 2, 0xFFF8FAFC);
            gfx_draw_rounded_rect_filled(x + 18, y + 5, 6, 6, 1, 0xFFBFDBFE);
            gfx_draw_line_aa(x + 11, y + 14, x + 21, y + 14, 0xFF94A3B8);
            gfx_draw_line_aa(x + 11, y + 18, x + 21, y + 18, 0xFF94A3B8);
            gfx_draw_line_aa(x + 11, y + 22, x + 19, y + 22, 0xFF94A3B8);
            break;
        }
        case ICON_TERMINAL: {
            icon_tile(x, y, 0xFF0F172A);
            gfx_draw_rounded_rect_filled(x + 5, y + 7, 22, 18, 3, 0xFF020617);
            gfx_draw_line_aa(x + 9, y + 13, x + 13, y + 16, 0xFF4ADE80);
            gfx_draw_line_aa(x + 13, y + 16, x + 9, y + 19, 0xFF4ADE80);
            gfx_draw_line_aa(x + 15, y + 19, x + 21, y + 19, 0xFF4ADE80);
            break;
        }
        case ICON_TEXT_EDITOR: {
            icon_tile(x, y, 0xFF0284C7);
            gfx_draw_rounded_rect_filled(x + 8, y + 5, 16, 22, 2, 0xFFF8FAFC);
            gfx_draw_rounded_rect_filled(x + 8, y + 5, 16, 6, 2, 0xFF38BDF8);
            gfx_draw_line_aa(x + 11, y + 15, x + 21, y + 15, 0xFF94A3B8);
            gfx_draw_line_aa(x + 11, y + 19, x + 19, y + 19, 0xFF94A3B8);
            gfx_draw_line_aa(x + 11, y + 23, x + 21, y + 23, 0xFF94A3B8);
            break;
        }
        case ICON_SETTINGS: {
            icon_tile(x, y, 0xFF475569);
            gfx_draw_circle_aa(cx, cy, 10, 0xFFE2E8F0);
            gfx_draw_circle_filled(cx, cy, 4, 0xFF475569);
            gfx_draw_line_aa(cx - 10, cy, cx - 14, cy, 0xFFE2E8F0);
            gfx_draw_line_aa(cx + 10, cy, cx + 14, cy, 0xFFE2E8F0);
            gfx_draw_line_aa(cx, cy - 10, cx, cy - 14, 0xFFE2E8F0);
            gfx_draw_line_aa(cx, cy + 10, cx, cy + 14, 0xFFE2E8F0);
            gfx_draw_line_aa(cx - 7, cy - 7, cx - 10, cy - 10, 0xFFE2E8F0);
            gfx_draw_line_aa(cx + 7, cy + 7, cx + 10, cy + 10, 0xFFE2E8F0);
            break;
        }
        case ICON_CALCULATOR: {
            icon_tile(x, y, 0xFF0F766E);
            gfx_draw_rounded_rect_filled(x + 6, y + 5, 20, 22, 3, 0xFF1F2937);
            gfx_draw_rounded_rect_filled(x + 8, y + 7, 16, 5, 1, 0xFF5EEAD4);
            for (int r = 0; r < 3; r++)
                for (int c = 0; c < 3; c++)
                    gfx_draw_rounded_rect_filled(x + 8 + c * 6, y + 14 + r * 4, 4, 3, 1, 0xFF9CA3AF);
            break;
        }
        case ICON_COMPUTER: {
            icon_tile(x, y, 0xFF4338CA);
            gfx_draw_rounded_rect_filled(x + 4, y + 6, 24, 17, 2, 0xFFE2E8F0);
            gfx_draw_rounded_rect_filled(x + 6, y + 8, 20, 13, 1, 0xFF0F172A);
            gfx_draw_line_aa(x + 8, y + 11, x + 18, y + 11, 0xFF38BDF8);
            gfx_draw_line_aa(x + 8, y + 14, x + 22, y + 14, 0xFF38BDF8);
            gfx_draw_rounded_rect_filled(x + 12, y + 25, 8, 3, 1, 0xFF94A3B8);
            break;
        }
        case ICON_TRASH: {
            icon_tile(x, y, 0xFFB91C1C);
            gfx_draw_rounded_rect_filled(x + 8, y + 10, 16, 17, 2, 0xFFE2E8F0);
            gfx_draw_rounded_rect_filled(x + 6, y + 7, 20, 4, 2, 0xFF94A3B8);
            gfx_draw_rounded_rect_filled(x + 12, y + 5, 8, 3, 1, 0xFF94A3B8);
            gfx_draw_line_aa(x + 12, y + 14, x + 12, y + 23, 0xFF94A3B8);
            gfx_draw_line_aa(x + 16, y + 14, x + 16, y + 23, 0xFF94A3B8);
            gfx_draw_line_aa(x + 20, y + 14, x + 20, y + 23, 0xFF94A3B8);
            break;
        }
        case ICON_PAINT: {
            icon_tile(x, y, 0xFFDB2777);
            gfx_draw_circle_aa(cx - 2, cy + 2, 9, 0xFFF5D0C5);
            gfx_draw_circle_filled(x + 9, cy, 2, 0xFFEF4444);
            gfx_draw_circle_filled(x + 15, cy - 3, 2, 0xFF22C55E);
            gfx_draw_circle_filled(cx + 1, cy + 5, 2, 0xFF3B82F6);
            gfx_draw_line_aa(x + 24, y + 5, x + 16, cy + 1, 0xFFA78BFA);
            gfx_draw_circle_filled(x + 25, y + 4, 2, 0xFFF8FAFC);
            break;
        }
        case ICON_HUD_MONITOR: {          /* task manager: activity graph */
            icon_tile(x, y, 0xFF0E7490);
            gfx_draw_rounded_rect_filled(x + 5, y + 7, 22, 17, 2, 0xFF083344);
            gfx_draw_line_aa(x + 7, y + 18, x + 12, y + 18, 0xFF67E8F9);
            gfx_draw_line_aa(x + 12, y + 18, x + 15, y + 10, 0xFF67E8F9);
            gfx_draw_line_aa(x + 15, y + 10, x + 19, y + 21, 0xFF67E8F9);
            gfx_draw_line_aa(x + 19, y + 21, x + 21, y + 15, 0xFF67E8F9);
            gfx_draw_line_aa(x + 21, y + 15, x + 25, y + 15, 0xFF67E8F9);
            break;
        }
        case ICON_HUD_CHIP: {             /* device manager: chip with pins */
            icon_tile(x, y, 0xFF9A3412);
            gfx_draw_rounded_rect_filled(x + 10, y + 10, 12, 12, 2, 0xFFFED7AA);
            gfx_draw_rounded_rect_filled(x + 13, y + 13, 6, 6, 1, 0xFF9A3412);
            for (int k = 0; k < 3; k++) {
                int o = 12 + k * 4;
                gfx_draw_line_aa(x + o, y + 6, x + o, y + 9, 0xFFFED7AA);
                gfx_draw_line_aa(x + o, y + 23, x + o, y + 26, 0xFFFED7AA);
                gfx_draw_line_aa(x + 6, y + o, x + 9, y + o, 0xFFFED7AA);
                gfx_draw_line_aa(x + 23, y + o, x + 26, y + o, 0xFFFED7AA);
            }
            break;
        }
        case ICON_HUD_DATABASE: {         /* storage: stacked disks */
            icon_tile(x, y, 0xFF0369A1);
            for (int k = 0; k < 3; k++) {
                gfx_draw_rounded_rect_filled(x + 7, y + 6 + k * 7, 18, 6, 3, 0xFFE0F2FE);
                gfx_draw_circle_filled(x + 21, y + 9 + k * 7, 1, 0xFF0369A1);
            }
            break;
        }
        case ICON_HUD_WIFI: {             /* network: three linked nodes */
            icon_tile(x, y, 0xFF15803D);
            gfx_draw_line_aa(cx, y + 9, x + 9, y + 22, 0xFFDCFCE7);
            gfx_draw_line_aa(cx, y + 9, x + 23, y + 22, 0xFFDCFCE7);
            gfx_draw_line_aa(x + 9, y + 22, x + 23, y + 22, 0xFFDCFCE7);
            gfx_draw_circle_filled(cx, y + 9, 3, 0xFFDCFCE7);
            gfx_draw_circle_filled(x + 9, y + 22, 3, 0xFFDCFCE7);
            gfx_draw_circle_filled(x + 23, y + 22, 3, 0xFFDCFCE7);
            break;
        }
        case ICON_HUD_CUBE: {             /* 3D / benchmark: isometric cube */
            icon_tile(x, y, 0xFF6D28D9);
            gfx_draw_line_aa(cx, y + 6, x + 25, y + 11, 0xFFEDE9FE);
            gfx_draw_line_aa(x + 25, y + 11, cx, y + 16, 0xFFEDE9FE);
            gfx_draw_line_aa(cx, y + 16, x + 7, y + 11, 0xFFEDE9FE);
            gfx_draw_line_aa(x + 7, y + 11, cx, y + 6, 0xFFEDE9FE);
            gfx_draw_line_aa(x + 7, y + 11, x + 7, y + 21, 0xFFEDE9FE);
            gfx_draw_line_aa(x + 25, y + 11, x + 25, y + 21, 0xFFEDE9FE);
            gfx_draw_line_aa(cx, y + 16, cx, y + 26, 0xFFEDE9FE);
            gfx_draw_line_aa(x + 7, y + 21, cx, y + 26, 0xFFEDE9FE);
            gfx_draw_line_aa(x + 25, y + 21, cx, y + 26, 0xFFEDE9FE);
            break;
        }
        case ICON_HUD_SEARCH: {           /* search: magnifier */
            icon_tile(x, y, 0xFF334155);
            gfx_draw_circle_aa(x + 14, y + 14, 7, 0xFFF1F5F9);
            gfx_draw_circle_aa(x + 14, y + 14, 6, 0xFFF1F5F9);
            gfx_draw_line_aa(x + 19, y + 19, x + 25, y + 25, 0xFFF1F5F9);
            gfx_draw_line_aa(x + 20, y + 19, x + 26, y + 25, 0xFFF1F5F9);
            break;
        }
        case ICON_HUD_UPDATE: {           /* clock */
            icon_tile(x, y, 0xFF1D4ED8);
            gfx_draw_circle_filled(cx, cy, 10, 0xFFEFF6FF);
            gfx_draw_line_aa(cx, cy, cx, cy - 7, 0xFF1D4ED8);
            gfx_draw_line_aa(cx, cy, cx + 5, cy + 2, 0xFF1D4ED8);
            break;
        }
        case ICON_IMAGE: {                /* image viewer: picture */
            icon_tile(x, y, 0xFF0F766E);
            gfx_draw_rounded_rect_filled(x + 5, y + 7, 22, 18, 2, 0xFFCCFBF1);
            gfx_draw_circle_filled(x + 21, y + 12, 2, 0xFFF59E0B);
            gfx_draw_line_aa(x + 7, y + 23, x + 13, y + 15, 0xFF0F766E);
            gfx_draw_line_aa(x + 13, y + 15, x + 18, y + 21, 0xFF0F766E);
            gfx_draw_line_aa(x + 18, y + 21, x + 21, y + 18, 0xFF0F766E);
            gfx_draw_line_aa(x + 21, y + 18, x + 25, y + 23, 0xFF0F766E);
            break;
        }
        case ICON_AUDIO: {                /* audio player: note */
            icon_tile(x, y, 0xFFBE185D);
            gfx_draw_circle_filled(x + 12, y + 22, 4, 0xFFFCE7F3);
            gfx_draw_circle_filled(x + 22, y + 20, 4, 0xFFFCE7F3);
            gfx_draw_rounded_rect_filled(x + 15, y + 7, 2, 15, 1, 0xFFFCE7F3);
            gfx_draw_rounded_rect_filled(x + 25, y + 5, 2, 15, 1, 0xFFFCE7F3);
            gfx_draw_line_aa(x + 15, y + 8, x + 26, y + 5, 0xFFFCE7F3);
            gfx_draw_line_aa(x + 15, y + 10, x + 26, y + 7, 0xFFFCE7F3);
            break;
        }
        case ICON_GAME: {                 /* games: controller */
            icon_tile(x, y, 0xFF4338CA);
            gfx_draw_rounded_rect_filled(x + 5, y + 11, 22, 12, 6, 0xFFE0E7FF);
            gfx_draw_line_aa(x + 10, y + 17, x + 14, y + 17, 0xFF4338CA);
            gfx_draw_line_aa(x + 12, y + 15, x + 12, y + 19, 0xFF4338CA);
            gfx_draw_circle_filled(x + 21, y + 15, 1, 0xFF4338CA);
            gfx_draw_circle_filled(x + 23, y + 18, 1, 0xFF4338CA);
            break;
        }
        case ICON_CALENDAR: {             /* calendar page */
            icon_tile(x, y, 0xFFB91C1C);
            gfx_draw_rounded_rect_filled(x + 6, y + 7, 20, 19, 2, 0xFFFFFFFF);
            gfx_draw_rounded_rect_filled(x + 6, y + 7, 20, 6, 2, 0xFFEF4444);
            for (int r = 0; r < 2; r++)
                for (int c = 0; c < 3; c++)
                    gfx_draw_rounded_rect_filled(x + 9 + c * 5, y + 16 + r * 4, 3, 2, 0, 0xFF94A3B8);
            break;
        }
        case ICON_HUD_POWER: {            /* power menu */
            icon_tile(x, y, 0xFFB91C1C);
            gfx_draw_circle_aa(cx, cy + 1, 9, 0xFFFEE2E2);
            gfx_draw_circle_aa(cx, cy + 1, 8, 0xFFFEE2E2);
            gfx_draw_rounded_rect_filled(cx - 3, y + 4, 6, 9, 1, 0xFFB91C1C);
            gfx_draw_rounded_rect_filled(cx - 1, y + 5, 3, 11, 1, 0xFFFEE2E2);
            break;
        }
        case ICON_APP:
        default: {
            icon_tile(x, y, 0xFF7C3AED);
            gfx_draw_rounded_rect_filled(x + 8, y + 8, 16, 16, 4, 0xFFFFFFFF);
            gfx_draw_circle_aa(cx, cy, 5, 0xFF7C3AED);
            break;
        }
    }
}

void icon_draw_futuristic(int cx, int cy, int radius, int icon_id, bool active) {
    // Base outer ring
    gfx_draw_circle_aa(cx, cy, radius, active ? COLOR_ACCENT : 0x334455);
    if (active) {
        // Inner glowing effect
        gfx_draw_circle_aa(cx, cy, radius - 1, COLOR_ACCENT);
        gfx_draw_circle_aa(cx, cy, radius - 2, 0x005577);
    }

    color_t c = active ? 0xFFFFFF : 0x88AADD;

    switch (icon_id) {
        case ICON_HUD_SYSTEM:
            gfx_draw_circle_filled(cx, cy, radius / 3, c);
            gfx_draw_circle_aa(cx, cy, radius / 2 + 1, c);
            break;
        case ICON_HUD_UPDATE:
            gfx_draw_circle_aa(cx, cy, radius / 2, c);
            gfx_draw_line_aa(cx, cy - radius/2, cx - 3, cy - radius/2 - 3, c);
            gfx_draw_line_aa(cx, cy - radius/2, cx - 3, cy - radius/2 + 3, c);
            break;
        case ICON_HUD_SECURITY:
            gfx_draw_line_aa(cx - 5, cy - 4, cx + 5, cy - 4, c);
            gfx_draw_line_aa(cx - 5, cy - 4, cx, cy + 6, c);
            gfx_draw_line_aa(cx + 5, cy - 4, cx, cy + 6, c);
            gfx_draw_circle_filled(cx, cy, 2, c);
            break;
        case ICON_HUD_MONITOR:
            gfx_draw_line_aa(cx - 6, cy, cx - 2, cy, c);
            gfx_draw_line_aa(cx - 2, cy, cx, cy - 6, c);
            gfx_draw_line_aa(cx, cy - 6, cx + 2, cy + 6, c);
            gfx_draw_line_aa(cx + 2, cy + 6, cx + 4, cy, c);
            gfx_draw_line_aa(cx + 4, cy, cx + 6, cy, c);
            break;
        case ICON_HUD_POWER:
            fb_draw_rect(cx - 4, cy - 6, 8, 12, c);
            fb_fill_rect(cx - 2, cy - 8, 4, 2, c);
            if (active) fb_fill_rect(cx - 2, cy, 4, 4, c);
            break;
        case ICON_HUD_APPS:
            fb_fill_rect(cx - 5, cy - 5, 4, 4, c);
            fb_fill_rect(cx + 1, cy - 5, 4, 4, c);
            fb_fill_rect(cx - 5, cy + 1, 4, 4, c);
            fb_fill_rect(cx + 1, cy + 1, 4, 4, c);
            break;
        case ICON_TERMINAL:
            gfx_draw_line_aa(cx - 4, cy - 3, cx, cy, c);
            gfx_draw_line_aa(cx, cy, cx - 4, cy + 3, c);
            gfx_draw_line_aa(cx + 1, cy + 3, cx + 5, cy + 3, c);
            break;
        case ICON_FOLDER:
            gfx_draw_line_aa(cx - 6, cy - 4, cx - 2, cy - 4, c);
            gfx_draw_line_aa(cx - 2, cy - 4, cx, cy - 2, c);
            gfx_draw_line_aa(cx, cy - 2, cx + 6, cy - 2, c);
            gfx_draw_line_aa(cx + 6, cy - 2, cx + 6, cy + 4, c);
            gfx_draw_line_aa(cx + 6, cy + 4, cx - 6, cy + 4, c);
            gfx_draw_line_aa(cx - 6, cy + 4, cx - 6, cy - 4, c);
            break;
        case ICON_SETTINGS:
            gfx_draw_circle_aa(cx, cy, radius/2, c);
            gfx_draw_line_aa(cx - radius/2 - 2, cy, cx + radius/2 + 2, cy, c);
            gfx_draw_line_aa(cx, cy - radius/2 - 2, cx, cy + radius/2 + 2, c);
            break;
        default:
            gfx_draw_circle_filled(cx, cy, 3, c);
            break;
    }
}

void icon_draw_bitmap(int x, int y, const uint32_t *bitmap, int w, int h) {
    if (!bitmap) return;
    for (int r = 0; r < h; r++) {
        for (int c = 0; c < w; c++) {
            uint32_t fg = bitmap[r * w + c];
            
            // Chroma key hack: Treat pure white as fully transparent
            if (fg == 0xFFFFFFFF) continue;

            uint8_t alpha = (fg >> 24) & 0xFF;
            
            if (alpha == 255) {
                fb_putpixel(x + c, y + r, fg);
            } else if (alpha > 0) {
                // True alpha blending for anti-aliasing
                uint32_t bg = fb_getpixel(x + c, y + r);
                
                uint8_t fg_r = (fg >> 16) & 0xFF;
                uint8_t fg_g = (fg >> 8) & 0xFF;
                uint8_t fg_b = fg & 0xFF;
                
                uint8_t bg_r = (bg >> 16) & 0xFF;
                uint8_t bg_g = (bg >> 8) & 0xFF;
                uint8_t bg_b = bg & 0xFF;
                
                uint8_t out_r = (fg_r * alpha + bg_r * (255 - alpha)) / 255;
                uint8_t out_g = (fg_g * alpha + bg_g * (255 - alpha)) / 255;
                uint8_t out_b = (fg_b * alpha + bg_b * (255 - alpha)) / 255;
                
                fb_putpixel(x + c, y + r, (0xFF << 24) | (out_r << 16) | (out_g << 8) | out_b);
            }
        }
    }
}

void icon_draw_shape(int cx, int cy, int r, int icon_id, color_t color) {
    switch (icon_id) {
        case ICON_HUD_SYSTEM:
            gfx_draw_circle_filled(cx, cy, r / 3, color);
            gfx_draw_circle(cx, cy, (r * 2) / 3, color);
            gfx_draw_circle(cx, cy, r - 2, color);
            break;
            
        case ICON_HUD_UPDATE:
            gfx_draw_circle(cx, cy, (r * 2) / 3, color);
            // Draw arrow head at top
            gfx_draw_line_aa(cx, cy - (r * 2)/3, cx - r/4, cy - (r * 2)/3 - r/4, color);
            gfx_draw_line_aa(cx, cy - (r * 2)/3, cx - r/4, cy - (r * 2)/3 + r/4, color);
            break;
            
        case ICON_HUD_SECURITY:
            // Shield outline
            gfx_draw_line_aa(cx - r/2, cy - r/2, cx + r/2, cy - r/2, color);
            gfx_draw_line_aa(cx - r/2, cy - r/2, cx - r/2, cy, color);
            gfx_draw_line_aa(cx + r/2, cy - r/2, cx + r/2, cy, color);
            gfx_draw_line_aa(cx - r/2, cy, cx, cy + r*2/3, color);
            gfx_draw_line_aa(cx + r/2, cy, cx, cy + r*2/3, color);
            // Inner checkmark
            gfx_draw_line_aa(cx - r/4, cy, cx - r/10, cy + r/5, color);
            gfx_draw_line_aa(cx - r/10, cy + r/5, cx + r/4, cy - r/6, color);
            break;
            
        case ICON_HUD_MONITOR:
            // Heartbeat/ECG line
            gfx_draw_line_aa(cx - r*3/4, cy, cx - r/3, cy, color);
            gfx_draw_line_aa(cx - r/3, cy, cx - r/6, cy - r/2, color);
            gfx_draw_line_aa(cx - r/6, cy - r/2, cx + r/6, cy + r/2, color);
            gfx_draw_line_aa(cx + r/6, cy + r/2, cx + r/3, cy, color);
            gfx_draw_line_aa(cx + r/3, cy, cx + r*3/4, cy, color);
            break;
            
        case ICON_HUD_POWER:
            // Battery representation
            fb_draw_rect(cx - r/3, cy - r/2, (r*2)/3, r, color);
            fb_fill_rect(cx - r/6, cy - r/2 - r/6, r/3, r/6, color); // tip
            fb_fill_rect(cx - r/6, cy - r/4, r/3, r/2, color); // charge level
            break;
            
        case ICON_HUD_APPS:
            // 4 boxes grid
            fb_fill_rect(cx - r/2, cy - r/2, r/3, r/3, color);
            fb_fill_rect(cx + r/6, cy - r/2, r/3, r/3, color);
            fb_fill_rect(cx - r/2, cy + r/6, r/3, r/3, color);
            fb_fill_rect(cx + r/6, cy + r/6, r/3, r/3, color);
            break;
            
        case ICON_TERMINAL:
            // CLI prompt ">_"
            gfx_draw_line_aa(cx - r/2, cy - r/3, cx - r/10, cy, color);
            gfx_draw_line_aa(cx - r/10, cy, cx - r/2, cy + r/3, color);
            gfx_draw_line_aa(cx, cy + r/3, cx + r/2, cy + r/3, color);
            break;
            
        case ICON_CALCULATOR:
            // Calculator grid
            fb_draw_rect(cx - r/2, cy - r*2/3, r, r*4/3, color);
            fb_draw_rect(cx - r/2 + 2, cy - r*2/3 + 2, r - 4, r/3, color); // screen
            fb_fill_rect(cx - r/2 + 2, cy - r/6, r/4 - 1, r/4 - 1, color);
            fb_fill_rect(cx - r/4 + 1, cy - r/6, r/4 - 1, r/4 - 1, color);
            fb_fill_rect(cx + 2, cy - r/6, r/4 - 1, r/4 - 1, color);
            fb_fill_rect(cx - r/2 + 2, cy + r/6, r/4 - 1, r/4 - 1, color);
            fb_fill_rect(cx - r/4 + 1, cy + r/6, r/4 - 1, r/4 - 1, color);
            fb_fill_rect(cx + 2, cy + r/6, r/4 - 1, r/4 - 1, color);
            break;
            
        case ICON_FOLDER:
            // Folder silhouette
            gfx_draw_line_aa(cx - r*3/4, cy - r/2, cx - r/4, cy - r/2, color);
            gfx_draw_line_aa(cx - r/4, cy - r/2, cx, cy - r/4, color);
            gfx_draw_line_aa(cx, cy - r/4, cx + r*3/4, cy - r/4, color);
            gfx_draw_line_aa(cx + r*3/4, cy - r/4, cx + r*3/4, cy + r/2, color);
            gfx_draw_line_aa(cx + r*3/4, cy + r/2, cx - r*3/4, cy + r/2, color);
            gfx_draw_line_aa(cx - r*3/4, cy + r/2, cx - r*3/4, cy - r/2, color);
            break;
            
        case ICON_SETTINGS:
            // Gear representation
            gfx_draw_circle(cx, cy, r/3, color);
            gfx_draw_circle(cx, cy, (r*2)/3, color);
            {
                static const int dxs[] = { 1,  1,  0, -1, -1, -1,  0,  1 };
                static const int dys[] = { 0,  1,  1,  1,  0, -1, -1, -1 };
                for (int step = 0; step < 8; step++) {
                    int dx = dxs[step];
                    int dy = dys[step];
                    int x_start = cx + (dx * r * 2)/3;
                    int y_start = cy + (dy * r * 2)/3;
                    int x_end = cx + (dx * r);
                    int y_end = cy + (dy * r);
                    gfx_draw_line_aa(x_start, y_start, x_end, y_end, color);
                }
            }
            break;
            
        case ICON_HUD_CUBE:
            // 3D wireframe cube
            fb_draw_rect(cx - r/3, cy - r/10, r/2, r/2, color);
            fb_draw_rect(cx - r/10, cy - r/3, r/2, r/2, color);
            gfx_draw_line_aa(cx - r/3, cy - r/10, cx - r/10, cy - r/3, color);
            gfx_draw_line_aa(cx - r/3 + r/2, cy - r/10, cx - r/10 + r/2, cy - r/3, color);
            gfx_draw_line_aa(cx - r/3, cy - r/10 + r/2, cx - r/10, cy - r/3 + r/2, color);
            gfx_draw_line_aa(cx - r/3 + r/2, cy - r/10 + r/2, cx - r/10 + r/2, cy - r/3 + r/2, color);
            break;
            
        case ICON_HUD_CHIP:
            // Microchip CPU
            fb_draw_rect(cx - r/2, cy - r/2, r, r, color);
            fb_draw_rect(cx - r/4, cy - r/4, r/2, r/2, color);
            // Pins
            gfx_draw_line_aa(cx - r*3/4, cy - r/4, cx - r/2, cy - r/4, color);
            gfx_draw_line_aa(cx - r*3/4, cy + r/4, cx - r/2, cy + r/4, color);
            gfx_draw_line_aa(cx + r/2, cy - r/4, cx + r*3/4, cy - r/4, color);
            gfx_draw_line_aa(cx + r/2, cy + r/4, cx + r*3/4, cy + r/4, color);
            gfx_draw_line_aa(cx - r/4, cy - r*3/4, cx - r/4, cy - r/2, color);
            gfx_draw_line_aa(cx + r/4, cy - r*3/4, cx + r/4, cy - r/2, color);
            gfx_draw_line_aa(cx - r/4, cy + r/2, cx - r/4, cy + r*3/4, color);
            gfx_draw_line_aa(cx + r/4, cy + r/2, cx + r/4, cy + r*3/4, color);
            break;
            
        case ICON_HUD_DATABASE:
            // Database stack cylinders
            gfx_draw_circle(cx, cy - r/3, r/2, color);
            gfx_draw_circle(cx, cy + r/3, r/2, color);
            gfx_draw_line_aa(cx - r/2, cy - r/3, cx - r/2, cy + r/3, color);
            gfx_draw_line_aa(cx + r/2, cy - r/3, cx + r/2, cy + r/3, color);
            gfx_draw_line_aa(cx - r/2, cy, cx + r/2, cy, color);
            break;
            
        case ICON_HUD_WIFI:
            // WiFi waves (arcs approximated as concentric circles)
            gfx_draw_circle_filled(cx, cy + r/2, 2, color);
            gfx_draw_circle(cx, cy + r/2, r/3, color);
            gfx_draw_circle(cx, cy + r/2, (r*2)/3, color);
            gfx_draw_circle(cx, cy + r/2, r, color);
            break;
            
        case ICON_HUD_USER:
            // User avatar (Head and shoulders)
            gfx_draw_circle_aa(cx, cy - r/4, r/3, color);
            gfx_draw_line_aa(cx - r/2, cy + r/2, cx + r/2, cy + r/2, color);
            gfx_draw_line_aa(cx - r/2, cy + r/2, cx - r/3, cy + r/10, color);
            gfx_draw_line_aa(cx + r/2, cy + r/2, cx + r/3, cy + r/10, color);
            break;
            
        case ICON_HUD_OPTIMIZATION:
            // Speedometer dial
            gfx_draw_circle_aa(cx, cy + r/4, r, color);
            gfx_draw_line_aa(cx, cy + r/4, cx + r/2, cy - r/4, color); // pointer
            gfx_draw_circle_filled(cx, cy + r/4, 3, color);
            break;
            
        case ICON_HUD_CLEANING:
            // Broom/Sparkles
            gfx_draw_line_aa(cx - r/2, cy - r/2, cx + r/4, cy + r/4, color); // Handle
            gfx_draw_line_aa(cx + r/4, cy + r/4, cx + r/2, cy + r/6, color);
            gfx_draw_line_aa(cx + r/4, cy + r/4, cx + r/6, cy + r/2, color);
            gfx_draw_line_aa(cx + r/2, cy + r/6, cx + r/6, cy + r/2, color);
            break;
            
        case ICON_HUD_PERSONALIZE:
            // Palette / Theme
            gfx_draw_circle_aa(cx, cy, r*3/4, color);
            gfx_draw_circle_filled(cx - r/4, cy - r/4, 2, color);
            gfx_draw_circle_filled(cx + r/4, cy - r/4, 2, color);
            gfx_draw_circle_filled(cx - r/4, cy + r/4, 2, color);
            break;
            
        case ICON_HUD_PRIORITY:
            // Three levels indicator
            fb_fill_rect(cx - r/2, cy + r/6, r/4, r/3, color);
            fb_fill_rect(cx - r/10, cy - r/6, r/4, r*2/3, color);
            fb_fill_rect(cx + r/3, cy - r/2, r/4, r, color);
            break;
            
        case ICON_HUD_SEARCH:
            // Magnifying glass
            gfx_draw_circle_aa(cx - r/5, cy - r/5, r/2, color);
            gfx_draw_line_aa(cx + r/10, cy + r/10, cx + r*2/3, cy + r*2/3, color);
            break;
            
        case ICON_HUD_BELL:
            // Notification bell
            gfx_draw_line_aa(cx - r/2, cy + r/3, cx + r/2, cy + r/3, color);
            gfx_draw_line_aa(cx - r/2, cy + r/3, cx - r/3, cy - r/3, color);
            gfx_draw_line_aa(cx + r/2, cy + r/3, cx + r/3, cy - r/3, color);
            gfx_draw_circle_aa(cx, cy - r/3, r/3, color);
            gfx_draw_circle_filled(cx, cy + r/2, 2, color);
            break;
            
        default:
            gfx_draw_circle_filled(cx, cy, 3, color);
            break;
    }
}
