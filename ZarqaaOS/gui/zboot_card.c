/* Boot card (reference #boot-screen). See include/gui/zboot_card.h. */
#include "gui/zboot_card.h"
#include "gui/zpaint.h"
#include "gui/ztext.h"
#include "gui/zicons.h"
#include "gui/dirty_rect.h"
#include "drivers/framebuffer.h"

#define CARD_W 560
#define CARD_H 372
#define PAD    44

static zp_target_t g_t;
static ztext_target_t g_zt;
static zp_bitmap_t g_strip;       /* clean copy of the bar + stage strip */
static int g_sx, g_sy, g_sw, g_sh;
static int g_track_x, g_track_y, g_track_w, g_cx;
static int g_w, g_h;
static int g_ready;

static void card_mark(zp_target_t *t, float x, float y, float s)
{
    zp_rect_t b = zp_rect(x, y, s, s);
    zp_radii_t rad = zp_radii_uniform(34.0f);
    zp_paint_t p;
    zp_shadow_rrect(t, b, rad, 0.0f, 0.0f, 50.0f, 0.0f, ZP_ARGB(140, 96, 165, 250), 1);
    zp_stop_t g[2] = { { 0.0f, ZP_ARGB(242, 96, 165, 250) }, { 1.0f, ZP_ARGB(199, 139, 92, 246) } };
    zp_paint_linear_css(&p, b, 135.0f, g, 2);
    zp_fill_rrect(t, b, rad, &p);
    zp_stop_t h[2] = { { 0.0f, ZP_ARGB(117, 255, 255, 255) }, { 0.30f, ZP_ARGB(0, 255, 255, 255) } };
    zp_paint_radial_css(&p, b, 0.30f, 0.25f, h, 2);
    zp_fill_rrect(t, b, rad, &p);
    zp_inset_shadow_rrect(t, b, rad, 0.0f, 1.0f, ZP_ARGB(110, 255, 255, 255));
    float gs = s * 0.558f;
    zicons_render_glyph(t, ZI_BRAND, x + (s - gs) * 0.5f, y + (s - gs) * 0.5f, gs,
                        ZP_ARGB(255, 255, 255, 255), 1.45f / 24.0f * gs);
}

void zboot_card_init(void)
{
    g_w = fb_get_width();
    g_h = fb_get_height();
    if (g_w <= 0 || g_h <= 0) return;
    zp_target_init(&g_t, fb_get_backbuffer(), g_w, g_h, fb_get_pitch() / 4);
    ztext_target_init(&g_zt, fb_get_backbuffer(), g_w, g_h, fb_get_pitch());

    zp_paint_t p;
    /* radial-gradient(circle at center, rgba(30,64,175,.26), transparent 42%) on #030712 */
    zp_paint_solid(&p, ZP_ARGB(255, 3, 7, 18));
    zp_fill_rect(&g_t, zp_rect(0, 0, (float)g_w, (float)g_h), &p);
    zp_stop_t glow[2] = { { 0.0f, ZP_ARGB(66, 30, 64, 175) }, { 0.42f, ZP_ARGB(0, 30, 64, 175) } };
    zp_rect_t full = zp_rect(0, 0, (float)g_w, (float)g_h);
    zp_paint_radial_css(&p, full, 0.5f, 0.5f, glow, 2);
    zp_fill_rect(&g_t, full, &p);
    zp_dither_region(&g_t, full, 1, 0x5A17u);

    int cx = (g_w - CARD_W) / 2, cy = (g_h - CARD_H) / 2;
    g_cx = g_w / 2;
    zp_rect_t card = zp_rect((float)cx, (float)cy, CARD_W, CARD_H);
    zp_radii_t rad = zp_radii_uniform(34.0f);
    zp_shadow_rrect(&g_t, card, rad, 0.0f, 30.0f, 80.0f, 0.0f, ZP_ARGB(107, 0, 0, 0), 1);
    zp_stop_t sheen[2] = { { 0.0f, ZP_ARGB(41, 255, 255, 255) }, { 1.0f, ZP_ARGB(9, 255, 255, 255) } };
    zp_paint_linear_css(&p, card, 135.0f, sheen, 2);
    zp_fill_rrect(&g_t, card, rad, &p);
    zp_paint_solid(&p, ZP_ARGB(41, 255, 255, 255));
    zp_stroke_rrect(&g_t, card, rad, 1.0f, &p);
    zp_inset_shadow_rrect(&g_t, card, rad, 0.0f, 1.0f, ZP_ARGB(51, 255, 255, 255));

    int y = cy + 1 + PAD;
    card_mark(&g_t, (float)(g_cx - 52), (float)y, 104.0f);
    y += 104 + 22;

    const char *title = "Zarqaa OS";
    int ls = ZTEXT_LS(-2400);
    int tw = ztext_measure(ZTEXT_48_LIGHT, title, ls);
    int asc = ztext_ascent(ZTEXT_48_LIGHT), desc = ztext_descent(ZTEXT_48_LIGHT);
    ztext_draw(&g_zt, ZTEXT_48_LIGHT, g_cx - tw / 2, y + (58 - asc - desc) / 2 + asc, title,
               ZP_ARGB(255, 248, 251, 255), ls);
    y += 58 + 10;

    const char *cap = "A LIVING OPERATING ENVIRONMENT";
    int cls = ZTEXT_LS(1920);
    int cw = ztext_measure(ZTEXT_12_REGULAR, cap, cls);
    ztext_draw(&g_zt, ZTEXT_12_REGULAR, g_cx - cw / 2, y + 12, cap, ZP_ARGB(158, 228, 238, 255), cls);
    y += 15 + 30;

    g_track_x = cx + 1 + PAD;
    g_track_w = CARD_W - 2 - 2 * PAD;
    g_track_y = y;
    g_sx = g_track_x - 4;
    g_sy = g_track_y - 8;
    g_sw = g_track_w + 8;
    g_sh = 7 + 16 + 20 + 16;
    zp_bitmap_free(&g_strip);
    if (zp_bitmap_from_target(&g_strip, &g_t, g_sx, g_sy, g_sw, g_sh) != 0) g_strip.px = 0;
    g_ready = 1;
    dirty_rect_add(0, 0, g_w, g_h);
    zboot_card_set(0, "Igniting visual core\xE2\x80\xA6", 0);
}

void zboot_card_set(int percent, const char *stage, int is_error)
{
    if (!g_ready) return;
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    if (g_strip.px) zp_blit(&g_t, &g_strip, g_sx, g_sy, 255);

    zp_paint_t p;
    zp_rect_t track = zp_rect((float)g_track_x, (float)g_track_y, (float)g_track_w, 7.0f);
    zp_radii_t pill = zp_radii_uniform(3.5f);
    zp_paint_solid(&p, ZP_ARGB(26, 255, 255, 255));
    zp_fill_rrect(&g_t, track, pill, &p);
    zp_paint_solid(&p, ZP_ARGB(26, 255, 255, 255));
    zp_stroke_rrect(&g_t, track, pill, 1.0f, &p);

    int fw = (g_track_w - 2) * percent / 100;
    if (fw > 0) {
        zp_rect_t fill = zp_rect((float)(g_track_x + 1), (float)(g_track_y + 1), (float)fw, 5.0f);
        zp_stop_t st[3] = { { 0.0f, ZP_ARGB(255, 56, 189, 248) }, { 0.5f, ZP_ARGB(255, 129, 140, 248) },
                            { 1.0f, ZP_ARGB(255, 244, 114, 182) } };
        zp_paint_linear_css(&p, fill, 90.0f, st, 3);
        zp_fill_rrect(&g_t, fill, zp_radii_uniform(2.5f), &p);
    }

    if (stage) {
        int w = ztext_measure(ZTEXT_13_REGULAR, stage, 0);
        ztext_draw(&g_zt, ZTEXT_13_REGULAR, g_cx - w / 2, g_track_y + 7 + 16 + 14, stage,
                   is_error ? ZP_ARGB(235, 253, 164, 175) : ZP_ARGB(173, 255, 255, 255), 0);
    }
    dirty_rect_add(g_sx, g_sy, g_sw, g_sh);
    fb_swap();
}

void zboot_card_end(void)
{
    g_ready = 0;
    zp_bitmap_free(&g_strip);
    g_strip.px = 0;
}
