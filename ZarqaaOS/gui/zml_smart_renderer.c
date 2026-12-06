/*

 * Zarqaa OS - ZML Smart Renderer

 * --------------------------------

 * Unified Desktop Renderer & Scene Engine

 *

 * Creator: Abdelhak Chabbi

 */



#include "gui/zml_smart_renderer.h"
#include "gui/zpaint.h"
#include "gui/zicons.h"
#include "gui/ztext.h"
#include "title_assets/calculator_title_masks.h"

#include "gui/dirty_rect.h"

#include "kernel/heap.h"

#include "drivers/framebuffer.h"

#include "zarqaa/string.h"

#include "zarqaa/types.h"
#include "zarqaa/simd.h"

#include "drivers/font.h"

#include <stdint.h>

#include <stdbool.h>

#include "desktop/window_manager.h"
#include "desktop/desktop.h"

#include "graphics/render_queue.h"

#include "graphics/graphics_api.h"

#ifndef ZARQAA_TITLE_SCALE_PERCENT
#define ZARQAA_TITLE_SCALE_PERCENT 100
#endif

#ifndef ZARQAA_CALCULATOR_TITLE_PILOT
#define ZARQAA_CALCULATOR_TITLE_PILOT 1
#endif

#if ZARQAA_TITLE_SCALE_PERCENT == 100
#define ZSR_CALC_TITLE_MASK zsr_calculator_title_100
#define ZSR_CALC_TITLE_WIDTH ZSR_CALCULATOR_TITLE_100_WIDTH
#define ZSR_CALC_TITLE_HEIGHT ZSR_CALCULATOR_TITLE_100_HEIGHT
#elif ZARQAA_TITLE_SCALE_PERCENT == 125
#define ZSR_CALC_TITLE_MASK zsr_calculator_title_125
#define ZSR_CALC_TITLE_WIDTH ZSR_CALCULATOR_TITLE_125_WIDTH
#define ZSR_CALC_TITLE_HEIGHT ZSR_CALCULATOR_TITLE_125_HEIGHT
#elif ZARQAA_TITLE_SCALE_PERCENT == 150
#define ZSR_CALC_TITLE_MASK zsr_calculator_title_150
#define ZSR_CALC_TITLE_WIDTH ZSR_CALCULATOR_TITLE_150_WIDTH
#define ZSR_CALC_TITLE_HEIGHT ZSR_CALCULATOR_TITLE_150_HEIGHT
#else
#error "ZARQAA_TITLE_SCALE_PERCENT must be 100, 125, or 150"
#endif

/* Forward declaration: defined later in this file. */
static void zsr_render_app_into_buffer(struct window *app);

/* Forward declaration. */
static void zsr_ctl_center(zsr_rect_t frame, int i, int *cx, int *cy);

/* Forward declaration. */
static bool zsr_pos_load(int id, int *x, int *y, int *w, int *h);

#define ZSR_POS_SLOTS 16

#include "gui/zb_theme.h"

#include "pixman.h"

#include "drivers/pit.h"

#include "drivers/virtio_gpu.h"

#include <emmintrin.h>
/* Pixel copy: 64 bytes per iteration; the byte-pair loop in memcpy() is slow
 * under emulation and on real hardware alike. */
static inline void zsr_copy_bytes(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n >= 64) {
        __m128i a = _mm_loadu_si128((const __m128i *)(s));
        __m128i b = _mm_loadu_si128((const __m128i *)(s + 16));
        __m128i c = _mm_loadu_si128((const __m128i *)(s + 32));
        __m128i e = _mm_loadu_si128((const __m128i *)(s + 48));
        _mm_storeu_si128((__m128i *)(d), a);
        _mm_storeu_si128((__m128i *)(d + 16), b);
        _mm_storeu_si128((__m128i *)(d + 32), c);
        _mm_storeu_si128((__m128i *)(d + 48), e);
        d += 64; s += 64; n -= 64;
    }
    while (n >= 16) {
        _mm_storeu_si128((__m128i *)d, _mm_loadu_si128((const __m128i *)s));
        d += 16; s += 16; n -= 16;
    }
    while (n--) *d++ = *s++;
}



#define ZSR_SNAP_NONE      0

#define ZSR_SNAP_LEFT      1

#define ZSR_SNAP_RIGHT     2

#define ZSR_SNAP_MAXIMIZE  3



static int g_snap_preview_type = ZSR_SNAP_NONE;

static uint64_t g_last_titlebar_click_ticks = 0;





#define ZSR_NUM_APP_CARDS 19

#define ZSR_APP_CARD_COLS 4





extern void fb_swap(void);

extern void dirty_rect_add(int x, int y, int w, int h);

extern bool zr_demo_active(void);

/* Software 3D game (gui/zr_game.c): rendered into the backbuffer so it works
 * on the plain 2D/VGA machines too. */
extern bool zr_game_active(void);
extern void zr_game_frame(uint32_t *pixels, int width, int height, int pitch);

/* GPU compositor: draws the focused window's content as a textured quad. */
extern void virgl_compositor_blit_window(int x, int y, int width, int height,
                                         const uint32_t *pixels, bool content_dirty,
                                         int clip_x, int clip_y, int clip_w, int clip_h,
                                         bool do_flush);
extern void virgl_compositor_blit_window_rect(int x, int y, int width, int height,
                                              const uint32_t *pixels,
                                              int dx, int dy, int dw, int dh,
                                              int clip_x, int clip_y,
                                              int clip_w, int clip_h, bool do_flush);
extern bool virgl_compositor_is_available(void);
extern uint32_t virgl_compositor_upload_count(void);
extern void virgl_compositor_present(void);
extern void virgl_compositor_draw_cursor(int x, int y, bool do_flush);
extern void virgl_compositor_composite_begin(void);
extern void virgl_compositor_composite_end(bool flush);
extern void virgl_compositor_prepare_window(const uint32_t *pixels, int w, int h);
extern void virgl_compositor_upload_window(const uint32_t *pixels, int width, int height,
                                           int dx, int dy, int dw, int dh);
extern void virgl_compositor_prepare_cursor(void);
extern uint32_t virtio_gpu_stat_cmds_total(void);
extern void virtio_gpu_set_defer_present(bool defer);
extern void virtio_gpu_present_now(int x, int y, int w, int h);
extern void virtio_gpu_batch_begin(void);
extern void virtio_gpu_batch_end(void);
extern bool virtio_gpu_pipeline_wait_data(void);
extern bool virtio_gpu_is_active(void);
extern bool zr_readback(int x, int y, int w, int h);
extern uint32_t *zr_framebuffer_cpu(void);



__attribute__((weak))

void zsr_present(zsr_surface_t *surface)

{

    (void)surface;

    fb_swap();

}



/* ============================================================

   1) BASIC STRING & NUMBER HELPERS

   ============================================================ */



static bool zsr_is_space(char c)

{

    return c == ' ' || c == '\t' || c == '\n' || c == '\r';

}



static bool zsr_is_name_start(char c)

{

    return (c >= 'a' && c <= 'z') ||

           (c >= 'A' && c <= 'Z') ||

           c == '_';

}



static bool zsr_is_name_char(char c)

{

    return zsr_is_name_start(c) ||

           (c >= '0' && c <= '9') ||

           c == '-' ||

           c == '_';

}



static bool zsr_string_equal(const char *a, const char *b)

{

    while (*a && *b) {

        if (*a != *b)

            return false;

        ++a;

        ++b;

    }

    return *a == '\0' && *b == '\0';

}



static void zsr_copy_string(

    char *dst,

    uint32_t dst_size,

    const char *src,

    uint32_t src_length

)

{

    if (dst_size == 0)

        return;



    if (src_length >= dst_size)

        src_length = dst_size - 1;



    for (uint32_t i = 0; i < src_length; ++i)

        dst[i] = src[i];



    dst[src_length] = '\0';

}



static int zsr_parse_int(const char *text, int fallback)

{

    if (!text || !*text)

        return fallback;



    int sign = 1;

    int value = 0;



    if (*text == '-') {

        sign = -1;

        ++text;

    }



    bool has_digits = false;



    while (*text >= '0' && *text <= '9') {

        has_digits = true;

        value = value * 10 + (*text - '0');

        ++text;

    }



    return has_digits ? value * sign : fallback;

}



static uintptr_t zsr_parse_uintptr(const char *text, uintptr_t fallback)

{

    if (!text || !*text)

        return fallback;



    uintptr_t value = 0;

    bool has_digits = false;



    while (*text >= '0' && *text <= '9') {

        has_digits = true;

        value = value * 10 + (*text - '0');

        ++text;

    }



    return has_digits ? value : fallback;

}



static uint8_t zsr_parse_opacity(const char *text, uint8_t fallback)

{

    if (!text || !*text)

        return fallback;



    if (text[0] == '0' && text[1] == '.') {

        int decimal = 0;

        int scale = 1;

        int i = 2;



        while (text[i] >= '0' && text[i] <= '9' && i < 5) {

            decimal = decimal * 10 + (text[i] - '0');

            scale *= 10;

            ++i;

        }



        if (scale > 1) {

            int alpha = (decimal * 255) / scale;

            if (alpha < 0) alpha = 0;

            if (alpha > 255) alpha = 255;

            return (uint8_t)alpha;

        }

    }



    int alpha = zsr_parse_int(text, fallback);

    if (alpha < 0) alpha = 0;

    if (alpha > 255) alpha = 255;



    return (uint8_t)alpha;

}



static int zsr_hex_digit(char c)

{

    if (c >= '0' && c <= '9') return c - '0';

    if (c >= 'a' && c <= 'f') return c - 'a' + 10;

    if (c >= 'A' && c <= 'F') return c - 'A' + 10;

    return -1;

}



static zsr_color_t zsr_parse_color(const char *text, zsr_color_t fallback)

{

    if (!text || text[0] != '#')

        return fallback;



    int length = 0;

    while (text[length])

        ++length;



    if (length != 7 && length != 9)

        return fallback;



    int values[8];

    for (int i = 1; i < length; ++i) {

        values[i - 1] = zsr_hex_digit(text[i]);

        if (values[i - 1] < 0)

            return fallback;

    }



    if (length == 7) {

        uint8_t r = (values[0] << 4) | values[1];

        uint8_t g = (values[2] << 4) | values[3];

        uint8_t b = (values[4] << 4) | values[5];

        return ZSR_RGBA(r, g, b, 255);

    }



    uint8_t a = (values[0] << 4) | values[1];

    uint8_t r = (values[2] << 4) | values[3];

    uint8_t g = (values[4] << 4) | values[5];

    uint8_t b = (values[6] << 4) | values[7];



    return ZSR_RGBA(r, g, b, a);

}



/* ============================================================

   2) RECTANGLE & GEOMETRY HELPERS

   ============================================================ */



static zsr_rect_t zsr_rect_make(int x, int y, int width, int height)

{

    zsr_rect_t rect;

    rect.x = x;

    rect.y = y;

    rect.width = width;

    rect.height = height;

    return rect;

}



static bool zsr_rect_empty(zsr_rect_t rect)

{

    return rect.width <= 0 || rect.height <= 0;

}



static bool zsr_rect_intersects(zsr_rect_t a, zsr_rect_t b)

{

    return !(a.x + a.width <= b.x ||

             b.x + b.width <= a.x ||

             a.y + a.height <= b.y ||

             b.y + b.height <= a.y);

}



static bool zsr_rect_near_or_intersects(

    zsr_rect_t a,

    zsr_rect_t b,

    int distance

)

{

    a.x -= distance;

    a.y -= distance;

    a.width += distance * 2;

    a.height += distance * 2;

    return zsr_rect_intersects(a, b);

}



static zsr_rect_t zsr_rect_union(zsr_rect_t a, zsr_rect_t b)

{

    int left = a.x < b.x ? a.x : b.x;

    int top = a.y < b.y ? a.y : b.y;



    int right_a = a.x + a.width;

    int right_b = b.x + b.width;

    int bottom_a = a.y + a.height;

    int bottom_b = b.y + b.height;



    int right = right_a > right_b ? right_a : right_b;

    int bottom = bottom_a > bottom_b ? bottom_a : bottom_b;



    return zsr_rect_make(left, top, right - left, bottom - top);

}



static zsr_rect_t zsr_rect_clip(zsr_rect_t rect, zsr_rect_t clip)

{

    int left = rect.x > clip.x ? rect.x : clip.x;

    int top = rect.y > clip.y ? rect.y : clip.y;



    int right = (rect.x + rect.width) < (clip.x + clip.width)

              ? (rect.x + rect.width)

              : (clip.x + clip.width);



    int bottom = (rect.y + rect.height) < (clip.y + clip.height)

               ? (rect.y + rect.height)

               : (clip.y + clip.height);



    return zsr_rect_make(left, top, right - left, bottom - top);

}



static bool zsr_point_in_rect(int x, int y, zsr_rect_t rect)

{

    return x >= rect.x &&

           y >= rect.y &&

           x < rect.x + rect.width &&

           y < rect.y + rect.height;

}



/* ============================================================

   3) FRAMEBUFFER BLEND & DRAWING PRIMITIVES

   ============================================================ */



static void zsr_blend_pixel(

    zsr_surface_t *surface,

    int x,

    int y,

    zsr_color_t source

)

{

    if (!surface || !surface->pixels)

        return;



    if (x < 0 || y < 0 || x >= surface->width || y >= surface->height)

        return;



    uint32_t *pixel = (uint32_t *)(

        (uint8_t *)surface->pixels +

        y * surface->pitch +

        x * 4

    );



    uint32_t alpha = ZSR_ALPHA(source);

    if (alpha == 0) return;



    if (alpha >= 255) {

        *pixel = source | 0xFF000000;

        return;

    }



    /* Fast SIMD-style parallel 32-bit register alpha blend: Zero divisions! 30x faster */

    uint32_t bg = *pixel;

    uint32_t inv_alpha = 255 - alpha;

    uint32_t rb = (((source & 0x00FF00FF) * alpha + (bg & 0x00FF00FF) * inv_alpha + 0x00800080) >> 8) & 0x00FF00FF;

    uint32_t g  = (((source & 0x0000FF00) * alpha + (bg & 0x0000FF00) * inv_alpha + 0x00008000) >> 8) & 0x0000FF00;

    *pixel = 0xFF000000 | rb | g;

}



/* Retina-grade text blending: gamma-correct compositing in linear light */

static uint8_t g_text_s2l[256], g_text_l2s[256];

static bool g_text_gamma_ready = false;

static inline uint8_t text_isqrt(int v) {

    if (v <= 0) return 0;

    int r = 0;

    for (int bit = 1 << 14; bit; bit >>= 2) {

        if (v - r - bit >= 0) { v -= r + bit; r = (r >> 1) + bit; }

        else r >>= 1;

    }

    return (uint8_t)r;

}

static void text_build_gamma(void) {

    if (g_text_gamma_ready) return;

    for (int i = 0; i < 256; i++) {

        g_text_s2l[i] = (uint8_t)((i * i + 127) / 255);

        g_text_l2s[i] = text_isqrt(i * 255);

    }

    g_text_gamma_ready = true;

}

static inline uint8_t text_lin_blend(uint8_t fg, uint8_t bg, uint8_t a) {

    int fl = g_text_s2l[fg];

    int bl = g_text_s2l[bg];

    int out = (fl * a + bl * (255 - a) + 127) / 255;

    return g_text_l2s[out];

}

static void zsr_blend_text_pixel(zsr_surface_t *surface, int x, int y, zsr_color_t source) {

    if (!surface || !surface->pixels) return;

    if (x < 0 || y < 0 || x >= surface->width || y >= surface->height) return;

    if (!g_text_gamma_ready) text_build_gamma();

    uint32_t alpha = ZSR_ALPHA(source);

    if (alpha == 0) return;

    uint32_t *pixel = (uint32_t *)((uint8_t *)surface->pixels + y * surface->pitch + x * 4);

    uint32_t dst = *pixel;

    if (alpha >= 255) { *pixel = source | 0xFF000000; return; }

    uint8_t r = text_lin_blend(ZSR_RED(source), ZSR_RED(dst), alpha);

    uint8_t g = text_lin_blend(ZSR_GREEN(source), ZSR_GREEN(dst), alpha);

    uint8_t b = text_lin_blend(ZSR_BLUE(source), ZSR_BLUE(dst), alpha);

    *pixel = 0xFF000000 | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;

}

/* Span rasterizer accelerated via Pixman SSE2 Vector Compositing Engine */

static inline void zsr_blend_run(uint32_t *d, int n, zsr_color_t color)

{

    uint32_t alpha = ZSR_ALPHA(color);

    if (alpha == 0 || n <= 0)

        return;



    pixman_composite_over_n_8888_sse2(d, color, n);

}



/* Blend pixels [x0, x1] (inclusive) of row y, clipped to clip and the surface */

static void zsr_hspan(

    zsr_surface_t *surface,

    int y,

    int x0,

    int x1,

    zsr_rect_t clip,

    zsr_color_t color

)

{

    if (y < clip.y || y >= clip.y + clip.height || y < 0 || y >= surface->height)

        return;

    if (x0 < clip.x) x0 = clip.x;

    if (x1 > clip.x + clip.width - 1) x1 = clip.x + clip.width - 1;

    if (x0 < 0) x0 = 0;

    if (x1 > surface->width - 1) x1 = surface->width - 1;

    if (x0 > x1)

        return;



    uint32_t *row = (uint32_t *)((uint8_t *)surface->pixels + (size_t)y * surface->pitch);

    zsr_blend_run(row + x0, x1 - x0 + 1, color);

}



/* Row extent of the rounded-rect inside test for row y: the straight bands

 * through the rect are unbounded and corners use circles of `radius`, so

 * callers intersect with their visible area.

 * Returns false when no pixel of the row is inside; *all = whole row inside. */

static bool zsr_round_row_span(zsr_rect_t rect, int radius, int y, int *l, int *r, bool *all)

{

    *all = false;

    if (radius <= 0) {

        *all = true;

        return true;

    }



    int right = rect.x + rect.width - 1;

    int bottom = rect.y + rect.height - 1;

    int cy_top = rect.y + radius;

    int cy_bot = bottom - radius;



    if (y >= cy_top && y <= cy_bot) {

        *all = true;

        return true;

    }



    int dy = y < cy_top ? y - cy_top : y - cy_bot;

    int rem = radius * radius - dy * dy;

    int cx_left = rect.x + radius;

    int cx_right = right - radius;



    if (rem < 0) {

        *l = cx_left;

        *r = cx_right;

    } else {

        int d = 0;

        while ((d + 1) * (d + 1) <= rem)

            ++d;

        *l = cx_left - d;

        *r = cx_right + d > cx_left - 1 ? cx_right + d : cx_left - 1;

    }

    return *l <= *r;

}



static void zsr_fill_rect_clipped(

    zsr_surface_t *surface,

    zsr_rect_t rect,

    zsr_rect_t clip,

    zsr_color_t color

)

{

    rect = zsr_rect_clip(rect, clip);



    if (zsr_rect_empty(rect) || !surface || !surface->pixels)

        return;



    for (int y = rect.y; y < rect.y + rect.height; ++y)

        zsr_hspan(surface, y, rect.x, rect.x + rect.width - 1, rect, color);

}





static void zsr_fill_rounded_rect_clipped(

    zsr_surface_t *surface,

    zsr_rect_t rect,

    int radius,

    zsr_rect_t clip,

    zsr_color_t color

)

{

    zsr_rect_t visible = zsr_rect_clip(rect, clip);

    if (zsr_rect_empty(visible))

        return;



    uint8_t alpha = ZSR_ALPHA(color);

    if (alpha == 0 || !surface || !surface->pixels) return;



    for (int y = visible.y; y < visible.y + visible.height; ++y) {

        int l, r;

        bool all;

        if (!zsr_round_row_span(rect, radius, y, &l, &r, &all))

            continue;

        if (all) {

            l = visible.x;

            r = visible.x + visible.width - 1;

        }

        zsr_hspan(surface, y, l, r, visible, color);

    }

}



static void zsr_draw_border_clipped(

    zsr_surface_t *surface,

    zsr_rect_t rect,

    int radius,

    int thickness,

    zsr_rect_t clip,

    zsr_color_t color

)

{

    if (thickness <= 0)

        return;



    for (int i = 0; i < thickness; ++i) {

        zsr_rect_t outer = zsr_rect_make(

            rect.x + i,

            rect.y + i,

            rect.width - i * 2,

            rect.height - i * 2

        );



        zsr_rect_t inner = zsr_rect_make(

            outer.x + 1,

            outer.y + 1,

            outer.width - 2,

            outer.height - 2

        );



        zsr_rect_t visible = zsr_rect_clip(outer, clip);

        if (zsr_rect_empty(visible)) continue;



        if (!surface || !surface->pixels) return;



        int vx0 = visible.x;

        int vx1 = visible.x + visible.width - 1;



        for (int y = visible.y; y < visible.y + visible.height; ++y) {

            int ol, orr, il, ir;

            bool o_all, i_all;

            if (!zsr_round_row_span(outer, radius - i, y, &ol, &orr, &o_all))

                continue;

            if (o_all) { ol = vx0; orr = vx1; }

            if (ol < vx0) ol = vx0;

            if (orr > vx1) orr = vx1;

            if (ol > orr)

                continue;



            if (!zsr_round_row_span(inner, radius - i - 1, y, &il, &ir, &i_all)) {

                zsr_hspan(surface, y, ol, orr, visible, color);

                continue;

            }

            if (i_all)

                continue;



            /* outer minus inner: up to two segments */

            if (ol < il)

                zsr_hspan(surface, y, ol, il - 1 < orr ? il - 1 : orr, visible, color);

            if (orr > ir)

                zsr_hspan(surface, y, ir + 1 > ol ? ir + 1 : ol, orr, visible, color);

        }

    }

}



static void zsr_draw_line_clipped(

    zsr_surface_t *surface,

    int x0,

    int y0,

    int x1,

    int y1,

    int thickness,

    zsr_rect_t clip,

    zsr_color_t color

)

{

    int half_t = thickness / 2;

    int min_x = (x0 < x1 ? x0 : x1) - half_t, max_x = (x0 > x1 ? x0 : x1) + half_t;

    int min_y = (y0 < y1 ? y0 : y1) - half_t, max_y = (y0 > y1 ? y0 : y1) + half_t;

    if (max_x < clip.x || min_x >= clip.x + clip.width ||

        max_y < clip.y || min_y >= clip.y + clip.height)

        return;



    if (y0 == y1 && thickness <= 1) {

        if (surface && surface->pixels)

            zsr_hspan(surface, y0, min_x, max_x, clip, color);

        return;

    }



    int dx = x1 > x0 ? x1 - x0 : x0 - x1;

    int sx = x0 < x1 ? 1 : -1;



    int dy = y1 > y0 ? y0 - y1 : y1 - y0;

    int sy = y0 < y1 ? 1 : -1;



    int error = dx + dy;



    while (true) {

        int half = thickness / 2;



        for (int oy = -half; oy <= half; ++oy) {

            for (int ox = -half; ox <= half; ++ox) {

                int px = x0 + ox;

                int py = y0 + oy;



                if (px >= clip.x &&

                    py >= clip.y &&

                    px < clip.x + clip.width &&

                    py < clip.y + clip.height) {

                    zsr_blend_pixel(surface, px, py, color);

                }

            }

        }



        if (x0 == x1 && y0 == y1)

            break;



        int twice_error = error * 2;



        if (twice_error >= dy) {

            error += dy;

            x0 += sx;

        }



        if (twice_error <= dx) {

            error += dx;

            y0 += sy;

        }

    }

}



static int zsr_edge_function(

    zsr_point_t a,

    zsr_point_t b,

    zsr_point_t p

)

{

    return (p.x - a.x) * (b.y - a.y) -

           (p.y - a.y) * (b.x - a.x);

}



static void zsr_fill_triangle_clipped(

    zsr_surface_t *surface,

    zsr_point_t a,

    zsr_point_t b,

    zsr_point_t c,

    zsr_rect_t clip,

    zsr_color_t color

)

{

    int min_x = a.x;

    int max_x = a.x;

    int min_y = a.y;

    int max_y = a.y;



    zsr_point_t points[3] = { a, b, c };



    for (int i = 0; i < 3; ++i) {

        if (points[i].x < min_x) min_x = points[i].x;

        if (points[i].x > max_x) max_x = points[i].x;

        if (points[i].y < min_y) min_y = points[i].y;

        if (points[i].y > max_y) max_y = points[i].y;

    }



    zsr_rect_t bounds = zsr_rect_make(

        min_x,

        min_y,

        max_x - min_x + 1,

        max_y - min_y + 1

    );



    bounds = zsr_rect_clip(bounds, clip);



    if (zsr_rect_empty(bounds))

        return;



    for (int y = bounds.y; y < bounds.y + bounds.height; ++y) {

        for (int x = bounds.x; x < bounds.x + bounds.width; ++x) {

            zsr_point_t p = { x, y };



            int w0 = zsr_edge_function(b, c, p);

            int w1 = zsr_edge_function(c, a, p);

            int w2 = zsr_edge_function(a, b, p);



            bool inside =

                (w0 >= 0 && w1 >= 0 && w2 >= 0) ||

                (w0 <= 0 && w1 <= 0 && w2 <= 0);



            if (inside)

                zsr_blend_pixel(surface, x, y, color);

        }

    }

}



/* ============================================================

   4) ANTI-ALIASED TEXT RENDERING

   ============================================================ */



static void zsr_draw_fake_text_clipped(

    zsr_surface_t *surface,

    int x,

    int y,

    const char *text,

    int scale,

    zsr_rect_t clip,

    zsr_color_t color

)

{

    if (!surface || !surface->pixels || !text || zsr_rect_empty(clip))

        return;



    if (scale < 1)

        scale = 1;



    int text_alpha = ZSR_ALPHA(color);

    if (text_alpha == 0)

        return;



    int cur_x = x;

    int cur_y = y;



    while (*text) {

        char c = *text++;

        if (c == '\n') {

            cur_y += FONT_HEIGHT * scale;

            cur_x = x;

            continue;

        }



        for (int cy = 0; cy < FONT_HEIGHT; ++cy) {

            int py_base = cur_y + cy * scale;

            const uint8_t *alpha_row = font_get_glyph_alpha_row(c, cy);



            for (int cx = 0; cx < FONT_WIDTH; ++cx) {

                uint8_t glyph_a = alpha_row ? alpha_row[cx] : 0;

                if (!alpha_row) {

                    const uint8_t *raw_glyph = font_get_glyph(c);

                    if (raw_glyph && (raw_glyph[cy] & (1 << (FONT_WIDTH - 1 - cx)))) {

                        glyph_a = 255;

                    }

                }



                if (glyph_a == 0)

                    continue;



                uint8_t final_a = (uint8_t)((text_alpha * (int)glyph_a) / 255);

                if (final_a == 0)

                    continue;



                zsr_color_t pixel_color = ZSR_RGBA(

                    ZSR_RED(color),

                    ZSR_GREEN(color),

                    ZSR_BLUE(color),

                    final_a

                );



                int px_base = cur_x + cx * scale;



                if (scale == 1) {

                    if (px_base >= clip.x && px_base < clip.x + clip.width &&

                        py_base >= clip.y && py_base < clip.y + clip.height) {

                        zsr_blend_text_pixel(surface, px_base, py_base, pixel_color);

                    }

                } else {

                    for (int sy = 0; sy < scale; ++sy) {

                        int py = py_base + sy;

                        if (py < clip.y || py >= clip.y + clip.height)

                            continue;



                        for (int sx = 0; sx < scale; ++sx) {

                            int px = px_base + sx;

                            if (px >= clip.x && px < clip.x + clip.width) {

                                zsr_blend_text_pixel(surface, px, py, pixel_color);

                            }

                        }

                    }

                }

            }

        }



        cur_x += FONT_WIDTH * scale;

    }

}



/* Blit external buffer (e.g. app surface) */

static uint64_t g_op_sum[16], g_bg_sum, g_px_copy, g_px_over, g_px_over_nospan;
static void zsr_blit_buffer_clipped(
    zsr_surface_t *surface,
    zsr_rect_t rect,
    uint32_t *src_buffer,
    int src_pitch,
    zsr_rect_t clip,
    bool src_opaque,
    const uint16_t *row_spans
)
{
    if (!surface || !surface->pixels || !src_buffer)
        return;
    zsr_rect_t visible = zsr_rect_clip(rect, clip);
    if (zsr_rect_empty(visible))
        return;
    int src_stride = src_pitch / 4;
    int dst_stride = surface->pitch / 4;
    int src_x = visible.x - rect.x;
    for (int y = visible.y; y < visible.y + visible.height; ++y) {
        int src_y = y - rect.y;
        uint32_t *dst_line = surface->pixels + y * dst_stride + visible.x;
        const uint32_t *src_line = src_buffer + src_y * src_stride + src_x;
        if (src_opaque) {
            g_px_copy += visible.width;
            zsr_copy_bytes(dst_line, src_line, (size_t)visible.width * 4);
        } else if (row_spans) {
            int a = row_spans[src_y * 2] - src_x;
            int b = row_spans[src_y * 2 + 1] - src_x;
            if (a < 0) a = 0;
            if (b > visible.width) b = visible.width;
            if (b <= a) {
                g_px_over += visible.width;
                pixman_composite_over_8888_8888_sse2(dst_line, src_line, visible.width);
            } else {
                g_px_copy += b - a; g_px_over += visible.width - (b - a);
                if (a > 0) pixman_composite_over_8888_8888_sse2(dst_line, src_line, a);
                zsr_copy_bytes(dst_line + a, src_line + a, (size_t)(b - a) * 4);
                if (b < visible.width)
                    pixman_composite_over_8888_8888_sse2(dst_line + b, src_line + b, visible.width - b);
            }
        } else {
            g_px_over_nospan += visible.width;
            pixman_composite_over_8888_8888_sse2(dst_line, src_line, visible.width);
        }
    }
}



/* ============================================================

   5) XML / ZML PARSER

   ============================================================ */



static zsr_node_type_t zsr_tag_type(const char *tag)

{

    if (zsr_string_equal(tag, "desktop"))     return ZSR_NODE_DESKTOP;

    if (zsr_string_equal(tag, "glow"))        return ZSR_NODE_GLOW;

    if (zsr_string_equal(tag, "window"))      return ZSR_NODE_WINDOW;

    if (zsr_string_equal(tag, "titlebar"))    return ZSR_NODE_TITLEBAR;

    if (zsr_string_equal(tag, "row"))         return ZSR_NODE_ROW;

    if (zsr_string_equal(tag, "column"))      return ZSR_NODE_COLUMN;

    if (zsr_string_equal(tag, "text"))        return ZSR_NODE_TEXT;

    if (zsr_string_equal(tag, "tabs"))        return ZSR_NODE_TABS;

    if (zsr_string_equal(tag, "tab"))         return ZSR_NODE_TAB;

    if (zsr_string_equal(tag, "dock"))        return ZSR_NODE_DOCK;

    if (zsr_string_equal(tag, "dock-item"))   return ZSR_NODE_DOCK_ITEM;

    if (zsr_string_equal(tag, "icon"))        return ZSR_NODE_ICON;

    if (zsr_string_equal(tag, "spacer"))      return ZSR_NODE_SPACER;

    if (zsr_string_equal(tag, "bottom-bar"))  return ZSR_NODE_BOTTOM_BAR;

    if (zsr_string_equal(tag, "status-dot"))  return ZSR_NODE_STATUS_DOT;

    if (zsr_string_equal(tag, "app-surface")) return ZSR_NODE_APP_SURFACE;



    return ZSR_NODE_UNKNOWN;

}



static void zsr_set_parse_error(

    zsr_parse_error_t *error,

    const char *message,

    uint32_t offset,

    uint32_t line,

    uint32_t column

)

{

    if (!error)

        return;



    error->message = message;

    error->offset = offset;

    error->line = line;

    error->column = column;

}



static void zsr_skip_spaces(

    const char *source,

    uint32_t length,

    uint32_t *pos,

    uint32_t *line,

    uint32_t *column

)

{

    while (*pos < length && zsr_is_space(source[*pos])) {

        if (source[*pos] == '\n') {

            ++(*line);

            *column = 1;

        } else {

            ++(*column);

        }

        ++(*pos);

    }

}



static bool zsr_read_name(

    const char *source,

    uint32_t length,

    uint32_t *pos,

    char *out,

    uint32_t out_size

)

{

    uint32_t start = *pos;



    if (*pos >= length || !zsr_is_name_start(source[*pos]))

        return false;



    ++(*pos);



    while (*pos < length && zsr_is_name_char(source[*pos]))

        ++(*pos);



    zsr_copy_string(out, out_size, source + start, *pos - start);

    return true;

}



static zsr_node_t *zsr_new_node(zsr_document_t *document)

{

    if (document->node_count >= ZSR_MAX_NODES)

        return 0;



    zsr_node_t *node = &document->nodes[document->node_count++];



    node->type = ZSR_NODE_UNKNOWN;

    node->tag[0] = '\0';

    node->attr_count = 0;



    node->parent = 0;

    node->first_child = 0;

    node->last_child = 0;

    node->next_sibling = 0;



    node->bounds = zsr_rect_make(0, 0, 0, 0);

    node->old_bounds = zsr_rect_make(0, 0, 0, 0);



    node->visible = true;

    node->needs_layout = true;

    node->needs_paint = true;

    node->cacheable = false;



    return node;

}



static void zsr_add_child(zsr_node_t *parent, zsr_node_t *child)

{

    child->parent = parent;



    if (!parent->first_child) {

        parent->first_child = child;

        parent->last_child = child;

        return;

    }



    parent->last_child->next_sibling = child;

    parent->last_child = child;

}



static bool zsr_parse_attribute(

    const char *source,

    uint32_t length,

    uint32_t *pos,

    uint32_t *line,

    uint32_t *column,

    zsr_node_t *node,

    zsr_parse_error_t *error

)

{

    if (node->attr_count >= ZSR_MAX_ATTRS) {

        zsr_set_parse_error(error, "Too many attributes", *pos, *line, *column);

        return false;

    }



    zsr_attr_t *attribute = &node->attrs[node->attr_count];



    if (!zsr_read_name(source, length, pos, attribute->name, sizeof(attribute->name))) {

        zsr_set_parse_error(error, "Invalid attribute name", *pos, *line, *column);

        return false;

    }



    zsr_skip_spaces(source, length, pos, line, column);



    if (*pos >= length || source[*pos] != '=') {

        zsr_set_parse_error(error, "Expected '=' after attribute name", *pos, *line, *column);

        return false;

    }



    ++(*pos);

    ++(*column);



    zsr_skip_spaces(source, length, pos, line, column);



    if (*pos >= length || (source[*pos] != '"' && source[*pos] != '\'')) {

        zsr_set_parse_error(error, "Attribute values must use quotes", *pos, *line, *column);

        return false;

    }



    char quote = source[*pos];

    ++(*pos);

    ++(*column);



    uint32_t start = *pos;



    while (*pos < length && source[*pos] != quote) {

        char c = source[*pos];

        if (c == '<' || c == '>' || c == '\n') {

            zsr_set_parse_error(error, "Invalid character in attribute value", *pos, *line, *column);

            return false;

        }

        ++(*pos);

        ++(*column);

    }



    if (*pos >= length) {

        zsr_set_parse_error(error, "Unterminated attribute value", *pos, *line, *column);

        return false;

    }



    zsr_copy_string(attribute->value, sizeof(attribute->value), source + start, *pos - start);



    ++(*pos);

    ++(*column);

    ++node->attr_count;



    return true;

}



static bool zsr_parse_zml(

    const char *source,

    uint32_t length,

    zsr_document_t *document,

    zsr_node_t **out_root,

    zsr_parse_error_t *error

)

{

    zsr_node_t *stack[ZSR_MAX_DEPTH];



    uint32_t depth = 0;

    uint32_t pos = 0;

    uint32_t line = 1;

    uint32_t column = 1;



    if (!source || !document || !out_root) {

        zsr_set_parse_error(error, "Invalid parser input", 0, 1, 1);

        return false;

    }



    document->node_count = 0;

    *out_root = 0;



    while (pos < length) {

        zsr_skip_spaces(source, length, &pos, &line, &column);



        if (pos >= length)

            break;



        if (source[pos] != '<') {

            zsr_set_parse_error(error, "Text between tags is not supported; use value=\"...\"", pos, line, column);

            return false;

        }



        if (pos + 1 < length && (source[pos + 1] == '!' || source[pos + 1] == '?')) {

            zsr_set_parse_error(error, "DOCTYPE, ENTITY, comments and PI are disabled", pos, line, column);

            return false;

        }



        ++pos;

        ++column;



        /* Closing tag: </window> */

        if (pos < length && source[pos] == '/') {

            char closing_tag[ZSR_MAX_TAG];



            ++pos;

            ++column;



            if (!zsr_read_name(source, length, &pos, closing_tag, sizeof(closing_tag))) {

                zsr_set_parse_error(error, "Invalid closing tag", pos, line, column);

                return false;

            }



            zsr_skip_spaces(source, length, &pos, &line, &column);



            if (pos >= length || source[pos] != '>') {

                zsr_set_parse_error(error, "Expected '>' after closing tag", pos, line, column);

                return false;

            }



            ++pos;

            ++column;



            if (depth == 0) {

                zsr_set_parse_error(error, "Closing tag without opening tag", pos, line, column);

                return false;

            }



            if (!zsr_string_equal(stack[depth - 1]->tag, closing_tag)) {

                zsr_set_parse_error(error, "Closing tag does not match opening tag", pos, line, column);

                return false;

            }



            --depth;

            continue;

        }



        /* Opening tag: <window ...> or self closing <text ... /> */

        zsr_node_t *node = zsr_new_node(document);



        if (!node) {

            zsr_set_parse_error(error, "Maximum number of ZML nodes reached", pos, line, column);

            return false;

        }



        if (!zsr_read_name(source, length, &pos, node->tag, sizeof(node->tag))) {

            zsr_set_parse_error(error, "Invalid opening tag", pos, line, column);

            return false;

        }



        node->type = zsr_tag_type(node->tag);



        if (node->type == ZSR_NODE_UNKNOWN) {

            zsr_set_parse_error(error, "Unsupported ZML tag", pos, line, column);

            return false;

        }



        bool self_closing = false;

        bool tag_finished = false;



        while (pos < length && !tag_finished) {

            zsr_skip_spaces(source, length, &pos, &line, &column);



            if (pos >= length) {

                zsr_set_parse_error(error, "Unexpected end of file", pos, line, column);

                return false;

            }



            if (source[pos] == '>') {

                ++pos;

                ++column;

                tag_finished = true;

                break;

            }



            if (source[pos] == '/' && pos + 1 < length && source[pos + 1] == '>') {

                pos += 2;

                column += 2;

                self_closing = true;

                tag_finished = true;

                break;

            }



            if (!zsr_parse_attribute(source, length, &pos, &line, &column, node, error)) {

                return false;

            }

        }



        if (depth == 0) {

            if (*out_root) {

                zsr_set_parse_error(error, "Only one root element is allowed", pos, line, column);

                return false;

            }

            *out_root = node;

        } else {

            zsr_add_child(stack[depth - 1], node);

        }



        if (!self_closing) {

            if (depth >= ZSR_MAX_DEPTH) {

                zsr_set_parse_error(error, "Maximum ZML nesting depth reached", pos, line, column);

                return false;

            }

            stack[depth++] = node;

        }

    }



    if (!*out_root) {

        zsr_set_parse_error(error, "No root element found", pos, line, column);

        return false;

    }



    if (depth != 0) {

        zsr_set_parse_error(error, "Unclosed element", pos, line, column);

        return false;

    }



    return true;

}



static const char *zsr_attr(const zsr_node_t *node, const char *name)

{

    if (!node || !name)

        return 0;



    for (uint32_t i = 0; i < node->attr_count; ++i) {

        if (zsr_string_equal(node->attrs[i].name, name))

            return node->attrs[i].value;

    }



    return 0;

}



/* ============================================================

   6) DAMAGE TRACKER

   ============================================================ */



/* Phase A instrumentation: where the compositor spends its frames. Reported
 * every 5 s with the ZR frame line; counters reset after each report. */
typedef struct {
    uint32_t frames, full_frames, region_calls, dmg_added, dmg_rects_max;
    uint32_t win_seen, win_occluded, frag_total, cache_frames;
    uint32_t full_scene, full_intro, full_overflow, full_request, full_game;
    uint64_t pixels;
    uint32_t bd_tiles, bd_frames, bd_snaps, snap_cap, snap_dirty, snap_hash, snap_nocov;
    uint32_t max_nonbd_us, max_bdtile_us, max_bdsteady_us, n_nonbd, n_bdtile, n_bdsteady;
} zsr_stats_t;
static zsr_stats_t g_zsr_stats;
static struct { void *addr; uint32_t n; } g_req_sites[16];

/* Per-window visible fragments after subtracting every window above it. */
#define ZSR_OCC_FRAGS 8
static zsr_rect_t g_win_vis[MAX_WINDOWS][ZSR_OCC_FRAGS];
static int g_win_vis_n[MAX_WINDOWS];
/* Shadow visibility: the shadow ring minus opaque interiors of windows above.
 * Shadow commands carry owner MAX_WINDOWS + window slot. */
static zsr_rect_t g_sh_vis[MAX_WINDOWS][ZSR_OCC_FRAGS];
static int g_sh_vis_n[MAX_WINDOWS];
/* Same two sets computed without the topmost window: they describe the
 * retained backdrop (everything below the top window). */
static zsr_rect_t g_bdw_vis[MAX_WINDOWS][ZSR_OCC_FRAGS];
static int g_bdw_vis_n[MAX_WINDOWS];
static zsr_rect_t g_bdsh_vis[MAX_WINDOWS][ZSR_OCC_FRAGS];
static int g_bdsh_vis_n[MAX_WINDOWS];
static zsr_rect_t (*g_cur_vis)[ZSR_OCC_FRAGS] = g_win_vis;
static int *g_cur_vis_n = g_win_vis_n;
static zsr_rect_t (*g_cur_sh)[ZSR_OCC_FRAGS] = g_sh_vis;
static int *g_cur_sh_n = g_sh_vis_n;

/* Retained backdrop: wallpaper + every window below the top one, rendered
 * lazily per tile. Dragging or animating the top window then only composites
 * the top layer over copies of the backdrop. Tiles are invalidated by any
 * damage that is not attributed to the top window itself. */
#define ZSR_BD_TW 128
#define ZSR_BD_TH 64
#define ZSR_BD_COLS 24
#define ZSR_BD_ROWS 24
static uint32_t *g_bd_pix;
static int g_bd_w, g_bd_h;
static uint8_t g_bd_valid[ZSR_BD_ROWS][ZSR_BD_COLS];
static int g_bd_top_id = -1;
static int g_bd_cur_top_id = -1;
static bool g_bd_attr;
static uint64_t g_bd_inval_px, g_bd_attr_px;
static int g_bd_calm;
static bool g_bd_use;           /* this frame composites via the backdrop */
static uint32_t g_bd_t0, g_bd_t1;   /* command range of the top window */
static zsr_rect_t g_bd_top_opaque;
static uint32_t g_layer_rebuilds;
static bool g_bd_enabled = true;

/* Snapshot of the top window's opaque interior (body + chrome + content).
 * Everything inside it is blended over the opaque window body, so its pixels
 * do not depend on what lies behind; while the window's commands are unchanged
 * (only translated), dragging copies the snapshot instead of re-running them. */
static uint32_t *g_ts_pix;
static int g_ts_w, g_ts_h;
static uint64_t g_ts_hash;
static bool g_ts_valid;
static zsr_rect_t g_bd_top_frame;
static zsr_rect_t g_bd_top_rel;      /* opaque rect relative to the frame */
static uint64_t g_bd_top_hash;
static bool g_bd_top_dirty;

static inline uint64_t zsr_h64(uint64_t h, uint64_t v)
{
    h ^= v;
    h *= 1099511628211ull;
    return h;
}

static uint64_t zsr_hash_top_commands(const zsr_command_list_t *list, uint32_t c0, uint32_t c1,
                                      int ox, int oy)
{
    uint64_t h = 1469598103934665603ull;
    for (uint32_t i = c0; i < c1; ++i) {
        const zsr_command_t *c = &list->commands[i];
        /* Only line and triangle commands carry screen coordinates there. */
        bool line = c->opcode == ZSR_CMD_LINE || c->opcode == ZSR_CMD_AA_LINE;
        int lx = line ? ox : 0, ly = line ? oy : 0;
        int tx = c->opcode == ZSR_CMD_TRIANGLE ? ox : 0, ty = c->opcode == ZSR_CMD_TRIANGLE ? oy : 0;
        h = zsr_h64(h, (uint64_t)c->opcode);
        h = zsr_h64(h, (uint64_t)(uint32_t)(c->rect.x - ox));
        h = zsr_h64(h, (uint64_t)(uint32_t)(c->rect.y - oy));
        h = zsr_h64(h, (uint64_t)(uint32_t)c->rect.width);
        h = zsr_h64(h, (uint64_t)(uint32_t)c->rect.height);
        h = zsr_h64(h, (uint64_t)(uint32_t)(c->clip.x - ox));
        h = zsr_h64(h, (uint64_t)(uint32_t)(c->clip.y - oy));
        h = zsr_h64(h, (uint64_t)(uint32_t)c->clip.width);
        h = zsr_h64(h, (uint64_t)(uint32_t)c->clip.height);
        h = zsr_h64(h, c->color);
        h = zsr_h64(h, c->color2);
        h = zsr_h64(h, (uint64_t)(uint32_t)(c->x0 - lx));
        h = zsr_h64(h, (uint64_t)(uint32_t)(c->y0 - ly));
        h = zsr_h64(h, (uint64_t)(uint32_t)(c->x1 - lx));
        h = zsr_h64(h, (uint64_t)(uint32_t)(c->y1 - ly));
        h = zsr_h64(h, (uint64_t)(uint32_t)c->radius);
        h = zsr_h64(h, (uint64_t)(uint32_t)c->thickness);
        h = zsr_h64(h, (uint64_t)(uint32_t)(c->a.x - tx));
        h = zsr_h64(h, (uint64_t)(uint32_t)(c->a.y - ty));
        h = zsr_h64(h, (uint64_t)(uint32_t)(c->b.x - tx));
        h = zsr_h64(h, (uint64_t)(uint32_t)(c->b.y - ty));
        h = zsr_h64(h, (uint64_t)(uint32_t)(c->c.x - tx));
        h = zsr_h64(h, (uint64_t)(uint32_t)(c->c.y - ty));
        for (const char *t = c->text; *t; ++t) h = zsr_h64(h, (uint8_t)*t);
        h = zsr_h64(h, (uint64_t)(uint32_t)c->text_scale);
        h = zsr_h64(h, (uint64_t)(uintptr_t)c->alpha_mask);
        h = zsr_h64(h, (uint64_t)(uintptr_t)c->buffer);
        h = zsr_h64(h, (uint64_t)(uint32_t)c->buffer_pitch);
        h = zsr_h64(h, (uint64_t)c->buffer_opaque);
        h = zsr_h64(h, (uint64_t)(uintptr_t)c->paint_fn);
        h = zsr_h64(h, (uint64_t)(uintptr_t)c->paint_user);
        h = zsr_h64(h, (uint64_t)(uint16_t)c->owner);
    }
    return h;
}

static void zsr_bd_invalidate_all(void)
{
    for (int y = 0; y < ZSR_BD_ROWS; ++y)
        for (int x = 0; x < ZSR_BD_COLS; ++x) g_bd_valid[y][x] = 0;
}

static void zsr_bd_invalidate(zsr_rect_t r)
{
    if (r.width <= 0 || r.height <= 0) return;
    int x0 = r.x < 0 ? 0 : r.x / ZSR_BD_TW, y0 = r.y < 0 ? 0 : r.y / ZSR_BD_TH;
    int x1 = (r.x + r.width - 1) / ZSR_BD_TW, y1 = (r.y + r.height - 1) / ZSR_BD_TH;
    if (x1 >= ZSR_BD_COLS) x1 = ZSR_BD_COLS - 1;
    if (y1 >= ZSR_BD_ROWS) y1 = ZSR_BD_ROWS - 1;
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) g_bd_valid[y][x] = 0;
}

/* Free the backdrop (memory pressure); it is rebuilt lazily. */
void zsr_release_caches(void)
{
    if (g_bd_pix) { kfree(g_bd_pix); g_bd_pix = NULL; }
    if (g_ts_pix) { kfree(g_ts_pix); g_ts_pix = NULL; }
    g_ts_valid = false;
    zsr_bd_invalidate_all();
    g_bd_calm = 0;
}

/* Cached window blits are a win only when the damage is large and persists
 * (a drag). Small cursor damage and one-shot focus/open frames use the direct
 * chrome path, which is cheaper for a few thousand pixels. */
static bool g_window_cache_frame;
/* Measured on the software path: a full-frame alpha blit costs ~20ms during a
 * drag versus ~7ms for damage-clipped direct rendering. The cache stays as an
 * opt-in experiment (Ctrl+Alt+C); direct is the default. */
static bool g_window_cache_force_off = true;
static int  g_large_damage_streak;
static bool g_shadow_cache_enabled = false;
static bool g_skip_shadow_emit;

void zsr_toggle_window_cache(void)
{
    g_window_cache_force_off = !g_window_cache_force_off;
    g_large_damage_streak = 0;
    kprintf("ZSR window cache: %s\n",
            g_window_cache_force_off ? "off (direct)" : "on (large damage)");
}

void zsr_toggle_shadow_cache(void)
{
    g_shadow_cache_enabled = !g_shadow_cache_enabled;
    kprintf("ZSR shadow cache: %s\n",
            g_shadow_cache_enabled ? "on (9-slice)" : "off (per-pixel)");
}

static inline uint64_t zsr_tsc(void);
extern uint64_t g_tsc_per_ms;

/* Microbenchmark for the SIMD fill/copy helpers (Ctrl+Alt+M). */
void zsr_simd_benchmark(void)
{
    enum { N = 65536, REP = 100 };
    static uint32_t src[N], dst[N];
    for (int i = 0; i < N; ++i) src[i] = (uint32_t)i * 2654435761u;
    uint64_t t0, t1;
    volatile uint32_t *vdst = dst;
    uint32_t checksum = 0;

    t0 = zsr_tsc();
    for (int r = 0; r < REP; ++r) zsr_memfill32(dst, N, 0xAABBCCDDu);
    t1 = zsr_tsc();
    uint64_t fill_simd = t1 - t0;

    t0 = zsr_tsc();
    for (int r = 0; r < REP; ++r)
        for (int i = 0; i < N; ++i) vdst[i] = 0xAABBCCDDu;
    t1 = zsr_tsc();
    uint64_t fill_scalar = t1 - t0;

    t0 = zsr_tsc();
    for (int r = 0; r < REP; ++r) zsr_memcopy32(dst, src, N);
    t1 = zsr_tsc();
    uint64_t copy_simd = t1 - t0;

    t0 = zsr_tsc();
    for (int r = 0; r < REP; ++r)
        for (int i = 0; i < N; ++i) vdst[i] = src[i];
    t1 = zsr_tsc();
    uint64_t copy_scalar = t1 - t0;
    checksum = dst[0] ^ dst[N - 1];

    if (!g_tsc_per_ms || !fill_simd || !copy_simd) return;
    uint64_t pixels = (uint64_t)N * REP;
    uint32_t fs = (uint32_t)(pixels * g_tsc_per_ms / (fill_simd * 1000ull));
    uint32_t fc = (uint32_t)(pixels * g_tsc_per_ms / (fill_scalar * 1000ull));
    uint32_t cs = (uint32_t)(pixels * g_tsc_per_ms / (copy_simd * 1000ull));
    uint32_t cc = (uint32_t)(pixels * g_tsc_per_ms / (copy_scalar * 1000ull));
    kprintf("ZSR SIMD: fill simd=%u scalar=%u Mpix/s | copy simd=%u scalar=%u Mpix/s (sum=%x)\n",
            fs, fc, cs, cc, checksum);
}
extern uint64_t pmm_get_free(void);
extern uint64_t g_tsc_per_ms;

static inline uint64_t zsr_tsc(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

/* Per-phase cycle totals and worst single call, reported in microseconds. */
typedef struct { uint64_t sum, max; } zsr_phase_t;
static zsr_phase_t g_zsr_tick, g_zsr_build, g_zsr_present, g_zsr_render;

#define ZSR_RENDER_SAMPLES 240
static uint32_t g_render_us[ZSR_RENDER_SAMPLES];
static uint32_t g_render_n;

static uint32_t zsr_render_percentile(uint32_t *v, int n, int pct) {
    for (int i = 1; i < n; ++i) {
        uint32_t x = v[i];
        int j = i - 1;
        while (j >= 0 && v[j] > x) { v[j + 1] = v[j]; --j; }
        v[j + 1] = x;
    }
    return v[(pct * (n - 1)) / 100];
}

/* Cycles spent in each phase of the most recent frame (0 when skipped). */
static zsr_frame_phases_t g_zsr_last;

/* Frame pacing controls for zsr_render_paced(); zsr_render() does both. */
static bool g_zsr_tick_apps = true;
static bool g_zsr_draw_allowed = true;
static bool g_zsr_frame_drew;

void zsr_last_frame_phases(zsr_frame_phases_t *out) {
    if (out) *out = g_zsr_last;
}

#define ZSR_TIMED(phase, stmt) do { \
    uint64_t _t0 = zsr_tsc(); \
    stmt; \
    uint64_t _d = zsr_tsc() - _t0; \
    g_zsr_last.phase = _d; \
    g_zsr_##phase.sum += _d; \
    if (_d > g_zsr_##phase.max) g_zsr_##phase.max = _d; \
} while (0)

static uint32_t zsr_cyc_to_us(uint64_t cyc) {
    if (!g_tsc_per_ms) return 0;
    return (uint32_t)((cyc * 1000ull) / g_tsc_per_ms);
}

void zsr_stats_report(void) {
    zsr_stats_t *s = &g_zsr_stats;
    uint32_t n = s->frames ? s->frames : 1;
    kprintf("ZSR stats: frames=%u windows=%d dmg_avg=%u dmg_max=%u regions=%u "
            "px_per_frame=%llu full=%u(scene=%u request=%u overflow=%u game=%u) intro=%u "
            "free_pages=%llu\n",
            s->frames, wm_get_window_count(), s->dmg_added / n, s->dmg_rects_max,
            s->region_calls, (unsigned long long)(s->pixels / n),
            s->full_frames,
            s->full_scene, s->full_request, s->full_overflow, s->full_game,
            s->full_intro,
            (unsigned long long)pmm_get_free());
    kprintf("ZSR occ: seen=%u occluded=%u frags=%u cache_frames=%u\n",
            s->win_seen, s->win_occluded, s->frag_total, s->cache_frames);
    kprintf("ZSR phase: tick_us=%u build_us=%u present_us=%u render_us=%u | "
            "max tick=%u build=%u present=%u render=%u us\n",
            zsr_cyc_to_us(g_zsr_tick.sum / n), zsr_cyc_to_us(g_zsr_build.sum / n),
            zsr_cyc_to_us(g_zsr_present.sum / n), zsr_cyc_to_us(g_zsr_render.sum / n),
            zsr_cyc_to_us(g_zsr_tick.max), zsr_cyc_to_us(g_zsr_build.max),
            zsr_cyc_to_us(g_zsr_present.max), zsr_cyc_to_us(g_zsr_render.max));
    kprintf("ZSR bd: frames=%u tiles=%u snaps=%u layer_rebuilds=%u snap cap=%u dirty=%u hashmiss=%u dw=%u\n", s->bd_frames, s->bd_tiles, s->bd_snaps, g_layer_rebuilds, s->snap_cap, s->snap_dirty, s->snap_hash, s->snap_nocov);
    kprintf("ZSR bd frames: direct=%u(max %uus) tiled=%u(max %uus) steady=%u(max %uus)\n", s->n_nonbd, s->max_nonbd_us, s->n_bdtile, s->max_bdtile_us, s->n_bdsteady, s->max_bdsteady_us);
    kprintf("ZSR ops:");
    kprintf(" bg=%u", zsr_cyc_to_us(g_bg_sum / n));
    for (int i = 0; i < 16; ++i)
        if (g_op_sum[i]) kprintf(" op%d=%u", i, zsr_cyc_to_us(g_op_sum[i] / n));
    kprintf(" us/frame blit_px copy=%llu over=%llu over_nospan=%llu\n",
            (unsigned long long)(g_px_copy / n), (unsigned long long)(g_px_over / n),
            (unsigned long long)(g_px_over_nospan / n));
    g_px_copy = g_px_over = g_px_over_nospan = 0;
    for (int i = 0; i < 16; ++i) g_op_sum[i] = 0;
    g_bg_sum = 0;
    if (g_render_n > 0) {
        uint32_t r50 = zsr_render_percentile(g_render_us, g_render_n, 50);
        uint32_t r99 = zsr_render_percentile(g_render_us, g_render_n, 99);
        kprintf("ZSR render: p50=%u p99=%u max=%u us n=%u\n",
                r50, r99, g_render_us[g_render_n - 1], g_render_n);
    }
    for (int i = 0; i < 16 && g_req_sites[i].addr; ++i)
        kprintf("ZSR req site: %llx=%u\n", (unsigned long long)(uintptr_t)g_req_sites[i].addr,
                g_req_sites[i].n);
    memset(g_req_sites, 0, sizeof(g_req_sites));
    memset(s, 0, sizeof(*s));
    memset(&g_zsr_tick, 0, sizeof(g_zsr_tick));
    memset(&g_zsr_build, 0, sizeof(g_zsr_build));
    memset(&g_zsr_present, 0, sizeof(g_zsr_present));
    memset(&g_zsr_render, 0, sizeof(g_zsr_render));
    g_render_n = 0;
}

/* Phase B: callers of zsr_request_full_redraw, keyed by return address. Map the
 * addresses to functions with `nm -n build/zarqaaos.elf`. */
static void zsr_note_request(void *addr)
{
    for (int i = 0; i < 16; ++i) {
        if (g_req_sites[i].addr == addr) { g_req_sites[i].n++; return; }
        if (!g_req_sites[i].addr) { g_req_sites[i].addr = addr; g_req_sites[i].n = 1; return; }
    }
}

/* Merge a rect into the damage entry whose union grows the least. Used when the
 * list is full: a slightly larger rect is far cheaper than a full-screen repaint. */
static void zsr_damage_merge(zsr_damage_t *damage, zsr_rect_t rect)
{
    if (damage->count == 0) { damage->full_redraw = true; return; }
    uint32_t best = 0;
    int64_t best_growth = -1;
    for (uint32_t i = 0; i < damage->count; ++i) {
        zsr_rect_t u = zsr_rect_union(damage->rects[i], rect);
        int64_t growth = (int64_t)u.width * u.height -
                         (int64_t)damage->rects[i].width * damage->rects[i].height;
        if (best_growth < 0 || growth < best_growth) { best_growth = growth; best = i; }
    }
    damage->rects[best] = zsr_rect_union(damage->rects[best], rect);
}

static void zsr_damage_reset(zsr_damage_t *damage)

{

    damage->count = 0;

    damage->full_redraw = false;

}



static int zsr_rect_sub(zsr_rect_t a, zsr_rect_t b, zsr_rect_t out[4]);
/* Merge only when the bounding box wastes little; otherwise keep the exact
 * difference as separate strips so a moved window does not repaint the empty
 * corners of old + new. */
static void zsr_damage_add_impl(zsr_damage_t *damage, zsr_rect_t rect)
{
    if (zsr_rect_empty(rect) || damage->full_redraw)
        return;
    for (uint32_t i = 0; i < damage->count; ++i) {
        zsr_rect_t e = damage->rects[i];
        if (!zsr_rect_near_or_intersects(e, rect, 12))
            continue;
        zsr_rect_t u = zsr_rect_union(e, rect);
        int64_t ua = (int64_t)u.width * u.height;
        int64_t ea = (int64_t)e.width * e.height;
        int64_t ra = (int64_t)rect.width * rect.height;
        zsr_rect_t ov = zsr_rect_clip(e, rect);
        int64_t oa = zsr_rect_empty(ov) ? 0 : (int64_t)ov.width * ov.height;
        if (oa == ra) return;
        if (ua <= (ea + ra - oa) + (ea + ra - oa) / 4 || damage->count >= ZSR_MAX_DAMAGE - 4) {
            damage->rects[i] = u;
            return;
        }
        if (oa > 0) {
            zsr_rect_t pieces[4];
            int np = zsr_rect_sub(rect, e, pieces);
            for (int p = 0; p < np; ++p) zsr_damage_add_impl(damage, pieces[p]);
            return;
        }
    }
    if (damage->count >= ZSR_MAX_DAMAGE) {
        g_zsr_stats.full_overflow++;
        zsr_damage_merge(damage, rect);
        return;
    }
    damage->rects[damage->count++] = rect;
}

static void zsr_damage_add(zsr_damage_t *damage, zsr_rect_t rect)
{
    if (zsr_rect_empty(rect)) return;
    uint64_t area = (uint64_t)(uint32_t)rect.width * (uint32_t)rect.height;
    if (g_bd_attr) {
        g_bd_attr_px += area;
    } else {
        zsr_bd_invalidate(rect);
        g_bd_inval_px += area;
    }
    zsr_damage_add_impl(damage, rect);
}



/* ============================================================

   7) SMART RENDER COMMANDS

   ============================================================ */



static void zsr_commands_reset(zsr_command_list_t *list)

{

    list->count = 0;

}



static zsr_command_t *zsr_command_push(

    zsr_command_list_t *list,

    zsr_opcode_t opcode

)

{

    if (list->count >= ZSR_MAX_COMMANDS)

        return 0;



    zsr_command_t *command = &list->commands[list->count++];



    command->opcode = opcode;

    command->rect = zsr_rect_make(0, 0, 0, 0);

    command->clip = zsr_rect_make(0, 0, 0, 0);

    command->owner = -1;



    command->color = 0;

    command->color2 = 0;



    command->x0 = 0;

    command->y0 = 0;

    command->x1 = 0;

    command->y1 = 0;



    command->radius = 0;

    command->thickness = 1;



    command->a = (zsr_point_t){0, 0};

    command->b = (zsr_point_t){0, 0};

    command->c = (zsr_point_t){0, 0};



    command->text[0] = '\0';

    command->text_scale = 1;



    command->alpha_mask = 0;

    command->buffer = 0;

    command->buffer_pitch = 0;
    command->buffer_opaque = false;
    command->row_spans = 0;
    command->opaque_rect = (zsr_rect_t){0, 0, 0, 0};



    command->paint_fn = 0;
    command->paint_user = 0;
    return command;

}



static void zsr_aa_rrect_clipped(zsr_surface_t *s, zsr_rect_t R, int r, zsr_rect_t clip, zsr_color_t color);

static void zsr_aa_ring_clipped(zsr_surface_t *s, zsr_rect_t R, int r, int t, zsr_rect_t clip, zsr_color_t color);

static void zsr_aa_line_clipped(zsr_surface_t *s, int x0, int y0, int x1, int y1, int t, zsr_rect_t clip, zsr_color_t color);

static void zsr_shadow_clipped(zsr_surface_t *s, zsr_rect_t R, int r, int blur, int dy, zsr_rect_t clip, zsr_color_t color);

static void zsr_ttf_draw_clipped(zsr_surface_t *s, int x, int y, const char *t, zsr_rect_t clip, zsr_color_t color);

static void zsr_alpha_mask_clipped(zsr_surface_t *s, zsr_rect_t rect, const uint8_t *mask,
                                   zsr_rect_t clip, zsr_color_t color);

static void zsr_ring_gap_clipped(zsr_surface_t *s, zsr_rect_t R, int t, int gap, zsr_rect_t clip, zsr_color_t color);



static void zsr_execute_command(

    zsr_surface_t *surface,

    const zsr_command_t *command,

    zsr_rect_t damage_clip,

    zsr_rect_t owner_clip

)

{

    zsr_rect_t clip = zsr_rect_clip(command->clip, damage_clip);

    clip = zsr_rect_clip(clip, owner_clip);



    if (zsr_rect_empty(clip))

        return;



    if (command->opcode == ZSR_CMD_TEXT) {

        int lines = 1, cols = 0, max_cols = 0;

        for (const char *t = command->text; *t; ++t) {

            if (*t == '\n') { ++lines; cols = 0; continue; }

            if (++cols > max_cols) max_cols = cols;

        }

        int sc = command->text_scale < 1 ? 1 : command->text_scale;

        zsr_rect_t bounds = zsr_rect_make(command->rect.x, command->rect.y,

                                          max_cols * FONT_WIDTH * sc, lines * FONT_HEIGHT * sc);

        if (!zsr_rect_intersects(bounds, clip))

            return;

    }



    switch (command->opcode) {

    case ZSR_CMD_FILL_RECT:

        zsr_fill_rect_clipped(surface, command->rect, clip, command->color);

        break;



    case ZSR_CMD_ROUNDED_RECT:

        zsr_fill_rounded_rect_clipped(surface, command->rect, command->radius, clip, command->color);

        break;



    case ZSR_CMD_BORDER:

        zsr_draw_border_clipped(surface, command->rect, command->radius, command->thickness, clip, command->color);

        break;



    case ZSR_CMD_LINE:

        zsr_draw_line_clipped(surface, command->x0, command->y0, command->x1, command->y1, command->thickness, clip, command->color);

        break;



    case ZSR_CMD_TRIANGLE:

        zsr_fill_triangle_clipped(surface, command->a, command->b, command->c, clip, command->color);

        break;



    case ZSR_CMD_TEXT:

        zsr_draw_fake_text_clipped(surface, command->rect.x, command->rect.y, command->text, command->text_scale, clip, command->color);

        break;



    case ZSR_CMD_BLIT_BUFFER:

        zsr_blit_buffer_clipped(surface, command->rect, command->buffer, command->buffer_pitch, clip,
                                command->buffer_opaque, command->row_spans);

        break;



    case ZSR_CMD_AA_ROUNDED:

        zsr_aa_rrect_clipped(surface, command->rect, command->radius, clip, command->color);

        break;

    case ZSR_CMD_AA_RING:

        zsr_aa_ring_clipped(surface, command->rect, command->radius, command->thickness, clip, command->color);

        break;

    case ZSR_CMD_AA_LINE:

        zsr_aa_line_clipped(surface, command->x0, command->y0, command->x1, command->y1, command->thickness, clip, command->color);

        break;

    case ZSR_CMD_SHADOW:

        zsr_shadow_clipped(surface, command->rect, command->radius, command->thickness, command->y0, clip, command->color);

        break;

    case ZSR_CMD_TTF_TEXT:

        zsr_ttf_draw_clipped(surface, command->rect.x, command->rect.y, command->text, clip, command->color);

        break;

    case ZSR_CMD_ALPHA_MASK:

        zsr_alpha_mask_clipped(surface, command->rect, command->alpha_mask, clip, command->color);

        break;

    case ZSR_CMD_RING_GAP:

        zsr_ring_gap_clipped(surface, command->rect, command->thickness, command->x0, clip, command->color);

        break;
    case ZSR_CMD_PAINT:
        if (command->paint_fn) command->paint_fn(surface, command, clip);
        break;

    }

}





/* ============================================================

   8) ZARQAA BACKGROUND & GLOW GENERATION

   ============================================================ */



static uint32_t *g_wallpaper_cache = NULL;

static int g_wallpaper_cache_width = 0;

static int g_wallpaper_cache_height = 0;



static bool g_icons_baked = false;

/* Desktop icons are baked into the cached wallpaper instead of painted as a
 * per-frame overlay: an overlay drawn after the region renderer is erased by
 * the next mouse-damage repaint (which also made the pointer look lost).
 *
 * Fills are blended here with a local src-over helper instead of
 * fb_fill_rect_alpha(): the framebuffer helper blends against the *global*
 * render target, which is not the wallpaper cache, so translucent fills came
 * out black. Opaque primitives (text, lines) stay on fb_*. */
static int zsr_ttf_width(const char *t);

/* Icons are composited with the renderer's own primitives against an explicit
 * zsr_surface_t. Nothing here may go through fb_draw_string_transparent():
 * that path renders through the global graphics API target, not through
 * current_rt_buffer, so icon labels silently disappeared from the cache. */
static void zsr_bake_desktop_icons(void);

/* Pre-blurred copy of the wallpaper (without icons): glass surfaces sample it. */
static uint32_t *g_wallpaper_blur = NULL;
static bool g_glass_dirty = true;

/* Gaussian-blurred disc (CSS filter: blur(sigma)) as a radial falloff. */
static void zsr_blurred_disc(zp_target_t *t, float cx, float cy, float r, float sigma,
                             uint32_t rgb, float opacity)
{
    float R = r + 2.0f * sigma;
    static const float a[6] = { 1.0f, 0.98f, 0.84f, 0.50f, 0.16f, 0.0f };
    float k[6] = { 0.0f, (r - 2.0f * sigma) / R, (r - sigma) / R, r / R, (r + sigma) / R, 1.0f };
    if (k[1] < 0.02f) k[1] = 0.02f;
    if (k[2] <= k[1]) k[2] = k[1] + 0.01f;
    zp_stop_t st[6];
    for (int i = 0; i < 6; ++i) {
        st[i].pos = k[i];
        st[i].color = zp_rgba(rgb, a[i] * opacity);
    }
    zp_paint_t p;
    zp_paint_radial(&p, cx, cy, R, st, 6);
    zp_fill_ellipse(t, cx, cy, R, R, &p);
}

/* The reference #universe background, rendered once. */
static void zsr_render_aurora(uint32_t *px, int W, int H)
{
    zp_target_t t;
    zp_target_init(&t, px, W, H, W);
    zp_rect_t box = zp_rect(0.0f, 0.0f, (float)W, (float)H);
    zp_paint_t p;

    zp_stop_t base[3] = {
        { 0.00f, ZP_ARGB(255, 6, 20, 46) },
        { 0.42f, ZP_ARGB(255, 10, 18, 49) },
        { 1.00f, ZP_ARGB(255, 19, 11, 46) },
    };
    zp_paint_linear_css(&p, box, 135.0f, base, 3);
    zp_fill_rect(&t, box, &p);

    /* Listed bottom-first: CSS paints the first radial gradient on top. */
    static const struct { float x, y; uint32_t rgb; float a, r; } blobs[4] = {
        { 0.18f, 0.82f, 0x06B6D4u, 0.42f, 0.33f },
        { 0.78f, 0.88f, 0xFB7185u, 0.40f, 0.30f },
        { 0.87f, 0.20f, 0x9333EAu, 0.54f, 0.34f },
        { 0.14f, 0.18f, 0x2563EBu, 0.88f, 0.32f },
    };
    for (int i = 0; i < 4; ++i) {
        zp_stop_t st[2] = {
            { 0.0f, zp_rgba(blobs[i].rgb, blobs[i].a) },
            { blobs[i].r, zp_rgba(blobs[i].rgb, 0.0f) },
        };
        zp_paint_radial_css(&p, box, blobs[i].x, blobs[i].y, st, 2);
        zp_fill_rect(&t, box, &p);
    }

    /* Big blurred orbs (#universe::before / ::after). */
    float fw = (float)W, fh = (float)H;
    zsr_blurred_disc(&t, 0.08f * fw, 0.08f * fw, 0.28f * fw, 80.0f, 0x2563EBu, 0.46f);
    zsr_blurred_disc(&t, 0.94f * fw, fh - 0.02f * fw, 0.28f * fw, 80.0f, 0xD946EFu, 0.46f);

    /* Soft diagonal aurora band, mid-animation. */
    {
        int pad = 135;
        int bw = (int)(0.70f * fw) + 2 * pad, bh = (int)(0.20f * fh) + 2 * pad;
        zp_bitmap_t bm;
        if (zp_bitmap_alloc(&bm, bw, bh) == 0) {
            zp_target_t bt;
            zp_target_from_bitmap(&bt, &bm);
            zp_rect_t eb = zp_rect((float)pad, (float)pad, 0.70f * fw, 0.20f * fh);
            zp_stop_t st[4] = {
                { 0.00f, zp_rgba(0x60A5FAu, 0.0f) },
                { 0.33f, zp_rgba(0x60A5FAu, 1.0f) },
                { 0.66f, zp_rgba(0xA78BFAu, 1.0f) },
                { 1.00f, zp_rgba(0xA78BFAu, 0.0f) },
            };
            zp_paint_linear_css(&p, eb, 90.0f, st, 4);
            zp_fill_ellipse(&bt, eb.x + eb.w * 0.5f, eb.y + eb.h * 0.5f, eb.w * 0.5f, eb.h * 0.5f, &p);
            zp_blur_region(&bt, zp_rect(0.0f, 0.0f, (float)bw, (float)bh), 45.0f);
            zp_blit(&t, &bm, (int)(0.435f * fw) - bw / 2, (int)(0.435f * fh) - bh / 2, 102);
            zp_bitmap_free(&bm);
        }
    }

    zp_dither_region(&t, box, 1, 0x5A17u);
}

/* Blur + saturate(150%) a copy of the wallpaper for backdrop-filter glass. */
static void zsr_build_wallpaper_blur(void)
{
    int W = g_wallpaper_cache_width, H = g_wallpaper_cache_height;
    if (!g_wallpaper_cache || W <= 0 || H <= 0) return;
    if (g_wallpaper_blur) { kfree(g_wallpaper_blur); g_wallpaper_blur = NULL; }
    size_t n = (size_t)W * H;
    g_wallpaper_blur = (uint32_t *)kmalloc(n * sizeof(uint32_t));
    if (!g_wallpaper_blur) return;
    memcpy(g_wallpaper_blur, g_wallpaper_cache, n * sizeof(uint32_t));
    zp_target_t t;
    zp_target_init(&t, g_wallpaper_blur, W, H, W);
    zp_blur_region(&t, zp_rect(0.0f, 0.0f, (float)W, (float)H), 30.0f);
    for (size_t i = 0; i < n; ++i) {
        uint32_t c = g_wallpaper_blur[i];
        int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
        int lum = (r * 54 + g * 183 + b * 19) >> 8;
        r = lum + (r - lum) * 3 / 2;
        g = lum + (g - lum) * 3 / 2;
        b = lum + (b - lum) * 3 / 2;
        r = r < 0 ? 0 : (r > 255 ? 255 : r);
        g = g < 0 ? 0 : (g > 255 ? 255 : g);
        b = b < 0 ? 0 : (b > 255 ? 255 : b);
        g_wallpaper_blur[i] = 0xFF000000u | (uint32_t)(r << 16) | (uint32_t)(g << 8) | (uint32_t)b;
    }
    g_glass_dirty = true;
}

static void zsr_pre_render_wallpaper(int width, int height) {

    if (g_wallpaper_cache && g_wallpaper_cache_width == width && g_wallpaper_cache_height == height) {

        return;

    }

    if (g_wallpaper_cache) {

        kfree(g_wallpaper_cache);

        g_wallpaper_cache = NULL;

    }

    size_t size = (size_t)width * height * sizeof(uint32_t);

    g_wallpaper_cache = (uint32_t *)kmalloc(size);

    if (!g_wallpaper_cache) {

        return;

    }

    g_wallpaper_cache_width = width;

    g_wallpaper_cache_height = height;

    /* New wallpaper -> the baked icons must be redrawn into it. */
    g_icons_baked = false;

    zsr_render_aurora(g_wallpaper_cache, width, height);
    zsr_build_wallpaper_blur();

}


/* Areas the background never needs: pixels a later opaque content blit
 * overwrites with memcpy. Whatever is drawn under them first (wallpaper,
 * folded glass body, translucent overlays) is discarded, so skipping it is
 * exact. Only blits that are certain to execute over the whole area qualify. */
#define ZSR_BG_SKIP_MAX 24
typedef struct {
    zsr_rect_t r[ZSR_BG_SKIP_MAX];
    int n;
} zsr_bg_skip_t;

#ifndef ZARQAA_BG_OPAQUE_SKIP
#define ZARQAA_BG_OPAQUE_SKIP 1
#endif

static void zsr_bg_skip_collect(zsr_bg_skip_t *sk, const zsr_command_list_t *list,
                                zsr_rect_t region, uint32_t cbegin, uint32_t cend)
{
    sk->n = 0;
#if ZARQAA_BG_OPAQUE_SKIP
    for (uint32_t i = cbegin; i < cend && sk->n < ZSR_BG_SKIP_MAX; ++i) {
        const zsr_command_t *c = &list->commands[i];
        if (c->opcode != ZSR_CMD_BLIT_BUFFER || !c->buffer)
            continue;
        zsr_rect_t base;
        if (c->buffer_opaque) base = c->rect;
        else if (c->row_spans) base = c->opaque_rect;
        else continue;
        zsr_rect_t a = zsr_rect_clip(zsr_rect_clip(base, c->clip), region);
        if (zsr_rect_empty(a)) continue;
        int owner = c->owner;
        if (owner >= 0 && owner < MAX_WINDOWS) {
            /* Zero fragments: never drawn. Each visible fragment is drawn. */
            for (int k = 0; k < g_cur_vis_n[owner] && sk->n < ZSR_BG_SKIP_MAX; ++k) {
                zsr_rect_t f = zsr_rect_clip(a, g_cur_vis[owner][k]);
                if (!zsr_rect_empty(f)) sk->r[sk->n++] = f;
            }
        } else {
            sk->r[sk->n++] = a;
        }
    }
#else
    (void)list; (void)region; (void)cbegin; (void)cend;
#endif
}

/* Writes the parts of [x0, x1) on row y that no skip rect covers into spans.
 * Returns the number of spans (at most ZSR_BG_SKIP_MAX + 1). */
static int zsr_bg_row_spans(const zsr_bg_skip_t *sk, int y, int x0, int x1,
                            int spans[ZSR_BG_SKIP_MAX + 1][2])
{
    int cov[ZSR_BG_SKIP_MAX][2], nc = 0;
    for (int i = 0; sk && i < sk->n; ++i) {
        const zsr_rect_t *r = &sk->r[i];
        if (y < r->y || y >= r->y + r->height) continue;
        int a = r->x, b = r->x + r->width;
        int j = nc++;
        while (j > 0 && cov[j - 1][0] > a) {
            cov[j][0] = cov[j - 1][0];
            cov[j][1] = cov[j - 1][1];
            --j;
        }
        cov[j][0] = a;
        cov[j][1] = b;
    }
    int n = 0, x = x0;
    for (int i = 0; i < nc && x < x1; ++i) {
        if (cov[i][0] > x)
            { spans[n][0] = x; spans[n][1] = cov[i][0] < x1 ? cov[i][0] : x1; n++; }
        if (cov[i][1] > x) x = cov[i][1];
    }
    if (x < x1) { spans[n][0] = x; spans[n][1] = x1; n++; }
    return n;
}

static void zsr_draw_zarqaa_background_region(

    zsr_surface_t *surface,

    zsr_rect_t region,

    const zsr_bg_skip_t *skip

)

{

    if (!surface || !surface->pixels || zsr_rect_empty(region))

        return;



    zsr_rect_t visible = zsr_rect_clip(

        zsr_rect_make(0, 0, surface->width, surface->height),

        region

    );



    if (zsr_rect_empty(visible))

        return;



    bool cached = g_wallpaper_cache && g_wallpaper_cache_width == surface->width &&
                  g_wallpaper_cache_height == surface->height;
    int pitch_pixels = surface->pitch / 4;
    for (int y = visible.y; y < visible.y + visible.height; ++y) {
        int spans[ZSR_BG_SKIP_MAX + 1][2];
        int ns = zsr_bg_row_spans(skip, y, visible.x, visible.x + visible.width, spans);
        uint32_t *dst = &surface->pixels[(size_t)y * pitch_pixels];
        for (int s = 0; s < ns; ++s) {
            int a = spans[s][0], w = spans[s][1] - spans[s][0];
            /* Ultra-fast path: copy from the pre-rendered wallpaper cache. */
            if (cached)
                zsr_copy_bytes(dst + a, &g_wallpaper_cache[(size_t)y * surface->width + a],
                       (size_t)w * sizeof(uint32_t));
            else  /* Fallback: base deep calm background */
                zsr_memfill32(dst + a, w, ZSR_RGBA(15, 23, 42, 255));
        }
    }

}



/* Paint the wallpaper for region with the area covered by fill command c0
 * taken from tint (= wallpaper with c0's colour already blended in).
 * Identical to drawing the wallpaper and then executing c0, except that
 * pixels under skip rects are left for the later opaque blit. */
static void zsr_draw_background_folded(
    zsr_surface_t *surface,
    zsr_rect_t region,
    const zsr_command_t *c0,
    const uint32_t *wallpaper,
    const uint32_t *tint,
    const zsr_bg_skip_t *skip
)
{
    int stride = surface->pitch / 4;
    zsr_rect_t visible = zsr_rect_clip(c0->rect, zsr_rect_clip(c0->clip, region));
    bool rounded = c0->opcode == ZSR_CMD_ROUNDED_RECT;
    for (int y = region.y; y < region.y + region.height; ++y) {
        uint32_t *dst = surface->pixels + (size_t)y * stride;
        const uint32_t *wp = wallpaper + (size_t)y * surface->width;
        const uint32_t *tp = tint + (size_t)y * surface->width;

        /* Tinted span [l, r) of this row; empty when c0 misses the row. */
        int l = 0, r = 0;
        if (!zsr_rect_empty(visible) && y >= visible.y && y < visible.y + visible.height) {
            l = visible.x;
            r = visible.x + visible.width;
            if (rounded) {
                int sl, sr;
                bool all;
                if (!zsr_round_row_span(c0->rect, c0->radius, y, &sl, &sr, &all)) {
                    r = l;
                } else if (!all) {
                    if (sl > l) l = sl;
                    if (sr + 1 < r) r = sr + 1;
                }
            }
        }

        int spans[ZSR_BG_SKIP_MAX + 1][2];
        int ns = zsr_bg_row_spans(skip, y, region.x, region.x + region.width, spans);
        for (int s = 0; s < ns; ++s) {
            int a = spans[s][0], b = spans[s][1];
            int ta = a > l ? a : l, tb = b < r ? b : r;
            if (ta >= tb) {
                zsr_copy_bytes(dst + a, wp + a, (size_t)(b - a) * 4);
                continue;
            }
            if (ta > a) zsr_copy_bytes(dst + a, wp + a, (size_t)(ta - a) * 4);
            zsr_copy_bytes(dst + ta, tp + ta, (size_t)(tb - ta) * 4);
            if (b > tb) zsr_copy_bytes(dst + tb, wp + tb, (size_t)(b - tb) * 4);
        }
    }
}



/* The first command usually paints straight onto the wallpaper (window shadow,

 * or the glass body while dragging), so its result there is cached per colour. */

#define ZSR_TINT_SLOTS 2

static uint32_t *g_tint_pixels[ZSR_TINT_SLOTS];

static zsr_color_t g_tint_color[ZSR_TINT_SLOTS];

static int g_tint_w[ZSR_TINT_SLOTS], g_tint_h[ZSR_TINT_SLOTS];

static int g_tint_next = 0;



static const uint32_t *zsr_tinted_wallpaper(zsr_color_t color, int width, int height)

{

    for (int i = 0; i < ZSR_TINT_SLOTS; ++i) {

        if (g_tint_pixels[i] && g_tint_color[i] == color &&

            g_tint_w[i] == width && g_tint_h[i] == height)

            return g_tint_pixels[i];

    }



    int slot = g_tint_next;

    g_tint_next = (g_tint_next + 1) % ZSR_TINT_SLOTS;



    size_t count = (size_t)width * height;

    if (!g_tint_pixels[slot] || g_tint_w[slot] != width || g_tint_h[slot] != height) {

        if (g_tint_pixels[slot]) kfree(g_tint_pixels[slot]);

        g_tint_pixels[slot] = (uint32_t *)kmalloc(count * 4);

        if (!g_tint_pixels[slot]) return NULL;

    }



    memcpy(g_tint_pixels[slot], g_wallpaper_cache, count * 4);

    zsr_blend_run(g_tint_pixels[slot], (int)count, color);

    g_tint_color[slot] = color;

    g_tint_w[slot] = width;

    g_tint_h[slot] = height;

    return g_tint_pixels[slot];

}



/* ============================================================

   9) COMMAND EMITTERS

   ============================================================ */



static void zsr_emit_rounded_rect(

    zsr_command_list_t *list,

    zsr_rect_t rect,

    int radius,

    zsr_rect_t clip,

    zsr_color_t color

)

{

    zsr_command_t *command = zsr_command_push(list, ZSR_CMD_ROUNDED_RECT);

    if (!command) return;

    command->rect = rect;

    command->radius = radius;

    command->clip = clip;

    command->color = color;

}



static void zsr_emit_border(

    zsr_command_list_t *list,

    zsr_rect_t rect,

    int radius,

    int thickness,

    zsr_rect_t clip,

    zsr_color_t color

)

{

    zsr_command_t *command = zsr_command_push(list, ZSR_CMD_BORDER);

    if (!command) return;

    command->rect = rect;

    command->radius = radius;

    command->thickness = thickness;

    command->clip = clip;

    command->color = color;

}



static void zsr_emit_line(

    zsr_command_list_t *list,

    int x0,

    int y0,

    int x1,

    int y1,

    int thickness,

    zsr_rect_t clip,

    zsr_color_t color

)

{

    zsr_command_t *command = zsr_command_push(list, ZSR_CMD_LINE);

    if (!command) return;

    command->x0 = x0;

    command->y0 = y0;

    command->x1 = x1;

    command->y1 = y1;

    command->thickness = thickness;

    command->clip = clip;

    command->color = color;

}



static void zsr_emit_triangle(

    zsr_command_list_t *list,

    zsr_point_t a,

    zsr_point_t b,

    zsr_point_t c,

    zsr_rect_t clip,

    zsr_color_t color

)

{

    zsr_command_t *command = zsr_command_push(list, ZSR_CMD_TRIANGLE);

    if (!command) return;

    command->a = a;

    command->b = b;

    command->c = c;

    command->clip = clip;

    command->color = color;

}



static void zsr_emit_text(

    zsr_command_list_t *list,

    int x,

    int y,

    const char *text,

    int scale,

    zsr_rect_t clip,

    zsr_color_t color

)

{

    zsr_command_t *command = zsr_command_push(list, ZSR_CMD_TEXT);

    if (!command) return;



    command->rect = zsr_rect_make(x, y, 0, 0);

    command->clip = clip;

    command->color = color;

    command->text_scale = scale;



    if (!text) text = "";



    uint32_t length = 0;

    while (text[length] && length < ZSR_MAX_TEXT - 1)

        ++length;



    zsr_copy_string(command->text, sizeof(command->text), text, length);

}



static void zsr_emit_blit_buffer(

    zsr_command_list_t *list,

    zsr_rect_t rect,

    uint32_t *buffer,

    int pitch,

    zsr_rect_t clip

)

{

    zsr_command_t *command = zsr_command_push(list, ZSR_CMD_BLIT_BUFFER);

    if (!command) return;



    command->rect = rect;

    command->clip = clip;

    command->buffer = buffer;

    command->buffer_pitch = pitch;

}



/* ============================================================

   10) CANONICAL ZARQAA DESKTOP WINDOW BUILDER

   ============================================================ */



/* ============================================================

   UI POLISH LAYER: AA shapes, soft shadow, TTF text, chrome helpers

   (self-contained: does not depend on the low-level span helpers)

   ============================================================ */



#define ZSR_TOPBAR_H        GUI_COMPOSITOR_TOPBAR_HEIGHT

#define ZSR_WIN_PAD         GUI_WINDOW_EDGE_MARGIN

#define ZSR_CHROME_RADIUS   GUI_ZSR_CHROME_RADIUS

#define ZSR_SHADOW_BLUR     GUI_ZSR_SHADOW_BLUR

#define ZSR_SHADOW_DY       GUI_ZSR_SHADOW_OFFSET_Y

#define ZSR_TTF_SIZE        16

#define ZSR_DIV255(v)       ((((v) + 128) * 257) >> 16)



static int g_mouse_x = -1;

static int g_mouse_y = -1;

static zsr_rect_t g_old_mouse_rect = {0, 0, 0, 0};

static bool g_window_open = false; /* Start with an empty, clean desktop! */

/* Live WM window drag, owned by the ZSR pointer path. The WM's own mouse
 * handler is not called by the live event loop, so without this windows could
 * be focused but never moved. */
static struct window *g_wm_drag = NULL;
static int  g_wm_drag_id = 0;          /* protects against slot reuse after close */
static int  g_wm_drag_off_x = 0;
static int  g_wm_drag_off_y = 0;
static bool g_wm_drag_moved = false;
static bool g_wm_drag_restore = false; /* restore maximized/snapped geometry on first move */
static struct window *g_wm_mouse_capture = NULL;
static int g_wm_mouse_capture_id = 0;
static bool g_wm_capture_dragged;
static int g_wm_capture_last_x, g_wm_capture_last_y;
static uint32_t g_wm_titlebar_click_ms = 0;
static int g_wm_titlebar_click_id = -1;

/* Window intro animation: a short slide-down as a window appears. The frame
 * offset also moves the content blit, so no scaling artifacts. */
#define ZSR_INTRO_MS 150
/* Slide-in disabled: frames are only rendered on input/damage, so the slide's
 * first (offset) frame stayed on screen and later partial repaints of the
 * window at its real position left a ghost of it. */
#define ZSR_INTRO_DY 0
static struct { int id; uint32_t start; } g_intro[32];
static uint32_t g_intro_until = 0;

static int zsr_intro_offset(int id)
{
    if (id <= 0) return 0;
    uint32_t now = pit_get_ms();
    int free_slot = -1;
    for (int i = 0; i < 32; ++i) {
        if (g_intro[i].id == id) {
            uint32_t el = now - g_intro[i].start;
            if (el >= ZSR_INTRO_MS) return 0;
            float t = (float)el / (float)ZSR_INTRO_MS;
            float e = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
            return -(int)((float)ZSR_INTRO_DY * (1.0f - e));
        }
        if (g_intro[i].id == 0 && free_slot < 0) free_slot = i;
    }
    if (free_slot < 0) return 0;
    g_intro[free_slot].id = id;
    g_intro[free_slot].start = now;
    return -ZSR_INTRO_DY;
}

static int g_screen_w = 1280;

static int g_screen_h = 720;



static uint32_t zsr_isqrt32(uint32_t v)

{

    uint32_t r = 0, b = 1u << 30;

    while (b > v) b >>= 2;

    while (b) {

        if (v >= r + b) { v -= r + b; r = (r >> 1) + b; }

        else r >>= 1;

        b >>= 2;

    }

    return r;

}



static inline uint32_t zsr_px_over(uint32_t dst, zsr_color_t c, int a)

{

    if (a <= 0) return dst;

    if (a >= 255) return 0xFF000000u | (c & 0x00FFFFFFu);

    uint32_t ia = 255 - a;

    uint32_t da = dst >> 24;

    if (da == 255) {

        /* Opaque destination (framebuffer): the original fast path. */

        uint32_t rb = (((c & 0x00FF00FFu) * a + (dst & 0x00FF00FFu) * ia + 0x00800080u) >> 8) & 0x00FF00FFu;

        uint32_t g  = (((c & 0x0000FF00u) * a + (dst & 0x0000FF00u) * ia + 0x00008000u) >> 8) & 0x0000FF00u;

        return 0xFF000000u | rb | g;

    }

    /* Transparent/translucent destination (cached surfaces): full over. */

    uint32_t wd = da * ia / 255;

    uint32_t out_a = (uint32_t)a + wd;

    if (out_a == 0) return 0;

    uint32_t sr = (c >> 16) & 0xFF, sg = (c >> 8) & 0xFF, sb = c & 0xFF;

    uint32_t dr = (dst >> 16) & 0xFF, dg = (dst >> 8) & 0xFF, db = dst & 0xFF;

    uint32_t r = (sr * (uint32_t)a + dr * wd) / out_a;

    uint32_t g = (sg * (uint32_t)a + dg * wd) / out_a;

    uint32_t b = (sb * (uint32_t)a + db * wd) / out_a;

    return (out_a << 24) | (r << 16) | (g << 8) | b;

}



/* True while drawing into an offscreen cache whose pixels have meaningful
 * alpha. The on-screen path keeps the original faster formula. */
static bool g_offscreen_render;

static void zsr_span_over(uint32_t *d, int n, zsr_color_t c, int a)

{

    if (n <= 0 || a <= 0) return;

    if (a >= 255) {

        zsr_memfill32(d, n, 0xFF000000u | (c & 0x00FFFFFFu));

        return;

    }

    if (!g_offscreen_render) {

        uint32_t sr = (c & 0x00FF00FFu) * a, sg = (c & 0x0000FF00u) * a, ia = 255 - a;

        for (int i = 0; i < n; ++i) {

            uint32_t bg = d[i];

            uint32_t rb = ((sr + (bg & 0x00FF00FFu) * ia + 0x00800080u) >> 8) & 0x00FF00FFu;

            uint32_t g  = ((sg + (bg & 0x0000FF00u) * ia + 0x00008000u) >> 8) & 0x0000FF00u;

            d[i] = 0xFF000000u | rb | g;

        }

        return;

    }

    for (int i = 0; i < n; ++i)

        d[i] = zsr_px_over(d[i], c, a);

}



/* Coverage (0..255) of pixel (x,y) inside rounded rect R with corner radius r */

static int zsr_rr_cov(int x, int y, zsr_rect_t R, int r)

{

    if (x < R.x || y < R.y || x >= R.x + R.width || y >= R.y + R.height) return 0;

    int cx, cy;

    if (x < R.x + r) cx = R.x + r;

    else if (x >= R.x + R.width - r) cx = R.x + R.width - r;

    else return 255;

    if (y < R.y + r) cy = R.y + r;

    else if (y >= R.y + R.height - r) cy = R.y + R.height - r;

    else return 255;

    int dx = cx * 4 - (x * 4 + 2); if (dx < 0) dx = -dx;

    int dy = cy * 4 - (y * 4 + 2); if (dy < 0) dy = -dy;

    int d = (int)zsr_isqrt32((uint32_t)(dx * dx + dy * dy)) - r * 4;

    int cov = (2 - d) * 64;

    return cov < 0 ? 0 : (cov > 255 ? 255 : cov);

}



static zsr_rect_t zsr_aa_visible(zsr_surface_t *s, zsr_rect_t R, zsr_rect_t clip)

{

    return zsr_rect_clip(R, zsr_rect_clip(clip, zsr_rect_make(0, 0, s->width, s->height)));

}



static int zsr_clamp_radius(zsr_rect_t R, int r)

{

    if (r * 2 > R.width) r = R.width / 2;

    if (r * 2 > R.height) r = R.height / 2;

    return r < 0 ? 0 : r;

}



static void zsr_aa_rrect_clipped(zsr_surface_t *s, zsr_rect_t R, int r, zsr_rect_t clip, zsr_color_t color)

{

    int a0 = ZSR_ALPHA(color);

    zsr_rect_t v = zsr_aa_visible(s, R, clip);

    if (!a0 || zsr_rect_empty(v)) return;

    r = zsr_clamp_radius(R, r);

    int stride = s->pitch / 4;

    int ls = R.x + r, rs = R.x + R.width - r;

    for (int y = v.y; y < v.y + v.height; ++y) {

        uint32_t *row = s->pixels + (size_t)y * stride;

        int xa = v.x, xb = v.x + v.width;

        if (y < R.y + r || y >= R.y + R.height - r) {

            int e = xb < ls ? xb : ls;

            for (int x = xa; x < e; ++x)

                row[x] = zsr_px_over(row[x], color, ZSR_DIV255(a0 * zsr_rr_cov(x, y, R, r)));

            int b = xa > rs ? xa : rs;

            for (int x = b; x < xb; ++x)

                row[x] = zsr_px_over(row[x], color, ZSR_DIV255(a0 * zsr_rr_cov(x, y, R, r)));

            int ms = xa > ls ? xa : ls, me = xb < rs ? xb : rs;

            if (me > ms) zsr_span_over(row + ms, me - ms, color, a0);

        } else {

            zsr_span_over(row + xa, xb - xa, color, a0);

        }

    }

}



static void zsr_ring_pixels(uint32_t *row, int y, int xs, int xe, zsr_rect_t R, int r,

                            zsr_rect_t I, int ri, zsr_color_t c, int a0)

{

    for (int x = xs; x < xe; ++x) {

        int cov = zsr_rr_cov(x, y, R, r) - zsr_rr_cov(x, y, I, ri);

        if (cov > 0) row[x] = zsr_px_over(row[x], c, ZSR_DIV255(a0 * cov));

    }

}



static void zsr_aa_ring_clipped(zsr_surface_t *s, zsr_rect_t R, int r, int t, zsr_rect_t clip, zsr_color_t color)

{

    int a0 = ZSR_ALPHA(color);

    zsr_rect_t v = zsr_aa_visible(s, R, clip);

    if (!a0 || t < 1 || zsr_rect_empty(v)) return;

    r = zsr_clamp_radius(R, r);

    zsr_rect_t I = zsr_rect_make(R.x + t, R.y + t, R.width - 2 * t, R.height - 2 * t);

    int ri = r > t ? r - t : 0;

    int band = r > t ? r : t;

    int stride = s->pitch / 4;

    int right = R.x + R.width;

    for (int y = v.y; y < v.y + v.height; ++y) {

        uint32_t *row = s->pixels + (size_t)y * stride;

        int xa = v.x, xb = v.x + v.width;

        bool edge = y < R.y + band || y >= R.y + R.height - band;

        bool thick = y < R.y + t || y >= R.y + R.height - t;

        if (edge) {

            int l1 = R.x + band, r0 = right - band;

            int e = xb < l1 ? xb : l1;

            zsr_ring_pixels(row, y, xa, e, R, r, I, ri, color, a0);

            int b = xa > r0 ? xa : r0;

            zsr_ring_pixels(row, y, b, xb, R, r, I, ri, color, a0);

            if (thick) {

                int ms = xa > l1 ? xa : l1, me = xb < r0 ? xb : r0;

                if (me > ms) zsr_span_over(row + ms, me - ms, color, a0);

            }

        } else {

            int e = xb < R.x + t ? xb : R.x + t;

            if (e > xa) zsr_span_over(row + xa, e - xa, color, a0);

            int b = xa > right - t ? xa : right - t;

            if (xb > b) zsr_span_over(row + b, xb - b, color, a0);

        }

    }

}



/* Endpoints are pixel-centre coordinates; t is the line width in pixels */

static void zsr_aa_line_clipped(zsr_surface_t *s, int x0, int y0, int x1, int y1, int t,

                                zsr_rect_t clip, zsr_color_t color)

{

    int a0 = ZSR_ALPHA(color);

    int minx = x0 < x1 ? x0 : x1, maxx = x0 < x1 ? x1 : x0;

    int miny = y0 < y1 ? y0 : y1, maxy = y0 < y1 ? y1 : y0;

    zsr_rect_t bb = zsr_rect_make(minx - t - 1, miny - t - 1, maxx - minx + 2 * t + 3, maxy - miny + 2 * t + 3);

    zsr_rect_t v = zsr_aa_visible(s, bb, clip);

    if (!a0 || zsr_rect_empty(v) || maxx - minx > 400 || maxy - miny > 400) return;

    int ax = x0 * 4 + 2, ay = y0 * 4 + 2, vx = (x1 - x0) * 4, vy = (y1 - y0) * 4;

    int len2 = vx * vx + vy * vy, half = t * 2, stride = s->pitch / 4;

    for (int y = v.y; y < v.y + v.height; ++y) {

        uint32_t *row = s->pixels + (size_t)y * stride;

        for (int x = v.x; x < v.x + v.width; ++x) {

            int wx = x * 4 + 2 - ax, wy = y * 4 + 2 - ay;

            int dx = wx, dy = wy;

            if (len2 > 0) {

                int num = wx * vx + wy * vy;

                if (num < 0) num = 0;

                if (num > len2) num = len2;

                dx = wx - vx * num / len2;

                dy = wy - vy * num / len2;

            }

            int d = (int)zsr_isqrt32((uint32_t)(dx * dx + dy * dy));

            int cov = (half + 2 - d) * 64;

            if (cov <= 0) continue;

            if (cov > 255) cov = 255;

            row[x] = zsr_px_over(row[x], color, ZSR_DIV255(a0 * cov));

        }

    }

}



/* Ring (outer square box R, thickness t) with a gap of +-gap px centred at the top */

static void zsr_ring_gap_clipped(zsr_surface_t *s, zsr_rect_t R, int t, int gap,

                                 zsr_rect_t clip, zsr_color_t color)

{

    int a0 = ZSR_ALPHA(color);

    zsr_rect_t v = zsr_aa_visible(s, R, clip);

    if (!a0 || zsr_rect_empty(v)) return;

    int cx4 = R.x * 4 + R.width * 2, cy4 = R.y * 4 + R.height * 2;

    int ro = R.width * 2, ri = ro - t * 4, stride = s->pitch / 4;

    for (int y = v.y; y < v.y + v.height; ++y) {

        uint32_t *row = s->pixels + (size_t)y * stride;

        for (int x = v.x; x < v.x + v.width; ++x) {

            int dx = x * 4 + 2 - cx4, dy = y * 4 + 2 - cy4;

            int d = (int)zsr_isqrt32((uint32_t)(dx * dx + dy * dy));

            int co = (ro + 2 - d) * 64, ci = (d - ri + 2) * 64;

            int cov = co < ci ? co : ci;

            if (dy < 0) {

                int adx = dx < 0 ? -dx : dx;

                int g = (adx - gap * 4 + 2) * 64;

                if (g < cov) cov = g;

            }

            if (cov <= 0) continue;

            if (cov > 255) cov = 255;

            row[x] = zsr_px_over(row[x], color, ZSR_DIV255(a0 * cov));

        }

    }

}



/* Soft shadow of rounded rect R (shifted down by dy), painted only outside R */

/* Soft drop shadow outside a rounded rect.
 *
 * The alpha at each pixel depends only on its offset from R and on
 * (R size, radius, blur, dy, peak alpha), never on R's screen position. A
 * moving window therefore reuses one cached 8-bit alpha mask per geometry,
 * and the cached path blends exactly the same alpha as the direct path. */
typedef struct {
    zsr_rect_t R;
    int r, blur, span, scx2, scy2, hw2, hh2, r2;
    int lut[2 * 64 + 1];
} zsr_shadow_geom_t;

static void zsr_shadow_geom_init(zsr_shadow_geom_t *g, zsr_rect_t R, int r, int blur,
                                 int dy, int peak)
{
    g->R = R;
    g->r = r;
    g->blur = blur;
    g->span = 2 * blur;
    for (int i = 0; i <= g->span; ++i) {
        int u = g->span - i;                    /* 1 at the core, 0 at the tail */
        g->lut[i] = peak * u * u / (g->span * g->span);
    }
    g->scx2 = 2 * R.x + R.width;
    g->scy2 = 2 * (R.y + dy) + R.height;
    g->hw2 = R.width;
    g->hh2 = R.height;
    g->r2 = 2 * r;
}

/* Spans of row y inside [xa, xb) that can carry shadow (the rect's opaque
 * interior is skipped). Returns the number of spans written to segs. */
static int zsr_shadow_row_segs(const zsr_shadow_geom_t *g, int y, int xa, int xb,
                               int segs[2][2])
{
    zsr_rect_t R = g->R;
    int r = g->r, right = R.x + R.width, n = 0;
    if (y >= R.y + r && y < R.y + R.height - r) {
        segs[n][0] = xa; segs[n][1] = xb < R.x ? xb : R.x; n++;
        segs[n][0] = xa > right ? xa : right; segs[n][1] = xb; n++;
    } else if (y >= R.y && y < R.y + R.height) {
        segs[n][0] = xa; segs[n][1] = xb < R.x + r ? xb : R.x + r; n++;
        segs[n][0] = xa > right - r ? xa : right - r; segs[n][1] = xb; n++;
    } else {
        segs[n][0] = xa; segs[n][1] = xb; n++;
    }
    return n;
}

static inline int zsr_shadow_row_qy(const zsr_shadow_geom_t *g, int y)
{
    int cy2 = 2 * y + 1;
    return (cy2 > g->scy2 ? cy2 - g->scy2 : g->scy2 - cy2) - (g->hh2 - g->r2);
}

/* Final blend alpha for one pixel; 0 means the pixel is left untouched. */
static inline int zsr_shadow_px_alpha(const zsr_shadow_geom_t *g, int x, int y, int qy)
{
    int cx2 = 2 * x + 1;
    int qx = (cx2 > g->scx2 ? cx2 - g->scx2 : g->scx2 - cx2) - (g->hw2 - g->r2);
    int outer, inner;
    if (qx > 0 && qy > 0) {
        outer = (int)zsr_isqrt32((uint32_t)(qx * qx + qy * qy));
        inner = 0;
    } else {
        outer = (qx > 0 ? qx : 0) + (qy > 0 ? qy : 0);
        inner = qx > qy ? qx : qy;
        if (inner > 0) inner = 0;
    }
    int idx = outer + inner - g->r2 + g->blur;
    if (idx >= g->span) return 0;
    if (idx < 0) idx = 0;
    int a = g->lut[idx];
    if (a <= 0) return 0;
    int cov = zsr_rr_cov(x, y, g->R, g->r);
    if (cov >= 255) return 0;
    if (cov > 0) a = a * (255 - cov) / 255;
    return a;
}

#ifndef ZARQAA_SHADOW_MASK_CACHE
#define ZARQAA_SHADOW_MASK_CACHE 1
#endif

#define ZSR_SHADOW_MASKS       6
#define ZSR_SHADOW_MISSES      8
#define ZSR_SHADOW_MASK_BYTES  (2u * 1024u * 1024u)

typedef struct {
    int w, h, r, blur, dy, peak;
} zsr_shadow_key_t;

typedef struct {
    zsr_shadow_key_t key;
    int bw, bh;
    uint8_t *alpha;
    uint32_t last_use;
} zsr_shadow_mask_t;

static zsr_shadow_mask_t g_shadow_masks[ZSR_SHADOW_MASKS];
static zsr_shadow_key_t g_shadow_misses[ZSR_SHADOW_MISSES];
static uint32_t g_shadow_miss_next, g_shadow_use_clock;

static bool zsr_shadow_key_eq(const zsr_shadow_key_t *a, const zsr_shadow_key_t *b)
{
    return a->w == b->w && a->h == b->h && a->r == b->r && a->blur == b->blur &&
           a->dy == b->dy && a->peak == b->peak;
}

/* Returns the cached mask for this geometry, building it on the second
 * request so one-off sizes (a live resize) never allocate. bb is the shadow's
 * bounding box at the caller's position; the mask is indexed relative to it. */
static const zsr_shadow_mask_t *zsr_shadow_mask_get(const zsr_shadow_geom_t *g,
                                                    const zsr_shadow_key_t *key,
                                                    zsr_rect_t bb)
{
#if !ZARQAA_SHADOW_MASK_CACHE
    (void)g; (void)key; (void)bb;
    return NULL;
#else
    for (int i = 0; i < ZSR_SHADOW_MASKS; ++i) {
        zsr_shadow_mask_t *m = &g_shadow_masks[i];
        if (m->alpha && zsr_shadow_key_eq(&m->key, key)) {
            m->last_use = ++g_shadow_use_clock;
            return m;
        }
    }
    uint64_t bytes = (uint64_t)(uint32_t)bb.width * (uint32_t)bb.height;
    if (bb.width <= 0 || bb.height <= 0 || bytes > ZSR_SHADOW_MASK_BYTES) return NULL;

    bool seen = false;
    for (int i = 0; i < ZSR_SHADOW_MISSES; ++i)
        if (zsr_shadow_key_eq(&g_shadow_misses[i], key)) seen = true;
    if (!seen) {
        g_shadow_misses[g_shadow_miss_next++ % ZSR_SHADOW_MISSES] = *key;
        return NULL;
    }

    zsr_shadow_mask_t *slot = &g_shadow_masks[0];
    for (int i = 0; i < ZSR_SHADOW_MASKS; ++i) {
        if (!g_shadow_masks[i].alpha) { slot = &g_shadow_masks[i]; break; }
        if (g_shadow_masks[i].last_use < slot->last_use) slot = &g_shadow_masks[i];
    }
    if (slot->alpha) kfree(slot->alpha);
    slot->alpha = (uint8_t *)kmalloc((size_t)bytes);
    if (!slot->alpha) return NULL;
    memset(slot->alpha, 0, (size_t)bytes);
    for (int y = bb.y; y < bb.y + bb.height; ++y) {
        int segs[2][2];
        int n = zsr_shadow_row_segs(g, y, bb.x, bb.x + bb.width, segs);
        int qy = zsr_shadow_row_qy(g, y);
        uint8_t *row = slot->alpha + (size_t)(y - bb.y) * bb.width - bb.x;
        for (int k = 0; k < n; ++k)
            for (int x = segs[k][0]; x < segs[k][1]; ++x)
                row[x] = (uint8_t)zsr_shadow_px_alpha(g, x, y, qy);
    }
    slot->key = *key;
    slot->bw = bb.width;
    slot->bh = bb.height;
    slot->last_use = ++g_shadow_use_clock;
    return slot;
#endif
}

static void zsr_shadow_clipped(zsr_surface_t *s, zsr_rect_t R, int r, int blur, int dy,
                               zsr_rect_t clip, zsr_color_t color)
{
    int peak = ZSR_ALPHA(color);
    if (blur < 2 || blur > 64) return;
    zsr_rect_t bb = zsr_rect_make(R.x - blur / 2 - 1, R.y + dy - blur / 2 - 1,
                                  R.width + blur + 2, R.height + blur + 2);
    zsr_rect_t v = zsr_aa_visible(s, bb, clip);
    if (!peak || zsr_rect_empty(v)) return;
    r = zsr_clamp_radius(R, r);

    zsr_shadow_geom_t g;
    zsr_shadow_geom_init(&g, R, r, blur, dy, peak);
    zsr_shadow_key_t key = { R.width, R.height, r, blur, dy, peak };
    const zsr_shadow_mask_t *mask = zsr_shadow_mask_get(&g, &key, bb);

    int stride = s->pitch / 4;
    for (int y = v.y; y < v.y + v.height; ++y) {
        uint32_t *row = s->pixels + (size_t)y * stride;
        int segs[2][2];
        int n = zsr_shadow_row_segs(&g, y, v.x, v.x + v.width, segs);
        if (mask) {
            const uint8_t *arow = mask->alpha + (size_t)(y - bb.y) * mask->bw - bb.x;
            for (int k = 0; k < n; ++k)
                for (int x = segs[k][0]; x < segs[k][1]; ++x) {
                    int a = arow[x];
                    if (a) row[x] = zsr_px_over(row[x], color, a);
                }
            continue;
        }
        int qy = zsr_shadow_row_qy(&g, y);
        for (int k = 0; k < n; ++k)
            for (int x = segs[k][0]; x < segs[k][1]; ++x) {
                int a = zsr_shadow_px_alpha(&g, x, y, qy);
                if (a) row[x] = zsr_px_over(row[x], color, a);
            }
    }
}



static int zsr_ttf_width(const char *t)

{

    int w = 0;

    for (; *t; ++t) {

        int gw, gh, xo, yo, adv;

        fb_ttf_glyph(*t, &gw, &gh, &xo, &yo, &adv);

        w += adv;

    }

    return w;

}



static void zsr_ttf_draw_clipped(zsr_surface_t *s, int x, int y, const char *t,

                                 zsr_rect_t clip, zsr_color_t color)

{

    int ca = ZSR_ALPHA(color);

    zsr_rect_t c = zsr_rect_clip(clip, zsr_rect_make(0, 0, s->width, s->height));

    if (!ca || zsr_rect_empty(c)) return;

    int stride = s->pitch / 4, base = y + ZSR_TTF_SIZE, cx = x;

    for (; *t; ++t) {

        int gw, gh, xo, yo, adv;

        const uint8_t *bm = fb_ttf_glyph(*t, &gw, &gh, &xo, &yo, &adv);

        for (int j = 0; j < gh; ++j) {

            int py = base + yo + j;

            if (py < c.y || py >= c.y + c.height) continue;

            uint32_t *row = s->pixels + (size_t)py * stride;

            for (int i = 0; i < gw; ++i) {

                int px = cx + xo + i, a = bm[j * 512 + i];

                if (!a || px < c.x || px >= c.x + c.width) continue;

                row[px] = zsr_px_over(row[px], color, ZSR_DIV255(ca * a));

            }

        }

        cx += adv;

    }

}



static void zsr_alpha_mask_clipped(zsr_surface_t *s, zsr_rect_t rect,

                                   const uint8_t *mask, zsr_rect_t clip,

                                   zsr_color_t color)

{

    if (!mask || !ZSR_ALPHA(color)) return;

    zsr_rect_t c = zsr_rect_clip(clip, rect);

    c = zsr_rect_clip(c, zsr_rect_make(0, 0, s->width, s->height));

    if (zsr_rect_empty(c)) return;

    int stride = s->pitch / 4;

    for (int y = c.y; y < c.y + c.height; ++y) {

        uint32_t *row = s->pixels + (size_t)y * stride;

        const uint8_t *alpha = mask + (size_t)(y - rect.y) * rect.width + (c.x - rect.x);

        for (int x = c.x; x < c.x + c.width; ++x, ++alpha) {

            if (*alpha) row[x] = zsr_px_over(row[x], color,

                                             ZSR_DIV255(ZSR_ALPHA(color) * *alpha));

        }

    }

}



static zsr_command_t *zsr_emit_op(zsr_command_list_t *list, zsr_opcode_t op, zsr_rect_t rect,

                                  int radius, zsr_rect_t clip, zsr_color_t color)

{

    zsr_command_t *c = zsr_command_push(list, op);

    if (!c) return 0;

    c->rect = rect;

    c->radius = radius;

    c->clip = clip;

    c->color = color;

    return c;

}



static void zsr_emit_aa_rrect(zsr_command_list_t *l, zsr_rect_t r, int radius, zsr_color_t color)

{

    zsr_emit_op(l, ZSR_CMD_AA_ROUNDED, r, radius, zsr_rect_make(0, 0, 32767, 32767), color);

}



static void zsr_emit_aa_ring(zsr_command_list_t *l, zsr_rect_t r, int radius, int t, zsr_color_t color)

{

    zsr_command_t *c = zsr_emit_op(l, ZSR_CMD_AA_RING, r, radius, zsr_rect_make(0, 0, 32767, 32767), color);

    if (c) c->thickness = t;

}



static void zsr_emit_aa_line(zsr_command_list_t *l, int x0, int y0, int x1, int y1, int t, zsr_color_t color)

{

    zsr_command_t *c = zsr_emit_op(l, ZSR_CMD_AA_LINE, zsr_rect_make(0, 0, 0, 0), 0,

                                   zsr_rect_make(0, 0, 32767, 32767), color);

    if (!c) return;

    c->x0 = x0; c->y0 = y0; c->x1 = x1; c->y1 = y1; c->thickness = t;

}



static void zsr_emit_ttf(zsr_command_list_t *l, int x, int baseline, const char *text,

                         zsr_rect_t clip, zsr_color_t color)

{

    zsr_command_t *c = zsr_emit_op(l, ZSR_CMD_TTF_TEXT, zsr_rect_make(x, baseline - ZSR_TTF_SIZE, 0, 0), 0, clip, color);

    if (!c) return;

    uint32_t n = 0;

    while (text[n] && n < ZSR_MAX_TEXT - 1) ++n;

    zsr_copy_string(c->text, sizeof(c->text), text, n);

}



static void zsr_emit_alpha_mask(zsr_command_list_t *l, int x, int y,

                                const uint8_t *mask, int width, int height,

                                zsr_rect_t clip, zsr_color_t color)

{

    if (!mask || width <= 0 || height <= 0) return;

    zsr_command_t *c = zsr_emit_op(l, ZSR_CMD_ALPHA_MASK,

                                   zsr_rect_make(x, y, width, height), 0, clip, color);

    if (c) c->alpha_mask = mask;

}



static int g_active_tab_index = 0;



/* The focused, visible, non-minimized app window (only while the shell is "open") */

static struct window *zsr_active_app(void)

{

    struct window *w = wm_get_focused();

    if (!g_window_open || !w || !w->visible || w->minimized) return 0;

    return w;

}



static bool zsr_overlay_hidden(void)

{

    struct window *w = zsr_active_app();

    return w && w->frameless;

}



static void zsr_content_origin(const struct window *w, zsr_rect_t frame, int *ox, int *oy)

{

    if (w->frameless) { *ox = frame.x; *oy = frame.y; }

    else { *ox = frame.x + ZSR_WIN_PAD; *oy = frame.y + ZSR_TITLEBAR_HEIGHT; }

}



/* The focused window's content, recorded while the scene is built so the GPU
 * compositor can draw it as a textured quad over the scanout. Now an array so
 * multiple windows can be composited per frame. */

static int           g_gpu_content_count = 0;
static int           g_gpu_content_x[ZSR_POS_SLOTS];
static int           g_gpu_content_y[ZSR_POS_SLOTS];
static int           g_gpu_content_w[ZSR_POS_SLOTS];
static int           g_gpu_content_h[ZSR_POS_SLOTS];
static const uint32_t *g_gpu_content_px[ZSR_POS_SLOTS];
static bool          g_gpu_content_dirty[ZSR_POS_SLOTS];
/* Sub-rect of the content that actually changed (0 size = whole window). */
static int           g_gpu_content_dx[ZSR_POS_SLOTS];
static int           g_gpu_content_dy[ZSR_POS_SLOTS];
static int           g_gpu_content_dw[ZSR_POS_SLOTS];
static int           g_gpu_content_dh[ZSR_POS_SLOTS];
/* Full frame (chrome included) of each recorded window, for occlusion tests. */
static int           g_gpu_frame_x[ZSR_POS_SLOTS];
static int           g_gpu_frame_y[ZSR_POS_SLOTS];
static int           g_gpu_frame_w[ZSR_POS_SLOTS];
static int           g_gpu_frame_h[ZSR_POS_SLOTS];

static void zsr_record_gpu_content(int x, int y, int w, int h,
                                   const uint32_t *px, bool dirty,
                                   int fx, int fy, int fw, int fh,
                                   int dx, int dy, int dw, int dh)

{

    if (g_gpu_content_count >= ZSR_POS_SLOTS) return;

    int i = g_gpu_content_count++;
    g_gpu_content_x[i] = x;
    g_gpu_content_y[i] = y;
    g_gpu_content_w[i] = w;
    g_gpu_content_h[i] = h;
    g_gpu_content_px[i] = px;
    g_gpu_content_dirty[i] = dirty;
    g_gpu_content_dx[i] = dx;
    g_gpu_content_dy[i] = dy;
    g_gpu_content_dw[i] = dw;
    g_gpu_content_dh[i] = dh;
    g_gpu_frame_x[i] = fx;
    g_gpu_frame_y[i] = fy;
    g_gpu_frame_w[i] = fw;
    g_gpu_frame_h[i] = fh;

}



/* Subtract rect b from rect a, appending up to 4 remaining pieces. */
static int zsr_rect_sub(zsr_rect_t a, zsr_rect_t b, zsr_rect_t out[4])
{
    int ax2 = a.x + a.width, ay2 = a.y + a.height;
    int bx2 = b.x + b.width, by2 = b.y + b.height;
    if (b.width <= 0 || b.height <= 0 ||
        b.x >= ax2 || bx2 <= a.x || b.y >= ay2 || by2 <= a.y) {
        out[0] = a;
        return 1;
    }
    int n = 0;
    if (b.y > a.y) out[n++] = zsr_rect_make(a.x, a.y, a.width, b.y - a.y);
    if (by2 < ay2) out[n++] = zsr_rect_make(a.x, by2, a.width, ay2 - by2);
    int oy0 = b.y > a.y ? b.y : a.y;
    int oy1 = by2 < ay2 ? by2 : ay2;
    if (oy1 > oy0) {
        if (b.x > a.x) out[n++] = zsr_rect_make(a.x, oy0, b.x - a.x, oy1 - oy0);
        if (bx2 < ax2) out[n++] = zsr_rect_make(bx2, oy0, ax2 - bx2, oy1 - oy0);
    }
    return n;
}

/* Hand the recorded window content to the GPU compositor. Only the regions
 * erased by this frame's deferred software present are redrawn; untouched
 * regions keep last frame's GPU content in the host texture. A window whose
 * content actually changed is always redrawn in full. */
static void zsr_gpu_composite_window(zsr_damage_t *damage)
{
    if (g_gpu_content_count == 0) return;

    int sw = fb_get_width();
    int sh = fb_get_height();
    int dock_top = sh - GUI_DOCK_RESERVED_BOTTOM;

    zsr_rect_t dmg[ZSR_MAX_DAMAGE];
    int ndmg = 0;
    if (damage) {
        if (damage->full_redraw) {
            dmg[ndmg++] = zsr_rect_make(0, 0, sw, sh);
        } else {
            for (uint32_t d = 0; d < damage->count && ndmg < ZSR_MAX_DAMAGE; d++) {
                zsr_rect_t r = damage->rects[d];
                if (r.width > 0 && r.height > 0) dmg[ndmg++] = r;
            }
        }
    }
    if (ndmg == 0) return;

    int draws = 0;

    for (int i = 0; i < g_gpu_content_count; i++) {
        const uint32_t *px = g_gpu_content_px[i];
        if (!px || g_gpu_content_w[i] <= 0 || g_gpu_content_h[i] <= 0) continue;

        bool force = g_gpu_content_dirty[i];
        uint32_t uploads_before = virgl_compositor_upload_count();

        /* Upload exactly once per frame, and only the sub-rect the app reported
         * as changed. Drawing is a separate, upload-free step. */
        if (force) {
            virgl_compositor_upload_window(px, g_gpu_content_w[i], g_gpu_content_h[i],
                                           g_gpu_content_dx[i], g_gpu_content_dy[i],
                                           g_gpu_content_dw[i], g_gpu_content_dh[i]);
        }

        zsr_rect_t vis[16];
        int nvis = 0;
        int cx = g_gpu_content_x[i], cy = g_gpu_content_y[i];
        int cw = g_gpu_content_w[i], ch = g_gpu_content_h[i];
        if (cx < 0) { cw += cx; cx = 0; }
        if (cy < 0) { ch += cy; cy = 0; }
        if (cx + cw > sw) cw = sw - cx;
        if (cy < ZSR_TOPBAR_H) { ch -= (ZSR_TOPBAR_H - cy); cy = ZSR_TOPBAR_H; }
        if (cy + ch > dock_top) ch = dock_top - cy;
        if (cw <= 0 || ch <= 0) continue;
        vis[nvis++] = zsr_rect_make(cx, cy, cw, ch);

        for (int j = i + 1; j < g_gpu_content_count && nvis > 0; j++) {
            zsr_rect_t fj = zsr_rect_make(g_gpu_frame_x[j], g_gpu_frame_y[j],
                                          g_gpu_frame_w[j], g_gpu_frame_h[j]);
            zsr_rect_t next[16];
            int nn = 0;
            for (int k = 0; k < nvis && nn < 16; k++) {
                zsr_rect_t pieces[4];
                int np = zsr_rect_sub(vis[k], fj, pieces);
                for (int p = 0; p < np && nn < 16; p++) next[nn++] = pieces[p];
            }
            for (int k = 0; k < nn; k++) vis[k] = next[k];
            nvis = nn;
        }

        for (int k = 0; k < nvis && draws < 256; k++) {
            zsr_rect_t r = vis[k];
            if (force) {
                virgl_compositor_blit_window(g_gpu_content_x[i], g_gpu_content_y[i],
                                             g_gpu_content_w[i], g_gpu_content_h[i],
                                             g_gpu_content_px[i], false,
                                             r.x, r.y, r.width, r.height, false);
                draws++;
                continue;
            }
            for (int d = 0; d < ndmg && draws < 256; d++) {
                int x1 = r.x > dmg[d].x ? r.x : dmg[d].x;
                int y1 = r.y > dmg[d].y ? r.y : dmg[d].y;
                int rx2 = r.x + r.width, dx2 = dmg[d].x + dmg[d].width;
                int ry2 = r.y + r.height, dy2 = dmg[d].y + dmg[d].height;
                int x2 = rx2 < dx2 ? rx2 : dx2;
                int y2 = ry2 < dy2 ? ry2 : dy2;
                if (x1 >= x2 || y1 >= y2) continue;
                virgl_compositor_blit_window(g_gpu_content_x[i], g_gpu_content_y[i],
                                             g_gpu_content_w[i], g_gpu_content_h[i],
                                             g_gpu_content_px[i], false,
                                             x1, y1, x2 - x1, y2 - y1, false);
                draws++;
            }
        }
        /* A fully occluded window has nvis == 0, so no texture upload took
         * place. Keep its dirty bit until it becomes visible; otherwise it
         * reappears with stale content after the covering window moves. */
        bool uploaded = virgl_compositor_upload_count() != uploads_before;
        g_gpu_content_dirty[i] = force && !uploaded;
    }
}


/* id of the WM window the legacy ZSR frame is currently tracking (-1 = none). */
static int g_sync_id = -1;

/* Derive the frame rect (chrome box) for a WM window.
 *
 * The WM owns the *content* rect: (x, y, width, height) is where the app draws.
 * The ZSR chrome adds ZSR_WIN_PAD around the content and a ZSR_TITLEBAR_HEIGHT
 * title above it, so the frame is shifted up/left and grown to keep the content
 * exactly under (x, y). One geometry source = no double-drawn / ghost window.
 *
 * The one exception is the legacy ZSR-driven window while a drag is in flight:
 * main_window.bounds tracks the live mouse there, so it stays authoritative. */
static zsr_rect_t zsr_wm_frame_geometry(struct window *app)
{
    if (!app) return zsr_rect_make(0, 0, 0, 0);
    if (app->frameless) return zsr_rect_make(0, 0, g_screen_w, g_screen_h);
    return zsr_rect_make(app->x - ZSR_WIN_PAD,
                         app->y - ZSR_TITLEBAR_HEIGHT,
                         app->width + 2 * ZSR_WIN_PAD,
                         ZSR_TITLEBAR_HEIGHT + app->height + ZSR_WIN_PAD);
}

/* Keep a window's chrome inside the usable desktop: the 44px titlebar must sit
 * below the 30px system bar, and the frame must stay above the dock. Apps ask
 * for content coordinates (50,50) etc. without knowing the chrome height, so
 * without this their titlebar would be painted under the system bar. */
static void zsr_clamp_window_to_desktop(struct window *w)
{
    if (!w || w->frameless || w->maximized) return;

    int min_x = ZSR_WIN_PAD;
    int min_y = ZSR_TOPBAR_H + ZSR_TITLEBAR_HEIGHT + GUI_ZSR_WINDOW_TOP_GAP;
    int dock_top = g_screen_h - GUI_DOCK_RESERVED_BOTTOM;
    int max_x = g_screen_w - w->width - ZSR_WIN_PAD;
    int max_y = dock_top - GUI_WINDOW_DOCK_GAP - w->height - ZSR_WIN_PAD;

    if (max_x < min_x) max_x = min_x;
    if (max_y < min_y) max_y = min_y;

    if (w->x < min_x) w->x = min_x;
    if (w->y < min_y) w->y = min_y;
    if (w->x > max_x) w->x = max_x;
    if (w->y > max_y) w->y = max_y;
}

/* All ZSR surfaces obey the same allocation ceiling as the classic WM.
 * Validate before multiplication/allocation so resize and snap cannot wrap. */
static uint32_t *zsr_alloc_window_buffer(int width, int height)
{
    if (width <= 0 || height <= 0) return NULL;
    uint64_t pixels = (uint64_t)(uint32_t)width * (uint64_t)(uint32_t)height;
    if (pixels > (uint64_t)GUI_WINDOW_MAX_BUFFER_BYTES / sizeof(uint32_t))
        return NULL;
    size_t bytes = (size_t)(pixels * sizeof(uint32_t));
    uint32_t *buffer = (uint32_t *)kmalloc(bytes);
    if (buffer) memset(buffer, 0, bytes);
    return buffer;
}

/* Frame-cache layer: pixels followed by one (x0, x1) opaque span per row. */
static uint32_t *zsr_alloc_layer_buffer(int width, int height)
{
    if (width <= 0 || height <= 0 || width > 65535) return NULL;
    uint64_t pixels = (uint64_t)(uint32_t)width * (uint64_t)(uint32_t)height;
    if (pixels > (uint64_t)GUI_WINDOW_MAX_BUFFER_BYTES / sizeof(uint32_t))
        return NULL;
    size_t bytes = (size_t)(pixels * sizeof(uint32_t)) + (size_t)height * 4;
    uint32_t *buffer = (uint32_t *)kmalloc(bytes);
    if (buffer) memset(buffer, 0, bytes);
    return buffer;
}

static void zsr_layer_scan(uint32_t *buf, int w, int h)
{
    uint16_t *sp = (uint16_t *)(buf + (size_t)w * h);
    for (int y = 0; y < h; ++y) {
        const uint32_t *row = buf + (size_t)y * w;
        int a = 0, b = w;
        while (a < w && (row[a] >> 24) != 255) ++a;
        while (b > a && (row[b - 1] >> 24) != 255) --b;
        for (int x = a; x < b; ++x)
            if ((row[x] >> 24) != 255) { a = b = 0; break; }
        sp[y * 2] = (uint16_t)a;
        sp[y * 2 + 1] = (uint16_t)b;
    }
}

/* Largest fully opaque rectangle (layer space) from the row spans. */
static zsr_rect_t zsr_layer_opaque_rect(const uint32_t *buf, int w, int h)
{
    const uint16_t *sp = (const uint16_t *)(buf + (size_t)w * h);
    int mid = h / 2;
    int X0 = sp[mid * 2], X1 = sp[mid * 2 + 1];
    if (X1 <= X0) return zsr_rect_make(0, 0, 0, 0);
    int ya = mid, yb = mid + 1;
    while (ya > 0 && sp[(ya - 1) * 2] <= X0 && sp[(ya - 1) * 2 + 1] >= X1) --ya;
    while (yb < h && sp[yb * 2] <= X0 && sp[yb * 2 + 1] >= X1) ++yb;
    return zsr_rect_make(X0, ya, X1 - X0, yb - ya);
}

static zsr_rect_t zsr_frame_for_window(struct window *app, zsr_compositor_t *compositor)
{
    if (!app) return zsr_rect_make(0, 0, 0, 0);
    if (app->frameless) return zsr_rect_make(0, 0, g_screen_w, g_screen_h);
    if (g_window_open && g_sync_id == app->id && app == wm_get_focused())
        return compositor->main_window.bounds;
    return zsr_wm_frame_geometry(app);
}

/* A frame paints slightly beyond its rect: the anti-aliased chrome ring spills
 * one pixel past the right/bottom edge and the soft drop shadow extends by the
 * blur radius (plus its downward offset). Damaging only the exact frame rect
 * leaves a thin ring/shadow ghost at every vacated position, which is exactly
 * the stale-window artifact seen while a window is moved or resized. */
#define ZSR_FRAME_DAMAGE_MARGIN (ZSR_SHADOW_BLUR + ZSR_SHADOW_DY + 16)

static void zsr_damage_frame(zsr_damage_t *damage, zsr_rect_t frame)
{
    if (!damage || zsr_rect_empty(frame)) return;
    zsr_damage_add(damage,
                   zsr_rect_make(frame.x - ZSR_FRAME_DAMAGE_MARGIN,
                                 frame.y - ZSR_FRAME_DAMAGE_MARGIN,
                                 frame.width + 2 * ZSR_FRAME_DAMAGE_MARGIN,
                                 frame.height + 2 * ZSR_FRAME_DAMAGE_MARGIN));
}

/* Composite every visible WM window through the GPU, in stacking order.
 * This is the reference frame pattern applied to real WM windows: surfaces are
 * created/uploaded before the frame, every window is *recorded* into one
 * command buffer, and one present covers the union of the frame. Window count
 * does not change the number of submits. */
/* Verify the GPU-composited top window against its CPU content buffer.
 * Exact comparison: alpha is 255, so blending must reproduce the source pixel
 * bit for bit. Prints the mismatch count, how many rows are affected and the
 * first differing pixel — a row-proportional mismatch means a stride/offset
 * bug, scattered mismatches mean stale texture content. */
static void zsr_verify_top_window(void)
{
    extern bool zr_readback(int x, int y, int w, int h);
    extern uint32_t *zr_framebuffer_cpu(void);
    extern uint32_t zr_width(void);

    int n = wm_get_window_count();
    if (n <= 0) return;
    struct window *w = wm_get_window_at_z(n - 1);
    if (!w || !w->visible || w->minimized || !w->content_buffer) return;

    int sw = fb_get_width(), sh = fb_get_height();
    int x = w->x, y = w->y, cw = w->width, ch = w->height;
    if (x < 0) { cw += x; x = 0; }
    if (y < ZSR_TOPBAR_H) { ch -= (ZSR_TOPBAR_H - y); y = ZSR_TOPBAR_H; }
    if (x + cw > sw) cw = sw - x;
    int dock_top = sh - GUI_DOCK_RESERVED_BOTTOM;
    if (y + ch > dock_top) ch = dock_top - y;
    if (cw <= 0 || ch <= 0) return;

    if (!zr_readback(x, y, cw, ch)) { kprintf("ZR verify: readback failed\n"); return; }
    uint32_t *fb = zr_framebuffer_cpu();
    if (!fb) return;
    uint32_t stride = zr_width();

    int bad = 0, bad_rows = 0;
    int bx = -1, by = -1;
    uint32_t got0 = 0, exp0 = 0;
    for (int j = 0; j < ch; j++) {
        int row_bad = 0;
        for (int i = 0; i < cw; i++) {
            uint32_t got = fb[(size_t)(y + j) * stride + (size_t)(x + i)];
            uint32_t exp = w->content_buffer[(size_t)(y - w->y + j) * w->width
                                             + (size_t)(x - w->x + i)];
            if (got != exp) {
                if (bad == 0) { bx = x + i; by = y + j; got0 = got; exp0 = exp; }
                bad++; row_bad++;
            }
        }
        if (row_bad) bad_rows++;
    }
    kprintf("ZR verify: '%s' rect=%d,%d %dx%d bad=%d rows=%d first=(%d,%d) got=%08x exp=%08x\n",
            w->title, x, y, cw, ch, bad, bad_rows, bx, by, got0, exp0);
}

void zsr_gpu_composite_all_windows(void)
{
    if (!virgl_compositor_is_available()) return;
    int n = wm_get_window_count();
    if (n == 0) return;
    int sw = fb_get_width();
    int sh = fb_get_height();
    int dock_top = sh - GUI_DOCK_RESERVED_BOTTOM;

    /* Pass 1: object creation only (submits internally -> outside the frame). */
    for (int i = 0; i < n; i++) {
        struct window *w = wm_get_window_at_z(i);
        if (!w || !w->visible || w->minimized) continue;
        if (!w->content_buffer) continue;
        virgl_compositor_prepare_window(w->content_buffer, w->width, w->height);
    }

    uint32_t cmds_before = virtio_gpu_stat_cmds_total();

    /* Pass 2: record every window into ONE command buffer. */
    virgl_compositor_composite_begin();
    for (int i = 0; i < n; i++) {
        struct window *w = wm_get_window_at_z(i);
        if (!w || !w->visible || w->minimized) continue;
        if (!w->content_buffer || !w->on_draw) continue;
        /* Content changed if the app asked for a redraw or reported a dirty
         * sub-rect (the flag may already have been consumed by wm_render). */
        bool dirty = w->needs_redraw || w->dirty_w != 0;
        if (w->needs_redraw) zsr_render_app_into_buffer(w);
        int x = w->x, y = w->y, cw = w->width, ch = w->height;
        if (x < 0) { cw += x; x = 0; }
        if (y < ZSR_TOPBAR_H) { ch -= (ZSR_TOPBAR_H - y); y = ZSR_TOPBAR_H; }
        if (x + cw > sw) cw = sw - x;
        if (y + ch > dock_top) ch = dock_top - y;
        if (cw <= 0 || ch <= 0) continue;
        /* Upload only the sub-rect the app reported as changed (a terminal line
         * instead of the whole buffer). No reported rect == full window. */
        int dx = 0, dy = 0, dw = 0, dh = 0;
        if (dirty && w->dirty_w > 0 && w->dirty_h > 0) {
            dx = w->dirty_x; dy = w->dirty_y;
            dw = w->dirty_w; dh = w->dirty_h;
        } else if (dirty) {
            dw = w->width; dh = w->height;
        }
        virgl_compositor_blit_window_rect(w->x, w->y, w->width, w->height,
                                          w->content_buffer,
                                          dx, dy, dw, dh,
                                          x, y, cw, ch, false);
        w->dirty_w = 0; w->dirty_h = 0;    }
    virgl_compositor_composite_end(false);   /* ONE submit for all windows */
    virgl_compositor_present();              /* ONE present */
    zsr_verify_top_window();
    {
        struct window *top = wm_get_window_at_z(n - 1);
        extern uint64_t virgl_compositor_upload_bytes(void);
        extern uint32_t virgl_compositor_skip_count(void);
        kprintf("ZR mw: windows=%d cmds=%u uploads=%u bytes=%llu skips=%u top=(%d,%d %dx%d)\n",
                n, virtio_gpu_stat_cmds_total() - cmds_before,
                virgl_compositor_upload_count(),
                (unsigned long long)virgl_compositor_upload_bytes(),
                virgl_compositor_skip_count(),
                top ? top->x : 0, top ? top->y : 0,
                top ? top->width : 0, top ? top->height : 0);
    }
}

/* Controls sit on the right in visual order [minimize][maximize][close].
 * Action index: 0=close, 1=minimize, 2=maximize; slot counts from the right. */
static zsr_rect_t zsr_ctl_rect(zsr_rect_t frame, int i)
{
    static const int slot_of[3] = { 0, 2, 1 };
    int slot = slot_of[i < 0 ? 0 : (i > 2 ? 2 : i)];
    int x = frame.x + frame.width - GUI_ZSR_CONTROL_RIGHT_PAD - GUI_ZSR_CONTROL_SIZE
            - slot * GUI_ZSR_CONTROL_STEP;
    int y = frame.y + (GUI_ZSR_TITLEBAR_HEIGHT - GUI_ZSR_CONTROL_SIZE) / 2;
    return zsr_rect_make(x, y, GUI_ZSR_CONTROL_SIZE, GUI_ZSR_CONTROL_SIZE);
}

static void zsr_ctl_center(zsr_rect_t frame, int i, int *cx, int *cy)
{
    zsr_rect_t r = zsr_ctl_rect(frame, i);
    *cx = r.x + r.width / 2;
    *cy = r.y + r.height / 2;
}

/* Index of the control under (mx,my), or -1. Shared by hover, click and the
 * legacy hit test. */
static int zsr_ctl_at(zsr_rect_t frame, int mx, int my)
{
    for (int i = 0; i < 3; ++i) {
        int cx, cy;
        zsr_ctl_center(frame, i, &cx, &cy);
        if (mx >= cx - GUI_ZSR_CONTROL_HIT_RADIUS && mx <= cx + GUI_ZSR_CONTROL_HIT_RADIUS &&
            my >= cy - GUI_ZSR_CONTROL_HIT_RADIUS && my <= cy + GUI_ZSR_CONTROL_HIT_RADIUS)
            return i;
    }
    return -1;
}

static int zsr_controls_hover_index(zsr_rect_t frame)
{
    return zsr_ctl_at(frame, g_mouse_x, g_mouse_y);
}

/* Bounding box of all three controls (hover damage). */
static zsr_rect_t zsr_ctl_cluster_rect(zsr_rect_t frame)
{
    zsr_rect_t a = zsr_ctl_rect(frame, 1);
    zsr_rect_t b = zsr_ctl_rect(frame, 0);
    int x0 = a.x - 6, x1 = b.x + b.width + 6;
    return zsr_rect_make(x0, frame.y, x1 - x0, GUI_ZSR_TITLEBAR_HEIGHT);
}



/* Run the app's on_draw straight into its content buffer (no render queue) */

static void zsr_render_app_into_buffer(struct window *app)

{

    if (!app->needs_redraw) return;

    app->needs_redraw = false;

    if (!app->content_buffer || !app->on_draw) return;

    render_queue_clear(&app->surface.queue);

    gapi_set_current_context(&app->surface.context);

    gapi_set_immediate(true);

    fb_set_base_target(app->content_buffer, app->width, app->height, app->width * 4);

    app->on_draw(app);

    fb_set_base_target(0, 0, 0, 0);

    gapi_set_immediate(false);

    gapi_set_current_context(NULL);

}



/* Hover is computed in screen coordinates; when building a window into its
 * local cache the frame origin is (0,0), so the real state is passed in. */
static bool g_cache_hover_valid;
static int g_cache_hover;     /* hovered control + 1, 0 = none */

/* Track whether a window's content is fully opaque so its per-frame blit can
 * copy rows. A partial repaint of already-opaque content rescans only its
 * dirty rect; anything else rescans the whole buffer. */
static void zsr_update_content_opacity(struct window *app, int x, int y, int w, int h)
{
    if (!app->content_buffer || app->width <= 0 || app->height <= 0) {
        app->content_opaque = false;
        return;
    }
    if (!app->content_opaque || w <= 0 || h <= 0) {
        x = 0; y = 0; w = app->width; h = app->height;
    }
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > app->width) w = app->width - x;
    if (y + h > app->height) h = app->height - y;
    for (int row = y; row < y + h; ++row) {
        const uint32_t *p = app->content_buffer + (size_t)row * app->width + x;
        for (int col = 0; col < w; ++col) {
            if ((p[col] >> 24) != 0xFF) {
                app->content_opaque = false;
                return;
            }
        }
    }
    app->content_opaque = true;
}

/* ── ZSR_CMD_PAINT helpers: vector/text content painted by zpaint/ztext ────── */
typedef void (*zsr_paint_fn_t)(zsr_surface_t *s, const zsr_command_t *cmd, zsr_rect_t clip);

static void zsr_zp_target(zp_target_t *t, zsr_surface_t *s, zsr_rect_t clip)
{
    zp_target_init(t, s->pixels, s->width, s->height, s->pitch / 4);
    zp_target_clip(t, clip.x, clip.y, clip.x + clip.width, clip.y + clip.height);
}

static void zsr_zt_target(ztext_target_t *t, zsr_surface_t *s, zsr_rect_t clip)
{
    ztext_target_init(t, s->pixels, s->width, s->height, s->pitch);
    t->clip_x0 = clip.x;
    t->clip_y0 = clip.y;
    t->clip_x1 = clip.x + clip.width;
    t->clip_y1 = clip.y + clip.height;
}

static zsr_command_t *zsr_emit_paint(zsr_command_list_t *l, zsr_rect_t rect, zsr_rect_t clip,
                                     zsr_paint_fn_t fn)
{
    zsr_command_t *c = zsr_emit_op(l, ZSR_CMD_PAINT, rect, 0, clip, 0);
    if (c) c->paint_fn = fn;
    return c;
}

/* Window chrome: titlebar sheen, hairline, app chip, controls and title.
 * rect = frame, x0 = flags (1 focus, 2 maximized, 4 no title), y0 = hovered
 * control (-1 none), radius = chip icon, text = title. */
static void zsr_paint_titlebar(zsr_surface_t *s, const zsr_command_t *cmd, zsr_rect_t clip)
{
    zp_target_t t;
    zsr_zp_target(&t, s, clip);
    const zsr_rect_t F = cmd->rect;
    const bool focus = (cmd->x0 & 1) != 0;
    const int TB = ZSR_TITLEBAR_HEIGHT;
    zp_paint_t p;

    zp_target_clip(&t, F.x, F.y, F.x + F.width, F.y + TB);
    zp_stop_t sheen[2] = { { 0.0f, ZP_ARGB(focus ? 34 : 20, 255, 255, 255) },
                           { 1.0f, ZP_ARGB(0, 255, 255, 255) } };
    zp_paint_linear_css(&p, zp_rect((float)F.x, (float)F.y, (float)F.width, (float)TB), 180.0f, sheen, 2);
    zp_fill_rrect(&t, zp_rect((float)F.x, (float)F.y, (float)F.width, (float)F.height),
                  zp_radii_uniform((float)ZSR_CHROME_RADIUS), &p);

    zp_paint_solid(&p, ZP_ARGB(23, 255, 255, 255));
    zp_fill_rect(&t, zp_rect((float)F.x + 1.0f, (float)(F.y + TB - 1), (float)F.width - 2.0f, 1.0f), &p);

    /* App chip */
    {
        float cx = (float)(F.x + 18) + GUI_ZSR_CHIP_SIZE * 0.5f;
        float cy = (float)F.y + TB * 0.5f;
        zp_paint_solid(&p, ZP_ARGB(26, 255, 255, 255));
        zp_fill_rrect(&t, zp_rect(cx - GUI_ZSR_CHIP_SIZE * 0.5f, cy - GUI_ZSR_CHIP_SIZE * 0.5f,
                                  (float)GUI_ZSR_CHIP_SIZE, (float)GUI_ZSR_CHIP_SIZE),
                      zp_radii_uniform((float)GUI_ZSR_CHIP_RADIUS), &p);
        zicons_render_glyph(&t, cmd->radius, cx - 8.5f, cy - 8.5f, 17.0f,
                            ZP_ARGB(focus ? 245 : 175, 226, 238, 255), -1.0f);
    }

    /* Controls */
    static const int glyph_of[3] = { ZI_CLOSE, ZI_MINIMIZE, ZI_MAXIMIZE };
    for (int i = 0; i < 3; ++i) {
        zsr_rect_t r = zsr_ctl_rect(F, i);
        bool hot = (i == cmd->y0);
        float g = hot ? 1.4f : 0.0f;
        zp_rect_t b = zp_rect((float)r.x - g, (float)r.y - g, (float)r.width + 2.0f * g, (float)r.height + 2.0f * g);
        uint32_t bg = ZP_ARGB(hot ? 46 : 20, 255, 255, 255);
        if (hot && i == 0) bg = ZP_ARGB(204, 251, 113, 133);
        zp_paint_solid(&p, bg);
        zp_fill_rrect(&t, b, zp_radii_uniform((float)GUI_ZSR_CONTROL_RADIUS), &p);
        zp_paint_solid(&p, ZP_ARGB(22, 255, 255, 255));
        zp_stroke_rrect(&t, b, zp_radii_uniform((float)GUI_ZSR_CONTROL_RADIUS), 1.0f, &p);
        zicons_render_glyph(&t, glyph_of[i], b.x + b.w * 0.5f - 6.5f, b.y + b.h * 0.5f - 6.5f, 13.0f,
                            ZP_ARGB(hot || focus ? 240 : 185, 240, 246, 255), -1.0f);
    }

    if (!(cmd->x0 & 4)) {
        ztext_target_t zt;
        zsr_zt_target(&zt, s, clip);
        int title_x = F.x + 18 + GUI_ZSR_CHIP_SIZE + 10;
        zsr_rect_t first = zsr_ctl_rect(F, 1);
        ztext_draw_ellipsized(&zt, ZTEXT_13_BOLD, title_x, F.y + TB / 2 + 5, cmd->text,
                              ZP_ARGB(focus ? 245 : 190, 244, 248, 255), 0,
                              first.x - 12 - title_x);
    }
}

static void zsr_build_zarqaa_window(

    zsr_command_list_t *list,

    zsr_rect_t frame,

    struct window *app

)

{

    zsr_rect_t screen_clip = zsr_rect_make(0, 0, 32767, 32767);

    if (!app) return;

    /* Focused windows get the bright glass; background ones sit back. */
    bool is_focus = (app == wm_get_focused()) && !app->minimized;
    bool is_calculator = ZARQAA_CALCULATOR_TITLE_PILOT && app->app_id == APP_CALCULATOR;

    /* Did the window ask for a content repaint? Only then does the GPU surface
     * need a re-upload; otherwise we just redraw it at its (possibly new) pos. */
    bool content_changed = app->needs_redraw;
    int gdx = 0, gdy = 0, gdw = 0, gdh = 0;
    if (content_changed) {
        if (app->dirty_w > 0 && app->dirty_h > 0) {
            gdx = app->dirty_x;
            gdy = app->dirty_y;
            gdw = app->dirty_w;
            gdh = app->dirty_h;
        } else {
            gdw = app->width;
            gdh = app->height;
        }
        app->dirty_w = 0;
        app->dirty_h = 0;
    }

    zsr_render_app_into_buffer(app);
    if (content_changed)
        zsr_update_content_opacity(app, gdx, gdy, gdw, gdh);



    if (app->frameless) {

        /* When the GPU compositor is live it paints the content as a textured
         * quad on top of the presented frame, so skip the CPU blit here.
         * Otherwise fall back to the software path. */

        if (app->content_buffer && !virgl_compositor_is_available())

            zsr_emit_blit_buffer(list, zsr_rect_make(frame.x, frame.y, app->width, app->height),

                                 app->content_buffer, app->width * 4, frame);
        if (app->content_buffer && !virgl_compositor_is_available() && list->count > 0 &&
            list->commands[list->count - 1].opcode == ZSR_CMD_BLIT_BUFFER)
            list->commands[list->count - 1].buffer_opaque = app->content_opaque;

        zsr_record_gpu_content(frame.x, frame.y, app->width, app->height,

                                app->content_buffer, content_changed,

                                frame.x, frame.y, frame.width, frame.height,
                                gdx, gdy, gdw, gdh);

        return;

    }



    /* Window body (must stay the first command: the renderer folds it into the wallpaper) */

    zsr_emit_rounded_rect(list, frame, ZSR_CHROME_RADIUS, screen_clip,
                          ZSR_RGBA(11, 24, 58, 255));

    if (!g_skip_shadow_emit) {
        zsr_command_t *sh = zsr_emit_op(list, ZSR_CMD_SHADOW, frame, ZSR_CHROME_RADIUS, screen_clip,
                                        is_focus ? ZSR_RGBA(0, 2, 12, 170) : ZSR_RGBA(0, 4, 18, 110));
        if (sh) sh->thickness = is_focus ? ZSR_SHADOW_BLUR + 6 : ZSR_SHADOW_BLUR,
                sh->y0 = is_focus ? ZSR_SHADOW_DY + 3 : ZSR_SHADOW_DY;
    }

    /* Titlebar band: the frame's rounded rect clipped to the bar keeps the top
     * corners rounded; focus lightens it like the reference's white sheen. */
    zsr_rect_t bar = zsr_rect_make(frame.x, frame.y, frame.width, ZSR_TITLEBAR_HEIGHT);
    zsr_emit_rounded_rect(list, frame, ZSR_CHROME_RADIUS, bar,
                          is_focus ? ZSR_RGBA(27, 47, 96, 255) : ZSR_RGBA(17, 31, 66, 255));
    zsr_emit_aa_line(list, frame.x + 1, frame.y + ZSR_TITLEBAR_HEIGHT - 1,
                     frame.x + frame.width - 2, frame.y + ZSR_TITLEBAR_HEIGHT - 1, 1,
                     ZSR_RGBA(255, 255, 255, 23));

    /* Border: cyan on the focused window, white 20% otherwise; plus an inset top highlight. */
    zsr_emit_aa_ring(list, frame, ZSR_CHROME_RADIUS, 1,
                     is_focus ? ZSR_RGBA(125, 211, 252, 140) : ZSR_RGBA(255, 255, 255, 51));
    zsr_emit_aa_line(list, frame.x + ZSR_CHROME_RADIUS, frame.y + 1,
                     frame.x + frame.width - ZSR_CHROME_RADIUS, frame.y + 1, 1,
                     ZSR_RGBA(255, 255, 255, is_focus ? 80 : 56));

    /* Chip, controls and title are painted together by zpaint/ztext. */
    {
        int hover_idx = g_cache_hover_valid ? g_cache_hover - 1 : zsr_controls_hover_index(frame);
        const zicons_app_t *ai = zicons_app_lookup(app->app_id);
        zsr_command_t *pc = zsr_emit_paint(list, frame, bar, zsr_paint_titlebar);
        if (pc) {
            pc->x0 = (is_focus ? 1 : 0) | (app->maximized ? 2 : 0) | (is_calculator ? 4 : 0);
            pc->y0 = hover_idx;
            pc->radius = ai ? ai->icon : ZI_BRAND;
            int n = 0;
            while (app->title[n] && n < ZSR_MAX_TEXT - 1) { pc->text[n] = app->title[n]; ++n; }
            pc->text[n] = '\0';
        }
    }
    if (is_calculator) {
        int title_x = frame.x + 18 + GUI_ZSR_CHIP_SIZE + 10;
        zsr_rect_t first_ctl = zsr_ctl_rect(frame, 1);
        zsr_rect_t title_clip = zsr_rect_make(title_x, frame.y, first_ctl.x - 12 - title_x, ZSR_TITLEBAR_HEIGHT);
        zsr_emit_alpha_mask(list, title_x, frame.y + (ZSR_TITLEBAR_HEIGHT - ZSR_CALC_TITLE_HEIGHT) / 2,
                            ZSR_CALC_TITLE_MASK, ZSR_CALC_TITLE_WIDTH, ZSR_CALC_TITLE_HEIGHT,
                            title_clip, ZSR_RGBA(244, 248, 255, is_focus ? 245 : 190));
    }

    /* App content, 1px hairline around it */

    if (app->content_buffer) {

        int ox, oy;

        zsr_content_origin(app, frame, &ox, &oy);

        zsr_rect_t cr = zsr_rect_make(ox, oy, app->width, app->height);

        zsr_emit_border(list, zsr_rect_make(ox - 1, oy - 1, app->width + 2, app->height + 2),

                        0, 1, screen_clip, ZSR_RGBA(255, 255, 255, 28));

        /* GPU path: the content is composited after present. CPU fallback
         * blits it inline when Virgl is unavailable. */

        if (!virgl_compositor_is_available()) {
            zsr_emit_blit_buffer(list, cr, app->content_buffer, app->width * 4, cr);
            if (list->count > 0 && list->commands[list->count - 1].opcode == ZSR_CMD_BLIT_BUFFER)
                list->commands[list->count - 1].buffer_opaque = app->content_opaque;
            /* Recede background windows so the active one stands out. */
            if (!is_focus)
                zsr_emit_rounded_rect(list, cr, 0, cr, ZSR_RGBA(4, 10, 28, 72));
        }

        zsr_record_gpu_content(ox, oy, app->width, app->height, app->content_buffer, content_changed,
                               frame.x, frame.y, frame.width, frame.height,
                               gdx, gdy, gdw, gdh);

    }

}



/* ── 9-slice soft shadow ──────────────────────────────────────────────────
 * A full per-window shadow costs hundreds of thousands of expensive distance
 * samples. Render one reference shadow per focus state, then stretch its four
 * edges and copy its four corners. The edge profile is constant along the
 * edge, so horizontal/vertical stretching is visually identical. */
#define ZSR_SHADOW_SLICE (ZSR_SHADOW_BLUR + ZSR_SHADOW_DY + ZSR_CHROME_RADIUS + 8)
#define ZSR_SHADOW_REF_SIDE (6 * ZSR_SHADOW_SLICE)
static uint32_t *g_shadow_ref[2];   /* [0]=background, [1]=focused */

static void zsr_shadow_ref_build(int focus)
{
    focus = focus ? 1 : 0;
    if (g_shadow_ref[focus]) return;

    int side = ZSR_SHADOW_REF_SIDE;
    uint32_t *buf = zsr_alloc_window_buffer(side, side);
    if (!buf) return;

    memset(buf, 0, (size_t)side * side * sizeof(uint32_t));
    /* Reference: 0 34px 84px rgba(0,0,0,.48); blur capped for the slice size. */
    zp_target_t zt;
    zp_target_init(&zt, buf, side, side, side);
    zp_shadow_rrect(&zt, zp_rect((float)ZSR_SHADOW_SLICE, (float)ZSR_SHADOW_SLICE,
                                 (float)(4 * ZSR_SHADOW_SLICE), (float)(4 * ZSR_SHADOW_SLICE)),
                    zp_radii_uniform((float)ZSR_CHROME_RADIUS),
                    0.0f, (float)(ZSR_SHADOW_DY + (focus ? 4 : 0)),
                    (float)(ZSR_SHADOW_BLUR + (focus ? 28 : 12)), 0.0f,
                    ZP_ARGB(focus ? 190 : 130, 0, 0, 0), 0);
    g_shadow_ref[focus] = buf;
}

static void zsr_blit_slice(uint32_t *dst, int dw, int dh, zsr_rect_t dr,
                           const uint32_t *src, int sstride,
                           int sx0, int sy0, int sw, int sh,
                           bool stretch_x, bool stretch_y)
{
    zsr_rect_t v = zsr_rect_clip(dr, zsr_rect_make(0, 0, dw, dh));
    if (zsr_rect_empty(v) || !src) return;
    int src_x1 = sx0 + sw, src_y1 = sy0 + sh;

    for (int y = v.y; y < v.y + v.height; ++y) {
        int sy = sy0 + (stretch_y ? (y - dr.y) * sh / dr.height : (y - dr.y));
        if (sy >= src_y1) sy = src_y1 - 1;
        const uint32_t *srow = src + (size_t)sy * sstride;
        uint32_t *drow = dst + (size_t)y * dw;
        for (int x = v.x; x < v.x + v.width; ++x) {
            int sx = sx0 + (stretch_x ? (x - dr.x) * sw / dr.width : (x - dr.x));
            if (sx >= src_x1) sx = src_x1 - 1;
            uint32_t p = srow[sx];
            uint32_t a = p >> 24;
            if (a) drow[x] = zsr_px_over(drow[x], p & 0x00FFFFFFu, (int)a);
        }
    }
}

/* Build the per-window shadow cache from the 9-slice reference (cheap). */
static bool zsr_shadow_cache_ensure(struct window *w, zsr_rect_t frame);

/* Compose the cached reference shadow into w->shadow_cache (w+2S x h+2S). */
static void zsr_shadow_cache_compose(struct window *w, zsr_rect_t frame)
{
    if (!w || !w->shadow_cache) return;
    int focus = (w == wm_get_focused()) && !w->minimized;
    zsr_shadow_ref_build(focus);
    const uint32_t *src = g_shadow_ref[focus ? 1 : 0];
    if (!src) return;

    int S = ZSR_SHADOW_SLICE;
    int dw = w->shadow_cache_w, dh = w->shadow_cache_h;
    int stride = ZSR_SHADOW_REF_SIDE;
    zsr_rect_t R = zsr_rect_make(S, S, frame.width, frame.height);

    /* Corners. */
    zsr_blit_slice(w->shadow_cache, dw, dh, zsr_rect_make(R.x - S, R.y - S, S, S),
                   src, stride, 0, 0, S, S, false, false);
    zsr_blit_slice(w->shadow_cache, dw, dh, zsr_rect_make(R.x + R.width, R.y - S, S, S),
                   src, stride, 5 * S, 0, S, S, false, false);
    zsr_blit_slice(w->shadow_cache, dw, dh, zsr_rect_make(R.x - S, R.y + R.height, S, S),
                   src, stride, 0, 5 * S, S, S, false, false);
    zsr_blit_slice(w->shadow_cache, dw, dh, zsr_rect_make(R.x + R.width, R.y + R.height, S, S),
                   src, stride, 5 * S, 5 * S, S, S, false, false);

    /* Edges stretched along the window side. */
    zsr_blit_slice(w->shadow_cache, dw, dh, zsr_rect_make(R.x, R.y - S, R.width, S),
                   src, stride, 3 * S, 0, S, S, true, false);
    zsr_blit_slice(w->shadow_cache, dw, dh, zsr_rect_make(R.x, R.y + R.height, R.width, S),
                   src, stride, 3 * S, 5 * S, S, S, true, false);
    zsr_blit_slice(w->shadow_cache, dw, dh, zsr_rect_make(R.x - S, R.y, S, R.height),
                   src, stride, 0, 3 * S, S, S, false, true);
    zsr_blit_slice(w->shadow_cache, dw, dh, zsr_rect_make(R.x + R.width, R.y, S, R.height),
                   src, stride, 5 * S, 3 * S, S, S, false, true);
}

/* Emit the cached shadow as eight ring slices so the transparent interior is
 * never touched. Source pointers index directly into the shadow cache. */
static void zsr_emit_shadow_slices(zsr_command_list_t *list, struct window *w,
                                   zsr_rect_t f, zsr_rect_t clip)
{
    if (!w || !w->shadow_cache_valid || !w->shadow_cache) return;
    int S = ZSR_SHADOW_SLICE;
    int stride = w->shadow_cache_w;
    uint32_t *base = w->shadow_cache;

    /* corners */
    zsr_emit_blit_buffer(list, zsr_rect_make(f.x - S, f.y - S, S, S),
                         base + 0 * stride + 0, stride * 4, clip);
    zsr_emit_blit_buffer(list, zsr_rect_make(f.x + f.width, f.y - S, S, S),
                         base + 0 * stride + (S + f.width), stride * 4, clip);
    zsr_emit_blit_buffer(list, zsr_rect_make(f.x - S, f.y + f.height, S, S),
                         base + (S + f.height) * stride + 0, stride * 4, clip);
    zsr_emit_blit_buffer(list, zsr_rect_make(f.x + f.width, f.y + f.height, S, S),
                         base + (S + f.height) * stride + (S + f.width), stride * 4, clip);
    /* top / bottom */
    zsr_emit_blit_buffer(list, zsr_rect_make(f.x, f.y - S, f.width, S),
                         base + 0 * stride + S, stride * 4, clip);
    zsr_emit_blit_buffer(list, zsr_rect_make(f.x, f.y + f.height, f.width, S),
                         base + (S + f.height) * stride + S, stride * 4, clip);
    /* left / right */
    zsr_emit_blit_buffer(list, zsr_rect_make(f.x - S, f.y, S, f.height),
                         base + S * stride + 0, stride * 4, clip);
    zsr_emit_blit_buffer(list, zsr_rect_make(f.x + f.width, f.y, S, f.height),
                         base + S * stride + (S + f.width), stride * 4, clip);
}

static bool zsr_shadow_cache_ensure(struct window *w, zsr_rect_t frame)
{
    if (!g_shadow_cache_enabled || !w || frame.width <= 0 || frame.height <= 0)
        return false;
    bool focus = (w == wm_get_focused()) && !w->minimized;
    int S = ZSR_SHADOW_SLICE;
    int sw = frame.width + 2 * S, sh = frame.height + 2 * S;
    if (w->shadow_cache && w->shadow_cache_valid &&
        w->shadow_cache_focus == focus &&
        w->shadow_cache_w == sw && w->shadow_cache_h == sh)
        return true;

    if (w->shadow_cache_w != sw || w->shadow_cache_h != sh) {
        if (w->shadow_cache) kfree(w->shadow_cache);
        w->shadow_cache = zsr_alloc_window_buffer(sw, sh);
        w->shadow_cache_w = sw;
        w->shadow_cache_h = sh;
    } else if (w->shadow_cache) {
        memset(w->shadow_cache, 0, (size_t)sw * sh * sizeof(uint32_t));
    }
    w->shadow_cache_valid = false;
    if (!w->shadow_cache) return false;
    zsr_shadow_cache_compose(w, frame);
    w->shadow_cache_valid = true;
    w->shadow_cache_focus = focus;
    return true;
}

/* ── Cached window surfaces (Phase D) ─────────────────────────────────────
 * Chrome + content live in a frame-sized surface; the soft shadow lives in a
 * second, usually larger surface that only changes with size/focus. Moving a
 * window then costs one clipped blit instead of redrawing gradients, text,
 * rings and the shadow every frame. */
static zsr_command_list_t g_cache_cmds;

static bool zsr_window_cache_build(struct window *w, zsr_rect_t frame)
{
    if (!w || frame.width <= 0 || frame.height <= 0) return false;
    /* The GPU compositor already owns window content on VirGL machines. */
    if (virgl_compositor_is_available()) return false;

    bool focus = (w == wm_get_focused()) && !w->minimized;
    int hover = zsr_controls_hover_index(frame) + 1;
    int S = ZSR_SHADOW_SLICE;
    int cw = frame.width, ch = frame.height;
    int sw = cw + 2 * S, sh = ch + 2 * S;

    bool content_ok = w->frame_cache && w->frame_cache_valid &&
                      w->frame_cache_w == cw && w->frame_cache_h == ch &&
                      w->frame_cache_focus == focus && w->frame_cache_hover == hover &&
                      !w->needs_redraw;
    bool shadow_ok = w->shadow_cache && w->shadow_cache_valid &&
                     w->shadow_cache_focus == focus &&
                     w->shadow_cache_w == sw && w->shadow_cache_h == sh;
    if (content_ok && shadow_ok) return true;
    g_layer_rebuilds++;

    if (!content_ok) {
        if (w->frame_cache_w != cw || w->frame_cache_h != ch) {
            if (w->frame_cache) kfree(w->frame_cache);
            w->frame_cache = zsr_alloc_layer_buffer(cw, ch);
            w->frame_cache_w = cw;
            w->frame_cache_h = ch;
        } else if (w->frame_cache) {
            memset(w->frame_cache, 0, (size_t)cw * ch * sizeof(uint32_t));
        }
        w->frame_cache_valid = false;
        if (!w->frame_cache) return false;

        zsr_commands_reset(&g_cache_cmds);
        g_cache_hover_valid = true;
        g_cache_hover = hover;
        zsr_build_zarqaa_window(&g_cache_cmds, zsr_rect_make(0, 0, cw, ch), w);
        g_cache_hover_valid = false;

        zsr_surface_t cs = { w->frame_cache, cw, ch, cw * 4 };
        zsr_rect_t cclip = zsr_rect_make(0, 0, cw, ch);
        zsr_rect_t huge = zsr_rect_make(0, 0, 32767, 32767);
        g_offscreen_render = true;
        for (uint32_t i = 0; i < g_cache_cmds.count; ++i) {
            zsr_command_t *cmd = &g_cache_cmds.commands[i];
            if (cmd->opcode != ZSR_CMD_SHADOW)
                zsr_execute_command(&cs, cmd, cclip, huge);
        }
        g_offscreen_render = false;
        zsr_layer_scan(w->frame_cache, cw, ch);
        w->frame_cache_valid = true;
        w->frame_cache_focus = focus;
        w->frame_cache_hover = hover;
    }

    if (!shadow_ok) {
        if (w->shadow_cache_w != sw || w->shadow_cache_h != sh) {
            if (w->shadow_cache) kfree(w->shadow_cache);
            w->shadow_cache = zsr_alloc_window_buffer(sw, sh);
            w->shadow_cache_w = sw;
            w->shadow_cache_h = sh;
        } else if (w->shadow_cache) {
            memset(w->shadow_cache, 0, (size_t)sw * sh * sizeof(uint32_t));
        }
        w->shadow_cache_valid = false;
        if (!w->shadow_cache) return false;
        zsr_shadow_cache_compose(w, frame);
        w->shadow_cache_valid = true;
        w->shadow_cache_focus = focus;
    }
    return w->frame_cache_valid;
}

/* ------------------------------------------------------------

   Top bar

   ------------------------------------------------------------ */




/* Floating top bar pill; ZSR_TOPBAR_H is the band reserved above windows. */
static zsr_rect_t zsr_topbar_pill(int sw)
{
    int w = sw - 42;
    if (w > GUI_ZSR_TOPBAR_PILL_MAX_WIDTH) w = GUI_ZSR_TOPBAR_PILL_MAX_WIDTH;
    return zsr_rect_make((sw - w) / 2, GUI_ZSR_TOPBAR_PILL_TOP, w, GUI_ZSR_TOPBAR_PILL_HEIGHT);
}

#define ZSR_NUM_DOCK 11

/* ── Glass: pill bitmaps baked once from the pre-blurred wallpaper ─────────── */
typedef struct {
    zp_bitmap_t bm;
    int ox, oy;     /* screen position of the bitmap's top-left */
} zsr_glass_t;

static zsr_glass_t g_glass_top, g_glass_dock;
static int g_glass_w, g_glass_h;

static void zsr_glass_free(zsr_glass_t *g)
{
    if (g->bm.px) zp_bitmap_free(&g->bm);
    g->bm.px = NULL;
}

/* Reference .glass: blurred+saturated backdrop, 135deg white 16%->3.5% sheen,
 * 1px white border, inset top highlight, soft drop shadow underneath. */
static void zsr_glass_bake(zsr_glass_t *g, zsr_rect_t box, float radius, int margin,
                           float sh_dy, float sh_blur, int sh_alpha)
{
    zsr_glass_free(g);
    int bw = box.width + 2 * margin, bh = box.height + 2 * margin;
    if (zp_bitmap_alloc(&g->bm, bw, bh) != 0) { g->bm.px = NULL; return; }
    g->ox = box.x - margin;
    g->oy = box.y - margin;

    zp_target_t t;
    zp_target_from_bitmap(&t, &g->bm);
    zp_rect_t b = zp_rect((float)margin, (float)margin, (float)box.width, (float)box.height);
    zp_radii_t rad = zp_radii_uniform(radius);
    zp_paint_t p;

    zp_shadow_rrect(&t, b, rad, 0.0f, sh_dy, sh_blur, 0.0f, ZP_ARGB(sh_alpha, 0, 0, 0), 1);

    if (g_wallpaper_blur) {
        zp_bitmap_t src;
        src.px = g_wallpaper_blur; src.w = g_wallpaper_cache_width;
        src.h = g_wallpaper_cache_height; src.stride_px = g_wallpaper_cache_width;
        zp_blit_rrect(&t, &src, box.x, box.y, box.width, box.height, margin, margin, rad, 255);
    }
    zp_stop_t sheen[2] = { { 0.0f, ZP_ARGB(41, 255, 255, 255) }, { 1.0f, ZP_ARGB(9, 255, 255, 255) } };
    zp_paint_linear_css(&p, b, 135.0f, sheen, 2);
    zp_fill_rrect(&t, b, rad, &p);
    zp_paint_solid(&p, ZP_ARGB(46, 255, 255, 255));
    zp_stroke_rrect(&t, b, rad, 1.0f, &p);
    zp_inset_shadow_rrect(&t, b, rad, 0.0f, 1.0f, ZP_ARGB(51, 255, 255, 255));
}

#define ZSR_TOP_GLASS_MARGIN  40
#define ZSR_TOPBAR_PAINT_H    (ZSR_TOPBAR_H + 40)   /* band + shadow fade */
#define ZSR_DOCK_GLASS_MARGIN 60


static void zsr_glass_ensure(void)
{
    if (!g_glass_dirty && g_glass_w == g_screen_w && g_glass_h == g_screen_h &&
        g_glass_top.bm.px && g_glass_dock.bm.px)
        return;
    g_glass_dirty = false;
    g_glass_w = g_screen_w;
    g_glass_h = g_screen_h;
    zsr_glass_bake(&g_glass_top, zsr_topbar_pill(g_screen_w), (float)GUI_ZSR_TOPBAR_PILL_RADIUS,
                   ZSR_TOP_GLASS_MARGIN, 6.0f, 26.0f, 80);
    int dw = ZSR_NUM_DOCK * GUI_ZSR_DOCK_ITEM + (ZSR_NUM_DOCK - 1) * GUI_ZSR_DOCK_GAP
             + 2 * GUI_ZSR_DOCK_PAD_X;
    int dh = GUI_ZSR_DOCK_ITEM + 2 * GUI_ZSR_DOCK_PAD_Y;
    zsr_glass_bake(&g_glass_dock,
                   zsr_rect_make((g_screen_w - dw) / 2, g_screen_h - GUI_ZSR_DOCK_BOTTOM - dh, dw, dh),
                   (float)GUI_ZSR_DOCK_RADIUS, ZSR_DOCK_GLASS_MARGIN, 14.0f, 40.0f, 110);
}

/* "04:06 PM", as in the reference. */
static void zsr_clock_12h(char *out, int cap)
{
    uint64_t now = zb_now();
    int hh = (int)((now / 3600) % 24), mm = (int)((now / 60) % 60);
    int h12 = hh % 12 == 0 ? 12 : hh % 12;
    snprintf(out, cap, "%02d:%02d %s", h12, mm, hh >= 12 ? "PM" : "AM");
}

/* Green status light: soft glow + 8px dot (box-shadow 0 0 12px). */
static void zsr_paint_status_light(zp_target_t *t, float cx, float cy)
{
    zp_paint_t p;
    zp_stop_t g[2] = { { 0.0f, ZP_ARGB(150, 86, 227, 159) }, { 1.0f, ZP_ARGB(0, 86, 227, 159) } };
    zp_paint_radial(&p, cx, cy, 12.0f, g, 2);
    zp_fill_ellipse(t, cx, cy, 12.0f, 12.0f, &p);
    zp_paint_solid(&p, ZP_ARGB(255, 86, 227, 159));
    zp_fill_ellipse(t, cx, cy, 4.0f, 4.0f, &p);
}

static void zsr_paint_topbar(zsr_surface_t *s, const zsr_command_t *cmd, zsr_rect_t clip)
{
    (void)cmd;
    zp_target_t t;
    zsr_zp_target(&t, s, clip);
    ztext_target_t zt;
    zsr_zt_target(&zt, s, clip);
    zsr_glass_ensure();

    zsr_rect_t pill = zsr_topbar_pill(g_screen_w);
    if (g_glass_top.bm.px) zp_blit(&t, &g_glass_top.bm, g_glass_top.ox, g_glass_top.oy, 255);

    float cy = (float)pill.y + pill.height * 0.5f;
    int icy = pill.y + pill.height / 2;
    zp_paint_t p;

    /* Brand chip + wordmark */
    float chx = (float)(pill.x + 18);
    zp_stop_t brand[2] = { { 0.0f, ZP_ARGB(255, 96, 165, 250) }, { 1.0f, ZP_ARGB(255, 139, 92, 246) } };
    zp_rect_t chip = zp_rect(chx, cy - 14.0f, 28.0f, 28.0f);
    zp_paint_linear_css(&p, chip, 135.0f, brand, 2);
    zp_fill_rrect(&t, chip, zp_radii_uniform((float)GUI_ZSR_CHIP_RADIUS), &p);
    zicons_render_glyph(&t, ZI_BRAND, chx + 14.0f - 8.5f, cy - 8.5f, 17.0f, ZP_ARGB(255, 255, 255, 255), -1.0f);
    ztext_draw(&zt, ZTEXT_13_BOLD, pill.x + 18 + 28 + 12, icy + 5, "ZARQAA",
               ZP_ARGB(255, 255, 255, 255), ZTEXT_LS(520));

    /* Centered status: light + tracked caps. */
    {
        const char *status = "WORKSPACE \xC2\xB7 ORBIT ONE";
        int tw = ztext_measure(ZTEXT_12_REGULAR, status, ZTEXT_LS(1200));
        int gw = 8 + 12 + tw;
        int gx = pill.x + (pill.width - gw) / 2;
        zsr_paint_status_light(&t, (float)gx + 4.0f, cy);
        ztext_draw(&zt, ZTEXT_12_REGULAR, gx + 20, icy + 4, status, ZP_ARGB(199, 255, 255, 255), ZTEXT_LS(1200));
    }

    /* Clock + light on the right. */
    {
        char buf[24];
        zsr_clock_12h(buf, sizeof(buf));
        int dot_x = pill.x + pill.width - 14 - 4;
        zsr_paint_status_light(&t, (float)dot_x, cy);
        int tw = ztext_measure(ZTEXT_13_REGULAR, buf, 0);
        ztext_draw(&zt, ZTEXT_13_REGULAR, dot_x - 4 - 12 - tw, icy + 5, buf, ZP_ARGB(204, 255, 255, 255), 0);
    }
}

static void zsr_build_topbar(zsr_command_list_t *list, int sw)
{
    zsr_rect_t pill = zsr_topbar_pill(sw);
    /* Painted area stays inside the reserved band so damage of the band always covers it. */
    zsr_rect_t area = zsr_rect_make(pill.x - ZSR_TOP_GLASS_MARGIN, 0,
                                    pill.width + 2 * ZSR_TOP_GLASS_MARGIN, ZSR_TOPBAR_PAINT_H);
    zsr_emit_paint(list, area, area, zsr_paint_topbar);
}



static uint64_t g_topbar_minute = ~0ull;



static void zsr_tick_topbar(zsr_compositor_t *compositor)

{

    uint64_t minute = zb_now() / 60;

    if (minute == g_topbar_minute) return;

    g_topbar_minute = minute;

    zsr_damage_add(&compositor->damage, zsr_rect_make(0, 0, g_screen_w, ZSR_TOPBAR_PAINT_H));

}



/* ------------------------------------------------------------

   Keep the window frame in sync with the hosted app

   ------------------------------------------------------------ */

static int g_sync_w, g_sync_h;

static bool g_force_center;



/* Remember where each window was left so switching apps does not recenter it */
static struct { int id, x, y, w, h; bool has_frame; } g_win_pos[ZSR_POS_SLOTS];

static int g_win_pos_next;



static void zsr_pos_store(int id, int x, int y, int w, int h)

{

    for (int i = 0; i < ZSR_POS_SLOTS; ++i)

        if (g_win_pos[i].id == id) { g_win_pos[i].x = x; g_win_pos[i].y = y; g_win_pos[i].w = w; g_win_pos[i].h = h; g_win_pos[i].has_frame = true; return; }

    g_win_pos[g_win_pos_next].id = id;

    g_win_pos[g_win_pos_next].x = x;

    g_win_pos[g_win_pos_next].y = y;

    g_win_pos[g_win_pos_next].w = w;

    g_win_pos[g_win_pos_next].h = h;

    g_win_pos[g_win_pos_next].has_frame = true;

    g_win_pos_next = (g_win_pos_next + 1) % ZSR_POS_SLOTS;

}



static bool zsr_pos_load(int id, int *x, int *y, int *w, int *h)

{

    for (int i = 0; i < ZSR_POS_SLOTS; ++i)

        if (g_win_pos[i].id == id && g_win_pos[i].has_frame) {

            if (x) *x = g_win_pos[i].x;
            if (y) *y = g_win_pos[i].y;
            if (w) *w = g_win_pos[i].w;
            if (h) *h = g_win_pos[i].h;
            return true;

        }

    return false;

}



zsr_compositor_t *zsr_get_desktop_compositor(void);

void zsr_request_full_redraw(zsr_compositor_t *compositor);

bool zsr_set_wallpaper_pixels(const uint32_t *pixels, int img_w, int img_h) {
    if (!pixels || img_w <= 0 || img_h <= 0) return false;

    int w = g_wallpaper_cache_width;
    int h = g_wallpaper_cache_height;
    if (!g_wallpaper_cache || w <= 0 || h <= 0) {
        w = fb_get_width();
        h = fb_get_height();
        zsr_pre_render_wallpaper(w, h);
        if (!g_wallpaper_cache) return false;
        w = g_wallpaper_cache_width;
        h = g_wallpaper_cache_height;
    }

    for (int y = 0; y < h; y++) {
        int src_y = (y * img_h) / h;
        if (src_y >= img_h) src_y = img_h - 1;
        uint32_t *dst_row = g_wallpaper_cache + (size_t)y * w;
        const uint32_t *src_row = pixels + (size_t)src_y * img_w;
        for (int x = 0; x < w; x++) {
            int src_x = (x * img_w) / w;
            if (src_x >= img_w) src_x = img_w - 1;
            dst_row[x] = src_row[src_x] | 0xFF000000;
        }
    }

    /* The new image overwrote the baked icons. */
    g_icons_baked = false;
    zsr_build_wallpaper_blur();

    /* Invalidate all cached tint surfaces so glass elements re-sample new wallpaper */
    for (int i = 0; i < ZSR_TINT_SLOTS; i++) {
        g_tint_w[i] = 0;
        g_tint_h[i] = 0;
    }

    zsr_compositor_t *comp = zsr_get_desktop_compositor();
    if (comp) {
        zsr_request_full_redraw(comp);
    }
    return true;
}



static void zsr_toggle_maximize(struct window *app, zsr_compositor_t *compositor)

{

    if (!app || app->frameless) return;

    zsr_rect_t old_frame = zsr_frame_for_window(app, compositor);



    int dock_top = g_screen_h - GUI_DOCK_RESERVED_BOTTOM;

    int max_frame_h = (dock_top - GUI_WINDOW_DOCK_GAP) - (ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP);

    int max_frame_w = g_screen_w - 2 * GUI_WINDOW_EDGE_MARGIN;



    if (!app->maximized) {

        /* Save current dimensions and frame pos */

        app->saved_x = app->x;

        app->saved_y = app->y;

        app->saved_w = app->width;

        app->saved_h = app->height;



        int target_cw = max_frame_w - 2 * ZSR_WIN_PAD;

        int target_ch = max_frame_h - ZSR_TITLEBAR_HEIGHT - ZSR_WIN_PAD;
        if (target_cw < ZSR_MIN_WINDOW_WIDTH || target_ch < ZSR_MIN_WINDOW_HEIGHT)
            return;

        uint32_t *new_buf = zsr_alloc_window_buffer(target_cw, target_ch);
        if (!new_buf) return;

        {
            if (app->content_buffer) {

                kfree(app->content_buffer);

            }

            app->content_buffer = new_buf;

            app->width = target_cw;

            app->height = target_ch;

            surface_init(&app->surface, 0, 0, target_cw, target_ch);

            if (app->on_resize) {

                app->on_resize(app, target_cw, target_ch);

            }

        }



        compositor->main_window.bounds.x = GUI_WINDOW_EDGE_MARGIN;

        compositor->main_window.bounds.y = ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP;

        compositor->main_window.bounds.width = max_frame_w;

        compositor->main_window.bounds.height = max_frame_h;



        /* WM geometry is the single source of truth for the ZSR frame, so the
         * content rect has to move too — otherwise only the app buffer would
         * resize while the chrome stayed at the old position. */
        app->x = GUI_WINDOW_EDGE_MARGIN + ZSR_WIN_PAD;

        app->y = ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP + ZSR_TITLEBAR_HEIGHT;

        app->maximized = true;

        app->snap_state = ZSR_SNAP_MAXIMIZE;

    } else {

        /* Restore original size, normalized to the shared window minimum. */

        int orig_w = app->saved_w;

        int orig_h = app->saved_h;

        if (orig_w < ZSR_MIN_WINDOW_WIDTH) orig_w = 400;

        if (orig_h < ZSR_MIN_WINDOW_HEIGHT) orig_h = 300;



        uint32_t *new_buf = zsr_alloc_window_buffer(orig_w, orig_h);
        if (!new_buf) return;

        {
            if (app->content_buffer) {

                kfree(app->content_buffer);

            }

            app->content_buffer = new_buf;

            app->width = orig_w;

            app->height = orig_h;

            surface_init(&app->surface, 0, 0, orig_w, orig_h);

            if (app->on_resize) {

                app->on_resize(app, orig_w, orig_h);

            }

        }



        int rx = app->saved_x - ZSR_WIN_PAD;

        int ry = app->saved_y - ZSR_TITLEBAR_HEIGHT;

        int rw = orig_w + 2 * ZSR_WIN_PAD;

        int rh = ZSR_TITLEBAR_HEIGHT + orig_h + ZSR_WIN_PAD;



        if (rx < GUI_WINDOW_EDGE_MARGIN) rx = GUI_WINDOW_EDGE_MARGIN;

        if (ry < ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP) ry = ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP;

        if (rx + rw > g_screen_w) rx = (g_screen_w - rw) / 2;

        if (ry + rh > dock_top - GUI_WINDOW_DOCK_GAP) ry = ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP;



        compositor->main_window.bounds.x = rx;

        compositor->main_window.bounds.y = ry;

        compositor->main_window.bounds.width = rw;

        compositor->main_window.bounds.height = rh;



        app->x = rx + ZSR_WIN_PAD;

        app->y = ry + ZSR_TITLEBAR_HEIGHT;

        app->maximized = false;

        app->snap_state = ZSR_SNAP_NONE;
        zsr_clamp_window_to_desktop(app);
        compositor->main_window.bounds = zsr_wm_frame_geometry(app);

    }



    g_sync_w = compositor->main_window.bounds.width;

    g_sync_h = compositor->main_window.bounds.height;

    compositor->main_window.previous_bounds = compositor->main_window.bounds;

    app->needs_redraw = true;

    /* Repaint the vacated and the new footprint only. */
    zsr_damage_frame(&compositor->damage, old_frame);
    zsr_damage_frame(&compositor->damage, zsr_wm_frame_geometry(app));

}



static void zsr_snap_window(struct window *app, zsr_compositor_t *compositor, int snap_type)

{

    if (!app || app->frameless) return;

    zsr_rect_t old_frame = zsr_frame_for_window(app, compositor);



    if (snap_type == ZSR_SNAP_MAXIMIZE) {

        if (!app->maximized) {

            zsr_toggle_maximize(app, compositor);

        }

        return;

    }



    int dock_top = g_screen_h - GUI_DOCK_RESERVED_BOTTOM;

    int max_frame_h = (dock_top - GUI_WINDOW_DOCK_GAP) - (ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP);

    int half_frame_w = (g_screen_w / 2) - GUI_WINDOW_EDGE_MARGIN - GUI_WINDOW_SNAP_CENTER_GUTTER;



    /* Save original bounds if not already saved */

    if (!app->maximized && app->snap_state == ZSR_SNAP_NONE) {

        app->saved_x = app->x;

        app->saved_y = app->y;

        app->saved_w = app->width;

        app->saved_h = app->height;

    }



    int target_cw = half_frame_w - 2 * ZSR_WIN_PAD;

    int target_ch = max_frame_h - ZSR_TITLEBAR_HEIGHT - ZSR_WIN_PAD;
    if (target_cw < ZSR_MIN_WINDOW_WIDTH || target_ch < ZSR_MIN_WINDOW_HEIGHT)
        return;



    uint32_t *new_buf = zsr_alloc_window_buffer(target_cw, target_ch);
    if (!new_buf) return;

    {
        if (app->content_buffer) {

            kfree(app->content_buffer);

        }

        app->content_buffer = new_buf;

        app->width = target_cw;

        app->height = target_ch;

        surface_init(&app->surface, 0, 0, target_cw, target_ch);

        if (app->on_resize) {

            app->on_resize(app, target_cw, target_ch);

        }

    }



    int frame_x = (snap_type == ZSR_SNAP_LEFT) ? GUI_WINDOW_EDGE_MARGIN :
                  ((g_screen_w / 2) + GUI_WINDOW_SNAP_CENTER_GUTTER);

    compositor->main_window.bounds.x = frame_x;

    compositor->main_window.bounds.y = ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP;

    compositor->main_window.bounds.width = half_frame_w;

    compositor->main_window.bounds.height = max_frame_h;



    app->x = frame_x + ZSR_WIN_PAD;

    app->y = ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP + ZSR_TITLEBAR_HEIGHT;

    app->maximized = false;

    app->snap_state = snap_type;
    zsr_clamp_window_to_desktop(app);
    compositor->main_window.bounds = zsr_wm_frame_geometry(app);



    g_sync_w = compositor->main_window.bounds.width;

    g_sync_h = compositor->main_window.bounds.height;

    compositor->main_window.previous_bounds = compositor->main_window.bounds;

    app->needs_redraw = true;

    zsr_damage_frame(&compositor->damage, old_frame);
    zsr_damage_frame(&compositor->damage, zsr_wm_frame_geometry(app));

}



static void zsr_sync_window_to_app(zsr_compositor_t *c)

{

    struct window *app = zsr_active_app();

    if (!app) {

        if (g_sync_id != -1) {

            g_sync_id = -1;

            zsr_request_full_redraw(c);

        }

        g_window_open = false;

        return;

    }

    zsr_rect_t *b = &c->main_window.bounds;

    if (g_sync_id != -1 && !app->frameless) zsr_pos_store(g_sync_id, b->x, b->y, b->width, b->height);

    int fw, fh;

    if (app->frameless) { fw = g_screen_w; fh = g_screen_h; }

    else { fw = app->width + 2 * ZSR_WIN_PAD; fh = ZSR_TITLEBAR_HEIGHT + app->height + ZSR_WIN_PAD; }



    bool fresh = app->id != g_sync_id;

    if (!fresh && !g_force_center && g_sync_w == fw && g_sync_h == fh) return;



    b->width = fw;

    b->height = fh;

    if (app->maximized) {

        int dock_top = g_screen_h - GUI_DOCK_RESERVED_BOTTOM;

        b->x = GUI_WINDOW_EDGE_MARGIN;

        b->y = ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP;

        b->width = g_screen_w - 2 * GUI_WINDOW_EDGE_MARGIN;

        b->height = (dock_top - GUI_WINDOW_DOCK_GAP) - (ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP);

    } else if (app->snap_state == ZSR_SNAP_LEFT) {

        int dock_top = g_screen_h - GUI_DOCK_RESERVED_BOTTOM;

        b->x = GUI_WINDOW_EDGE_MARGIN;

        b->y = ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP;

        b->width = (g_screen_w / 2) - GUI_WINDOW_EDGE_MARGIN - GUI_WINDOW_SNAP_CENTER_GUTTER;

        b->height = (dock_top - GUI_WINDOW_DOCK_GAP) - (ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP);

    } else if (app->snap_state == ZSR_SNAP_RIGHT) {

        int dock_top = g_screen_h - GUI_DOCK_RESERVED_BOTTOM;

        b->x = (g_screen_w / 2) + GUI_WINDOW_SNAP_CENTER_GUTTER;

        b->y = ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP;

        b->width = (g_screen_w / 2) - GUI_WINDOW_EDGE_MARGIN - GUI_WINDOW_SNAP_CENTER_GUTTER;

        b->height = (dock_top - GUI_WINDOW_DOCK_GAP) - (ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP);

    } else if (fresh || g_force_center || app->frameless) {

        int dock_top = g_screen_h - GUI_DOCK_RESERVED_BOTTOM;

        int usable = dock_top - GUI_WINDOW_CENTERING_GAP - ZSR_TOPBAR_H;

        b->x = (g_screen_w - fw) / 2;

        b->y = ZSR_TOPBAR_H + (usable - fh) / 2;

        if (b->y < ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP) b->y = ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP;

        int px, py;

        if (fresh && !g_force_center && !app->frameless && zsr_pos_load(app->id, &px, &py, NULL, NULL)) {

            b->x = px;

            b->y = py;

        }

        if (app->frameless) { b->x = 0; b->y = 0; }

    }

    g_force_center = false;

    g_sync_id = app->id;

    g_sync_w = fw;

    g_sync_h = fh;

    zsr_rect_t prev_b = c->main_window.previous_bounds;
    c->main_window.previous_bounds = *b;
    /* Repaint the old and the new footprint of the active window only. */
    zsr_damage_frame(&c->damage, zsr_rect_make(prev_b.x - ZSR_WIN_PAD, prev_b.y - ZSR_TITLEBAR_HEIGHT,
                                               prev_b.width + 2 * ZSR_WIN_PAD,
                                               ZSR_TITLEBAR_HEIGHT + prev_b.height + ZSR_WIN_PAD));
    zsr_damage_frame(&c->damage, zsr_rect_make(b->x - ZSR_WIN_PAD, b->y - ZSR_TITLEBAR_HEIGHT,
                                               b->width + 2 * ZSR_WIN_PAD,
                                               ZSR_TITLEBAR_HEIGHT + b->height + ZSR_WIN_PAD));

}





/* ============================================================

   11) SCENE TREE LAYOUT & COMMAND TRANSLATION

   ============================================================ */



static void zsr_layout_node(zsr_node_t *node, zsr_rect_t parent_bounds)

{

    if (!node || !node->visible)

        return;



    const char *x_str = zsr_attr(node, "x");

    const char *y_str = zsr_attr(node, "y");

    const char *w_str = zsr_attr(node, "width");

    const char *h_str = zsr_attr(node, "height");



    int x = zsr_parse_int(x_str, parent_bounds.x);

    int y = zsr_parse_int(y_str, parent_bounds.y);

    int w = zsr_parse_int(w_str, parent_bounds.width);

    int h = zsr_parse_int(h_str, parent_bounds.height);



    if (node->type == ZSR_NODE_WINDOW) {

        if (!x_str) x = (parent_bounds.width - w) / 2;

        if (!y_str) y = (parent_bounds.height - h) / 2;

    }



    node->old_bounds = node->bounds;

    node->bounds = zsr_rect_make(x, y, w, h);

    node->needs_layout = false;



    for (zsr_node_t *child = node->first_child; child; child = child->next_sibling) {

        zsr_layout_node(child, node->bounds);

    }

}



static void zsr_build_from_node(zsr_node_t *node, zsr_command_list_t *list)

{

    if (!node || !node->visible)

        return;



    zsr_rect_t screen_clip = zsr_rect_make(0, 0, 32767, 32767);



    switch (node->type) {

    case ZSR_NODE_WINDOW:

        zsr_build_zarqaa_window(list, node->bounds, zsr_active_app());

        break;



    case ZSR_NODE_APP_SURFACE: {

        const char *ptr_str = zsr_attr(node, "buffer");

        const char *pitch_str = zsr_attr(node, "pitch");

        if (ptr_str) {

            uint32_t *buffer = (uint32_t *)zsr_parse_uintptr(ptr_str, 0);

            int pitch = zsr_parse_int(pitch_str, node->bounds.width * 4);



            zsr_rect_t content_clip = node->bounds;

            if (node->parent && node->parent->type == ZSR_NODE_WINDOW) {

                content_clip = zsr_rect_make(

                    node->parent->bounds.x + 1,

                    node->parent->bounds.y + ZSR_TITLEBAR_HEIGHT,

                    node->parent->bounds.width - 2,

                    node->parent->bounds.height - ZSR_TITLEBAR_HEIGHT - 35

                );

            }

            content_clip = zsr_rect_clip(content_clip, screen_clip);

            zsr_emit_blit_buffer(list, node->bounds, buffer, pitch, content_clip);

        }

        break;

    }



    default:

        break;

    }



    for (zsr_node_t *child = node->first_child; child; child = child->next_sibling) {

        if (node->type != ZSR_NODE_WINDOW) {

            zsr_build_from_node(child, list);

        }

    }

}



/* ============================================================

   12) WINDOW INTERACTION & DRAG

   ============================================================ */





static void zsr_draw_mouse_cursor(zsr_surface_t *surface)

{

    if (g_mouse_x < 0 || g_mouse_y < 0) return;

    

    zsr_rect_t clip = zsr_rect_make(0, 0, surface->width, surface->height);

    

    // Draw an aesthetic arrow cursor pointing top-left

    zsr_fill_triangle_clipped(surface, 

        (zsr_point_t){g_mouse_x, g_mouse_y}, 

        (zsr_point_t){g_mouse_x + 13, g_mouse_y + 13}, 

        (zsr_point_t){g_mouse_x, g_mouse_y + 18}, 

        clip, ZSR_RGBA(0, 0, 0, 200));

        

    zsr_fill_triangle_clipped(surface, 

        (zsr_point_t){g_mouse_x + 1, g_mouse_y + 2}, 

        (zsr_point_t){g_mouse_x + 10, g_mouse_y + 11}, 

        (zsr_point_t){g_mouse_x + 1, g_mouse_y + 15}, 

        clip, ZSR_RGBA(255, 255, 255, 255));

}



/* ------------------------------------------------------------

   Desktop Dock UI

   ------------------------------------------------------------ */

#include "gui/bitmap_icons.h"



#include "desktop/desktop.h"

#include "gui/new_app_icons.h"



struct zsr_hud_button {

    const uint32_t *bitmap;

    int bw, bh;

    char name[24];

    char desc[24];

    int app_id;

};



#define ICON_DOCK_SIZE 40



extern const uint32_t icon_dock_browser[1600];
extern const uint32_t icon_dock_terminal[1600];
extern const uint32_t icon_dock_studio[1600];
extern const uint32_t icon_dock_files[1600];
extern const uint32_t icon_dock_notepad[1600];
extern const uint32_t icon_dock_calculator[1600];
extern const uint32_t icon_dock_gallery[1600];
extern const uint32_t icon_dock_settings[1600];
extern const uint32_t icon_dock_power[1600];

static struct zsr_hud_button g_zsr_dock_buttons[] = {
    {icon_dock_browser,              ICON_DOCK_SIZE, ICON_DOCK_SIZE, "Browser",       "Web Engine",          APP_HTML_VIEWER},
    {icon_dock_terminal,             ICON_DOCK_SIZE, ICON_DOCK_SIZE, "Terminal",      "Command Line",        APP_TERMINAL},
    {icon_dock_studio,               ICON_DOCK_SIZE, ICON_DOCK_SIZE, "Word",          "Zarqaa Word",         APP_WORD},
    {icon_dock_studio,               ICON_DOCK_SIZE, ICON_DOCK_SIZE, "Studio",        "Zarqaa Studio",       APP_PAINT},
    {icon_dock_files,                ICON_DOCK_SIZE, ICON_DOCK_SIZE, "Files",         "File Manager",        APP_FILE_MANAGER},
    {icon_dock_notepad,              ICON_DOCK_SIZE, ICON_DOCK_SIZE, "Notepad+",      "Text Editor",         APP_TEXT_EDITOR},
    {icon_dock_calculator,           ICON_DOCK_SIZE, ICON_DOCK_SIZE, "Calculator",    "Math Tool",           APP_CALCULATOR},
    {icon_dock_gallery,              ICON_DOCK_SIZE, ICON_DOCK_SIZE, "Gallery",       "Image Viewer",        APP_IMAGE_VIEWER},
    {new_icon_dock[NEWICON_2048],    ICON_DOCK_SIZE, ICON_DOCK_SIZE, "All Apps",      "Launchpad Hub",       APP_LAUNCHPAD},
    {icon_dock_settings,             ICON_DOCK_SIZE, ICON_DOCK_SIZE, "Settings",      "Control Center",      APP_SETTINGS},
    {icon_dock_power,                ICON_DOCK_SIZE, ICON_DOCK_SIZE, "Power",         "Management",          APP_POWER},
};

#define ZSR_NUM_DOCK 11



extern bool desktop_is_app_running(int app_id, bool *out_minimized);

extern void desktop_launch_app(int app_id);



static void zsr_draw_bitmap_rgba_centered(zsr_surface_t *surface, int cx, int cy, const uint32_t *bitmap, int w, int h)

{

    int start_x = cx - w / 2;

    int start_y = cy - h / 2;

    

    for (int y = 0; y < h; ++y) {

        int sy = start_y + y;

        if (sy < 0 || sy >= surface->height) continue;

        int dst_row = sy * (surface->pitch / 4);

        

        for (int x = 0; x < w; ++x) {

            int sx = start_x + x;

            if (sx < 0 || sx >= surface->width) continue;

            

            zsr_color_t color = bitmap[y * w + x];

            if ((color & 0xFF000000) == 0) continue;

            

            if ((color & 0xFF000000) == 0xFF000000) {

                surface->pixels[dst_row + sx] = color;

            } else {

                zsr_color_t bg = surface->pixels[dst_row + sx];

                uint8_t a = (color >> 24) & 0xFF;

                uint8_t inv_a = 255 - a;

                

                uint8_t r = (((color >> 16) & 0xFF) * a + ((bg >> 16) & 0xFF) * inv_a) >> 8;

                uint8_t g = (((color >> 8) & 0xFF) * a + ((bg >> 8) & 0xFF) * inv_a) >> 8;

                uint8_t b = ((color & 0xFF) * a + (bg & 0xFF) * inv_a) >> 8;

                

                surface->pixels[dst_row + sx] = (0xFF000000 | (r << 16) | (g << 8) | b);

            }

        }

    }

}



static int g_drag_dock_index = -1;

static int g_drag_start_x = 0;

static bool g_is_dock_dragging = false;



/* ZSR dock geometry: the single source for drawing, hit-testing, hover and damage. */
typedef struct {
    zsr_rect_t pill;
    int item_x0;     /* left edge of item 0 */
    int item_y;      /* top edge of every resting item */
} zsr_dock_geo_t;

static zsr_dock_geo_t zsr_dock_layout(int sw, int sh)
{
    zsr_dock_geo_t g;
    int w = ZSR_NUM_DOCK * GUI_ZSR_DOCK_ITEM + (ZSR_NUM_DOCK - 1) * GUI_ZSR_DOCK_GAP
            + 2 * GUI_ZSR_DOCK_PAD_X;
    int h = GUI_ZSR_DOCK_ITEM + 2 * GUI_ZSR_DOCK_PAD_Y;
    g.pill = zsr_rect_make((sw - w) / 2, sh - GUI_ZSR_DOCK_BOTTOM - h, w, h);
    g.item_x0 = g.pill.x + GUI_ZSR_DOCK_PAD_X;
    g.item_y = g.pill.y + GUI_ZSR_DOCK_PAD_Y;
    return g;
}

static int zsr_dock_item_cx(const zsr_dock_geo_t *g, int i)
{
    return g->item_x0 + i * (GUI_ZSR_DOCK_ITEM + GUI_ZSR_DOCK_GAP) + GUI_ZSR_DOCK_ITEM / 2;
}

/* Item under the pointer: each slot spans half a gap to either side, so
 * there is no dead zone between items. */
static int zsr_dock_item_at(const zsr_dock_geo_t *g, int mx, int my)
{
    if (my < g->pill.y || my > g->pill.y + g->pill.height) return -1;
    for (int i = 0; i < ZSR_NUM_DOCK; ++i) {
        int cx = zsr_dock_item_cx(g, i);
        if (mx >= cx - GUI_ZSR_DOCK_ITEM / 2 - GUI_ZSR_DOCK_GAP / 2 &&
            mx <= cx + GUI_ZSR_DOCK_ITEM / 2 + GUI_ZSR_DOCK_GAP / 2)
            return i;
    }
    return -1;
}

/* Everything the dock can paint: pill, shadow, lifted item, tooltip. */
static zsr_rect_t zsr_dock_damage_rect(const zsr_dock_geo_t *g, int sh)
{
    int top = g->pill.y - 90;
    return zsr_rect_make(g->pill.x - 60, top, g->pill.width + 120, sh - top);
}

/* ── Dock rendering ────────────────────────────────────────────────────────── */
typedef struct {
    int app_id;
    zp_bitmap_t rest, hov;
} zsr_dock_sprite_t;

static zsr_dock_sprite_t g_dock_sprites[ZSR_NUM_DOCK + 4];
static int g_dock_sprite_n;

#define ZSR_DOCK_HOVER_SIZE 63   /* 55px * 1.14 */

static void zsr_bake_dock_item(zp_bitmap_t *bm, int app_id, int size, bool hover)
{
    if (zp_bitmap_alloc(bm, size, size) != 0) { bm->px = NULL; return; }
    zp_target_t t;
    zp_target_from_bitmap(&t, bm);
    float sc = (float)size / (float)GUI_ZSR_DOCK_ITEM;
    zp_rect_t b = zp_rect(0.0f, 0.0f, (float)size, (float)size);
    zp_radii_t rad = zp_radii_uniform(GUI_ZSR_DOCK_ITEM_RADIUS * sc);
    zp_paint_t p;

    uint32_t fill = ZP_ARGB(hover ? 38 : 23, 255, 255, 255);
    if (app_id == APP_POWER) fill = ZP_ARGB(hover ? 120 : 84, 251, 113, 133);
    zp_paint_solid(&p, fill);
    zp_fill_rrect(&t, b, rad, &p);
    zp_paint_solid(&p, ZP_ARGB(hover ? 56 : 36, 255, 255, 255));
    zp_stroke_rrect(&t, b, rad, 1.0f, &p);
    zp_inset_shadow_rrect(&t, b, rad, 0.0f, 1.0f, ZP_ARGB(46, 255, 255, 255));

    const zicons_app_t *ai = zicons_app_lookup(app_id);
    int icon = ai ? ai->icon : ZI_GRID;
    uint32_t c = ai ? ai->c1 : 0xFF94A3B8u;
    int r = (int)((c >> 16) & 255), g = (int)((c >> 8) & 255), bl = (int)(c & 255);
    r = (r + 255 * 2) / 3; g = (g + 255 * 2) / 3; bl = (bl + 255 * 2) / 3;
    if (app_id == APP_POWER || app_id == APP_WORD) r = g = bl = 255;
    float gs = 29.0f * sc;
    zicons_render_glyph(&t, icon, (size - gs) * 0.5f, (size - gs) * 0.5f, gs,
                        ZP_ARGB(hover ? 255 : 235, r, g, bl), -1.0f);
}

static zsr_dock_sprite_t *zsr_dock_sprite_for(int app_id)
{
    for (int i = 0; i < g_dock_sprite_n; ++i)
        if (g_dock_sprites[i].app_id == app_id) return &g_dock_sprites[i];
    if (g_dock_sprite_n >= (int)(sizeof(g_dock_sprites) / sizeof(g_dock_sprites[0]))) return NULL;
    zsr_dock_sprite_t *sp = &g_dock_sprites[g_dock_sprite_n++];
    sp->app_id = app_id;
    zsr_bake_dock_item(&sp->rest, app_id, GUI_ZSR_DOCK_ITEM, false);
    zsr_bake_dock_item(&sp->hov, app_id, ZSR_DOCK_HOVER_SIZE, true);
    return sp;
}

/* Per-slot hover progress 0..1 driven by time; the pending-frame hook keeps
 * frames coming until every slot has settled. */
static float g_dock_p[ZSR_NUM_DOCK];
static uint32_t g_dock_anim_ms;
static bool g_dock_anim_busy;
static int g_dock_hover = -1;

static float zsr_ease_out_back(float p)
{
    float u = p - 1.0f;
    return 1.0f + 2.70158f * u * u * u + 1.70158f * u * u;
}

static void zsr_dock_anim_step(int hovered)
{
    uint32_t now = pit_get_ms();
    uint32_t dt = now - g_dock_anim_ms;
    if (g_dock_anim_ms == 0 || dt > 50) dt = 16;
    g_dock_anim_ms = now;
    float step = (float)dt / 220.0f;
    bool busy = false;
    for (int i = 0; i < ZSR_NUM_DOCK; ++i) {
        float target = (i == hovered) ? 1.0f : 0.0f;
        float v = g_dock_p[i];
        if (v < target) { v += step; if (v > target) v = target; }
        else if (v > target) { v -= step; if (v < target) v = target; }
        g_dock_p[i] = v;
        if (v != target) busy = true;
    }
    g_dock_hover = hovered;
    g_dock_anim_busy = busy;
}

static void zsr_paint_dock(zsr_surface_t *s, const zsr_command_t *cmd, zsr_rect_t clip)
{
    (void)cmd;
    zp_target_t t;
    zsr_zp_target(&t, s, clip);
    ztext_target_t zt;
    zsr_zt_target(&zt, s, clip);
    zsr_glass_ensure();
    zsr_dock_geo_t g = zsr_dock_layout(g_screen_w, g_screen_h);
    const int IT = GUI_ZSR_DOCK_ITEM;

    if (g_glass_dock.bm.px) zp_blit(&t, &g_glass_dock.bm, g_glass_dock.ox, g_glass_dock.oy, 255);

    for (int i = 0; i < ZSR_NUM_DOCK; ++i) {
        int app_id = g_zsr_dock_buttons[i].app_id;
        zsr_dock_sprite_t *sp = zsr_dock_sprite_for(app_id);
        int cx = zsr_dock_item_cx(&g, i);
        bool dragged = g_is_dock_dragging && i == g_drag_dock_index;
        float e = dragged ? 0.0f : zsr_ease_out_back(g_dock_p[i]);
        float ec = e > 1.0f ? 1.0f : (e < 0.0f ? 0.0f : e);
        int lift = (int)(GUI_ZSR_DOCK_LIFT * e + 0.5f);
        if (dragged) cx = g_mouse_x;

        if (sp) {
            if (ec < 0.999f && sp->rest.px)
                zp_blit(&t, &sp->rest, cx - IT / 2, g.item_y - lift, dragged ? 215 : (int)(255.0f * (1.0f - ec)));
            if (ec > 0.001f && sp->hov.px)
                zp_blit(&t, &sp->hov, cx - ZSR_DOCK_HOVER_SIZE / 2,
                        g.item_y + IT / 2 - ZSR_DOCK_HOVER_SIZE / 2 - lift, (int)(255.0f * ec));
        }

        bool is_minimized = false;
        if (desktop_is_app_running(app_id, &is_minimized)) {
            float dcx = (float)zsr_dock_item_cx(&g, i);
            float dcy = (float)(g.item_y + IT + 3 - lift);
            zp_paint_t p;
            zp_stop_t gl[2] = { { 0.0f, ZP_ARGB(is_minimized ? 90 : 170, 96, 165, 250) },
                                { 1.0f, ZP_ARGB(0, 96, 165, 250) } };
            zp_paint_radial(&p, dcx, dcy, 9.0f, gl, 2);
            zp_fill_ellipse(&t, dcx, dcy, 9.0f, 9.0f, &p);
            zp_paint_solid(&p, ZP_ARGB(is_minimized ? 140 : 255, 219, 234, 254));
            zp_fill_ellipse(&t, dcx, dcy, 3.0f, 3.0f, &p);
        }
    }

    /* Tooltip */
    if (g_dock_hover >= 0 && !g_is_dock_dragging) {
        const char *name = g_zsr_dock_buttons[g_dock_hover].name;
        int tw = ztext_measure(ZTEXT_11_REGULAR, name, 0);
        int pw = tw + 20, ph = 28;
        int cx = zsr_dock_item_cx(&g, g_dock_hover);
        int px = cx - pw / 2;
        if (px < GUI_WINDOW_EDGE_MARGIN) px = GUI_WINDOW_EDGE_MARGIN;
        if (px + pw > g_screen_w - GUI_WINDOW_EDGE_MARGIN) px = g_screen_w - GUI_WINDOW_EDGE_MARGIN - pw;
        int py = g.item_y - GUI_ZSR_DOCK_LIFT - ph - 12;
        zp_rect_t b = zp_rect((float)px, (float)py, (float)pw, (float)ph);
        zp_paint_t p;
        zp_paint_solid(&p, ZP_ARGB(224, 4, 9, 22));
        zp_fill_rrect(&t, b, zp_radii_uniform(9.0f), &p);
        zp_paint_solid(&p, ZP_ARGB(31, 255, 255, 255));
        zp_stroke_rrect(&t, b, zp_radii_uniform(9.0f), 1.0f, &p);
        ztext_draw(&zt, ZTEXT_11_REGULAR, px + 10, py + 18, name, ZP_ARGB(255, 255, 255, 255), 0);
    }
}

static void zsr_build_desktop_dock(zsr_command_list_t *list, int screen_width, int screen_height)
{
    zsr_dock_geo_t g = zsr_dock_layout(screen_width, screen_height);
    int hovered = g_is_dock_dragging ? -1 : zsr_dock_item_at(&g, g_mouse_x, g_mouse_y);
    zsr_dock_anim_step(hovered);
    zsr_rect_t area = zsr_dock_damage_rect(&g, screen_height);
    zsr_emit_paint(list, area, area, zsr_paint_dock);
}



/* ------------------------------------------------------------
   Alt+Tab task switcher
   ------------------------------------------------------------ */
#define ZSR_SW_MAX      8
#define ZSR_SW_THUMB_W  176
#define ZSR_SW_THUMB_H  110

static bool g_sw_open = false;
static int g_sw_sel = 0;
static int g_sw_count = 0;
static int g_sw_ids[ZSR_SW_MAX];
static uint32_t g_sw_thumbs[ZSR_SW_MAX][ZSR_SW_THUMB_W * ZSR_SW_THUMB_H];
static int g_sw_tw[ZSR_SW_MAX], g_sw_th[ZSR_SW_MAX];

static struct window *zsr_sw_window(int idx)
{
    if (idx < 0 || idx >= g_sw_count) return NULL;
    for (int i = 0; i < wm_get_window_count(); i++) {
        struct window *w = wm_get_window_at_z(i);
        if (w && w->id == g_sw_ids[idx]) return w;
    }
    return NULL;
}

/* Nearest-neighbour downscale, aspect preserved; built once per open. */
static void zsr_sw_make_thumb(int idx, struct window *w)
{
    g_sw_tw[idx] = g_sw_th[idx] = 0;
    if (!w->content_buffer || w->width <= 0 || w->height <= 0) return;
    if (w->needs_redraw) zsr_render_app_into_buffer(w);
    int tw = ZSR_SW_THUMB_W, th = (w->height * ZSR_SW_THUMB_W) / w->width;
    if (th > ZSR_SW_THUMB_H) { th = ZSR_SW_THUMB_H; tw = (w->width * ZSR_SW_THUMB_H) / w->height; }
    if (tw < 1) tw = 1;
    if (th < 1) th = 1;
    uint32_t *dst = g_sw_thumbs[idx];
    for (int y = 0; y < th; y++) {
        const uint32_t *row = w->content_buffer + (size_t)((y * w->height) / th) * w->width;
        for (int x = 0; x < tw; x++)
            dst[y * tw + x] = row[(x * w->width) / tw] | 0xFF000000u;
    }
    g_sw_tw[idx] = tw;
    g_sw_th[idx] = th;
}

static void zsr_sw_damage_panel(void);

static void zsr_sw_refresh_screen(void)
{
    zsr_compositor_t *c = zsr_get_desktop_compositor();
    if (c) zsr_request_full_redraw(c);
}

static bool zsr_sw_open(void)
{
    g_sw_count = 0;
    /* Top of the z-order first = most recently used first. */
    for (int i = wm_get_window_count() - 1; i >= 0 && g_sw_count < ZSR_SW_MAX; i--) {
        struct window *w = wm_get_window_at_z(i);
        if (!w || !w->visible || w->frameless) continue;
        g_sw_ids[g_sw_count] = w->id;
        zsr_sw_make_thumb(g_sw_count, w);
        g_sw_count++;
    }
    if (g_sw_count == 0) return false;
    g_sw_open = true;
    g_sw_sel = 0;
    return true;
}

static void zsr_sw_commit(void)
{
    struct window *w = zsr_sw_window(g_sw_sel);
    g_sw_open = false;
    if (w) {
        kprintf("[WM] switcher -> '%s'\n", w->title);
        w->minimized = false;
        wm_focus_window(w);
        w->needs_redraw = true;
    }
    zsr_sw_refresh_screen();
}

bool zsr_switcher_active(void) { return g_sw_open; }

/* Returns true when the key belongs to the switcher. */
bool zsr_switcher_handle_key(uint8_t scancode, bool shift, bool alt)
{
    if (scancode == 0x0F && alt) {               /* Tab */
        bool opening = !g_sw_open;
        if (opening) {
            if (!zsr_sw_open()) return true;
            /* First Tab already moves to the previous window. */
            if (g_sw_count > 1) g_sw_sel = shift ? g_sw_count - 1 : 1;
        } else if (g_sw_count > 0) {
            g_sw_sel = (g_sw_sel + (shift ? g_sw_count - 1 : 1)) % g_sw_count;
        }
        /* The dim overlay appears once; later selection changes only repaint
         * the switcher panel. */
        if (opening) zsr_sw_refresh_screen();
        else zsr_sw_damage_panel();
        return true;
    }
    if (!g_sw_open) return false;
    if (scancode == 0x01) {                      /* Esc cancels */
        g_sw_open = false;
        zsr_sw_refresh_screen();
    } else if (scancode == 0x4B) {               /* Left */
        g_sw_sel = (g_sw_sel + g_sw_count - 1) % g_sw_count;
        zsr_sw_damage_panel();
    } else if (scancode == 0x4D) {               /* Right */
        g_sw_sel = (g_sw_sel + 1) % g_sw_count;
        zsr_sw_damage_panel();
    } else if (scancode == 0x1C) {               /* Enter */
        zsr_sw_commit();
    }
    return true;
}

void zsr_switcher_alt_released(void)
{
    if (g_sw_open) zsr_sw_commit();
}

static zsr_rect_t zsr_sw_panel_rect(int sw, int sh)
{
    int gap = 14, pad = 20;
    int card_w = ZSR_SW_THUMB_W + 16, card_h = ZSR_SW_THUMB_H + 50;
    int max_w = sw - 80;
    if (g_sw_count * (card_w + gap) - gap + 2 * pad > max_w)
        card_w = (max_w - 2 * pad + gap) / g_sw_count - gap;
    int pw = g_sw_count * (card_w + gap) - gap + 2 * pad;
    int ph = card_h + 2 * pad;
    return zsr_rect_make((sw - pw) / 2, (sh - ph) / 2, pw, ph);
}

static void zsr_sw_damage_panel(void)
{
    if (!g_sw_open || g_sw_count == 0) return;
    zsr_compositor_t *c = zsr_get_desktop_compositor();
    if (!c) return;
    zsr_rect_t p = zsr_sw_panel_rect(fb_get_width(), fb_get_height());
    int m = ZSR_SHADOW_SLICE;
    zsr_damage_add(&c->damage,
                   zsr_rect_make(p.x - m, p.y - m, p.width + 2 * m, p.height + 2 * m));
}

static void zsr_build_task_switcher(zsr_command_list_t *list, int sw, int sh)
{
    if (!g_sw_open || g_sw_count == 0) return;
    zsr_rect_t clip = zsr_rect_make(0, 0, sw, sh);
    int gap = 14, pad = 20;
    int card_w = ZSR_SW_THUMB_W + 16, card_h = ZSR_SW_THUMB_H + 50;
    zsr_rect_t panel = zsr_sw_panel_rect(sw, sh);

    zsr_emit_rounded_rect(list, clip, 0, clip, ZSR_RGBA(0, 4, 16, 90));
    zsr_command_t *s = zsr_emit_op(list, ZSR_CMD_SHADOW, panel, 22, clip, ZSR_RGBA(0, 4, 18, 170));
    if (s) s->thickness = 26, s->y0 = 8;
    zsr_emit_aa_rrect(list, panel, 22, ZSR_RGBA(10, 24, 58, 240));
    zsr_emit_aa_ring(list, panel, 22, 1, ZSR_RGBA(130, 185, 255, 90));

    for (int i = 0; i < g_sw_count; i++) {
        struct window *w = zsr_sw_window(i);
        if (!w) continue;
        zsr_rect_t card = zsr_rect_make(panel.x + pad + i * (card_w + gap), panel.y + pad, card_w, card_h);
        bool sel = (i == g_sw_sel);
        if (sel) {
            zsr_emit_aa_rrect(list, card, 14, ZSR_RGBA(59, 130, 246, 70));
            zsr_emit_aa_ring(list, card, 14, 2, ZSR_RGBA(120, 180, 255, 255));
        }
        /* Thumbnail centred in the card's preview area. */
        zsr_rect_t area = zsr_rect_make(card.x + 8, card.y + 8, card_w - 16, ZSR_SW_THUMB_H);
        zsr_emit_rounded_rect(list, area, 6, clip, ZSR_RGBA(6, 14, 34, 255));
        int tw = g_sw_tw[i], th = g_sw_th[i];
        if (tw > 0 && th > 0) {
            zsr_rect_t tr = zsr_rect_make(area.x + (area.width - tw) / 2, area.y + (area.height - th) / 2, tw, th);
            zsr_emit_blit_buffer(list, tr, g_sw_thumbs[i], tw * 4, zsr_rect_clip(tr, area));
            if (w->minimized)
                zsr_emit_rounded_rect(list, zsr_rect_clip(tr, area), 0, area, ZSR_RGBA(4, 10, 28, 120));
        }
        zsr_emit_aa_ring(list, area, 6, 1, ZSR_RGBA(255, 255, 255, 30));

        zsr_rect_t label = zsr_rect_make(card.x + 8, card.y + ZSR_SW_THUMB_H + 12, card_w - 16, 30);
        int lw = zsr_ttf_width(w->title);
        int lx = lw < label.width ? label.x + (label.width - lw) / 2 : label.x;
        zsr_emit_ttf(list, lx, label.y + 19, w->title, label,
                     sel ? ZSR_RGBA(244, 248, 255, 255) : ZSR_RGBA(176, 196, 224, 220));
        if (w->minimized)
            zsr_emit_aa_rrect(list, zsr_rect_make(card.x + card_w / 2 - 3, card.y + card_h - 7, 6, 4), 2,
                              ZSR_RGBA(108, 180, 255, 200));
    }
}

static void zsr_window_init(

    zsr_window_state_t *window,

    int screen_width,

    int screen_height

)

{

    window->bounds = zsr_rect_make(

        (screen_width - 900) / 2,

        (screen_height - 600) / 2,

        900,

        600

    );



    window->previous_bounds = window->bounds;



    window->dragging = false;

    window->resize_right = false;

    window->resize_bottom = false;



    window->drag_offset_x = 0;

    window->drag_offset_y = 0;



    window->start_mouse_x = 0;

    window->start_mouse_y = 0;

    window->start_width = 0;

    window->start_height = 0;

}



static void zsr_window_mouse_down(

    zsr_window_state_t *window,

    int mouse_x,

    int mouse_y

)

{

    if (!zsr_point_in_rect(mouse_x, mouse_y, window->bounds))

        return;



    struct window *app = zsr_active_app();

    if (app && app->frameless)

        return;



    zsr_rect_t r = window->bounds;

    window->previous_bounds = window->bounds;

    window->start_mouse_x = mouse_x;

    window->start_mouse_y = mouse_y;

    window->start_width = r.width;

    window->start_height = r.height;

    window->resize_right = false;

    window->resize_bottom = false;



    if (mouse_y >= r.y && mouse_y < r.y + ZSR_TITLEBAR_HEIGHT) {

        /* Titlebar double-click to toggle maximize/restore */

        uint64_t now_ticks = pit_get_ticks();

        if (now_ticks - g_last_titlebar_click_ticks <= 350) {

            zsr_toggle_maximize(app, zsr_get_desktop_compositor());

            g_last_titlebar_click_ticks = 0;

            window->dragging = false;

            return;

        }

        g_last_titlebar_click_ticks = now_ticks;



        window->dragging = true;

        window->drag_offset_x = mouse_x - r.x;

        window->drag_offset_y = mouse_y - r.y;

    }

}



static void zsr_damage_add_no_merge(zsr_damage_t *damage, zsr_rect_t rect)

{

    if (zsr_rect_empty(rect) || damage->full_redraw)

        return;



    if (damage->count < ZSR_MAX_DAMAGE) {

        damage->rects[damage->count++] = rect;

    } else {

        g_zsr_stats.full_overflow++;
        zsr_damage_merge(damage, rect);

    }

}



static void zsr_window_mouse_move(

    zsr_window_state_t *window,

    int mouse_x,

    int mouse_y,

    zsr_damage_t *damage

)

{

    if (!window->dragging &&

        !window->resize_right &&

        !window->resize_bottom) {

        return;

    }



    window->previous_bounds = window->bounds;



    if (window->dragging) {

        struct window *app = zsr_active_app();

        if (app && (app->maximized || app->snap_state != ZSR_SNAP_NONE)) {

            /* Smoothly un-snap / un-maximize when user drags titlebar */

            int orig_w = app->saved_w > 100 ? app->saved_w : 400;

            int restored_fw = orig_w + 2 * ZSR_WIN_PAD;



            zsr_toggle_maximize(app, zsr_get_desktop_compositor());



            window->bounds.x = mouse_x - (restored_fw / 2);

            window->bounds.y = mouse_y - (ZSR_TITLEBAR_HEIGHT / 2);

            window->drag_offset_x = restored_fw / 2;

            window->drag_offset_y = ZSR_TITLEBAR_HEIGHT / 2;

        }



        window->bounds.x = mouse_x - window->drag_offset_x;

        window->bounds.y = mouse_y - window->drag_offset_y;

        if (window->bounds.y < ZSR_TOPBAR_H) window->bounds.y = ZSR_TOPBAR_H;

        if (window->bounds.y > g_screen_h - 60) window->bounds.y = g_screen_h - 60;

        if (window->bounds.x < 80 - window->bounds.width) window->bounds.x = 80 - window->bounds.width;

        if (window->bounds.x > g_screen_w - 80) window->bounds.x = g_screen_w - 80;



        /* Snapping candidate detection */

        int snap_candidate = ZSR_SNAP_NONE;

        if (mouse_y <= ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP) {

            snap_candidate = ZSR_SNAP_MAXIMIZE;

        } else if (mouse_x <= 10) {

            snap_candidate = ZSR_SNAP_LEFT;

        } else if (mouse_x >= g_screen_w - 10) {

            snap_candidate = ZSR_SNAP_RIGHT;

        }



        if (g_snap_preview_type != snap_candidate) {

            g_snap_preview_type = snap_candidate;

            damage->full_redraw = true;

        }

    }



    if (window->resize_right) {

        int new_width = window->start_width + (mouse_x - window->start_mouse_x);

        if (new_width < ZSR_MIN_WINDOW_WIDTH)

            new_width = ZSR_MIN_WINDOW_WIDTH;

        window->bounds.width = new_width;

    }



    if (window->resize_bottom) {

        int new_height = window->start_height + (mouse_y - window->start_mouse_y);

        if (new_height < ZSR_MIN_WINDOW_HEIGHT)

            new_height = ZSR_MIN_WINDOW_HEIGHT;

        window->bounds.height = new_height;

    }



    if (window->resize_right || window->resize_bottom) {

        damage->full_redraw = true;

        return;

    }



    /* Pure move: repaint only the old and new footprint (+margin for the 16px shadow) */

    const int m = 40;

    zsr_rect_t old_r = window->previous_bounds;

    zsr_rect_t new_r = window->bounds;

    zsr_damage_add(damage, zsr_rect_make(old_r.x - m, old_r.y - m, old_r.width + 2 * m, old_r.height + 2 * m));

    zsr_damage_add(damage, zsr_rect_make(new_r.x - m, new_r.y - m, new_r.width + 2 * m, new_r.height + 2 * m));

}



static void zsr_window_mouse_up(zsr_window_state_t *window)

{

    if (window->dragging) {

        struct window *app = zsr_active_app();

        if (app && g_snap_preview_type != ZSR_SNAP_NONE) {

            zsr_compositor_t *comp = zsr_get_desktop_compositor();

            if (g_snap_preview_type == ZSR_SNAP_MAXIMIZE) {

                zsr_toggle_maximize(app, comp);

            } else {

                zsr_snap_window(app, comp, g_snap_preview_type);

            }

        }

    }

    g_snap_preview_type = ZSR_SNAP_NONE;

    window->dragging = false;

    window->resize_right = false;

    window->resize_bottom = false;

}



/* ============================================================

   13) COMPOSITOR ENGINE

   ============================================================ */



static void zsr_compositor_init(

    zsr_compositor_t *compositor,

    zsr_surface_t *backbuffer

)

{

    compositor->backbuffer = backbuffer;

    g_screen_w = backbuffer->width;

    g_screen_h = backbuffer->height;

    new_app_icons_init();

    zsr_pre_render_wallpaper(backbuffer->width, backbuffer->height);



    zsr_window_init(

        &compositor->main_window,

        backbuffer->width,

        backbuffer->height

    );



    zsr_damage_reset(&compositor->damage);

    zsr_damage_add(

        &compositor->damage,

        zsr_rect_make(0, 0, backbuffer->width, backbuffer->height)

    );



    compositor->root = 0;

    compositor->document.node_count = 0;

}






void zsr_toggle_maximize_active(zsr_compositor_t *compositor) {
    if (!compositor) return;
    /* WM windows are the live path: the focused window is the target even when
     * the legacy ZSR app frame is closed (g_window_open == false). */
    struct window *app = wm_get_focused();
    kprintf("[ZSR] toggle_maximize_active app: %p (%s)\n", app, app ? app->title : "none");
    if (app) {
        zsr_toggle_maximize(app, compositor);
        zsr_request_full_redraw(compositor);
    }
}

void zsr_open_window(zsr_compositor_t *compositor) {

    g_window_open = true;

    if (compositor) zsr_request_full_redraw(compositor);

}



void zsr_close_window(zsr_compositor_t *compositor) {

    g_window_open = false;

    if (compositor) zsr_request_full_redraw(compositor);

}



/* Single source of truth for desktop icons: bake, hit-test, hover and damage
 * all walk this table. Runner has no app id: it toggles the game. */
#define ZSR_DESK_RUNNER (-1)
typedef struct {
    const char *label;
    int app_id;
    int icon;           /* ZI_*; -1 = take the app tile from zicons */
    uint32_t c0, c1;    /* gradient for non-app tiles */
} zsr_desk_icon_t;

static const zsr_desk_icon_t g_desk_icons[] = {
    { "Word",   APP_WORD,        -1,       0, 0 },
    { "Runner", ZSR_DESK_RUNNER, ZI_GAUGE, 0xFF6D28D9u, 0xFFC026D3u },
};
#define ZSR_DESK_ICON_COUNT ((int)(sizeof(g_desk_icons) / sizeof(g_desk_icons[0])))

static zsr_rect_t zsr_desk_icon_tile(int i)
{
    return zsr_rect_make(GUI_DESKTOP_ICON_X,
                         GUI_DESKTOP_ICON_TOP + i * (GUI_DESKTOP_ICON_SIZE + GUI_DESKTOP_ICON_VERTICAL_GAP),
                         GUI_DESKTOP_ICON_SIZE, GUI_DESKTOP_ICON_SIZE);
}

static zsr_rect_t zsr_desk_icon_cell(int i)
{
    zsr_rect_t t = zsr_desk_icon_tile(i);
    return zsr_rect_make(GUI_DESKTOP_GRID_X, t.y - GUI_DESKTOP_CELL_PAD,
                         GUI_DESKTOP_ICON_HIT_WIDTH, GUI_DESKTOP_ICON_HIT_HEIGHT);
}

static int zsr_desk_icon_at(int mx, int my)
{
    for (int i = 0; i < ZSR_DESK_ICON_COUNT; ++i) {
        zsr_rect_t c = zsr_desk_icon_cell(i);
        if (mx >= c.x && mx < c.x + c.width && my >= c.y && my < c.y + c.height) return i;
    }
    return -1;
}

static zsr_rect_t zsr_desk_icon_damage(int i)
{
    zsr_rect_t c = zsr_desk_icon_cell(i);
    return zsr_rect_make(c.x - 8, c.y - 8, c.width + 16, c.height + 16);
}

static void zsr_bake_desktop_icons(void) {

    if (g_icons_baked || !g_wallpaper_cache) return;

    g_icons_baked = true;

    int W = g_wallpaper_cache_width, H = g_wallpaper_cache_height;

    if (W <= 0 || H <= 0) return;

    zp_target_t t;
    zp_target_init(&t, g_wallpaper_cache, W, H, W);
    ztext_target_t zt;
    ztext_target_init(&zt, g_wallpaper_cache, W, H, W * 4);

    int iy = GUI_DESKTOP_ICON_TOP;   /* first tile top; later rows step by tile + gap */

    for (int i = 0; i < ZSR_DESK_ICON_COUNT; ++i, iy += GUI_DESKTOP_ICON_SIZE + GUI_DESKTOP_ICON_VERTICAL_GAP) {
        const zsr_desk_icon_t *ic = &g_desk_icons[i];
        float ix = (float)GUI_DESKTOP_ICON_X, fy = (float)iy, sz = (float)GUI_DESKTOP_ICON_SIZE;

        if (ic->icon < 0) zicons_render_app_tile(&t, ic->app_id, ix, fy, sz);
        else zicons_render_tile(&t, ic->icon, ic->c0, ic->c1, ix, fy, sz);

        int tw = ztext_measure(ZTEXT_12_REGULAR, ic->label, 0);
        ztext_draw(&zt, ZTEXT_12_REGULAR, GUI_DESKTOP_GRID_X + (GUI_DESKTOP_CELL_W - tw) / 2,
                   iy + GUI_DESKTOP_ICON_SIZE + 19, ic->label, ZP_ARGB(224, 255, 255, 255), 0);
    }
}



/* A soft focus ring around the desktop icon under the pointer. The icons
 * themselves are baked into the wallpaper cache, so this is the only part of
 * the icon layer that has to be emitted per frame. */
static void zsr_emit_desktop_icon_hover(zsr_command_list_t *list)
{
    if (!list || g_mouse_x < 0 || g_mouse_y < 0) return;

    int i = zsr_desk_icon_at(g_mouse_x, g_mouse_y);
    if (i < 0) return;
    zsr_rect_t c = zsr_desk_icon_cell(i);
    zsr_emit_aa_rrect(list, c, 22, ZSR_RGBA(255, 255, 255, 34));
    zsr_emit_aa_ring(list, c, 22, 1, ZSR_RGBA(255, 255, 255, 70));
}

static bool g_night_light = false;

void zsr_set_night_light(bool on)
{
    if (g_night_light == on) return;
    g_night_light = on;
    zsr_compositor_t *compositor = zsr_get_desktop_compositor();
    if (compositor) zsr_request_full_redraw(compositor);
}

/* Shadow ring of window i minus the opaque interiors of windows (i, jend). */
static void zsr_shadow_visible(zsr_rect_t frame, const zsr_rect_t *wop, int i, int jend,
                               zsr_rect_t *out, int *outn)
{
    int S = ZSR_SHADOW_SLICE;
    zsr_rect_t fr[16];
    int nf = 1;
    fr[0] = zsr_rect_make(frame.x - S, frame.y - S, frame.width + 2 * S, frame.height + 2 * S);
    for (int j = i + 1; j < jend && nf > 0; ++j) {
        if (zsr_rect_empty(wop[j])) continue;
        zsr_rect_t nx[16];
        int nn = 0;
        for (int k = 0; k < nf; ++k) {
            zsr_rect_t pc[4];
            int np = zsr_rect_sub(fr[k], wop[j], pc);
            if (nn + np > 16) { nn = -1; break; }
            for (int q = 0; q < np; ++q) nx[nn++] = pc[q];
        }
        if (nn < 0 || nn > ZSR_OCC_FRAGS) { nf = -1; break; }
        for (int k = 0; k < nn; ++k) fr[k] = nx[k];
        nf = nn;
    }
    if (nf < 0) { nf = 1; fr[0] = zsr_rect_make(0, 0, 32767, 32767); }
    for (int k = 0; k < nf; ++k) out[k] = fr[k];
    *outn = nf;
}

static void zsr_compositor_build_commands(zsr_compositor_t *compositor)

{
    g_bd_use = false;

    zsr_commands_reset(&compositor->commands);

    /* Icons live in the wallpaper cache; the hover ring is a live overlay. */
    zsr_emit_desktop_icon_hover(&compositor->commands);

    /* Reset the per-frame GPU window list. */
    g_gpu_content_count = 0;



    if (compositor->root) {

        zsr_layout_node(

            compositor->root,

            zsr_rect_make(0, 0, compositor->backbuffer->width, compositor->backbuffer->height)

        );



        for (zsr_node_t *child = compositor->root->first_child; child; child = child->next_sibling) {

            if (child->type == ZSR_NODE_WINDOW) {

                compositor->main_window.bounds = child->bounds;

                break;

            }

        }



        zsr_build_from_node(compositor->root, &compositor->commands);

    } else if (wm_get_window_count() > 0) {

        /* Two passes: gather the frames in stacking order, then subtract every
         * window above each one. Fully covered windows are never built; partial
         * windows are clipped to their visible fragments at draw time. */
        struct window *win[MAX_WINDOWS];
        zsr_rect_t wf[MAX_WINDOWS];
        int wn = 0;

        for (int i = 0; i < wm_get_window_count() && wn < MAX_WINDOWS; i++) {
            struct window *w = wm_get_window_at_z(i);
            if (!w || !w->visible || w->minimized) continue;
            zsr_clamp_window_to_desktop(w);
            if (g_window_open && g_sync_id == w->id && w == wm_get_focused())
                compositor->main_window.bounds = zsr_wm_frame_geometry(w);
            zsr_rect_t f = zsr_frame_for_window(w, compositor);
            int intro_dy = zsr_intro_offset(w->id);
            if (intro_dy) {
                f.y += intro_dy;
                if (f.y < ZSR_TOPBAR_H) f.y = ZSR_TOPBAR_H;
            }
            win[wn] = w;
            wf[wn] = f;
            wn++;
        }

        for (int i = 0; i < MAX_WINDOWS; ++i) g_win_vis_n[i] = 0;
        for (int i = 0; i < MAX_WINDOWS; ++i) g_sh_vis_n[i] = 0;
        g_zsr_stats.win_seen += (uint32_t)wn;

        for (int i = 0; i < wn; ++i) {
            g_win_vis[i][0] = wf[i];
            int nvis = 1;
            for (int j = i + 1; j < wn && nvis > 0; ++j) {
                zsr_rect_t next[ZSR_OCC_FRAGS];
                int nn = 0;
                for (int k = 0; k < nvis && nn < ZSR_OCC_FRAGS; ++k) {
                    zsr_rect_t pieces[4];
                    int np = zsr_rect_sub(g_win_vis[i][k], wf[j], pieces);
                    for (int p = 0; p < np && nn < ZSR_OCC_FRAGS; ++p)
                        next[nn++] = pieces[p];
                }
                for (int k = 0; k < nn; ++k) g_win_vis[i][k] = next[k];
                nvis = nn;
            }
            g_win_vis_n[i] = nvis;
            g_zsr_stats.frag_total += (uint32_t)nvis;
            if (nvis == 0) g_zsr_stats.win_occluded++;
        }

        /* Backdrop visibility: fragments with the top window removed. */
        bool bd_want = g_bd_enabled && g_bd_calm >= 1 && wn >= 1;
        for (int i = 0; i < MAX_WINDOWS; ++i) { g_bdw_vis_n[i] = 0; g_bdsh_vis_n[i] = 0; }
        if (bd_want) {
            for (int i = 0; i < wn - 1; ++i) {
                zsr_rect_t cur[ZSR_OCC_FRAGS];
                cur[0] = wf[i];
                int nvis = 1;
                for (int j = i + 1; j < wn - 1 && nvis > 0; ++j) {
                    zsr_rect_t next[ZSR_OCC_FRAGS];
                    int nn = 0;
                    for (int k = 0; k < nvis && nn < ZSR_OCC_FRAGS; ++k) {
                        zsr_rect_t pieces[4];
                        int np = zsr_rect_sub(cur[k], wf[j], pieces);
                        for (int p = 0; p < np && nn < ZSR_OCC_FRAGS; ++p)
                            next[nn++] = pieces[p];
                    }
                    for (int k = 0; k < nn; ++k) cur[k] = next[k];
                    nvis = nn;
                }
                for (int k = 0; k < nvis; ++k) g_bdw_vis[i][k] = cur[k];
                g_bdw_vis_n[i] = nvis;
            }
        }
        /* Retained layers first: their opaque interiors cull shadows below. */
        bool layer_ok[MAX_WINDOWS];
        zsr_rect_t wop[MAX_WINDOWS];
        for (int i = 0; i < wn; ++i) {
            layer_ok[i] = false;
            wop[i] = zsr_rect_make(0, 0, 0, 0);
            bool need = g_win_vis_n[i] > 0 || (bd_want && g_bdw_vis_n[i] > 0);
            if (!need || !g_window_cache_frame) continue;
            uint32_t rb0 = g_layer_rebuilds;
            if (zsr_window_cache_build(win[i], wf[i])) {
                layer_ok[i] = true;
                zsr_rect_t orc = zsr_layer_opaque_rect(win[i]->frame_cache,
                                                       win[i]->frame_cache_w, win[i]->frame_cache_h);
                wop[i] = zsr_rect_make(wf[i].x + orc.x, wf[i].y + orc.y, orc.width, orc.height);
            }
            if (g_layer_rebuilds != rb0 && i < wn - 1) {
                int S = ZSR_SHADOW_SLICE;
                zsr_bd_invalidate(zsr_rect_make(wf[i].x - S, wf[i].y - S, wf[i].width + 2 * S, wf[i].height + 2 * S));
                bd_want = false;   /* rebuilt this frame; stay on the direct path */
            }
        }
        /* A lower window that repaints itself without damage invalidates its area. */
        for (int i = 0; i < wn - 1; ++i) {
            if (win[i]->needs_redraw || win[i]->dirty_w != 0) {
                int S = ZSR_SHADOW_SLICE;
                zsr_bd_invalidate(zsr_rect_make(wf[i].x - S, wf[i].y - S, wf[i].width + 2 * S, wf[i].height + 2 * S));
                bd_want = false;
            }
        }
        g_bd_use = false;
        if (bd_want && !g_bd_pix) {
            g_bd_w = compositor->backbuffer->width;
            g_bd_h = compositor->backbuffer->height;
            if (g_bd_w <= ZSR_BD_COLS * ZSR_BD_TW && g_bd_h <= ZSR_BD_ROWS * ZSR_BD_TH)
                g_bd_pix = (uint32_t *)kmalloc((size_t)g_bd_w * g_bd_h * 4);
            zsr_bd_invalidate_all();
            if (!g_bd_pix) bd_want = false;
        }
        if (bd_want) {
            for (int i = 0; i < wn - 1; ++i)
                if (layer_ok[i] && win[i]->shadow_cache_valid && win[i]->shadow_cache)
                    zsr_shadow_visible(wf[i], wop, i, wn - 1, g_bdsh_vis[i], &g_bdsh_vis_n[i]);
        }
        g_bd_top_dirty = wn >= 1 && win[wn - 1]->needs_redraw;
        for (int i = 0; i < wn; ++i) {
            if (i == wn - 1) g_bd_t0 = compositor->commands.count;
            if (g_win_vis_n[i] == 0 && !(bd_want && g_bdw_vis_n[i] > 0)) continue;   /* fully occluded */
            zsr_rect_t huge = zsr_rect_make(0, 0, 32767, 32767);
            if (layer_ok[i]) {
                /* Shadow first (uncut: it extends beyond the frame), then the
                 * frame blit clipped exactly to the window's visible parts. */
                if (win[i]->shadow_cache_valid && win[i]->shadow_cache) {
                    uint32_t sstart = compositor->commands.count;
                    zsr_emit_shadow_slices(&compositor->commands, win[i], wf[i], huge);
                    zsr_shadow_visible(wf[i], wop, i, wn, g_sh_vis[i], &g_sh_vis_n[i]);
                    if (g_win_vis_n[i] == 0) g_sh_vis_n[i] = 0;
                    for (uint32_t c = sstart; c < compositor->commands.count; ++c)
                        compositor->commands.commands[c].owner = (int16_t)(MAX_WINDOWS + i);
                }
                uint32_t start = compositor->commands.count;
                zsr_emit_blit_buffer(&compositor->commands, wf[i],
                    win[i]->frame_cache, win[i]->frame_cache_w * 4, wf[i]);
                if (compositor->commands.count > start) {
                    zsr_command_t *bc = &compositor->commands.commands[start];
                    bc->owner = (int16_t)i;
                    int cw = win[i]->frame_cache_w, ch = win[i]->frame_cache_h;
                    zsr_rect_t orc = zsr_layer_opaque_rect(win[i]->frame_cache, cw, ch);
                    bc->row_spans = (const uint16_t *)(win[i]->frame_cache + (size_t)cw * ch);
                    bc->opaque_rect = zsr_rect_make(wf[i].x + orc.x, wf[i].y + orc.y, orc.width, orc.height);
                }
                continue;
            }
            /* Direct path: the frame cache is not used, but the 9-slice
             * shadow cache is still worth keeping. */
            win[i]->frame_cache_valid = false;
            bool shadow_blit = zsr_shadow_cache_ensure(win[i], wf[i]);
            if (shadow_blit) {
                zsr_emit_shadow_slices(&compositor->commands, win[i], wf[i], huge);
                g_skip_shadow_emit = true;
            }
            uint32_t start = compositor->commands.count;
            zsr_build_zarqaa_window(&compositor->commands, wf[i], win[i]);
            g_skip_shadow_emit = false;
            for (uint32_t c = start; c < compositor->commands.count; ++c) {
                /* Shadows extend outside the frame; clipping them to the
                 * window's visible fragments would erase the soft edge. The
                 * next (opaque) window paints over them anyway. */
                if (compositor->commands.commands[c].opcode != ZSR_CMD_SHADOW)
                    compositor->commands.commands[c].owner = (int16_t)i;
            }
        }

        g_bd_t1 = compositor->commands.count;
        if (bd_want && g_bd_t1 > g_bd_t0) {
            g_bd_use = true;
            g_bd_top_opaque = wop[wn - 1];
            for (uint32_t c = g_bd_t0; c < g_bd_t1; ++c) {
                const zsr_command_t *tc = &compositor->commands.commands[c];
                if (tc->opcode == ZSR_CMD_ROUNDED_RECT && ZSR_ALPHA(tc->color) == 255 &&
                    tc->owner == (int16_t)(wn - 1) && tc->radius >= 0) {
                    /* Opaque window body: everything except the rounded corner rows. */
                    zsr_rect_t r = zsr_rect_clip(zsr_rect_make(tc->rect.x, tc->rect.y + tc->radius,
                                                               tc->rect.width, tc->rect.height - 2 * tc->radius),
                                                 tc->clip);
                    if ((int64_t)r.width * r.height > (int64_t)g_bd_top_opaque.width * g_bd_top_opaque.height)
                        g_bd_top_opaque = r;
                }
                if (tc->opcode == ZSR_CMD_BLIT_BUFFER && tc->buffer_opaque && tc->buffer && tc->owner == (int16_t)(wn - 1)) {
                    zsr_rect_t r = zsr_rect_clip(tc->rect, tc->clip);
                    if ((int64_t)r.width * r.height > (int64_t)g_bd_top_opaque.width * g_bd_top_opaque.height)
                        g_bd_top_opaque = r;
                }
            }
            g_bd_top_frame = wf[wn - 1];
            g_bd_top_rel = zsr_rect_make(g_bd_top_opaque.x - wf[wn - 1].x, g_bd_top_opaque.y - wf[wn - 1].y,
                                         g_bd_top_opaque.width, g_bd_top_opaque.height);
            g_bd_top_hash = zsr_hash_top_commands(&compositor->commands, g_bd_t0, g_bd_t1,
                                                  wf[wn - 1].x, wf[wn - 1].y);
            g_zsr_stats.bd_frames++;
        }
        if (g_snap_preview_type != ZSR_SNAP_NONE) {

            int dock_top = compositor->backbuffer->height - GUI_DOCK_RESERVED_BOTTOM;

            int max_h = (dock_top - GUI_WINDOW_DOCK_GAP) - (ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP);

            zsr_rect_t screen_clip = zsr_rect_make(0, 0, compositor->backbuffer->width, compositor->backbuffer->height);

            zsr_rect_t snap_rect;

            if (g_snap_preview_type == ZSR_SNAP_MAXIMIZE) {

                snap_rect = zsr_rect_make(GUI_WINDOW_EDGE_MARGIN, ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP, compositor->backbuffer->width - 2 * GUI_WINDOW_EDGE_MARGIN, max_h);

            } else if (g_snap_preview_type == ZSR_SNAP_LEFT) {

                snap_rect = zsr_rect_make(GUI_WINDOW_EDGE_MARGIN, ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP, (compositor->backbuffer->width / 2) - GUI_WINDOW_EDGE_MARGIN - GUI_WINDOW_SNAP_CENTER_GUTTER, max_h);

            } else {

                snap_rect = zsr_rect_make((compositor->backbuffer->width / 2) + GUI_WINDOW_SNAP_CENTER_GUTTER, ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP, (compositor->backbuffer->width / 2) - GUI_WINDOW_EDGE_MARGIN - GUI_WINDOW_SNAP_CENTER_GUTTER, max_h);

            }

            zsr_emit_rounded_rect(&compositor->commands, snap_rect, ZSR_CHROME_RADIUS, screen_clip, ZSR_RGBA(59, 130, 246, 55));

            zsr_emit_aa_ring(&compositor->commands, snap_rect, ZSR_CHROME_RADIUS, 2, ZSR_RGBA(147, 197, 253, 220));

        }

    }

    

    if (!zsr_overlay_hidden()) {

        zsr_build_topbar(&compositor->commands, compositor->backbuffer->width);

        // Build the dock on top of everything!

        zsr_build_desktop_dock(&compositor->commands, compositor->backbuffer->width, compositor->backbuffer->height);

    }
    zsr_build_task_switcher(&compositor->commands, compositor->backbuffer->width, compositor->backbuffer->height);

    /* Warm Night Light filter: one translucent overlay above the whole scene. */
    if (g_night_light) {
        zsr_command_t *tint = zsr_command_push(&compositor->commands, ZSR_CMD_FILL_RECT);
        if (tint) {
            tint->rect = zsr_rect_make(0, 0, compositor->backbuffer->width,
                                       compositor->backbuffer->height);
            tint->clip = zsr_rect_make(0, 0, 32767, 32767);
            tint->color = ZSR_RGBA(45, 26, 10, 45);
        }
    }

}



static void zsr_render_range(zsr_surface_t *surface, zsr_rect_t region,
                             uint32_t cbegin, uint32_t cend, bool do_bg,
                             const zsr_command_list_t *list)
{
    uint32_t first = cbegin;
    if (do_bg) {
        uint64_t bg_t0 = zsr_tsc();
        zsr_bg_skip_t skip;
        zsr_bg_skip_collect(&skip, list, region, cbegin, cend);
        if (cend > cbegin && g_wallpaper_cache &&
            g_wallpaper_cache_width == surface->width &&
            g_wallpaper_cache_height == surface->height) {
            const zsr_command_t *c0 = &list->commands[cbegin];
            bool fill = c0->opcode == ZSR_CMD_FILL_RECT || c0->opcode == ZSR_CMD_ROUNDED_RECT;
            if (fill && ZSR_ALPHA(c0->color) != 0) {
                const uint32_t *tint = zsr_tinted_wallpaper(c0->color, surface->width, surface->height);
                if (tint) {
                    zsr_draw_background_folded(surface, region, c0, g_wallpaper_cache, tint, &skip);
                    first = cbegin + 1;
                }
            }
        }
        if (first == cbegin)
            zsr_draw_zarqaa_background_region(surface, region, &skip);
        { uint64_t bd = zsr_tsc() - bg_t0; g_zsr_last.background += bd; g_bg_sum += bd; }
    }
    for (uint32_t i = first; i < cend; ++i) {
        const zsr_command_t *cmd = &list->commands[i];
        int owner = cmd->owner;
        uint64_t op_t0 = zsr_tsc();
        if (owner >= MAX_WINDOWS && owner < 2 * MAX_WINDOWS) {
            int sw = owner - MAX_WINDOWS;
            for (int k = 0; k < g_cur_sh_n[sw]; ++k)
                zsr_execute_command(surface, cmd, region, g_cur_sh[sw][k]);
        } else if (owner >= 0 && owner < MAX_WINDOWS && g_cur_vis_n[owner] > 0) {
            for (int k = 0; k < g_cur_vis_n[owner]; ++k)
                zsr_execute_command(surface, cmd, region, g_cur_vis[owner][k]);
        } else if (owner < 0 || owner >= 2 * MAX_WINDOWS) {
            /* Global overlay. A tracked owner with zero fragments is fully
             * occluded and must not draw at all. */
            zsr_execute_command(surface, cmd, region,
                                zsr_rect_make(0, 0, 32767, 32767));
        }
        { uint64_t od = zsr_tsc() - op_t0; g_zsr_last.op[cmd->opcode & 15] += od; g_op_sum[cmd->opcode & 15] += od; }
    }
}

static void zsr_compositor_render_region(
    zsr_compositor_t *compositor,
    zsr_rect_t region
)
{
    zsr_surface_t *surface = compositor->backbuffer;
    zsr_rect_t screen = zsr_rect_make(0, 0, surface->width, surface->height);
    region = zsr_rect_clip(region, screen);
    g_zsr_stats.region_calls++;
    if (zsr_rect_empty(region))
        return;
    g_zsr_stats.pixels += (uint64_t)region.width * region.height;
    const zsr_command_list_t *list = &compositor->commands;
    if (!g_bd_use) {
        zsr_render_range(surface, region, 0, list->count, true, list);
        return;
    }
    zsr_surface_t bds = { g_bd_pix, g_bd_w, g_bd_h, g_bd_w * 4 };
    int tx0 = region.x / ZSR_BD_TW, tx1 = (region.x + region.width - 1) / ZSR_BD_TW;
    int ty0 = region.y / ZSR_BD_TH, ty1 = (region.y + region.height - 1) / ZSR_BD_TH;
    bool covered[ZSR_BD_ROWS][ZSR_BD_COLS];
    for (int ty = ty0; ty <= ty1; ++ty) {
        for (int tx = tx0; tx <= tx1; ++tx) {
            zsr_rect_t tile = zsr_rect_clip(zsr_rect_make(tx * ZSR_BD_TW, ty * ZSR_BD_TH, ZSR_BD_TW, ZSR_BD_TH), screen);
            zsr_rect_t part = zsr_rect_clip(tile, region);
            /* Under the top window's opaque interior nothing of the backdrop
             * is visible; the top blit overwrites it. */
            zsr_rect_t in = zsr_rect_clip(part, g_bd_top_opaque);
            covered[ty][tx] = zsr_rect_empty(part) ||
                              (!zsr_rect_empty(g_bd_top_opaque) && in.width == part.width && in.height == part.height);
        }
    }
    /* Render each run of missing tiles in a row as one rect, so window chrome
     * (titlebar paint) runs once per run instead of once per tile. */
    for (int ty = ty0; ty <= ty1; ++ty) {
        int tx = tx0;
        while (tx <= tx1) {
            if (covered[ty][tx] || g_bd_valid[ty][tx]) { ++tx; continue; }
            int run0 = tx;
            while (tx <= tx1 && !covered[ty][tx] && !g_bd_valid[ty][tx]) ++tx;
            zsr_rect_t run = zsr_rect_clip(zsr_rect_make(run0 * ZSR_BD_TW, ty * ZSR_BD_TH,
                                                        (tx - run0) * ZSR_BD_TW, ZSR_BD_TH), screen);
            g_cur_vis = g_bdw_vis; g_cur_vis_n = g_bdw_vis_n;
            g_cur_sh = g_bdsh_vis; g_cur_sh_n = g_bdsh_vis_n;
            zsr_render_range(&bds, run, 0, g_bd_t0, true, list);
            g_cur_vis = g_win_vis; g_cur_vis_n = g_win_vis_n;
            g_cur_sh = g_sh_vis; g_cur_sh_n = g_sh_vis_n;
            for (int k = run0; k < tx; ++k) g_bd_valid[ty][k] = 1;
            g_zsr_stats.bd_tiles += (uint32_t)(tx - run0);
        }
    }
    for (int ty = ty0; ty <= ty1; ++ty) {
        for (int tx = tx0; tx <= tx1; ++tx) {
            if (covered[ty][tx]) continue;
            zsr_rect_t tile = zsr_rect_clip(zsr_rect_make(tx * ZSR_BD_TW, ty * ZSR_BD_TH, ZSR_BD_TW, ZSR_BD_TH), screen);
            zsr_rect_t part = zsr_rect_clip(tile, region);
            int dst_stride = surface->pitch / 4;
            for (int y = part.y; y < part.y + part.height; ++y)
                zsr_copy_bytes(surface->pixels + (size_t)y * dst_stride + part.x,
                               g_bd_pix + (size_t)y * g_bd_w + part.x, (size_t)part.width * 4);
        }
    }
    /* Top window: reuse the snapshot of its opaque interior when unchanged. */
    zsr_rect_t srect = zsr_rect_make(g_bd_top_frame.x + g_bd_top_rel.x, g_bd_top_frame.y + g_bd_top_rel.y,
                                     g_bd_top_rel.width, g_bd_top_rel.height);
    bool have_snap = !zsr_rect_empty(srect) && g_ts_pix && g_ts_valid && !g_bd_top_dirty &&
                     g_ts_hash == g_bd_top_hash && g_ts_w == srect.width && g_ts_h == srect.height;
    if (g_bd_top_dirty) g_zsr_stats.snap_dirty++;
    else if (g_ts_valid && g_ts_hash != g_bd_top_hash) g_zsr_stats.snap_hash++;
    if (have_snap) {
        zsr_rect_t part = zsr_rect_clip(srect, region);
        int dst_stride = surface->pitch / 4;
        for (int y = part.y; y < part.y + part.height; ++y)
            zsr_copy_bytes(surface->pixels + (size_t)y * dst_stride + part.x,
                           g_ts_pix + (size_t)(y - srect.y) * g_ts_w + (part.x - srect.x),
                           (size_t)part.width * 4);
        zsr_rect_t pieces[4];
        int np = zsr_rect_empty(part) ? 0 : zsr_rect_sub(region, part, pieces);
        if (zsr_rect_empty(part)) { pieces[0] = region; np = 1; }
        for (int k = 0; k < np; ++k)
            zsr_render_range(surface, pieces[k], g_bd_t0, g_bd_t1, false, list);
        g_zsr_stats.bd_snaps++;
    } else {
        zsr_render_range(surface, region, g_bd_t0, g_bd_t1, false, list);
        zsr_rect_t scr = zsr_rect_clip(srect, screen);
        if (!zsr_rect_empty(srect) && scr.width == srect.width && scr.height == srect.height &&
            zsr_rect_clip(srect, region).width == srect.width &&
            zsr_rect_clip(srect, region).height == srect.height) {
            if (g_ts_w != srect.width || g_ts_h != srect.height || !g_ts_pix) {
                if (g_ts_pix) kfree(g_ts_pix);
                g_ts_pix = (uint32_t *)kmalloc((size_t)srect.width * srect.height * 4);
                g_ts_w = srect.width;
                g_ts_h = srect.height;
            }
            if (g_ts_pix) {
                int dst_stride = surface->pitch / 4;
                for (int y = 0; y < srect.height; ++y)
                    zsr_copy_bytes(g_ts_pix + (size_t)y * g_ts_w,
                                   surface->pixels + (size_t)(srect.y + y) * dst_stride + srect.x,
                                   (size_t)srect.width * 4);
                g_ts_hash = g_bd_top_hash;
                g_ts_valid = true;
                g_zsr_stats.snap_cap++;
            }
        }
    }
    zsr_render_range(surface, region, g_bd_t1, list->count, false, list);
}



/* Drive the hosted app's on_tick and turn its redraw requests into damage */

static void zsr_tick_active_app(zsr_compositor_t *compositor)

{

    zsr_sync_window_to_app(compositor);

    zsr_tick_topbar(compositor);



    /* Tick the focused WM window. This must not depend on g_window_open
     * (which only tracks the legacy ZSR frame): apps launched from the dock or
     * the desktop are WM windows and still need on_tick + damage here. */
    struct window *win = wm_get_focused();
    /* App-host hook: frames finished by hosted apps (and not-responding
     * panels) of unfocused windows need frame damage too. */
    for (int hi = wm_get_window_count() - 1; hi >= 0; hi--) {
        struct window *hw = wm_get_window_at_z(hi);
        if (hw && hw != win && hw->host && hw->needs_redraw && hw->visible && !hw->minimized)
            zsr_damage_frame(&compositor->damage, zsr_wm_frame_geometry(hw));
    }
    if (!win || !win->visible || win->minimized) return;



    if (win->on_tick) win->on_tick(win);

    if (win->needs_redraw) {
        /* Repaint chrome + shadow too, not just the content rectangle. A
         * content-only damage rect can leave a one-pixel seam or a stale
         * border/shadow strip at the frame edge after scrolling or moving. */
        g_bd_attr = (win->id == g_bd_cur_top_id);
        zsr_damage_frame(&compositor->damage, zsr_wm_frame_geometry(win));
        g_bd_attr = false;
    }

}



static void zsr_draw_selection_overlay(zsr_compositor_t *compositor)
{
    if (!compositor || !compositor->backbuffer) return;

    /* Only the rubber band is drawn. Selected windows intentionally have no
     * outline: a plain click selects (for Ctrl+W / Ctrl+M), and a permanent
     * blue frame around every clicked window was visual noise. */
    int w = compositor->backbuffer->width, h = compositor->backbuffer->height;
    fb_set_render_target(compositor->backbuffer->pixels, w, h, w * 4);
    fb_reset_clip();

    int bx, by, bw, bh;
    if (!wm_selection_band(&bx, &by, &bw, &bh) || bw <= 0 || bh <= 0) {
        fb_reset_render_target();
        return;
    }
    fb_fill_rect_alpha(bx, by, bw, bh, 0x4DA3FF, 40);
    fb_draw_rect(bx, by, bw + 1, bh + 1, 0xFF4DA3FF);
    fb_reset_render_target();
}

/* Screen footprint of a window from its last-known geometry (frame + shadow pad). */
static zsr_rect_t zsr_last_footprint(int x, int y, int w, int h)
{
    return zsr_rect_make(x - ZSR_WIN_PAD, y - ZSR_TITLEBAR_HEIGHT,
                         w + 2 * ZSR_WIN_PAD, ZSR_TITLEBAR_HEIGHT + h + ZSR_WIN_PAD);
}

/* ── Lock screen ───────────────────────────────────────────────────────────
 * Drawn instead of the desktop while g_lock_active. The veiled wallpaper is
 * copied once; the glass card (with its mark) is baked once; the clock, date
 * and button are painted per update into a clipped region. Compile with
 * -DZSR_NO_LOCK to start unlocked. */
#ifdef ZSR_NO_LOCK
static bool g_lock_active = false;
#else
static bool g_lock_active = true;
#endif
#define ZSR_LOCK_CARD_W   440
#define ZSR_LOCK_CARD_H   371
#define ZSR_LOCK_MARGIN   120
#define ZSR_LOCK_BTN_H    49
#define ZSR_LOCK_BTN_PAD  70

static uint32_t *g_lock_bg;
static zp_bitmap_t g_lock_card;
static int g_lock_cx, g_lock_cy;
static bool g_lock_need_full = true;
static bool g_lock_have_dirty;
static zsr_rect_t g_lock_dirty;
static uint64_t g_lock_minute = ~0ull;
static int g_lock_mx = -1, g_lock_my = -1;
static bool g_lock_hover, g_lock_pressed;
static int g_lock_hv;              /* hover amount 0..256 */
static uint32_t g_lock_anim_ms;

static zsr_rect_t zsr_lock_button(void)
{
    return zsr_rect_make(g_lock_cx + 35, g_lock_cy + 289, ZSR_LOCK_CARD_W - 70, ZSR_LOCK_BTN_H);
}

static void zsr_lock_mark(zp_target_t *t, float x, float y, float s)
{
    zp_rect_t b = zp_rect(x, y, s, s);
    zp_radii_t rad = zp_radii_uniform(s * (24.0f / 72.0f));
    zp_paint_t p;
    zp_shadow_rrect(t, b, rad, 0.0f, 0.0f, 44.0f, 0.0f, ZP_ARGB(90, 96, 165, 250), 1);
    zp_stop_t g[2] = { { 0.0f, ZP_ARGB(242, 96, 165, 250) }, { 1.0f, ZP_ARGB(199, 139, 92, 246) } };
    zp_paint_linear_css(&p, b, 135.0f, g, 2);
    zp_fill_rrect(t, b, rad, &p);
    zp_stop_t h[2] = { { 0.0f, ZP_ARGB(117, 255, 255, 255) }, { 0.30f, ZP_ARGB(0, 255, 255, 255) } };
    zp_paint_radial_css(&p, b, 0.30f, 0.25f, h, 2);
    zp_fill_rrect(t, b, rad, &p);
    zp_inset_shadow_rrect(t, b, rad, 0.0f, 1.0f, ZP_ARGB(110, 255, 255, 255));
    float gs = 58.0f;
    zp_draw_svg_icon(t, "M12 1.8L14.8 9.2L22.2 12L14.8 14.8L12 22.2L9.2 14.8L1.8 12L9.2 9.2L12 1.8Z",
                     x + (s - gs) * 0.5f, y + (s - gs) * 0.5f, gs, 0, ZP_ARGB(255, 255, 255, 255), 1.45f);
}

static bool zsr_lock_prepare(zsr_surface_t *s)
{
    int W = s->width, H = s->height;
    if (!g_wallpaper_cache) zsr_pre_render_wallpaper(W, H);
    if (!g_wallpaper_cache || g_wallpaper_cache_width != W || g_wallpaper_cache_height != H) return false;
    if (g_lock_bg && g_lock_card.px) return true;

    g_lock_cx = (W - ZSR_LOCK_CARD_W) / 2;
    g_lock_cy = (H - ZSR_LOCK_CARD_H + 1) / 2;
    if (!g_lock_bg) {
        size_t n = (size_t)W * H;
        g_lock_bg = (uint32_t *)kmalloc(n * 4);
        if (!g_lock_bg) return false;
        /* rgba(1,7,22,.28) veil over the wallpaper. */
        for (size_t i = 0; i < n; ++i) {
            uint32_t c = g_wallpaper_cache[i];
            uint32_t r = (((c >> 16) & 255) * 184 + 1 * 72) >> 8;
            uint32_t g = (((c >> 8) & 255) * 184 + 7 * 72) >> 8;
            uint32_t b = ((c & 255) * 184 + 22 * 72) >> 8;
            g_lock_bg[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
    if (zp_bitmap_alloc(&g_lock_card, ZSR_LOCK_CARD_W + 2 * ZSR_LOCK_MARGIN,
                        ZSR_LOCK_CARD_H + 2 * ZSR_LOCK_MARGIN) != 0) {
        g_lock_card.px = NULL;
        return false;
    }
    zp_target_t t;
    zp_target_from_bitmap(&t, &g_lock_card);
    zp_rect_t b = zp_rect((float)ZSR_LOCK_MARGIN, (float)ZSR_LOCK_MARGIN,
                          (float)ZSR_LOCK_CARD_W, (float)ZSR_LOCK_CARD_H);
    zp_radii_t rad = zp_radii_uniform(32.0f);
    zp_paint_t p;
    zp_shadow_rrect(&t, b, rad, 0.0f, 30.0f, 80.0f, 0.0f, ZP_ARGB(107, 0, 0, 0), 1);
    if (g_wallpaper_blur) {
        zp_bitmap_t src;
        src.px = g_wallpaper_blur; src.w = W; src.h = H; src.stride_px = W;
        zp_blit_rrect(&t, &src, g_lock_cx, g_lock_cy, ZSR_LOCK_CARD_W, ZSR_LOCK_CARD_H,
                      ZSR_LOCK_MARGIN, ZSR_LOCK_MARGIN, rad, 255);
    }
    zp_paint_solid(&p, ZP_ARGB(71, 1, 7, 22));
    zp_fill_rrect(&t, b, rad, &p);
    zp_stop_t sheen[2] = { { 0.0f, ZP_ARGB(41, 255, 255, 255) }, { 1.0f, ZP_ARGB(9, 255, 255, 255) } };
    zp_paint_linear_css(&p, b, 135.0f, sheen, 2);
    zp_fill_rrect(&t, b, rad, &p);
    zp_paint_solid(&p, ZP_ARGB(41, 255, 255, 255));
    zp_stroke_rrect(&t, b, rad, 1.0f, &p);
    zp_inset_shadow_rrect(&t, b, rad, 0.0f, 1.0f, ZP_ARGB(51, 255, 255, 255));
    zsr_lock_mark(&t, (float)(ZSR_LOCK_MARGIN + (ZSR_LOCK_CARD_W - 72) / 2),
                  (float)(ZSR_LOCK_MARGIN + 43), 72.0f);
    return true;
}

static void zsr_lock_damage(zsr_rect_t r)
{
    if (!g_lock_have_dirty) { g_lock_dirty = r; g_lock_have_dirty = true; return; }
    int x0 = r.x < g_lock_dirty.x ? r.x : g_lock_dirty.x;
    int y0 = r.y < g_lock_dirty.y ? r.y : g_lock_dirty.y;
    int x1 = r.x + r.width > g_lock_dirty.x + g_lock_dirty.width ? r.x + r.width : g_lock_dirty.x + g_lock_dirty.width;
    int y1 = r.y + r.height > g_lock_dirty.y + g_lock_dirty.height ? r.y + r.height : g_lock_dirty.y + g_lock_dirty.height;
    g_lock_dirty = zsr_rect_make(x0, y0, x1 - x0, y1 - y0);
}

static zsr_rect_t zsr_lock_button_region(void)
{
    zsr_rect_t b = zsr_lock_button();
    return zsr_rect_make(b.x - ZSR_LOCK_BTN_PAD, b.y - ZSR_LOCK_BTN_PAD,
                         b.width + 2 * ZSR_LOCK_BTN_PAD, b.height + 2 * ZSR_LOCK_BTN_PAD);
}

static bool zsr_lock_in_button(int x, int y)
{
    zsr_rect_t b = zsr_lock_button();
    int lift = (3 * g_lock_hv) >> 8;
    return x >= b.x && x < b.x + b.width && y >= b.y - lift && y < b.y + b.height;
}

static void zsr_lock_set_hover(bool h)
{
    if (h == g_lock_hover) return;
    g_lock_hover = h;
    g_lock_anim_ms = pit_get_ms();
    zsr_lock_damage(zsr_lock_button_region());
}

static void zsr_lock_dismiss(zsr_compositor_t *compositor)
{
    g_lock_active = false;
    g_lock_pressed = false;
    if (g_lock_bg) { kfree(g_lock_bg); g_lock_bg = NULL; }
    zp_bitmap_free(&g_lock_card);
    g_lock_card.px = NULL;
    zsr_request_full_redraw(compositor);
}

bool zsr_lock_active(void) { return g_lock_active; }
void zsr_lock_unlock(void) { if (g_lock_active) zsr_lock_dismiss(zsr_get_desktop_compositor()); }

static void zsr_lock_mouse(zsr_compositor_t *compositor, int x, int y, int ev)
{
    g_lock_mx = x; g_lock_my = y;
    if (!virtio_gpu_cursor_active()) g_lock_need_full = true;
    if (ev == 1) {                       /* down */
        g_lock_pressed = zsr_lock_in_button(x, y);
        zsr_lock_damage(zsr_lock_button_region());
    } else if (ev == 2) {                /* up */
        bool fire = g_lock_pressed && zsr_lock_in_button(x, y);
        g_lock_pressed = false;
        if (fire) { zsr_lock_dismiss(compositor); return; }
        zsr_lock_damage(zsr_lock_button_region());
    }
    zsr_lock_set_hover(zsr_lock_in_button(x, y));
}

static bool zsr_lock_pending(void)
{
    if (g_lock_need_full || g_lock_have_dirty || g_lock_minute != zb_now() / 60) return true;
    int want = g_lock_hover ? 256 : 0;
    return g_lock_hv != want;
}

static void zsr_lock_paint(zsr_surface_t *s, zsr_rect_t R)
{
    static const char *const days[7] = { "Sunday", "Monday", "Tuesday", "Wednesday",
                                          "Thursday", "Friday", "Saturday" };
    static const char *const months[12] = { "January", "February", "March", "April", "May",
        "June", "July", "August", "September", "October", "November", "December" };
    int W = s->width, pitch_px = s->pitch / 4;
    for (int y = R.y; y < R.y + R.height; ++y)
        zsr_copy_bytes(s->pixels + (size_t)y * pitch_px + R.x, g_lock_bg + (size_t)y * W + R.x, (size_t)R.width * 4);

    zp_target_t t;
    zsr_zp_target(&t, s, R);
    ztext_target_t zt;
    zsr_zt_target(&zt, s, R);
    zp_blit(&t, &g_lock_card, g_lock_cx - ZSR_LOCK_MARGIN, g_lock_cy - ZSR_LOCK_MARGIN, 255);

    int cx = g_lock_cx + ZSR_LOCK_CARD_W / 2;
    char buf[32];
    zsr_clock_12h(buf, sizeof(buf));
    {
        int ls = ZTEXT_LS(-2900);
        int w = ztext_measure(ZTEXT_72_LIGHT, buf, ls);
        int asc = ztext_ascent(ZTEXT_72_LIGHT), desc = ztext_descent(ZTEXT_72_LIGHT);
        int top = g_lock_cy + 140;
        ztext_draw(&zt, ZTEXT_72_LIGHT, cx - w / 2, top + (88 - asc - desc) / 2 + asc, buf,
                   ZP_ARGB(255, 248, 251, 255), ls);
    }
    {
        uint64_t now = zb_now();
        int y, m, d;
        zb_civil((int64_t)(now / 86400), &y, &m, &d);
        snprintf(buf, sizeof(buf), "%s, %s %d", days[zb_weekday(y, m, d) % 7], months[(m - 1) % 12], d);
        int w = ztext_measure(ZTEXT_16_REGULAR, buf, 0);
        int asc = ztext_ascent(ZTEXT_16_REGULAR), desc = ztext_descent(ZTEXT_16_REGULAR);
        int mid = g_lock_cy + 249;
        ztext_draw(&zt, ZTEXT_16_REGULAR, cx - w / 2, mid + (asc - desc) / 2, buf,
                   ZP_ARGB(158, 228, 238, 255), 0);
    }

    /* Enter button: lifts 3px and glows on hover. */
    {
        zsr_rect_t br = zsr_lock_button();
        float k = (float)g_lock_hv / 256.0f;
        float press = g_lock_pressed ? 1.0f : 0.0f;
        zp_rect_t b = zp_rect((float)br.x, (float)br.y - 3.0f * k + press, (float)br.width, (float)br.height);
        zp_radii_t rad = zp_radii_uniform(16.0f);
        zp_paint_t p;
        zp_shadow_rrect(&t, b, rad, 0.0f, 10.0f + 8.0f * k, 28.0f + 8.0f * k, 0.0f,
                        ZP_ARGB((int)(61.0f + 54.0f * k), 96, 165, 250), 1);
        zp_stop_t g[2] = { { 0.0f, ZP_ARGB(255, 219, 234, 254) }, { 1.0f, ZP_ARGB(255, 165, 180, 252) } };
        zp_paint_linear_css(&p, b, 135.0f, g, 2);
        zp_fill_rrect(&t, b, rad, &p);
        const char *label = "Enter Zarqaa Workspace";
        int w = ztext_measure(ZTEXT_13_BOLD, label, 0);
        int asc = ztext_ascent(ZTEXT_13_BOLD), desc = ztext_descent(ZTEXT_13_BOLD);
        int mid = (int)(b.y + b.h * 0.5f + 0.5f);
        ztext_draw(&zt, ZTEXT_13_BOLD, br.x + (br.width - w) / 2, mid + (asc - desc) / 2, label,
                   ZP_ARGB(255, 6, 17, 37), 0);
    }
}

static void zsr_lock_frame(zsr_surface_t *s)
{
    if (!zsr_lock_prepare(s)) {
        /* No wallpaper memory: still show something instead of a stale desktop. */
        memset(s->pixels, 0x10, (size_t)s->pitch * s->height);
        dirty_rect_add(0, 0, s->width, s->height);
        zsr_present(s);
        return;
    }
    uint32_t ms = pit_get_ms();
    int want = g_lock_hover ? 256 : 0;
    if (g_lock_hv != want) {
        int step = (int)(ms - g_lock_anim_ms) * 256 / 250;
        g_lock_anim_ms = ms;
        if (step < 1) step = 1;
        g_lock_hv = g_lock_hv < want ? (g_lock_hv + step > want ? want : g_lock_hv + step)
                                     : (g_lock_hv - step < want ? want : g_lock_hv - step);
        zsr_lock_damage(zsr_lock_button_region());
    }
    uint64_t minute = zb_now() / 60;
    if (minute != g_lock_minute) {
        g_lock_minute = minute;
        zsr_lock_damage(zsr_rect_make(g_lock_cx, g_lock_cy + 120, ZSR_LOCK_CARD_W, 140));
    }
    zsr_rect_t R;
    if (g_lock_need_full) {
        for (int y = 0; y < s->height; ++y)
            zsr_copy_bytes(s->pixels + (size_t)y * (s->pitch / 4), g_lock_bg + (size_t)y * s->width, (size_t)s->width * 4);
        R = zsr_rect_make(g_lock_cx - ZSR_LOCK_MARGIN, g_lock_cy - ZSR_LOCK_MARGIN,
                          g_lock_card.w, g_lock_card.h);
    } else {
        R = g_lock_dirty;
    }
    int x0 = R.x < 0 ? 0 : R.x, y0 = R.y < 0 ? 0 : R.y;
    int x1 = R.x + R.width > s->width ? s->width : R.x + R.width;
    int y1 = R.y + R.height > s->height ? s->height : R.y + R.height;
    R = zsr_rect_make(x0, y0, x1 - x0, y1 - y0);
    if (R.width > 0 && R.height > 0) zsr_lock_paint(s, R);
    if (!virtio_gpu_cursor_active()) zsr_draw_mouse_cursor(s);
    if (g_lock_need_full) dirty_rect_add(0, 0, s->width, s->height);
    else dirty_rect_add(R.x, R.y, R.width, R.height);
    g_lock_need_full = false;
    g_lock_have_dirty = false;
    bool batch = virtio_gpu_is_active();
    if (batch) virtio_gpu_batch_begin();
    zsr_present(s);
    if (batch) virtio_gpu_batch_end();
    g_zsr_frame_drew = true;
}

static void zsr_compositor_frame(zsr_compositor_t *compositor)

{

    g_zsr_frame_drew = false;
    /* Tick-only pass: run app timers at their fixed cadence without drawing
     * (or touching scene state), because a frame was presented too recently. */
    if (!g_zsr_draw_allowed) {
        if (g_zsr_tick_apps && !zr_game_active())
            ZSR_TIMED(tick, zsr_tick_active_app(compositor));
        return;
    }

    /* Never write the shared guest backing while the previous frame's
     * TRANSFER_TO_HOST_2D is still reading it. The tail (flush/scanout) is
     * allowed to overlap this frame's CPU rasterization. */
    memset(&g_zsr_last, 0, sizeof(g_zsr_last));
    {
        uint64_t t0 = zsr_tsc();
        virtio_gpu_pipeline_wait_data();
        g_zsr_last.gpu_wait = zsr_tsc() - t0;
    }

    zsr_damage_t *damage = &compositor->damage;

    zsr_surface_t *surface = compositor->backbuffer;

    // Dynamic backbuffer

    surface->pixels = fb_get_backbuffer();
    if (g_lock_active) {
        zsr_lock_frame(surface);
        return;
    }

    /* Fullscreen game: do not touch the desktop scene at all. The old path
     * rebuilt and rasterized every window + dock + wallpaper and then drew the
     * game on top, so N open windows made the game N times heavier. */
    if (zr_game_active()) {
        zr_game_frame(surface->pixels, surface->width, surface->height, surface->pitch);
        if (!virtio_gpu_cursor_active())
            zsr_draw_mouse_cursor(surface);
        dirty_rect_add(0, 0, surface->width, surface->height);

        bool batch = virtio_gpu_is_active();
        if (batch) virtio_gpu_batch_begin();
        zsr_present(surface);
        if (batch) virtio_gpu_batch_end();

        zsr_damage_reset(damage);
        g_zsr_stats.frames++;
        g_zsr_stats.full_game++;
        g_zsr_stats.full_frames++;
        g_zsr_stats.pixels += (uint64_t)surface->width * surface->height;
        g_zsr_frame_drew = true;
        return;
    }

    g_bd_cur_top_id = -1;
    for (int zi = wm_get_window_count() - 1; zi >= 0; --zi) {
        struct window *tw = wm_get_window_at_z(zi);
        if (tw && tw->visible && !tw->minimized) { g_bd_cur_top_id = tw->id; break; }
    }
    g_bd_use = false;
    if (g_zsr_tick_apps)
        ZSR_TIMED(tick, zsr_tick_active_app(compositor));

    /* Bake the desktop icons into the wallpaper layer (once per wallpaper). */
    zsr_bake_desktop_icons();



    /* A window appearing, disappearing, minimizing, restoring or changing
     * stack order invalidates the complete scene.  Count/focus alone missed a
     * lower window being minimized while the focused top window stayed the
     * same, leaving stale pixels from the removed window (window ghosting). */
    {
        static int last_count = -1;
        static int last_focus = -1;
        static int last_ids[MAX_WINDOWS];
        static int last_widths[MAX_WINDOWS];
        static int last_heights[MAX_WINDOWS];
        static int last_xs[MAX_WINDOWS];
        static int last_ys[MAX_WINDOWS];
        static uint8_t last_flags[MAX_WINDOWS];
        int wc = wm_get_window_count();
        struct window *fw = wm_get_focused();
        int fid = fw ? fw->id : -1;
        bool scene_changed = (wc > MAX_WINDOWS);
        int limit = wc < MAX_WINDOWS ? wc : MAX_WINDOWS;

        for (int i = 0; i < limit; ++i) {
            struct window *w = wm_get_window_at_z(i);
            int id = w ? w->id : 0;
            int ww = w ? w->width : 0;
            int wh = w ? w->height : 0;
            int wx = w ? w->x : 0;
            int wy = w ? w->y : 0;
            uint8_t flags = 0;
            if (w) {
                if (w->visible) flags |= 0x01;
                if (w->minimized) flags |= 0x02;
                if (w->frameless) flags |= 0x04;
                if (w->maximized) flags |= 0x08;
                if (w->snap_state != ZSR_SNAP_NONE) flags |= 0x10;
            }
            /* Precise damage instead of a full repaint. Each slot that changed
             * repaints where it used to be and where it is now. This covers open,
             * close, minimize, restore, snap, move and z-order shifts, because a
             * pixel changes owner only when a window covering it changed slot. */
            bool moved = last_xs[i] != wx || last_ys[i] != wy;
            bool changed = last_count < 0 || last_ids[i] != id ||
                           last_widths[i] != ww || last_heights[i] != wh ||
                           last_flags[i] != flags || moved;
            /* Damage that belongs to the top window alone leaves the retained
             * backdrop valid. */
            bool top_same = (id != 0 && id == g_bd_cur_top_id && last_ids[i] == id);
            g_bd_attr = top_same;
            if (changed && last_ids[i] != 0)
                zsr_damage_frame(damage, zsr_last_footprint(last_xs[i], last_ys[i],
                                                            last_widths[i], last_heights[i]));
            if (changed && w && w->visible)
                zsr_damage_frame(damage, zsr_wm_frame_geometry(w));
            g_bd_attr = false;
            /* Focus change repaints the old focused chrome and the new one only. */
            if (fid != last_focus) {
                g_bd_attr = (last_ids[i] != 0 && last_ids[i] == g_bd_cur_top_id);
                if (last_ids[i] != 0 && last_ids[i] == last_focus)
                    zsr_damage_frame(damage, zsr_last_footprint(last_xs[i], last_ys[i],
                                                                last_widths[i], last_heights[i]));
                g_bd_attr = (id != 0 && id == g_bd_cur_top_id);
                if (w && w->visible && id == fid)
                    zsr_damage_frame(damage, zsr_wm_frame_geometry(w));
                g_bd_attr = false;
            }
            last_ids[i] = id;
            last_widths[i] = ww;
            last_heights[i] = wh;
            last_xs[i] = wx;
            last_ys[i] = wy;
            last_flags[i] = flags;
        }
        for (int i = limit; i < MAX_WINDOWS; ++i) {
            if (last_ids[i] != 0)
                zsr_damage_frame(damage, zsr_last_footprint(last_xs[i], last_ys[i],
                                                            last_widths[i], last_heights[i]));
            last_ids[i] = 0;
            last_widths[i] = 0;
            last_heights[i] = 0;
            last_xs[i] = 0;
            last_ys[i] = 0;
            last_flags[i] = 0;
        }

        if (last_count >= 0 && wc > last_count)
            g_intro_until = pit_get_ms() + ZSR_INTRO_MS + 60;
        if (scene_changed || last_count < 0) {
            /* Only untracked overflow (more windows than slots) or the very first
             * frame still needs a complete repaint. */
            g_zsr_stats.full_scene++;
            damage->full_redraw = true;
        }
        last_count = wc;
        last_focus = fid;
    }

    /* Keep repainting while a window intro slide is running. */
    /* Window-open intro: the slide is disabled (ZSR_INTRO_DY 0), so only the
     * focused, newly opened window needs repainting until it settles. */
    if (pit_get_ms() < g_intro_until) {
        struct window *iw = wm_get_focused();
        if (iw && iw->visible && !iw->minimized) {
            g_zsr_stats.full_intro++;
            g_bd_attr = (iw->id == g_bd_cur_top_id);
            zsr_damage_frame(damage, zsr_wm_frame_geometry(iw));
            g_bd_attr = false;
        }
    }

    if (damage->count == 0 && !damage->full_redraw && !zr_demo_active() && !zr_game_active())
        return;
    g_zsr_frame_drew = true;

    {
        bool top_changed = g_bd_cur_top_id != g_bd_top_id;
        if (damage->full_redraw || top_changed) zsr_bd_invalidate_all();
        g_bd_top_id = g_bd_cur_top_id;
        if (damage->full_redraw || top_changed || g_bd_inval_px > 40000)
            g_bd_calm = 0;
        else if (g_bd_attr_px > 0)
            g_bd_calm++;
        g_bd_inval_px = 0;
        g_bd_attr_px = 0;
    }

    /* Fullscreen game: every frame repaints the whole scene. */
    if (zr_game_active()) { g_zsr_stats.full_game++; damage->full_redraw = true; }



    uint64_t dmg_area = 0;
    if (damage->full_redraw) {
        dmg_area = (uint64_t)surface->width * surface->height;
    } else {
        for (uint32_t i = 0; i < damage->count; ++i)
            dmg_area += (uint64_t)damage->rects[i].width * damage->rects[i].height;
    }
    bool large_damage = damage->full_redraw || dmg_area >= 250000;
    if (large_damage) {
        if (g_large_damage_streak < 1000) g_large_damage_streak++;
    } else {
        g_large_damage_streak = 0;
    }
    g_window_cache_frame = !g_window_cache_force_off && g_large_damage_streak >= 2;
    if (g_window_cache_frame) g_zsr_stats.cache_frames++;
    g_zsr_last.window_cache = g_window_cache_frame;

    g_zsr_stats.frames++;
    if (damage->count > g_zsr_stats.dmg_rects_max) g_zsr_stats.dmg_rects_max = damage->count;
    g_zsr_stats.dmg_added += damage->count;

    ZSR_TIMED(build, zsr_compositor_build_commands(compositor));
    uint64_t render_t0 = zsr_tsc();



    if (damage->full_redraw) {
        g_zsr_stats.full_frames++;

        zsr_compositor_render_region(

            compositor,

            zsr_rect_make(0, 0, surface->width, surface->height)

        );

        dirty_rect_add(0, 0, surface->width, surface->height);

    } else {

        for (uint32_t i = 0; i < damage->count; ++i) {

            zsr_compositor_render_region(

                compositor,

                damage->rects[i]

            );

            dirty_rect_add(damage->rects[i].x, damage->rects[i].y, damage->rects[i].width, damage->rects[i].height);

        }

    }



    {
        uint64_t d = zsr_tsc() - render_t0;
        g_zsr_last.render = d;
        {
            static uint32_t last_tiles2;
            uint32_t us = zsr_cyc_to_us(d);
            bool tiled = g_zsr_stats.bd_tiles != last_tiles2;
            last_tiles2 = g_zsr_stats.bd_tiles;
            if (!g_bd_use) { g_zsr_stats.n_nonbd++; if (us > g_zsr_stats.max_nonbd_us) g_zsr_stats.max_nonbd_us = us; }
            else if (tiled) { g_zsr_stats.n_bdtile++; if (us > g_zsr_stats.max_bdtile_us) g_zsr_stats.max_bdtile_us = us; }
            else { g_zsr_stats.n_bdsteady++; if (us > g_zsr_stats.max_bdsteady_us) g_zsr_stats.max_bdsteady_us = us; }
        }
        g_zsr_last.full = damage->full_redraw;
        g_zsr_last.damage_rects = damage->full_redraw ? 1 : damage->count;
        g_zsr_render.sum += d;
        if (d > g_zsr_render.max) g_zsr_render.max = d;
        if (g_render_n < ZSR_RENDER_SAMPLES)
            g_render_us[g_render_n++] = zsr_cyc_to_us(d);
    }

    /* Selection outline + rubber band, above the window content. */
    zsr_draw_selection_overlay(compositor);

    /* Fullscreen software-3D game, above the desktop but below the cursor. */
    if (zr_game_active()) {
        /* Entering the game cancels desktop gestures. */
        g_wm_drag = NULL;
        g_wm_drag_id = 0;
        g_wm_drag_moved = false;
        g_wm_drag_restore = false;
        wm_band_end();
        zr_game_frame(surface->pixels, surface->width, surface->height, surface->pitch);
        dirty_rect_add(0, 0, surface->width, surface->height);
    }

    /* Single renderer: WM windows are built into the ZSR command list above.
     * wm_render() must NOT also run, or every window is painted twice at two
     * different geometries — that was the "old and new overlapping" ghost. */

    /* Cursor last, so it always sits above window content. On the GPU path it
     * is composited as an overlay after present (below). The game uses the
     * software present path even on virgl machines, so it needs the in-buffer
     * cursor. A hardware cursor is drawn by the host and must not be duplicated
     * in the guest buffer. */
    bool hw_cursor = virtio_gpu_cursor_active();
    if (hw_cursor && g_mouse_x >= 0 && g_mouse_y >= 0) {
        virtio_gpu_cursor_move(g_mouse_x, g_mouse_y);
    }

    if (!hw_cursor && (!virgl_compositor_is_available() || zr_game_active()))

        zsr_draw_mouse_cursor(surface);

    /* Ensure the mouse area is added to dirty rects only for software cursor */
    if (!hw_cursor && g_mouse_x != -1) {

        dirty_rect_add(g_old_mouse_rect.x, g_old_mouse_rect.y, g_old_mouse_rect.width, g_old_mouse_rect.height);

        dirty_rect_add(g_mouse_x, g_mouse_y, 16, 24);

    }



    /* Single-present + single-kick flow: defer the software flush, batch the
     * software transfers, the GPU composite and the final present into one
     * virtqueue kick + one wait. */
    bool defer = virgl_compositor_is_available() && !zr_game_active();
    /* Plain 2D present goes through the same frame batch. Without this every
     * dirty rect costs two synchronous control-queue round-trips (transfer +
     * flush); with it the whole frame is one kick and one wait. */
    bool batch2d = !defer && virtio_gpu_is_active();
    if (defer) {
        virtio_gpu_set_defer_present(true);
        virtio_gpu_batch_begin();
    } else if (batch2d) {
        virtio_gpu_batch_begin();
    }


    ZSR_TIMED(present, zsr_present(surface));

    if (defer) {
        /* Create any missing surfaces/objects BEFORE the frame batch: creation
         * submits internally and must not nest inside the composite command
         * buffer. */
        for (int i = 0; i < g_gpu_content_count; i++) {
            if (g_gpu_content_px[i] && g_gpu_content_w[i] > 0 && g_gpu_content_h[i] > 0)
                virgl_compositor_prepare_window(g_gpu_content_px[i],
                                                g_gpu_content_w[i], g_gpu_content_h[i]);
        }
        if (!hw_cursor && g_mouse_x >= 0 && g_mouse_y >= 0) virgl_compositor_prepare_cursor();

        virgl_compositor_composite_begin();
        zsr_gpu_composite_window(damage);
        /* Cursor last, as a GPU overlay, so window content never hides it. */
        if (!hw_cursor && g_mouse_x >= 0 && g_mouse_y >= 0)
            virgl_compositor_draw_cursor(g_mouse_x, g_mouse_y, false);
        virgl_compositor_composite_end(false);
        virtio_gpu_set_defer_present(false);
        virtio_gpu_present_now(0, 0, surface->width, surface->height);
        virtio_gpu_batch_end();
    } else if (batch2d) {
        virtio_gpu_batch_end();
    }

    zsr_damage_reset(damage);

}



/* ============================================================

   14) PUBLIC API IMPLEMENTATION

   ============================================================ */



static zsr_compositor_t g_zarqaa_compositor;



zsr_compositor_t *zsr_get_desktop_compositor(void)

{

    return &g_zarqaa_compositor;

}



void zsr_init(

    zsr_compositor_t *compositor,

    zsr_surface_t *backbuffer

)

{

    zsr_compositor_init(compositor, backbuffer);

}



void zsr_render(zsr_compositor_t *compositor)

{

    zsr_compositor_frame(compositor);

}

bool zsr_render_paced(zsr_compositor_t *compositor, bool tick_apps, bool draw)
{
    g_zsr_tick_apps = tick_apps;
    g_zsr_draw_allowed = draw;
    zsr_compositor_frame(compositor);
    g_zsr_tick_apps = true;
    g_zsr_draw_allowed = true;
    return g_zsr_frame_drew;
}

bool zsr_has_pending_frame(zsr_compositor_t *compositor)
{
    if (g_lock_active) return zsr_lock_pending();
    if (g_dock_anim_busy) {
        zsr_dock_geo_t dg = zsr_dock_layout(g_screen_w, g_screen_h);
        zsr_damage_add(&compositor->damage, zsr_dock_damage_rect(&dg, g_screen_h));
        return true;
    }
    const zsr_damage_t *damage = &compositor->damage;
    if (damage->count > 0 || damage->full_redraw || zr_demo_active() ||
        zr_game_active() || pit_get_ms() < g_intro_until)
        return true;
    /* An app may have repainted its buffer from on_tick without adding
     * damage yet; do not leave that frame waiting for the next timer slot. */
    int n = wm_get_window_count();
    for (int i = 0; i < n; ++i) {
        struct window *w = wm_get_window_at_z(i);
        if (w && w->visible && !w->minimized &&
            (w->needs_redraw || w->dirty_w != 0))
            return true;
    }
    return false;
}



/* Debug hook (F7): open the Launchpad so the GPU window compositing path can be
 * exercised without a mouse. */

void zsr_debug_open_launchpad(void)

{

    g_window_open = true;

    desktop_launch_app(APP_LAUNCHPAD);

}

/* Focus the next visible window (keyboard window switching / testing). */
void zsr_debug_cycle_focus(void)

{

    struct window *focused = wm_get_focused();

    for (int i = wm_get_window_count() - 1; i >= 0; i--) {

        struct window *w = wm_get_window_at_z(i);

        if (!w || !w->visible || w->minimized) continue;

        if (w == focused) continue;

        kprintf("[ZSR] cycle focus -> '%s'\n", w->title);

        wm_focus_window(w);

        w->needs_redraw = true;

        /* Focus change is detected by the frame diff (old and new chrome). */

        return;

    }

}



static bool zsr_hit_test_controls(zsr_compositor_t *compositor, zsr_rect_t frame, int mx, int my)

{

    struct window *app = zsr_active_app();

    if (!app || app->frameless) return false;



    for (int i = 0; i < 3; ++i) {

        if (zsr_ctl_at(frame, mx, my) != i) continue;



        if (i == 0) {

            wm_destroy_window(app);

            wm_focus_top_visible();

        } else if (i == 1) {

            app->minimized = true;

            wm_focus_top_visible();

        } else {

            zsr_toggle_maximize(app, compositor);

        }

        if (compositor) zsr_request_full_redraw(compositor);

        return true;

    }

    return false;

}



static bool zsr_hit_test_tabs(zsr_rect_t frame, int mx, int my)

{

    if (!g_window_open) return false;



    struct window *active_win = wm_get_focused();

    if (active_win && active_win->visible && !active_win->minimized) return false;



    int tab_x = frame.x + 24;

    int tab_y = frame.y + 52;



    for (int i = 0; i < 4; ++i) {

        zsr_rect_t tab_rect = zsr_rect_make(tab_x, tab_y, 74, 28);

        if (zsr_point_in_rect(mx, my, tab_rect)) {

            if (g_active_tab_index != i) {

                g_active_tab_index = i;

                return true;

            }

            return true;

        }

        tab_x += 82;

    }

    return false;

}



void zsr_handle_mouse_down(

    zsr_compositor_t *compositor,

    int mouse_x,

    int mouse_y,

    bool right

)

{

    if (!compositor) return;

    if (g_lock_active) { zsr_lock_mouse(compositor, mouse_x, mouse_y, 1); return; }
    /* The game owns the whole screen: no desktop hit-testing while it runs. */
    if (zr_game_active()) return;



    if (g_mouse_x != mouse_x || g_mouse_y != mouse_y) {

        if (g_mouse_x != -1) {

            zsr_damage_add(&compositor->damage, g_old_mouse_rect);

        }

        g_mouse_x = mouse_x;

        g_mouse_y = mouse_y;

        zsr_rect_t new_mouse_rect = zsr_rect_make(mouse_x, mouse_y, 16, 24);

        g_old_mouse_rect = new_mouse_rect;

        zsr_damage_add(&compositor->damage, new_mouse_rect);

    }



    /* Desktop icons: hit-tested first so the top bar / dock never steal them. */
    if (!right) {
        int di = zsr_desk_icon_at(mouse_x, mouse_y);
        for (int zi = wm_get_window_count() - 1; di >= 0 && zi >= 0; --zi) {
            struct window *cw = wm_get_window_at_z(zi);
            if (!cw || !cw->visible || cw->minimized) continue;
            zsr_rect_t cf = zsr_frame_for_window(cw, compositor);
            if (mouse_x >= cf.x && mouse_x < cf.x + cf.width &&
                mouse_y >= cf.y && mouse_y < cf.y + cf.height)
                di = -1;
        }
        if (di >= 0) {
            if (g_desk_icons[di].app_id == ZSR_DESK_RUNNER) {
                extern void zr_game_toggle(void);
                zr_game_toggle();
            } else {
                kprintf("[WM] desktop icon: launching %s\n", g_desk_icons[di].label);
                desktop_launch_app(g_desk_icons[di].app_id);
                /* WM windows are composited on demand, so a newly opened one
                 * is invisible until a composite happens. Do it now. */
                extern void zsr_gpu_composite_all_windows(void);
                zsr_gpu_composite_all_windows();
            }
            zsr_request_full_redraw(compositor);
            return;
        }
    }

    // Check if topbar Zarqaa menu was clicked
    zsr_rect_t tb_pill = zsr_topbar_pill(compositor->backbuffer ? compositor->backbuffer->width : g_screen_w);
    if (mouse_y >= tb_pill.y && mouse_y < tb_pill.y + tb_pill.height &&
        mouse_x >= tb_pill.x && mouse_x <= tb_pill.x + 150) {
        g_window_open = true;
        desktop_launch_app(APP_LAUNCHPAD);
        zsr_request_full_redraw(compositor);
        return;
    }

    // Check if dock icon was pressed/dragged

    if (compositor->backbuffer && !zsr_overlay_hidden()) {

        zsr_dock_geo_t dg = zsr_dock_layout(compositor->backbuffer->width, compositor->backbuffer->height);
        int di = zsr_dock_item_at(&dg, mouse_x, mouse_y);
        if (di >= 0) {
            g_drag_dock_index = di;
            g_drag_start_x = mouse_x;
            g_is_dock_dragging = false;
            return; // Consumed event
        }
    }



    /* Focus + select the window under the cursor (topmost wins) so clicking a
     * background window brings it to the front. Ctrl+click toggles membership
     * in a multi-selection; clicking the empty desktop starts a rubber band.
     * This runs even when the legacy ZSR app frame is not open, because WM
     * windows are independent of it. */
    if (!right) {
        extern bool keyboard_ctrl_pressed(void);

        struct window *focused_w = wm_get_focused();
        struct window *hit_w = NULL;
        for (int i = wm_get_window_count() - 1; i >= 0; i--) {
            struct window *w = wm_get_window_at_z(i);
            if (!w || !w->visible || w->minimized) continue;
            zsr_rect_t f = zsr_frame_for_window(w, compositor);
            if (mouse_x >= f.x && mouse_x < f.x + f.width &&
                mouse_y >= f.y && mouse_y < f.y + f.height) {
                hit_w = w;
                break;
            }
        }

        if (hit_w) {
            zsr_rect_t hf = zsr_frame_for_window(hit_w, compositor);
            bool on_titlebar = !hit_w->frameless &&
                               mouse_y >= hf.y && mouse_y < hf.y + ZSR_TITLEBAR_HEIGHT;

            /* Traffic lights: close / minimize / zoom. Act on the first click
             * (they are pre-highlighted on hover), like a real desktop. */
            if (!hit_w->frameless) {
                int ci = zsr_ctl_at(hf, mouse_x, mouse_y);
                {
                    if (ci >= 0) {
                        g_wm_mouse_capture = NULL;
                        g_wm_mouse_capture_id = 0;
                        if (hit_w != focused_w) wm_focus_window(hit_w);
                        if (g_wm_drag == hit_w) {
                            g_wm_drag = NULL;
                            g_wm_drag_id = 0;
                            g_wm_drag_moved = false;
                            g_wm_drag_restore = false;
                        }
                        if (ci == 0) {
                            kprintf("[WM] close via traffic light '%s'\n", hit_w->title);
                            wm_destroy_window(hit_w);
                            wm_focus_top_visible();
                        } else if (ci == 1) {
                            kprintf("[WM] minimize via traffic light '%s'\n", hit_w->title);
                            hit_w->minimized = true;
                            hit_w->selected = false;
                            wm_focus_top_visible();
                        } else {
                            zsr_toggle_maximize(hit_w, compositor);
                        }
                        /* One clean frame after close/minimize/zoom: precise
                         * footprint damage can otherwise leave a shadow/border
                         * sliver at the vacated edge. */
                        zsr_request_full_redraw(compositor);
                        return;
                    }
                }
            }

            if (on_titlebar) {
                g_wm_mouse_capture = NULL;
                g_wm_mouse_capture_id = 0;
                if (hit_w != focused_w) {
                    wm_focus_window(hit_w);
                    hit_w->needs_redraw = true;
                    zsr_request_full_redraw(compositor);
                }

                /* Double-click on the titlebar toggles zoom. Track the window id
                 * so a fast click on another window's titlebar is not treated
                 * as a double-click. */
                uint32_t now_ms = pit_get_ms();
                if (hit_w->id == g_wm_titlebar_click_id &&
                    now_ms - g_wm_titlebar_click_ms <= 320) {
                    g_wm_titlebar_click_ms = 0;
                    g_wm_titlebar_click_id = -1;
                    g_wm_drag = NULL;
                    g_wm_drag_id = 0;
                    g_wm_drag_moved = false;
                    g_wm_drag_restore = false;
                    g_wm_mouse_capture = NULL;
                    g_wm_mouse_capture_id = 0;
                    zsr_toggle_maximize(hit_w, compositor);
                    return;
                }
                g_wm_titlebar_click_ms = now_ms;
                g_wm_titlebar_click_id = hit_w->id;

                zsr_rect_t gf = zsr_frame_for_window(hit_w, compositor);
                g_wm_drag = hit_w;
                g_wm_drag_id = hit_w->id;
                g_wm_drag_off_x = mouse_x - gf.x;
                g_wm_drag_off_y = mouse_y - gf.y;
                g_wm_drag_moved = false;
                g_wm_drag_restore = hit_w->maximized || hit_w->snap_state != ZSR_SNAP_NONE;
                /* An already-maximized window must also be draggable: the
                 * first movement restores it under the cursor. */
                g_wm_mouse_capture = NULL;
                g_wm_mouse_capture_id = 0;
                return;
            }

            wm_select_window(hit_w, keyboard_ctrl_pressed());
            if (hit_w != focused_w) {
                wm_focus_window(hit_w);
                hit_w->needs_redraw = true;
                /* Focus chrome is damaged by the frame diff. */
                return;   /* one click focuses; the next one drags */
            }
        } else if (mouse_y > ZSR_TOPBAR_H) {
            wm_band_begin(mouse_x, mouse_y, keyboard_ctrl_pressed());
            zsr_request_full_redraw(compositor);
        }
    }

    /* Route clicks to the topmost WM content surface before the legacy ZSR
     * panel. The old g_window_open gate caused apps to stop receiving clicks
     * whenever Launchpad/the legacy shell had been opened. */
    g_wm_mouse_capture = NULL;
    g_wm_mouse_capture_id = 0;
    bool wm_content_hit = false;
    for (int i = wm_get_window_count() - 1; i >= 0; --i) {
        struct window *w = wm_get_window_at_z(i);
        if (!w || !w->visible || w->minimized) continue;
        zsr_rect_t f = zsr_frame_for_window(w, compositor);
        int ox, oy;
        zsr_content_origin(w, f, &ox, &oy);
        int cx = mouse_x - ox;
        int cy = mouse_y - oy;
        if (cx < 0 || cx >= w->width || cy < 0 || cy >= w->height) continue;
        wm_content_hit = true;
        if (w->on_mouse) {
            g_wm_mouse_capture = w;
            g_wm_mouse_capture_id = w->id;
            g_wm_capture_dragged = false;
            g_wm_capture_last_x = mouse_x;
            g_wm_capture_last_y = mouse_y;
            w->on_mouse(w, cx, cy, !right, right);
            w->needs_redraw = true;
        }
        break;
    }

    /* Do not pass the same click to both a WM app and the legacy shell. */
    if (wm_content_hit || !g_window_open) return;



    zsr_rect_t frame = compositor->main_window.bounds;



    /* Hit test window controls */

    if (zsr_hit_test_controls(compositor, frame, mouse_x, mouse_y)) {

        return;

    }



    /* Hit test tabs */

    if (zsr_hit_test_tabs(frame, mouse_x, mouse_y)) {

        zsr_damage_add(&compositor->damage, frame);

        return;

    }



    /* Click on App card inside Apps tab */

    struct window *focused_win = wm_get_focused();

    if ((!focused_win || !focused_win->visible || focused_win->minimized) && g_active_tab_index == 1) {

        int ox = frame.x + 24;

        int oy = frame.y + 100;

        int cols = ZSR_APP_CARD_COLS;

        int card_w = (frame.width - 48 - (cols - 1) * 16) / cols;

        int card_h = 56;



        static const int app_ids[ZSR_NUM_APP_CARDS] = {

            APP_TERMINAL,     APP_CALCULATOR,   APP_TEXT_EDITOR,  APP_FILE_MANAGER,

            APP_PAINT,        APP_HTML_VIEWER,  APP_IMAGE_VIEWER, APP_TASK_MANAGER,

            APP_SNAKE,        APP_PYTHON_IDE,   APP_SETTINGS,     APP_DEVICE_MANAGER,

            APP_BENCHMARK,    APP_BOOT_LOGGER,  APP_CLOCK,        APP_CALENDAR,

            APP_SYSINFO,      APP_GAME2048,     APP_MINESWEEPER

        };



        for (int i = 0; i < ZSR_NUM_APP_CARDS; i++) {

            int col = i % cols;

            int row = i / cols;

            int cx = ox + col * (card_w + 16);

            int cy = oy + 36 + row * (card_h + 14);



            if (mouse_x >= cx && mouse_x <= cx + card_w &&

                mouse_y >= cy && mouse_y <= cy + card_h) {

                desktop_launch_app(app_ids[i]);

                zsr_request_full_redraw(compositor);

                return;

            }

        }

    }



    /* Click on File item inside Files tab */

    if ((!focused_win || !focused_win->visible || focused_win->minimized) && g_active_tab_index == 2) {

        int ox = frame.x + 24;

        int oy = frame.y + 100;

        for (int i = 0; i < 8; i++) {

            int row_y = oy + 32 + i * 26;

            if (mouse_x >= ox && mouse_x <= ox + frame.width - 48 &&

                mouse_y >= row_y && mouse_y <= row_y + 22) {

                if (i == 2) desktop_launch_app(APP_CALCULATOR);      // calc.elf

                else if (i == 4) desktop_launch_app(APP_SNAKE);      // snake.elf

                else if (i == 5) desktop_launch_app(APP_TERMINAL);   // sh.elf

                else if (i == 6) desktop_launch_app(APP_TEXT_EDITOR);// test.txt

                else desktop_launch_app(APP_FILE_MANAGER);           // directories/others

                zsr_request_full_redraw(compositor);

                return;

            }

        }

    }



    /* Click on Settings items inside Settings tab (Tab 3) */

    if ((!focused_win || !focused_win->visible || focused_win->minimized) && g_active_tab_index == 3) {

        int ox = frame.x + 24;

        int oy = frame.y + 100;

        if (mouse_x >= ox && mouse_x <= ox + frame.width - 48 &&

            mouse_y >= oy + 92 && mouse_y <= oy + 140) {

            fb_set_vsync(!fb_get_vsync());

            zsr_request_full_redraw(compositor);

            return;

        }

    }



    /* Focus the window under the cursor (topmost wins) — the selection was
     * already applied above. */
    if (!right) {
        struct window *focused = wm_get_focused();
        for (int i = wm_get_window_count() - 1; i >= 0; i--) {
            struct window *w = wm_get_window_at_z(i);
            if (!w || !w->visible || w->minimized) continue;
            zsr_rect_t f = zsr_frame_for_window(w, compositor);
            if (mouse_x >= f.x && mouse_x < f.x + f.width &&
                mouse_y >= f.y && mouse_y < f.y + f.height) {
                if (w != focused) {
                    wm_focus_window(w);
                    w->needs_redraw = true;
                    zsr_request_full_redraw(compositor);
                    return;
                }
                break;
            }
        }
    }

    /* Drag / Resize */

    zsr_window_mouse_down(&compositor->main_window, mouse_x, mouse_y);



    /* Forward input to active app */

    struct window *active_win = wm_get_focused();

    if (active_win && active_win->visible && !active_win->minimized && !compositor->main_window.dragging) {

        int cox, coy;

            zsr_content_origin(active_win, frame, &cox, &coy);

            int app_mx = mouse_x - cox;

            int app_my = mouse_y - coy;

            if (app_mx >= 0 && app_mx < active_win->width && app_my >= 0 && app_my < active_win->height) {

            if (active_win->on_mouse) {

                active_win->on_mouse(active_win, app_mx, app_my, !right, right); // left / right state

                active_win->needs_redraw = true;

            }

        }

    }



    if (compositor->root) {

        for (zsr_node_t *child = compositor->root->first_child; child; child = child->next_sibling) {

            if (child->type == ZSR_NODE_WINDOW) {

                child->bounds = compositor->main_window.bounds;

                break;

            }

        }

    }

}



/* Restore a maximized/snapped WM window before the first drag movement.
 * Allocate the restored content buffer before mutating window state so an
 * allocation failure leaves the existing window usable and stationary. */
static bool zsr_restore_wm_window_for_drag(struct window *app)
{
    if (!app || app->frameless) return false;
    if (!app->maximized && app->snap_state == ZSR_SNAP_NONE) return true;

    int rw = app->saved_w > 100 ? app->saved_w : 400;
    int rh = app->saved_h > 80 ? app->saved_h : 300;
    if (rw < ZSR_MIN_WINDOW_WIDTH) rw = ZSR_MIN_WINDOW_WIDTH;
    if (rh < ZSR_MIN_WINDOW_HEIGHT) rh = ZSR_MIN_WINDOW_HEIGHT;

    uint32_t *buffer = zsr_alloc_window_buffer(rw, rh);
    if (!buffer) return false;

    if (app->content_buffer) kfree(app->content_buffer);
    app->content_buffer = buffer;
    app->width = rw;
    app->height = rh;
    app->x = app->saved_x;
    app->y = app->saved_y;
    app->maximized = false;
    app->snap_state = ZSR_SNAP_NONE;
    zsr_clamp_window_to_desktop(app);
    surface_init(&app->surface, 0, 0, app->width, app->height);
    app->needs_redraw = true;
    if (app->on_resize) app->on_resize(app, rw, rh);
    return true;
}

static bool zsr_wm_drag_target_valid(void)
{
    if (!g_wm_drag) return false;
    if (g_wm_drag->id == 0 || g_wm_drag->id != g_wm_drag_id) {
        g_wm_drag = NULL;
        g_wm_drag_id = 0;
        g_wm_drag_moved = false;
        g_wm_drag_restore = false;
        return false;
    }
    if (!g_wm_drag->visible || g_wm_drag->minimized) {
        g_wm_drag = NULL;
        g_wm_drag_id = 0;
        g_wm_drag_moved = false;
        g_wm_drag_restore = false;
        return false;
    }
    return true;
}

void zsr_handle_mouse_move(

    zsr_compositor_t *compositor,

    int mouse_x,

    int mouse_y,

    bool left_down,

    bool right_down

)

{

    if (!compositor) return;

    if (g_lock_active) { zsr_lock_mouse(compositor, mouse_x, mouse_y, 0); return; }
    /* The game owns the screen: only track the pointer, never forward it to
     * desktop windows or run a titlebar drag underneath the game. */
    if (zr_game_active()) {
        if (g_wm_drag) {
            g_wm_drag = NULL; g_wm_drag_id = 0;
            g_wm_drag_moved = false; g_wm_drag_restore = false;
        }
        /* A fullscreen takeover invalidates desktop pointer capture too. */
        g_wm_mouse_capture = NULL;
        g_wm_mouse_capture_id = 0;
        g_mouse_x = mouse_x;
        g_mouse_y = mouse_y;
        g_old_mouse_rect = zsr_rect_make(mouse_x, mouse_y, 16, 24);
        return;
    }

    /* Drop stale drag/capture targets, including a destroyed window whose
     * object slot has already been reused for a different application. */
    (void)zsr_wm_drag_target_valid();
    if (g_wm_mouse_capture &&
        (g_wm_mouse_capture->id == 0 ||
         g_wm_mouse_capture->id != g_wm_mouse_capture_id ||
         !g_wm_mouse_capture->visible || g_wm_mouse_capture->minimized)) {
        g_wm_mouse_capture = NULL;
        g_wm_mouse_capture_id = 0;
    }

    /* Live titlebar drag: move the WM window under the pointer and damage the
     * old frame so the desktop behind it is restored. */
    if (g_wm_drag) {
        zsr_rect_t oldf = zsr_frame_for_window(g_wm_drag, compositor);
        if (g_wm_drag_restore) {
            if (!zsr_restore_wm_window_for_drag(g_wm_drag)) {
                /* Keep the maximized window intact if its restored buffer
                 * cannot be allocated. */
                g_wm_drag = NULL;
                g_wm_drag_id = 0;
                g_wm_drag_moved = false;
                g_wm_drag_restore = false;
                zsr_damage_frame(&compositor->damage, oldf);
                return;
            }
            zsr_rect_t restored = zsr_wm_frame_geometry(g_wm_drag);
            g_wm_drag_off_x = restored.width / 2;
            g_wm_drag_off_y = ZSR_TITLEBAR_HEIGHT / 2;
            g_wm_drag_restore = false;
            if (g_window_open && g_sync_id == g_wm_drag->id)
                compositor->main_window.bounds = restored;
            zsr_damage_frame(&compositor->damage, oldf);
            oldf = restored;
        }
        int fx = mouse_x - g_wm_drag_off_x;
        int fy = mouse_y - g_wm_drag_off_y;
        int dock_top = g_screen_h - GUI_DOCK_RESERVED_BOTTOM;

        const int min_frame_y = ZSR_TOPBAR_H + GUI_ZSR_WINDOW_TOP_GAP;
        const int max_frame_bottom = dock_top - GUI_WINDOW_DOCK_GAP;
        if (fy < min_frame_y) fy = min_frame_y;
        if (fx < GUI_WINDOW_EDGE_MARGIN) fx = GUI_WINDOW_EDGE_MARGIN;
        if (fx + oldf.width > g_screen_w - GUI_WINDOW_EDGE_MARGIN)
            fx = g_screen_w - GUI_WINDOW_EDGE_MARGIN - oldf.width;
        if (fy + oldf.height > max_frame_bottom)
            fy = max_frame_bottom - oldf.height;
        if (fy < min_frame_y) fy = min_frame_y;

        if (fx != oldf.x || fy != oldf.y) {
            g_wm_drag_moved = true;
            g_wm_drag->x = fx + ZSR_WIN_PAD;
            g_wm_drag->y = fy + ZSR_TITLEBAR_HEIGHT;
            zsr_clamp_window_to_desktop(g_wm_drag);
            g_bd_attr = (g_wm_drag->id == g_bd_cur_top_id);
            zsr_damage_frame(&compositor->damage, oldf);
            zsr_rect_t nf = zsr_wm_frame_geometry(g_wm_drag);
            if (g_window_open && g_sync_id == g_wm_drag->id)
                compositor->main_window.bounds = nf;
            zsr_damage_frame(&compositor->damage, nf);
            g_bd_attr = false;
        }
    }

    /* Rubber-band selection follows the pointer; repaint both the old and the
     * new band rect so no outline is left behind. */
    {
        int ox = 0, oy = 0, ow = 0, oh = 0;
        bool had = wm_selection_band(&ox, &oy, &ow, &oh);
        wm_band_update(mouse_x, mouse_y);
        if (had)
            zsr_damage_add(&compositor->damage,
                           zsr_rect_make(ox - 2, oy - 2, ow + 4, oh + 4));
        int nx = 0, ny = 0, nw = 0, nh = 0;
        if (wm_selection_band(&nx, &ny, &nw, &nh))
            zsr_damage_add(&compositor->damage,
                           zsr_rect_make(nx - 2, ny - 2, nw + 4, nh + 4));
    }

    if (g_mouse_x != -1) {

        zsr_damage_add(&compositor->damage, g_old_mouse_rect);

    }

    

    g_mouse_x = mouse_x;

    g_mouse_y = mouse_y;

    /* Repaint the hovered icon cell only when the hovered icon changes. */
    {
        static int last_icon_hover = -1;
        int hov = zsr_desk_icon_at(mouse_x, mouse_y);
        if (hov != last_icon_hover) {
            if (last_icon_hover >= 0) zsr_damage_add(&compositor->damage, zsr_desk_icon_damage(last_icon_hover));
            if (hov >= 0) zsr_damage_add(&compositor->damage, zsr_desk_icon_damage(hov));
            last_icon_hover = hov;
        }
    }

    zsr_rect_t new_mouse_rect = zsr_rect_make(mouse_x, mouse_y, 16, 24);

    g_old_mouse_rect = new_mouse_rect;

    zsr_damage_add(&compositor->damage, new_mouse_rect);



    {

        static int ctl_hover_id = 0, ctl_hover_idx = -1;
        int hid = 0, hidx = -1;
        zsr_rect_t hf = zsr_rect_make(0, 0, 0, 0);

        for (int zi = wm_get_window_count() - 1; zi >= 0; --zi) {
            struct window *hw = wm_get_window_at_z(zi);
            if (!hw || !hw->visible || hw->minimized) continue;
            zsr_rect_t f = zsr_frame_for_window(hw, compositor);
            if (mouse_x < f.x || mouse_x >= f.x + f.width ||
                mouse_y < f.y || mouse_y >= f.y + f.height) continue;
            if (!hw->frameless) {
                hid = hw->id;
                hf = f;
                hidx = zsr_ctl_at(f, mouse_x, mouse_y);
            }
            break;
        }

        if (hid != ctl_hover_id || hidx != ctl_hover_idx) {
            for (int zi = 0; zi < wm_get_window_count(); ++zi) {
                struct window *hw = wm_get_window_at_z(zi);
                if (!hw || hw->frameless || (hw->id != ctl_hover_id && hw->id != hid)) continue;
                zsr_damage_add(&compositor->damage,
                               zsr_ctl_cluster_rect(zsr_frame_for_window(hw, compositor)));
            }
            (void)hf;
            ctl_hover_id = hid;
            ctl_hover_idx = hidx;
        }

    }



    // Handle Dock Icon Drag & Reordering

    if (g_drag_dock_index != -1 && compositor->backbuffer) {

        int dx = mouse_x - g_drag_start_x;

        if (!g_is_dock_dragging && (dx * dx > 25)) {

            g_is_dock_dragging = true;

        }

        if (g_is_dock_dragging) {

            zsr_dock_geo_t dg = zsr_dock_layout(compositor->backbuffer->width, compositor->backbuffer->height);
            int target = zsr_dock_item_at(&dg, mouse_x, dg.pill.y + 1);

            if (target >= 0 && target != g_drag_dock_index) {
                // Swap dock icons!
                struct zsr_hud_button temp = g_zsr_dock_buttons[target];
                g_zsr_dock_buttons[target] = g_zsr_dock_buttons[g_drag_dock_index];
                g_zsr_dock_buttons[g_drag_dock_index] = temp;
                g_drag_dock_index = target;
                g_drag_start_x = mouse_x;
                zsr_damage_add(&compositor->damage, zsr_dock_damage_rect(&dg, compositor->backbuffer->height));
            }

        }

    }



    // Damage dock area ONLY if the hovered item changes (to prevent lag)

    static int g_hovered_dock_index = -1;

    if (compositor->backbuffer) {

        zsr_dock_geo_t dg = zsr_dock_layout(compositor->backbuffer->width, compositor->backbuffer->height);
        int new_hover = zsr_dock_item_at(&dg, mouse_x, mouse_y);

        if (new_hover != g_hovered_dock_index || g_is_dock_dragging) {

            g_hovered_dock_index = new_hover;

            // Hover changed or dragging, damage the dock area to trigger redraw
            zsr_damage_add(&compositor->damage, zsr_dock_damage_rect(&dg, compositor->backbuffer->height));

        }

    }



    /* WM apps receive a captured pointer stream until release, even when the
     * cursor leaves their content bounds. This is required for paint strokes,
     * sliders and other click-drag interactions. Without capture, retain hover
     * delivery only while the pointer is over the focused window. */
    bool wm_pointer_captured = false;
    if (!g_wm_drag && g_wm_mouse_capture &&
        g_wm_mouse_capture->id == g_wm_mouse_capture_id &&
        g_wm_mouse_capture->visible && !g_wm_mouse_capture->minimized) {
        struct window *w = g_wm_mouse_capture;
        wm_pointer_captured = true;
        if (w->on_mouse && (left_down || right_down)) {
            if (mouse_x != g_wm_capture_last_x || mouse_y != g_wm_capture_last_y)
                g_wm_capture_dragged = true;
            g_wm_capture_last_x = mouse_x;
            g_wm_capture_last_y = mouse_y;
            zsr_rect_t f = zsr_frame_for_window(w, compositor);
            int ox, oy;
            zsr_content_origin(w, f, &ox, &oy);
            w->on_mouse(w, mouse_x - ox, mouse_y - oy, left_down, right_down);
            w->needs_redraw = true;
        }
    } else if (!g_window_open && !g_wm_drag) {
        /* Hover events (without capture) are only sent to a WM app when the
         * legacy shell is not the active input surface. */
        g_wm_mouse_capture = NULL;
        g_wm_mouse_capture_id = 0;
        struct window *w = wm_get_focused();
        if (w && w->on_mouse) {
            zsr_rect_t f = zsr_frame_for_window(w, compositor);
            int ox, oy;
            zsr_content_origin(w, f, &ox, &oy);
            int cx = mouse_x - ox;
            int cy = mouse_y - oy;
            if (cx >= 0 && cx < w->width && cy >= 0 && cy < w->height)
                w->on_mouse(w, cx, cy, false, false);
        }
    }

    /* A captured WM app or a WM titlebar drag owns this pointer stream. Do not
     * also move/notify the legacy shell window underneath it. */
    if (g_window_open && !wm_pointer_captured && !g_wm_drag) {

        zsr_window_mouse_move(

            &compositor->main_window,

            mouse_x,

            mouse_y,

            &compositor->damage

        );



        /* Forward mouse move to active app */

        struct window *active_win = wm_get_focused();

        zsr_rect_t frame = compositor->main_window.bounds;

        if (active_win && active_win->visible && !active_win->minimized && !compositor->main_window.dragging) {

            int cox, coy;

            zsr_content_origin(active_win, frame, &cox, &coy);

            int app_mx = mouse_x - cox;

            int app_my = mouse_y - coy;

            if (app_mx >= 0 && app_mx < active_win->width && app_my >= 0 && app_my < active_win->height) {

                if (active_win->on_mouse) {

                    active_win->on_mouse(active_win, app_mx, app_my, false, false); // Not clicking, just moving

                }

            }

        }

    }



    if (compositor->root) {

        for (zsr_node_t *child = compositor->root->first_child; child; child = child->next_sibling) {

            if (child->type == ZSR_NODE_WINDOW) {

                child->bounds = compositor->main_window.bounds;

                break;

            }

        }

    }

}



void zsr_handle_mouse_up(zsr_compositor_t *compositor)

{

    if (!compositor) return;

    if (g_lock_active) { zsr_lock_mouse(compositor, g_lock_mx, g_lock_my, 2); return; }
    /* Finish a window drag: edge release snaps left/right, top release zooms. */
    bool wm_drag_finished = zsr_wm_drag_target_valid();
    if (g_wm_drag) {
        struct window *w = g_wm_drag;
        int mx = g_mouse_x, my = g_mouse_y;
        g_wm_drag = NULL;
        g_wm_drag_id = 0;
        g_wm_drag_restore = false;

        if (g_wm_drag_moved) {
            if (my <= ZSR_TOPBAR_H + 2) {
                zsr_snap_window(w, compositor, ZSR_SNAP_MAXIMIZE);
            } else if (mx <= 6) {
                zsr_snap_window(w, compositor, ZSR_SNAP_LEFT);
            } else if (mx >= g_screen_w - 7) {
                zsr_snap_window(w, compositor, ZSR_SNAP_RIGHT);
            } else {
                /* The scene diff already damaged old and new footprints. */
                zsr_damage_frame(&compositor->damage, zsr_wm_frame_geometry(w));
            }
        }
        g_wm_drag_moved = false;
    }

    /* Deliver button-up to the original target even if the pointer was dragged
     * outside the window. Clear capture before invoking application code so a
     * callback that closes its own window cannot leave a dangling capture. */
    bool wm_capture_released = false;
    {
        struct window *w = g_wm_mouse_capture;
        int capture_id = g_wm_mouse_capture_id;
        g_wm_mouse_capture = NULL;
        g_wm_mouse_capture_id = 0;
        if (w && w->id != 0 && w->id == capture_id &&
            w->visible && !w->minimized && w->on_mouse) {
            zsr_rect_t f = zsr_frame_for_window(w, compositor);
            int ox, oy;
            zsr_content_origin(w, f, &ox, &oy);
            w->on_mouse(w, g_mouse_x - ox, g_mouse_y - oy, false, false);
            wm_capture_released = true;
        } else if (!w && !g_window_open) {
            struct window *focused = wm_get_focused();
            if (focused && focused->visible && !focused->minimized && focused->on_mouse) {
                zsr_rect_t f = zsr_frame_for_window(focused, compositor);
                int ox, oy;
                zsr_content_origin(focused, f, &ox, &oy);
                int cx = g_mouse_x - ox;
                int cy = g_mouse_y - oy;
                if (cx >= 0 && cx < focused->width && cy >= 0 && cy < focused->height)
                    focused->on_mouse(focused, cx, cy, false, false);
            }
        }
    }

    /* A scrollbar/drag release gets one clean full frame: any last pointer
     * sample or deferred draw can otherwise leave a tiny edge/scrollbar strip
     * behind. This is once per drag, not per frame. */
    if (wm_capture_released && g_wm_capture_dragged)
        zsr_request_full_redraw(compositor);
    g_wm_capture_dragged = false;

    /* Finish a rubber-band selection, then repaint what it covered. */
    {
        int bx = 0, by = 0, bw = 0, bh = 0;
        bool had = wm_selection_band(&bx, &by, &bw, &bh);
        wm_band_end();
        if (had)
            zsr_damage_add(&compositor->damage,
                           zsr_rect_make(bx - 2, by - 2, bw + 4, bh + 4));
    }



    if (g_drag_dock_index != -1) {

        if (!g_is_dock_dragging) {

            // Clicked without drag -> Open app window!

            g_window_open = true;

            /* The new window is damaged by the next frame's scene diff. A
             * full-screen repaint here costs ~60ms on the software path. */
            desktop_launch_app(g_zsr_dock_buttons[g_drag_dock_index].app_id);

            /* A WM window is only visible after a composite. */
            extern void zsr_gpu_composite_all_windows(void);
            zsr_gpu_composite_all_windows();

        } else {

            // Drag finished -> Redraw dock area

            if (compositor->backbuffer) {

                zsr_dock_geo_t dg = zsr_dock_layout(compositor->backbuffer->width, compositor->backbuffer->height);

                zsr_damage_add(&compositor->damage, zsr_dock_damage_rect(&dg, compositor->backbuffer->height));

            }

        }

        g_drag_dock_index = -1;

        g_is_dock_dragging = false;

    }



    if (compositor->main_window.dragging || compositor->main_window.resize_right || compositor->main_window.resize_bottom) {

        zsr_request_full_redraw(compositor);

    }



    if (!wm_capture_released && !wm_drag_finished)
        zsr_window_mouse_up(&compositor->main_window);



    /* Forward mouse up to active app */

    if (g_window_open && !wm_capture_released && !wm_drag_finished) {

        struct window *active_win = wm_get_focused();

        zsr_rect_t frame = compositor->main_window.bounds;

        if (active_win && active_win->visible && !active_win->minimized) {

            int cox, coy;

            zsr_content_origin(active_win, frame, &cox, &coy);

            int app_mx = g_mouse_x - cox;

            int app_my = g_mouse_y - coy;

            if (app_mx >= 0 && app_mx < active_win->width && app_my >= 0 && app_my < active_win->height) {

                if (active_win->on_mouse) {

                    /* Call with left_down = false */

                    active_win->on_mouse(active_win, app_mx, app_my, false, false);

                }

            }

        }

    }

}



void zsr_request_full_redraw(zsr_compositor_t *compositor)

{

    if (!compositor) return;

    compositor->damage.count = 0;

    g_zsr_stats.full_request++;
    zsr_note_request(__builtin_return_address(0));
    compositor->damage.full_redraw = true;

}



void zsr_add_window(

    zsr_compositor_t *compositor,

    const char *title,

    int x, int y, int width, int height,

    uint32_t *buffer, int buffer_pitch

)

{

    if (!compositor || !compositor->root) return;



    zsr_node_t *win = zsr_new_node(&compositor->document);

    if (!win) return;

    win->type = ZSR_NODE_WINDOW;

    win->bounds = zsr_rect_make(x, y, width, height);

    win->needs_layout = true;



    if (title) {

        zsr_node_t *titlebar = zsr_new_node(&compositor->document);

        if (titlebar) {

            titlebar->type = ZSR_NODE_TITLEBAR;

            titlebar->bounds = zsr_rect_make(x, y, width, 44);



            zsr_node_t *txt = zsr_new_node(&compositor->document);

            if (txt) {

                txt->type = ZSR_NODE_TEXT;

                txt->bounds = zsr_rect_make(x + 16, y + 12, 0, 0);

                zsr_attr_t *attr = &txt->attrs[txt->attr_count++];

                int i = 0;

                while (title[i] && i < ZSR_MAX_ATTR_VALUE - 1) {

                    attr->value[i] = title[i];

                    i++;

                }

                attr->value[i] = '\0';

                attr->name[0] = 'v'; attr->name[1] = 'a'; attr->name[2] = 'l'; attr->name[3] = 'u'; attr->name[4] = 'e'; attr->name[5] = '\0';

                zsr_add_child(titlebar, txt);

            }

            zsr_add_child(win, titlebar);

        }

    }



    if (buffer) {

        zsr_node_t *app_surface = zsr_new_node(&compositor->document);

        if (app_surface) {

            app_surface->type = ZSR_NODE_APP_SURFACE;

            app_surface->bounds = zsr_rect_make(x, y + 44, width, height - 44);



            zsr_attr_t *attr_buf = &app_surface->attrs[app_surface->attr_count++];

            attr_buf->name[0] = 'b'; attr_buf->name[1] = 'u'; attr_buf->name[2] = 'f'; attr_buf->name[3] = 'f'; attr_buf->name[4] = 'e'; attr_buf->name[5] = 'r'; attr_buf->name[6] = '\0';



            uintptr_t ptr_val = (uintptr_t)buffer;

            int idx = 0;

            if (ptr_val == 0) attr_buf->value[idx++] = '0';

            else {

                char temp[32];

                int t = 0;

                while (ptr_val > 0) { temp[t++] = '0' + (char)(ptr_val % 10); ptr_val /= 10; }

                while (t > 0) { attr_buf->value[idx++] = temp[--t]; }

            }

            attr_buf->value[idx] = '\0';



            zsr_attr_t *attr_pitch = &app_surface->attrs[app_surface->attr_count++];

            attr_pitch->name[0] = 'p'; attr_pitch->name[1] = 'i'; attr_pitch->name[2] = 't'; attr_pitch->name[3] = 'c'; attr_pitch->name[4] = 'h'; attr_pitch->name[5] = '\0';

            int p_val = buffer_pitch;

            idx = 0;

            if (p_val == 0) attr_pitch->value[idx++] = '0';

            else {

                char temp[20];

                int t = 0;

                while (p_val > 0) { temp[t++] = '0' + (p_val % 10); p_val /= 10; }

                while (t > 0) { attr_pitch->value[idx++] = temp[--t]; }

            }

            attr_pitch->value[idx] = '\0';



            zsr_add_child(win, app_surface);

        }

    }



    zsr_add_child(compositor->root, win);

    zsr_request_full_redraw(compositor);

}

