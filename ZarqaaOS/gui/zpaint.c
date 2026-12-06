/* zpaint - 2D vector paint library.  See include/gui/zpaint.h for the API. */
#include "gui/zpaint.h"

#ifdef ZP_HOST
#include <stdlib.h>
#include <string.h>
#else
#include "kernel/heap.h"
#include "zarqaa/string.h"
#define malloc  kmalloc
#define calloc  kcalloc
#define realloc krealloc
#define free    kfree
#endif

#define ZP_PI 3.14159265358979f
#define ZP_SUBSCAN 16            /* vertical samples per pixel for paths */
#define ZP_MAX_POINTS (1 << 18)  /* flattened polygon point cap */
#define ZP_MAX_MASK (4 << 20)    /* shadow mask pixel cap */

typedef uint32_t u32;

static inline float f_abs(float x) { return x < 0 ? -x : x; }
static inline float f_min(float a, float b) { return a < b ? a : b; }
static inline float f_max(float a, float b) { return a > b ? a : b; }
static inline float f_clamp(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
/* Direct sqrtss: __builtin_sqrtf would emit a libm sqrtf() call for the
 * errno path, and the kernel has no libm. */
static inline float f_sqrt(float x)
{
    if (!(x > 0)) return 0;
#if defined(__x86_64__) || defined(__SSE2__)
    float r;
    __asm__("sqrtss %1, %0" : "=x"(r) : "x"(x));
    return r;
#else
    return __builtin_sqrtf(x);
#endif
}
static inline int i_min(int a, int b) { return a < b ? a : b; }
static inline int i_max(int a, int b) { return a > b ? a : b; }
static inline int f_floor_i(float x) { int i = (int)x; return (float)i > x ? i - 1 : i; }
static inline int f_ceil_i(float x) { int i = (int)x; return (float)i < x ? i + 1 : i; }

/* ------------------------------------------------------------------ */
/* Math                                                                */
/* ------------------------------------------------------------------ */

float zp_sinf(float x)
{
    /* reduce to [-pi, pi] */
    if (x > ZP_PI || x < -ZP_PI) {
        float k = x * (1.0f / (2.0f * ZP_PI));
        int ki = (int)(k + (k < 0 ? -0.5f : 0.5f));
        x -= (float)ki * (2.0f * ZP_PI);
    }
    /* fold to [-pi/2, pi/2] */
    if (x > ZP_PI * 0.5f) x = ZP_PI - x;
    else if (x < -ZP_PI * 0.5f) x = -ZP_PI - x;
    float x2 = x * x;
    return x * (1.0f + x2 * (-1.0f / 6 + x2 * (1.0f / 120 + x2 * (-1.0f / 5040 + x2 * (1.0f / 362880)))));
}

float zp_cosf(float x) { return zp_sinf(x + ZP_PI * 0.5f); }

static float zp_atanf(float z)
{
    int inv = 0, neg = 0;
    if (z < 0) { z = -z; neg = 1; }
    if (z > 1.0f) { z = 1.0f / z; inv = 1; }
    float z2 = z * z;
    float r = z * (0.9998660f + z2 * (-0.3302995f + z2 * (0.1801410f + z2 * (-0.0851330f + z2 * 0.0208351f))));
    if (inv) r = ZP_PI * 0.5f - r;
    return neg ? -r : r;
}

float zp_atan2f(float y, float x)
{
    if (x == 0.0f) {
        if (y > 0) return ZP_PI * 0.5f;
        if (y < 0) return -ZP_PI * 0.5f;
        return 0.0f;
    }
    float a = zp_atanf(y / x);
    if (x < 0) a += (y >= 0) ? ZP_PI : -ZP_PI;
    return a;
}

/* ------------------------------------------------------------------ */
/* Small constructors                                                  */
/* ------------------------------------------------------------------ */

zp_rect_t zp_rect(float x, float y, float w, float h) { zp_rect_t r = { x, y, w, h }; return r; }
zp_radii_t zp_radii(float tl, float tr, float br, float bl) { zp_radii_t r = { tl, tr, br, bl }; return r; }
zp_radii_t zp_radii_uniform(float r) { return zp_radii(r, r, r, r); }
zp_matrix_t zp_matrix_identity(void) { zp_matrix_t m = { 1, 0, 0, 1, 0, 0 }; return m; }
zp_matrix_t zp_matrix_scale_translate(float s, float tx, float ty)
{
    zp_matrix_t m = { s, 0, 0, s, tx, ty };
    return m;
}

uint32_t zp_rgba(uint32_t rgb, float alpha)
{
    int a = (int)(f_clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
    return ((u32)a << 24) | (rgb & 0x00ffffffu);
}

/* ------------------------------------------------------------------ */
/* Pixel math (premultiplied)                                          */
/* ------------------------------------------------------------------ */

#define LANE 0x00ff00ffu

/* x*a/255 on two 16-bit lanes (a: 0..255), still in lane layout */
static inline u32 lane_scale(u32 lanes, u32 a)
{
    u32 v = lanes * a + 0x00800080u;
    return ((v + ((v >> 8) & LANE)) >> 8) & LANE;
}

static inline u32 pm_scale(u32 px, u32 a)
{
    return lane_scale(px & LANE, a) | (lane_scale((px >> 8) & LANE, a) << 8);
}

/* src (premultiplied, already coverage-scaled) over dst */
static inline u32 pm_over(u32 dst, u32 src)
{
    u32 ia = 255u - (src >> 24);
    u32 rb = (src & LANE) + lane_scale(dst & LANE, ia);
    u32 ag = ((src >> 8) & LANE) + lane_scale((dst >> 8) & LANE, ia);
    u32 m = (rb >> 8) & 0x00010001u;
    rb = (rb | ((m << 8) - m)) & LANE;
    m = (ag >> 8) & 0x00010001u;
    ag = (ag | ((m << 8) - m)) & LANE;
    return rb | (ag << 8);
}

static inline u32 premul(u32 c)
{
    u32 a = c >> 24;
    if (a == 255) return c;
    if (a == 0) return 0;
    return pm_scale(c & 0x00ffffffu, a) | (a << 24);
}

/* ------------------------------------------------------------------ */
/* Targets, bitmaps, blit                                              */
/* ------------------------------------------------------------------ */

void zp_target_init(zp_target_t *t, uint32_t *px, int w, int h, int stride_px)
{
    t->px = px; t->w = w; t->h = h; t->stride_px = stride_px;
    t->clip_x0 = 0; t->clip_y0 = 0; t->clip_x1 = w; t->clip_y1 = h;
}

void zp_target_reset_clip(zp_target_t *t)
{
    t->clip_x0 = 0; t->clip_y0 = 0; t->clip_x1 = t->w; t->clip_y1 = t->h;
}

void zp_target_clip(zp_target_t *t, int x0, int y0, int x1, int y1)
{
    t->clip_x0 = i_max(t->clip_x0, i_max(x0, 0));
    t->clip_y0 = i_max(t->clip_y0, i_max(y0, 0));
    t->clip_x1 = i_min(t->clip_x1, i_min(x1, t->w));
    t->clip_y1 = i_min(t->clip_y1, i_min(y1, t->h));
}

int zp_bitmap_alloc(zp_bitmap_t *b, int w, int h)
{
    b->px = NULL; b->w = b->h = b->stride_px = 0;
    if (w <= 0 || h <= 0 || (long)w * (long)h > (16L << 20)) return -1;
    b->px = (uint32_t *)calloc((size_t)w * (size_t)h, 4);
    if (!b->px) return -1;
    b->w = w; b->h = h; b->stride_px = w;
    return 0;
}

void zp_bitmap_free(zp_bitmap_t *b)
{
    if (b->px) free(b->px);
    b->px = NULL; b->w = b->h = b->stride_px = 0;
}

void zp_target_from_bitmap(zp_target_t *t, zp_bitmap_t *b)
{
    zp_target_init(t, b->px, b->w, b->h, b->stride_px);
}

void zp_blit_sub(zp_target_t *t, const zp_bitmap_t *src, int sx, int sy,
                 int sw, int sh, int dx, int dy, int opacity)
{
    if (!t->px || !src->px || opacity <= 0) return;
    if (opacity > 255) opacity = 255;
    /* clip source rect to bitmap */
    if (sx < 0) { dx -= sx; sw += sx; sx = 0; }
    if (sy < 0) { dy -= sy; sh += sy; sy = 0; }
    if (sx + sw > src->w) sw = src->w - sx;
    if (sy + sh > src->h) sh = src->h - sy;
    /* clip dest */
    if (dx < t->clip_x0) { int d = t->clip_x0 - dx; sx += d; sw -= d; dx = t->clip_x0; }
    if (dy < t->clip_y0) { int d = t->clip_y0 - dy; sy += d; sh -= d; dy = t->clip_y0; }
    if (dx + sw > t->clip_x1) sw = t->clip_x1 - dx;
    if (dy + sh > t->clip_y1) sh = t->clip_y1 - dy;
    if (sw <= 0 || sh <= 0) return;
    for (int j = 0; j < sh; j++) {
        const u32 *s = src->px + (size_t)(sy + j) * src->stride_px + sx;
        u32 *d = t->px + (size_t)(dy + j) * t->stride_px + dx;
        if (opacity == 255) {
            for (int i = 0; i < sw; i++) {
                u32 p = s[i];
                u32 a = p >> 24;
                if (a == 255) d[i] = p;
                else if (a) d[i] = pm_over(d[i], p);
            }
        } else {
            for (int i = 0; i < sw; i++) {
                u32 p = s[i];
                if (p >> 24) d[i] = pm_over(d[i], pm_scale(p, (u32)opacity));
            }
        }
    }
}

void zp_blit(zp_target_t *t, const zp_bitmap_t *src, int dx, int dy, int opacity)
{
    zp_blit_sub(t, src, 0, 0, src->w, src->h, dx, dy, opacity);
}

int zp_bitmap_from_target(zp_bitmap_t *b, const zp_target_t *t, int x, int y, int w, int h)
{
    if (zp_bitmap_alloc(b, w, h)) return -1;
    for (int j = 0; j < h; j++) {
        int sy = y + j;
        if (sy < 0 || sy >= t->h) continue;
        for (int i = 0; i < w; i++) {
            int sx = x + i;
            if (sx >= 0 && sx < t->w) b->px[(size_t)j * w + i] = t->px[(size_t)sy * t->stride_px + sx];
        }
    }
    return 0;
}

void zp_clear_rect(zp_target_t *t, int x, int y, int w, int h, uint32_t argb)
{
    int x0 = i_max(x, t->clip_x0), y0 = i_max(y, t->clip_y0);
    int x1 = i_min(x + w, t->clip_x1), y1 = i_min(y + h, t->clip_y1);
    u32 c = premul(argb);
    for (int j = y0; j < y1; j++) {
        u32 *d = t->px + (size_t)j * t->stride_px;
        for (int i = x0; i < x1; i++) d[i] = c;
    }
}

/* ------------------------------------------------------------------ */
/* Paints                                                              */
/* ------------------------------------------------------------------ */

void zp_paint_solid(zp_paint_t *p, uint32_t argb)
{
    p->kind = ZP_PAINT_SOLID;
    p->solid = premul(argb);
}

/* Builds the premultiplied ramp.  Interpolates premultiplied floats so
 * fades to "transparent" carry no colour fringe (CSS behaviour). */
static void build_lut(zp_paint_t *p, const zp_stop_t *stops, int n)
{
    float pos[8], c[8][4];
    if (n > 8) n = 8;
    if (n < 1) { for (int i = 0; i < 256; i++) p->lut[i] = 0; return; }
    float prev = 0;
    for (int i = 0; i < n; i++) {
        float a = (float)(stops[i].color >> 24);
        float s = a * (1.0f / 255.0f);
        pos[i] = f_clamp(stops[i].pos, 0.0f, 1.0f);
        if (pos[i] < prev) pos[i] = prev;
        prev = pos[i];
        c[i][0] = a;
        c[i][1] = (float)((stops[i].color >> 16) & 255) * s;
        c[i][2] = (float)((stops[i].color >> 8) & 255) * s;
        c[i][3] = (float)(stops[i].color & 255) * s;
    }
    int seg = 0;
    for (int i = 0; i < 256; i++) {
        float t = (float)i * (1.0f / 255.0f);
        float v[4];
        if (t <= pos[0]) {
            for (int k = 0; k < 4; k++) v[k] = c[0][k];
        } else if (t >= pos[n - 1]) {
            for (int k = 0; k < 4; k++) v[k] = c[n - 1][k];
        } else {
            while (seg < n - 2 && t > pos[seg + 1]) seg++;
            float span = pos[seg + 1] - pos[seg];
            float f = span > 1e-6f ? (t - pos[seg]) / span : 1.0f;
            for (int k = 0; k < 4; k++) v[k] = c[seg][k] + (c[seg + 1][k] - c[seg][k]) * f;
        }
        u32 a = (u32)(v[0] + 0.5f);
        u32 r = (u32)(v[1] + 0.5f), g = (u32)(v[2] + 0.5f), b = (u32)(v[3] + 0.5f);
        if (r > a) r = a;
        if (g > a) g = a;
        if (b > a) b = a;
        p->lut[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
}

void zp_paint_linear(zp_paint_t *p, float x0, float y0, float x1, float y1,
                     const zp_stop_t *stops, int n)
{
    float dx = x1 - x0, dy = y1 - y0;
    float l2 = dx * dx + dy * dy;
    p->kind = ZP_PAINT_LINEAR;
    p->ox = x0; p->oy = y0;
    if (l2 < 1e-12f) { p->ax = 0; p->ay = 0; }
    else { p->ax = dx / l2; p->ay = dy / l2; }
    build_lut(p, stops, n);
    p->solid = p->lut[255];
}

void zp_paint_linear_css(zp_paint_t *p, zp_rect_t box, float deg,
                         const zp_stop_t *stops, int n)
{
    float rad = deg * (ZP_PI / 180.0f);
    float s = zp_sinf(rad), c = zp_cosf(rad);
    float len = f_abs(box.w * s) + f_abs(box.h * c);
    float cx = box.x + box.w * 0.5f, cy = box.y + box.h * 0.5f;
    float ux = s, uy = -c;
    zp_paint_linear(p, cx - ux * len * 0.5f, cy - uy * len * 0.5f,
                    cx + ux * len * 0.5f, cy + uy * len * 0.5f, stops, n);
}

void zp_paint_radial(zp_paint_t *p, float cx, float cy, float r,
                     const zp_stop_t *stops, int n)
{
    p->kind = ZP_PAINT_RADIAL;
    p->cx = cx; p->cy = cy;
    p->inv_r = r > 1e-6f ? 1.0f / r : 0.0f;
    build_lut(p, stops, n);
    p->solid = p->lut[255];
}

void zp_paint_radial_css(zp_paint_t *p, zp_rect_t box, float xpct, float ypct,
                         const zp_stop_t *stops, int n)
{
    float cx = box.x + box.w * xpct, cy = box.y + box.h * ypct;
    float fx = f_max(cx - box.x, box.x + box.w - cx);
    float fy = f_max(cy - box.y, box.y + box.h - cy);
    zp_paint_radial(p, cx, cy, f_sqrt(fx * fx + fy * fy), stops, n);
}

static inline int ramp_index(float t)
{
    if (!(t > 0.0f)) return 0;
    if (t >= 1.0f) return 255;
    return (int)(t * 255.0f + 0.5f);
}

/* Composite one row.  cov: 0..255 coverage per pixel, or NULL for full.
 * x0/n must already be clipped to the target. */
static void paint_row(const zp_target_t *t, const zp_paint_t *p, int y, int x0, int n,
                      const uint8_t *cov)
{
    u32 *d = t->px + (size_t)y * t->stride_px + x0;
    if (p->kind == ZP_PAINT_SOLID) {
        u32 s = p->solid;
        u32 sa = s >> 24;
        if (sa == 0) return;
        if (!cov) {
            if (sa == 255) { for (int i = 0; i < n; i++) d[i] = s; }
            else { for (int i = 0; i < n; i++) d[i] = pm_over(d[i], s); }
            return;
        }
        if (sa == 255) {
            for (int i = 0; i < n; i++) {
                u32 c = cov[i];
                if (c == 255) d[i] = s;
                else if (c) d[i] = pm_over(d[i], pm_scale(s, c));
            }
        } else {
            for (int i = 0; i < n; i++) {
                u32 c = cov[i];
                if (c) d[i] = pm_over(d[i], c == 255 ? s : pm_scale(s, c));
            }
        }
        return;
    }
    float py = (float)y + 0.5f;
    if (p->kind == ZP_PAINT_LINEAR) {
        float tt = ((float)x0 + 0.5f - p->ox) * p->ax + (py - p->oy) * p->ay;
        float dt = p->ax;
        for (int i = 0; i < n; i++, tt += dt) {
            u32 c = cov ? cov[i] : 255u;
            if (!c) continue;
            u32 s = p->lut[ramp_index(tt)];
            if (c != 255) s = pm_scale(s, c);
            if ((s >> 24) == 255) d[i] = s;
            else if (s) d[i] = pm_over(d[i], s);
        }
    } else {
        float dy = py - p->cy;
        float dy2 = dy * dy;
        for (int i = 0; i < n; i++) {
            u32 c = cov ? cov[i] : 255u;
            if (!c) continue;
            float dx = (float)(x0 + i) + 0.5f - p->cx;
            u32 s = p->lut[ramp_index(f_sqrt(dx * dx + dy2) * p->inv_r)];
            if (c != 255) s = pm_scale(s, c);
            if ((s >> 24) == 255) d[i] = s;
            else if (s) d[i] = pm_over(d[i], s);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Rounded rectangles / ellipses (signed-distance coverage)            */
/* ------------------------------------------------------------------ */

typedef struct {
    float x0, y0, x1, y1;
    float rtl, rtr, rbr, rbl;
    float cx, cy, hw, hh;
} rr_t;

static void rr_init(rr_t *r, zp_rect_t b, zp_radii_t rad)
{
    float m = f_min(b.w, b.h) * 0.5f;
    if (m < 0) m = 0;
    r->x0 = b.x; r->y0 = b.y; r->x1 = b.x + b.w; r->y1 = b.y + b.h;
    r->rtl = f_clamp(rad.tl, 0, m); r->rtr = f_clamp(rad.tr, 0, m);
    r->rbr = f_clamp(rad.br, 0, m); r->rbl = f_clamp(rad.bl, 0, m);
    r->cx = b.x + b.w * 0.5f; r->cy = b.y + b.h * 0.5f;
    r->hw = b.w * 0.5f; r->hh = b.h * 0.5f;
}

static inline float rr_sd(const rr_t *r, float px, float py)
{
    float rad = (px < r->cx) ? (py < r->cy ? r->rtl : r->rbl) : (py < r->cy ? r->rtr : r->rbr);
    float qx = f_abs(px - r->cx) - (r->hw - rad);
    float qy = f_abs(py - r->cy) - (r->hh - rad);
    float mx = f_max(qx, 0), my = f_max(qy, 0);
    return f_sqrt(mx * mx + my * my) + f_min(f_max(qx, qy), 0) - rad;
}

static inline uint8_t cov8(float sd)
{
    float c = 0.5f - sd;
    if (c <= 0) return 0;
    if (c >= 1) return 255;
    return (uint8_t)(c * 255.0f + 0.5f);
}

/* Coverage of pixels [xa,xb) on row y into cov[0..xb-xa). */
static void rr_row(const rr_t *r, int y, int xa, int xb, uint8_t *cov)
{
    float py = (float)y + 0.5f;
    float vsd = f_abs(py - r->cy) - r->hh;
    uint8_t cmid = cov8(vsd);
    int n = xb - xa;
    if (n <= 0) return;
    if (cmid == 0) { memset(cov, 0, (size_t)n); return; }
    int top = py < r->cy;
    float rl = top ? r->rtl : r->rbl, rr = top ? r->rtr : r->rbr;
    int m0 = f_ceil_i(r->x0 + rl + 1.0f - 0.5f);
    int m1 = f_floor_i(r->x1 - rr - 1.0f - 0.5f) + 1;
    if (m1 <= m0) { m0 = m1 = xb; }
    if (m0 < xa) m0 = xa;
    if (m1 > xb) m1 = xb;
    if (m1 < m0) m1 = m0;
    if (m0 >= xb) { m0 = m1 = xb; }
    for (int x = xa; x < m0; x++) cov[x - xa] = cov8(rr_sd(r, (float)x + 0.5f, py));
    if (m1 > m0) memset(cov + (m0 - xa), cmid, (size_t)(m1 - m0));
    for (int x = m1; x < xb; x++) cov[x - xa] = cov8(rr_sd(r, (float)x + 0.5f, py));
}

static uint8_t *scratch_row(const zp_target_t *t)
{
    return (uint8_t *)malloc((size_t)(t->clip_x1 - t->clip_x0) + 4);
}

static void fill_rr(zp_target_t *t, const rr_t *r, const zp_paint_t *p)
{
    int xa = i_max(t->clip_x0, f_floor_i(r->x0)), xb = i_min(t->clip_x1, f_ceil_i(r->x1));
    int ya = i_max(t->clip_y0, f_floor_i(r->y0)), yb = i_min(t->clip_y1, f_ceil_i(r->y1));
    if (xb <= xa || yb <= ya) return;
    uint8_t *cov = scratch_row(t);
    if (!cov) return;
    for (int y = ya; y < yb; y++) {
        rr_row(r, y, xa, xb, cov);
        paint_row(t, p, y, xa, xb - xa, cov);
    }
    free(cov);
}

void zp_fill_rrect(zp_target_t *t, zp_rect_t b, zp_radii_t rad, const zp_paint_t *p)
{
    rr_t r;
    if (b.w <= 0 || b.h <= 0) return;
    rr_init(&r, b, rad);
    fill_rr(t, &r, p);
}

void zp_fill_rect(zp_target_t *t, zp_rect_t b, const zp_paint_t *p)
{
    zp_fill_rrect(t, b, zp_radii_uniform(0), p);
}

void zp_stroke_rrect(zp_target_t *t, zp_rect_t b, zp_radii_t rad, float width,
                     const zp_paint_t *p)
{
    rr_t o, in;
    if (b.w <= 0 || b.h <= 0 || width <= 0) return;
    rr_init(&o, b, rad);
    if (width * 2 >= f_min(b.w, b.h)) { fill_rr(t, &o, p); return; }
    zp_rect_t ib = zp_rect(b.x + width, b.y + width, b.w - 2 * width, b.h - 2 * width);
    zp_radii_t ir = zp_radii(o.rtl - width, o.rtr - width, o.rbr - width, o.rbl - width);
    rr_init(&in, ib, ir);
    int xa = i_max(t->clip_x0, f_floor_i(o.x0)), xb = i_min(t->clip_x1, f_ceil_i(o.x1));
    int ya = i_max(t->clip_y0, f_floor_i(o.y0)), yb = i_min(t->clip_y1, f_ceil_i(o.y1));
    if (xb <= xa || yb <= ya) return;
    int ixa = i_max(xa, f_floor_i(in.x0)), ixb = i_min(xb, f_ceil_i(in.x1));
    int iya = f_floor_i(in.y0), iyb = f_ceil_i(in.y1);
    size_t n = (size_t)(xb - xa);
    uint8_t *co = (uint8_t *)malloc(n * 2 + 4);
    if (!co) return;
    uint8_t *ci = co + n;
    for (int y = ya; y < yb; y++) {
        rr_row(&o, y, xa, xb, co);
        if (y >= iya && y < iyb && ixb > ixa) {
            memset(ci, 0, n);
            rr_row(&in, y, ixa, ixb, ci + (ixa - xa));
            for (size_t i = 0; i < n; i++)
                if (ci[i]) co[i] = (uint8_t)(((u32)co[i] * (255u - ci[i]) + 127u) / 255u);
        }
        paint_row(t, p, y, xa, (int)n, co);
    }
    free(co);
}

typedef struct { float cx, cy, rx, ry, inner2; } el_t;

static void el_init(el_t *e, float cx, float cy, float rx, float ry)
{
    e->cx = cx; e->cy = cy; e->rx = rx; e->ry = ry;
    float m = f_min(rx, ry);
    float k = m > 2.0f ? 1.0f - 1.5f / m : 0.0f;
    e->inner2 = k > 0 ? k * k : -1.0f;
}

static inline float el_sd(const el_t *e, float px, float py)
{
    float x = px - e->cx, y = py - e->cy;
    float k0x = x / e->rx, k0y = y / e->ry;
    float k0 = f_sqrt(k0x * k0x + k0y * k0y);
    float k1x = x / (e->rx * e->rx), k1y = y / (e->ry * e->ry);
    float k1 = f_sqrt(k1x * k1x + k1y * k1y);
    if (k1 < 1e-9f) return -f_min(e->rx, e->ry);
    return k0 * (k0 - 1.0f) / k1;
}

static void el_row(const el_t *e, int y, int xa, int xb, uint8_t *cov)
{
    float py = (float)y + 0.5f;
    float ny = (py - e->cy) / e->ry;
    float ny2 = ny * ny;
    for (int x = xa; x < xb; x++) {
        float px = (float)x + 0.5f;
        float nx = (px - e->cx) / e->rx;
        if (e->inner2 > 0 && nx * nx + ny2 < e->inner2) cov[x - xa] = 255;
        else cov[x - xa] = cov8(el_sd(e, px, py));
    }
}

void zp_fill_ellipse(zp_target_t *t, float cx, float cy, float rx, float ry,
                     const zp_paint_t *p)
{
    if (rx <= 0 || ry <= 0) return;
    el_t e; el_init(&e, cx, cy, rx, ry);
    int xa = i_max(t->clip_x0, f_floor_i(cx - rx)), xb = i_min(t->clip_x1, f_ceil_i(cx + rx));
    int ya = i_max(t->clip_y0, f_floor_i(cy - ry)), yb = i_min(t->clip_y1, f_ceil_i(cy + ry));
    if (xb <= xa || yb <= ya) return;
    uint8_t *cov = scratch_row(t);
    if (!cov) return;
    for (int y = ya; y < yb; y++) {
        el_row(&e, y, xa, xb, cov);
        paint_row(t, p, y, xa, xb - xa, cov);
    }
    free(cov);
}

void zp_stroke_ellipse(zp_target_t *t, float cx, float cy, float rx, float ry,
                       float width, const zp_paint_t *p)
{
    if (rx <= 0 || ry <= 0 || width <= 0) return;
    if (width >= f_min(rx, ry)) { zp_fill_ellipse(t, cx, cy, rx, ry, p); return; }
    el_t o, in;
    el_init(&o, cx, cy, rx, ry);
    el_init(&in, cx, cy, rx - width, ry - width);
    int xa = i_max(t->clip_x0, f_floor_i(cx - rx)), xb = i_min(t->clip_x1, f_ceil_i(cx + rx));
    int ya = i_max(t->clip_y0, f_floor_i(cy - ry)), yb = i_min(t->clip_y1, f_ceil_i(cy + ry));
    if (xb <= xa || yb <= ya) return;
    size_t n = (size_t)(xb - xa);
    uint8_t *co = (uint8_t *)malloc(n * 2 + 4);
    if (!co) return;
    uint8_t *ci = co + n;
    for (int y = ya; y < yb; y++) {
        el_row(&o, y, xa, xb, co);
        el_row(&in, y, xa, xb, ci);
        for (size_t i = 0; i < n; i++)
            if (ci[i]) co[i] = (uint8_t)(((u32)co[i] * (255u - ci[i]) + 127u) / 255u);
        paint_row(t, p, y, xa, (int)n, co);
    }
    free(co);
}

void zp_blit_rrect(zp_target_t *t, const zp_bitmap_t *src, int sx, int sy,
                   int sw, int sh, int dx, int dy, zp_radii_t rad, int opacity)
{
    if (!t->px || !src->px || sw <= 0 || sh <= 0 || opacity <= 0) return;
    if (opacity > 255) opacity = 255;
    if (sx < 0 || sy < 0 || sx + sw > src->w || sy + sh > src->h) return;
    rr_t r;
    rr_init(&r, zp_rect((float)dx, (float)dy, (float)sw, (float)sh), rad);
    int xa = i_max(t->clip_x0, dx), xb = i_min(t->clip_x1, dx + sw);
    int ya = i_max(t->clip_y0, dy), yb = i_min(t->clip_y1, dy + sh);
    if (xb <= xa || yb <= ya) return;
    uint8_t *cov = scratch_row(t);
    if (!cov) return;
    for (int y = ya; y < yb; y++) {
        rr_row(&r, y, xa, xb, cov);
        const u32 *s = src->px + (size_t)(sy + y - dy) * src->stride_px + sx + (xa - dx);
        u32 *d = t->px + (size_t)y * t->stride_px + xa;
        for (int i = 0; i < xb - xa; i++) {
            u32 c = cov[i];
            if (!c) continue;
            if (opacity != 255) c = (c * (u32)opacity + 127u) / 255u;
            u32 p = s[i];
            if (c != 255) p = pm_scale(p, c);
            if ((p >> 24) == 255) d[i] = p;
            else if (p >> 24) d[i] = pm_over(d[i], p);
        }
    }
    free(cov);
}

/* ------------------------------------------------------------------ */
/* Shadows, blur, dither                                               */
/* ------------------------------------------------------------------ */

/* Box blur of one line of bytes with zero padding.  r >= 1. */
static void box_u8(const uint8_t *s, uint8_t *d, int n, int sstride, int dstride, int r)
{
    u32 k = (u32)(2 * r + 1);
    u32 inv = 65536u / k;
    int sum = 0;
    for (int i = 0; i <= r && i < n; i++) sum += s[(size_t)i * sstride];
    for (int i = 0; i < n; i++) {
        d[(size_t)i * dstride] = (uint8_t)(((u32)sum * inv + 32768u) >> 16);
        int add = i + r + 1, sub = i - r;
        if (add < n) sum += s[(size_t)add * sstride];
        if (sub >= 0) sum -= s[(size_t)sub * sstride];
    }
}

static void box_u8_cols(const uint8_t *s, uint8_t *d, int w, int h, int r)
{
    /* vertical box pass using per-column running sums, row-major friendly */
    u32 k = (u32)(2 * r + 1);
    u32 inv = 65536u / k;
    int *sum = (int *)calloc((size_t)w, sizeof(int));
    if (!sum) { memcpy(d, s, (size_t)w * h); return; }
    for (int y = 0; y <= r && y < h; y++)
        for (int x = 0; x < w; x++) sum[x] += s[(size_t)y * w + x];
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++)
            d[(size_t)y * w + x] = (uint8_t)(((u32)sum[x] * inv + 32768u) >> 16);
        int add = y + r + 1, sub = y - r;
        if (add < h) for (int x = 0; x < w; x++) sum[x] += s[(size_t)add * w + x];
        if (sub >= 0) for (int x = 0; x < w; x++) sum[x] -= s[(size_t)sub * w + x];
    }
    free(sum);
}

void zp_shadow_rrect(zp_target_t *t, zp_rect_t box, zp_radii_t rad,
                     float dx, float dy, float blur, float spread,
                     uint32_t color, int knockout)
{
    if (box.w <= 0 || box.h <= 0 || (color >> 24) == 0) return;
    int B = (int)(blur + 0.5f);
    int r = B >= 2 ? (B | 1) / 2 : 0;           /* box half-width per pass */
    int reach = 3 * r;
    zp_rect_t sb = zp_rect(box.x + dx - spread, box.y + dy - spread,
                           box.w + 2 * spread, box.h + 2 * spread);
    if (sb.w <= 0 || sb.h <= 0) return;
    zp_radii_t sr = zp_radii(f_max(rad.tl + spread, 0), f_max(rad.tr + spread, 0),
                             f_max(rad.br + spread, 0), f_max(rad.bl + spread, 0));
    /* visible region: shadow bbox grown by reach, limited to clip grown by reach */
    int rx0 = i_max(f_floor_i(sb.x) - reach, t->clip_x0 - reach);
    int ry0 = i_max(f_floor_i(sb.y) - reach, t->clip_y0 - reach);
    int rx1 = i_min(f_ceil_i(sb.x + sb.w) + reach, t->clip_x1 + reach);
    int ry1 = i_min(f_ceil_i(sb.y + sb.h) + reach, t->clip_y1 + reach);
    int mw = rx1 - rx0, mh = ry1 - ry0;
    if (mw <= 0 || mh <= 0 || (long)mw * (long)mh > ZP_MAX_MASK) return;
    size_t sz = (size_t)mw * (size_t)mh;
    uint8_t *A = (uint8_t *)calloc(sz, 2);
    if (!A) return;
    uint8_t *Bf = A + sz;

    rr_t rr;
    rr_init(&rr, sb, sr);
    {
        int xa = i_max(rx0, f_floor_i(rr.x0)), xb = i_min(rx1, f_ceil_i(rr.x1));
        int ya = i_max(ry0, f_floor_i(rr.y0)), yb = i_min(ry1, f_ceil_i(rr.y1));
        for (int y = ya; y < yb && xb > xa; y++)
            rr_row(&rr, y, xa, xb, A + (size_t)(y - ry0) * mw + (xa - rx0));
    }
    if (r > 0) {
        for (int pass = 0; pass < 3; pass++) {
            uint8_t *s = (pass & 1) ? Bf : A, *d = (pass & 1) ? A : Bf;
            for (int y = 0; y < mh; y++)
                box_u8(s + (size_t)y * mw, d + (size_t)y * mw, mw, 1, 1, r);
        }
        /* three horizontal passes ended in Bf */
        for (int pass = 0; pass < 3; pass++) {
            uint8_t *s = (pass & 1) ? A : Bf, *d = (pass & 1) ? Bf : A;
            box_u8_cols(s, d, mw, mh, r);
        }
        /* three vertical passes: Bf->A->Bf->A, result in A */
    }

    int xa = i_max(t->clip_x0, rx0), xb = i_min(t->clip_x1, rx1);
    int ya = i_max(t->clip_y0, ry0), yb = i_min(t->clip_y1, ry1);
    zp_paint_t paint;
    zp_paint_solid(&paint, color);
    rr_t kb;
    uint8_t *kc = NULL;
    if (knockout) {
        rr_init(&kb, box, rad);
        kc = (uint8_t *)malloc((size_t)(xb - xa > 0 ? xb - xa : 1));
    }
    for (int y = ya; y < yb && xb > xa; y++) {
        uint8_t *row = A + (size_t)(y - ry0) * mw + (xa - rx0);
        if (kc && y >= f_floor_i(kb.y0) && y < f_ceil_i(kb.y1)) {
            int ka = i_max(xa, f_floor_i(kb.x0)), kz = i_min(xb, f_ceil_i(kb.x1));
            if (kz > ka) {
                rr_row(&kb, y, ka, kz, kc);
                for (int x = ka; x < kz; x++)
                    row[x - xa] = (uint8_t)(((u32)row[x - xa] * (255u - kc[x - ka]) + 127u) / 255u);
            }
        }
        paint_row(t, &paint, y, xa, xb - xa, row);
    }
    if (kc) free(kc);
    free(A);
}

void zp_inset_shadow_rrect(zp_target_t *t, zp_rect_t box, zp_radii_t rad,
                           float dx, float dy, uint32_t color)
{
    if (box.w <= 0 || box.h <= 0 || (color >> 24) == 0) return;
    rr_t a, b;
    rr_init(&a, box, rad);
    rr_init(&b, zp_rect(box.x + dx, box.y + dy, box.w, box.h), rad);
    int xa = i_max(t->clip_x0, f_floor_i(a.x0)), xb = i_min(t->clip_x1, f_ceil_i(a.x1));
    int ya = i_max(t->clip_y0, f_floor_i(a.y0)), yb = i_min(t->clip_y1, f_ceil_i(a.y1));
    if (xb <= xa || yb <= ya) return;
    size_t n = (size_t)(xb - xa);
    uint8_t *ca = (uint8_t *)malloc(n * 2 + 4);
    if (!ca) return;
    uint8_t *cb = ca + n;
    zp_paint_t paint;
    zp_paint_solid(&paint, color);
    for (int y = ya; y < yb; y++) {
        rr_row(&a, y, xa, xb, ca);
        rr_row(&b, y, xa, xb, cb);
        for (size_t i = 0; i < n; i++)
            ca[i] = (uint8_t)(((u32)ca[i] * (255u - cb[i]) + 127u) / 255u);
        paint_row(t, &paint, y, xa, (int)n, ca);
    }
    free(ca);
}

/* Replicate-edge box blur of packed ARGB, 4 channel sums. */
static void box_px(const u32 *s, u32 *d, int n, int sstride, int dstride, int r)
{
    u32 k = (u32)(2 * r + 1);
    u32 inv = 65536u / k;
    u32 sa = 0, sr = 0, sg = 0, sb = 0;
    #define ACC_ADD(px) do { u32 q_ = (px); \
        sa += q_ >> 24; sr += (q_ >> 16) & 255; sg += (q_ >> 8) & 255; sb += q_ & 255; } while (0)
    #define ACC_SUB(px) do { u32 q_ = (px); \
        sa -= q_ >> 24; sr -= (q_ >> 16) & 255; sg -= (q_ >> 8) & 255; sb -= q_ & 255; } while (0)
    u32 first = s[0];
    for (int j = -r; j <= r; j++) {
        int jj = j < 0 ? 0 : (j >= n ? n - 1 : j);
        ACC_ADD(j < 0 ? first : s[(size_t)jj * sstride]);
    }
    for (int i = 0; i < n; i++) {
        d[(size_t)i * dstride] = (((sa * inv + 32768u) >> 16) << 24) |
                                 (((sr * inv + 32768u) >> 16) << 16) |
                                 (((sg * inv + 32768u) >> 16) << 8) |
                                  ((sb * inv + 32768u) >> 16);
        int add = i + r + 1, sub = i - r;
        ACC_ADD(s[(size_t)(add >= n ? n - 1 : add) * sstride]);
        ACC_SUB(s[(size_t)(sub < 0 ? 0 : sub) * sstride]);
    }
    #undef ACC_ADD
    #undef ACC_SUB
}

void zp_blur_region(zp_target_t *t, zp_rect_t region, float sigma)
{
    if (sigma < 0.5f) return;
    int x0 = i_max(t->clip_x0, f_floor_i(region.x));
    int y0 = i_max(t->clip_y0, f_floor_i(region.y));
    int x1 = i_min(t->clip_x1, f_ceil_i(region.x + region.w));
    int y1 = i_min(t->clip_y1, f_ceil_i(region.y + region.h));
    int w = x1 - x0, h = y1 - y0;
    if (w <= 0 || h <= 0) return;
    /* three boxes of width k give variance 3(k^2-1)/12 */
    float kf = f_sqrt(4.0f * sigma * sigma + 1.0f);
    int r = (int)((kf - 1.0f) * 0.5f + 0.5f);
    if (r < 1) r = 1;
    int len = i_max(w, h);
    u32 *tmp = (u32 *)malloc((size_t)len * 2 * sizeof(u32));
    if (!tmp) return;
    u32 *t1 = tmp, *t2 = tmp + len;
    for (int y = y0; y < y1; y++) {
        u32 *row = t->px + (size_t)y * t->stride_px + x0;
        box_px(row, t1, w, 1, 1, r);
        box_px(t1, t2, w, 1, 1, r);
        box_px(t2, row, w, 1, 1, r);
    }
    for (int x = x0; x < x1; x++) {
        u32 *col = t->px + (size_t)y0 * t->stride_px + x;
        box_px(col, t1, h, t->stride_px, 1, r);
        box_px(t1, t2, h, 1, 1, r);
        box_px(t2, col, h, 1, t->stride_px, r);
    }
    free(tmp);
}

static inline u32 hash2(u32 x, u32 y, u32 seed)
{
    u32 h = x * 0x9E3779B1u ^ (y + seed) * 0x85EBCA77u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h;
}

void zp_dither_region(zp_target_t *t, zp_rect_t region, int amp, uint32_t seed)
{
    if (amp < 1) return;
    int x0 = i_max(t->clip_x0, f_floor_i(region.x));
    int y0 = i_max(t->clip_y0, f_floor_i(region.y));
    int x1 = i_min(t->clip_x1, f_ceil_i(region.x + region.w));
    int y1 = i_min(t->clip_y1, f_ceil_i(region.y + region.h));
    u32 mod = (u32)(2 * amp + 1);
    for (int y = y0; y < y1; y++) {
        u32 *d = t->px + (size_t)y * t->stride_px;
        for (int x = x0; x < x1; x++) {
            u32 p = d[x];
            if ((p >> 24) != 255) continue;
            int v = (int)(hash2((u32)x, (u32)y, seed) % mod) - amp;
            int r = (int)((p >> 16) & 255) + v, g = (int)((p >> 8) & 255) + v, b = (int)(p & 255) + v;
            r = r < 0 ? 0 : (r > 255 ? 255 : r);
            g = g < 0 ? 0 : (g > 255 ? 255 : g);
            b = b < 0 ? 0 : (b > 255 ? 255 : b);
            d[x] = 0xff000000u | ((u32)r << 16) | ((u32)g << 8) | (u32)b;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Path storage                                                        */
/* ------------------------------------------------------------------ */

enum { C_MOVE = 1, C_LINE, C_QUAD, C_CUBIC, C_CLOSE };

void zp_path_init(zp_path_t *p) { memset(p, 0, sizeof(*p)); }

void zp_path_free(zp_path_t *p)
{
    if (p->cmd) free(p->cmd);
    if (p->pt) free(p->pt);
    zp_path_init(p);
}

void zp_path_reset(zp_path_t *p)
{
    p->ncmd = p->npt = 0;
    p->cx = p->cy = p->sx = p->sy = 0;
    p->oom = 0;
}

static int path_reserve(zp_path_t *p, int ncmd, int npt)
{
    if (p->oom) return 0;
    if (p->ncmd + ncmd > p->cap_cmd) {
        int nc = p->cap_cmd ? p->cap_cmd * 2 : 32;
        while (nc < p->ncmd + ncmd) nc *= 2;
        uint8_t *q = (uint8_t *)realloc(p->cmd, (size_t)nc);
        if (!q) { p->oom = 1; return 0; }
        p->cmd = q; p->cap_cmd = nc;
    }
    if (p->npt + npt > p->cap_pt) {
        int nc = p->cap_pt ? p->cap_pt * 2 : 128;
        while (nc < p->npt + npt) nc *= 2;
        float *q = (float *)realloc(p->pt, (size_t)nc * sizeof(float));
        if (!q) { p->oom = 1; return 0; }
        p->pt = q; p->cap_pt = nc;
    }
    return 1;
}

static void path_push(zp_path_t *p, int cmd, const float *v, int nv)
{
    if (!path_reserve(p, 1, nv)) return;
    p->cmd[p->ncmd++] = (uint8_t)cmd;
    for (int i = 0; i < nv; i++) p->pt[p->npt++] = v[i];
}

void zp_path_move_to(zp_path_t *p, float x, float y)
{
    float v[2] = { x, y };
    path_push(p, C_MOVE, v, 2);
    p->cx = p->sx = x; p->cy = p->sy = y;
}

static void ensure_start(zp_path_t *p)
{
    if (p->ncmd == 0 || p->cmd[p->ncmd - 1] == C_CLOSE) {
        float v[2] = { p->cx, p->cy };
        path_push(p, C_MOVE, v, 2);
        p->sx = p->cx; p->sy = p->cy;
    }
}

void zp_path_line_to(zp_path_t *p, float x, float y)
{
    float v[2] = { x, y };
    ensure_start(p);
    path_push(p, C_LINE, v, 2);
    p->cx = x; p->cy = y;
}

void zp_path_quad_to(zp_path_t *p, float x1, float y1, float x, float y)
{
    float v[4] = { x1, y1, x, y };
    ensure_start(p);
    path_push(p, C_QUAD, v, 4);
    p->cx = x; p->cy = y;
}

void zp_path_cubic_to(zp_path_t *p, float x1, float y1, float x2, float y2, float x, float y)
{
    float v[6] = { x1, y1, x2, y2, x, y };
    ensure_start(p);
    path_push(p, C_CUBIC, v, 6);
    p->cx = x; p->cy = y;
}

void zp_path_close(zp_path_t *p)
{
    if (p->ncmd == 0 || p->cmd[p->ncmd - 1] == C_CLOSE) return;
    path_push(p, C_CLOSE, NULL, 0);
    p->cx = p->sx; p->cy = p->sy;
}

void zp_path_arc_to(zp_path_t *p, float rx, float ry, float rot_deg,
                    int large_arc, int sweep, float x, float y)
{
    float x0 = p->cx, y0 = p->cy;
    rx = f_abs(rx); ry = f_abs(ry);
    if (rx < 1e-6f || ry < 1e-6f) { zp_path_line_to(p, x, y); return; }
    if (f_abs(x - x0) < 1e-6f && f_abs(y - y0) < 1e-6f) return;
    float phi = rot_deg * (ZP_PI / 180.0f);
    float cp = zp_cosf(phi), sp = zp_sinf(phi);
    float dx2 = (x0 - x) * 0.5f, dy2 = (y0 - y) * 0.5f;
    float x1p = cp * dx2 + sp * dy2, y1p = -sp * dx2 + cp * dy2;
    float lam = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
    if (lam > 1.0f) { float s = f_sqrt(lam); rx *= s; ry *= s; }
    float rx2 = rx * rx, ry2 = ry * ry;
    float den = rx2 * y1p * y1p + ry2 * x1p * x1p;
    float num = rx2 * ry2 - den;
    float co = den > 1e-12f ? f_sqrt(f_max(num, 0.0f) / den) : 0.0f;
    if (large_arc == sweep) co = -co;
    float cxp = co * rx * y1p / ry, cyp = -co * ry * x1p / rx;
    float cx = cp * cxp - sp * cyp + (x0 + x) * 0.5f;
    float cy = sp * cxp + cp * cyp + (y0 + y) * 0.5f;
    float th1 = zp_atan2f((y1p - cyp) / ry, (x1p - cxp) / rx);
    float th2 = zp_atan2f((-y1p - cyp) / ry, (-x1p - cxp) / rx);
    float dth = th2 - th1;
    if (!sweep && dth > 0) dth -= 2 * ZP_PI;
    else if (sweep && dth < 0) dth += 2 * ZP_PI;
    int n = (int)(f_abs(dth) / (ZP_PI * 0.5f) - 1e-3f) + 1;
    float dl = dth / (float)n;
    float tk = (4.0f / 3.0f) * (zp_sinf(dl * 0.25f) / zp_cosf(dl * 0.25f));
    float a1 = th1;
    for (int i = 0; i < n; i++) {
        float a2 = a1 + dl;
        float c1 = zp_cosf(a1), s1 = zp_sinf(a1), c2 = zp_cosf(a2), s2 = zp_sinf(a2);
        float u1x = c1 - tk * s1, u1y = s1 + tk * c1;
        float u2x = c2 + tk * s2, u2y = s2 - tk * c2;
        float ex = (i == n - 1) ? x : cx + rx * c2 * cp - ry * s2 * sp;
        float ey = (i == n - 1) ? y : cy + rx * c2 * sp + ry * s2 * cp;
        zp_path_cubic_to(p,
            cx + rx * u1x * cp - ry * u1y * sp, cy + rx * u1x * sp + ry * u1y * cp,
            cx + rx * u2x * cp - ry * u2y * sp, cy + rx * u2x * sp + ry * u2y * cp,
            ex, ey);
        a1 = a2;
    }
}

void zp_path_add_ellipse(zp_path_t *p, float cx, float cy, float rx, float ry)
{
    zp_path_move_to(p, cx + rx, cy);
    zp_path_arc_to(p, rx, ry, 0, 0, 1, cx, cy + ry);
    zp_path_arc_to(p, rx, ry, 0, 0, 1, cx - rx, cy);
    zp_path_arc_to(p, rx, ry, 0, 0, 1, cx, cy - ry);
    zp_path_arc_to(p, rx, ry, 0, 0, 1, cx + rx, cy);
    zp_path_close(p);
}

void zp_path_add_rrect(zp_path_t *p, zp_rect_t b, zp_radii_t rad)
{
    float m = f_min(b.w, b.h) * 0.5f;
    float tl = f_clamp(rad.tl, 0, m), tr = f_clamp(rad.tr, 0, m);
    float br = f_clamp(rad.br, 0, m), bl = f_clamp(rad.bl, 0, m);
    float x1 = b.x + b.w, y1 = b.y + b.h;
    zp_path_move_to(p, b.x + tl, b.y);
    zp_path_line_to(p, x1 - tr, b.y);
    if (tr > 0) zp_path_arc_to(p, tr, tr, 0, 0, 1, x1, b.y + tr);
    zp_path_line_to(p, x1, y1 - br);
    if (br > 0) zp_path_arc_to(p, br, br, 0, 0, 1, x1 - br, y1);
    zp_path_line_to(p, b.x + bl, y1);
    if (bl > 0) zp_path_arc_to(p, bl, bl, 0, 0, 1, b.x, y1 - bl);
    zp_path_line_to(p, b.x, b.y + tl);
    if (tl > 0) zp_path_arc_to(p, tl, tl, 0, 0, 1, b.x + tl, b.y);
    zp_path_close(p);
}

/* ------------------------------------------------------------------ */
/* SVG path data parser                                                */
/* ------------------------------------------------------------------ */

static const char *skip_sep(const char *s)
{
    while (*s == ' ' || *s == ',' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    return s;
}

static int parse_num(const char **sp, float *out)
{
    const char *s = skip_sep(*sp);
    float sign = 1.0f, v = 0.0f;
    int digits = 0;
    if (*s == '+') s++;
    else if (*s == '-') { sign = -1.0f; s++; }
    while (*s >= '0' && *s <= '9') { v = v * 10.0f + (float)(*s - '0'); s++; digits++; }
    if (*s == '.') {
        float f = 0.1f;
        s++;
        while (*s >= '0' && *s <= '9') { v += f * (float)(*s - '0'); f *= 0.1f; s++; digits++; }
    }
    if (!digits) return 0;
    if ((*s == 'e' || *s == 'E') && (s[1] == '-' || s[1] == '+' || (s[1] >= '0' && s[1] <= '9'))) {
        const char *q = s + 1;
        int es = 1, ev = 0;
        if (*q == '-') { es = -1; q++; } else if (*q == '+') q++;
        if (*q >= '0' && *q <= '9') {
            while (*q >= '0' && *q <= '9') { ev = ev * 10 + (*q - '0'); q++; }
            if (ev > 38) ev = 38;
            while (ev--) v = es > 0 ? v * 10.0f : v * 0.1f;
            s = q;
        }
    }
    *out = sign * v;
    *sp = s;
    return 1;
}

static int parse_flag(const char **sp, int *out)
{
    const char *s = skip_sep(*sp);
    if (*s != '0' && *s != '1') return 0;
    *out = *s - '0';
    *sp = s + 1;
    return 1;
}

int zp_path_from_svg(zp_path_t *p, const char *d)
{
    const char *s = d;
    char cmd = 0, prev = 0;
    float cx = p->cx, cy = p->cy, sx = p->sx, sy = p->sy;
    float lcx = 0, lcy = 0;           /* last control point */
    int first = 1;
    while (1) {
        s = skip_sep(s);
        if (!*s) break;
        if ((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z')) {
            cmd = *s++;
            if (first && cmd != 'M' && cmd != 'm') return -1;
        } else if (!cmd) {
            return -1;
        } else if (cmd == 'Z' || cmd == 'z') {
            return -1;
        }
        first = 0;
        int rel = cmd >= 'a';
        char C = (char)(rel ? cmd - 32 : cmd);
        float v[7];
        int cur_cmd = C;
        float ox = rel ? cx : 0, oy = rel ? cy : 0;
        if (C == 'Z') {
            zp_path_close(p);
            cx = sx; cy = sy; prev = 'Z';
            continue;
        }
        switch (C) {
        case 'M':
            if (!parse_num(&s, &v[0]) || !parse_num(&s, &v[1])) return -1;
            cx = ox + v[0]; cy = oy + v[1]; sx = cx; sy = cy;
            zp_path_move_to(p, cx, cy);
            cmd = rel ? 'l' : 'L';      /* implicit lineto */
            break;
        case 'L':
            if (!parse_num(&s, &v[0]) || !parse_num(&s, &v[1])) return -1;
            cx = ox + v[0]; cy = oy + v[1];
            zp_path_line_to(p, cx, cy);
            break;
        case 'H':
            if (!parse_num(&s, &v[0])) return -1;
            cx = ox + v[0];
            zp_path_line_to(p, cx, cy);
            break;
        case 'V':
            if (!parse_num(&s, &v[0])) return -1;
            cy = oy + v[0];
            zp_path_line_to(p, cx, cy);
            break;
        case 'C':
            for (int i = 0; i < 6; i++) if (!parse_num(&s, &v[i])) return -1;
            zp_path_cubic_to(p, ox + v[0], oy + v[1], ox + v[2], oy + v[3], ox + v[4], oy + v[5]);
            lcx = ox + v[2]; lcy = oy + v[3]; cx = ox + v[4]; cy = oy + v[5];
            break;
        case 'S': {
            for (int i = 0; i < 4; i++) if (!parse_num(&s, &v[i])) return -1;
            float c1x = cx, c1y = cy;
            if (prev == 'C' || prev == 'S') { c1x = 2 * cx - lcx; c1y = 2 * cy - lcy; }
            zp_path_cubic_to(p, c1x, c1y, ox + v[0], oy + v[1], ox + v[2], oy + v[3]);
            lcx = ox + v[0]; lcy = oy + v[1]; cx = ox + v[2]; cy = oy + v[3];
            break;
        }
        case 'Q':
            for (int i = 0; i < 4; i++) if (!parse_num(&s, &v[i])) return -1;
            zp_path_quad_to(p, ox + v[0], oy + v[1], ox + v[2], oy + v[3]);
            lcx = ox + v[0]; lcy = oy + v[1]; cx = ox + v[2]; cy = oy + v[3];
            break;
        case 'T': {
            for (int i = 0; i < 2; i++) if (!parse_num(&s, &v[i])) return -1;
            float c1x = cx, c1y = cy;
            if (prev == 'Q' || prev == 'T') { c1x = 2 * cx - lcx; c1y = 2 * cy - lcy; }
            zp_path_quad_to(p, c1x, c1y, ox + v[0], oy + v[1]);
            lcx = c1x; lcy = c1y; cx = ox + v[0]; cy = oy + v[1];
            break;
        }
        case 'A': {
            int fa, fs;
            if (!parse_num(&s, &v[0]) || !parse_num(&s, &v[1]) || !parse_num(&s, &v[2]) ||
                !parse_flag(&s, &fa) || !parse_flag(&s, &fs) ||
                !parse_num(&s, &v[3]) || !parse_num(&s, &v[4])) return -1;
            cx = ox + v[3]; cy = oy + v[4];
            zp_path_arc_to(p, v[0], v[1], v[2], fa, fs, cx, cy);
            break;
        }
        default:
            return -1;
        }
        prev = (char)cur_cmd;
        if (prev == 'M') prev = 'L';
        p->cx = cx; p->cy = cy;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Flattening                                                          */
/* ------------------------------------------------------------------ */

typedef struct {
    float *pts;                 /* x,y pairs */
    int np, cap;
    int *start;                 /* contour start indices */
    uint8_t *closed;
    int nc, capc;
    int oom;
} poly_t;

static void poly_free(poly_t *q)
{
    if (q->pts) free(q->pts);
    if (q->start) free(q->start);
    if (q->closed) free(q->closed);
    memset(q, 0, sizeof(*q));
}

static void poly_add_pt(poly_t *q, float x, float y)
{
    if (q->oom) return;
    if (q->np >= ZP_MAX_POINTS) { q->oom = 1; return; }
    if (q->np + 1 > q->cap) {
        int nc = q->cap ? q->cap * 2 : 256;
        float *n = (float *)realloc(q->pts, (size_t)nc * 2 * sizeof(float));
        if (!n) { q->oom = 1; return; }
        q->pts = n; q->cap = nc;
    }
    /* keep coordinates in a range where int conversion is safe */
    x = f_clamp(x, -30000.0f, 30000.0f);
    y = f_clamp(y, -30000.0f, 30000.0f);
    q->pts[q->np * 2] = x; q->pts[q->np * 2 + 1] = y;
    q->np++;
}

static void poly_begin(poly_t *q, int closed)
{
    if (q->oom) return;
    if (q->nc + 1 > q->capc) {
        int nc = q->capc ? q->capc * 2 : 16;
        int *s = (int *)realloc(q->start, (size_t)nc * sizeof(int));
        if (!s) { q->oom = 1; return; }
        q->start = s;
        uint8_t *c = (uint8_t *)realloc(q->closed, (size_t)nc);
        if (!c) { q->oom = 1; return; }
        q->closed = c; q->capc = nc;
    }
    q->start[q->nc] = q->np;
    q->closed[q->nc] = (uint8_t)closed;
    q->nc++;
}

static inline void xf(const zp_matrix_t *m, float x, float y, float *ox, float *oy)
{
    *ox = m->a * x + m->c * y + m->e;
    *oy = m->b * x + m->d * y + m->f;
}

static int seg_count(float dev, float tol)
{
    int n = (int)f_sqrt(dev / tol) + 1;
    return n > 100 ? 100 : n;
}

static void flatten(const zp_path_t *p, const zp_matrix_t *m, poly_t *out)
{
    const float *pt = p->pt;
    float cx = 0, cy = 0, sx = 0, sy = 0;
    int open = 0;
    for (int i = 0; i < p->ncmd && !out->oom; i++) {
        float a[6];
        switch (p->cmd[i]) {
        case C_MOVE:
            xf(m, pt[0], pt[1], &cx, &cy); pt += 2;
            sx = cx; sy = cy;
            poly_begin(out, 0);
            poly_add_pt(out, cx, cy);
            open = 1;
            break;
        case C_LINE:
            xf(m, pt[0], pt[1], &cx, &cy); pt += 2;
            poly_add_pt(out, cx, cy);
            break;
        case C_QUAD: {
            xf(m, pt[0], pt[1], &a[0], &a[1]);
            xf(m, pt[2], pt[3], &a[2], &a[3]); pt += 4;
            float ddx = cx - 2 * a[0] + a[2], ddy = cy - 2 * a[1] + a[3];
            int n = seg_count(f_sqrt(ddx * ddx + ddy * ddy) * 0.25f, 0.05f);
            for (int k = 1; k <= n; k++) {
                float u = (float)k / (float)n, v = 1 - u;
                poly_add_pt(out, v * v * cx + 2 * u * v * a[0] + u * u * a[2],
                                 v * v * cy + 2 * u * v * a[1] + u * u * a[3]);
            }
            cx = a[2]; cy = a[3];
            break;
        }
        case C_CUBIC: {
            xf(m, pt[0], pt[1], &a[0], &a[1]);
            xf(m, pt[2], pt[3], &a[2], &a[3]);
            xf(m, pt[4], pt[5], &a[4], &a[5]); pt += 6;
            float d1x = cx - 2 * a[0] + a[2], d1y = cy - 2 * a[1] + a[3];
            float d2x = a[0] - 2 * a[2] + a[4], d2y = a[1] - 2 * a[3] + a[5];
            float dd = f_max(d1x * d1x + d1y * d1y, d2x * d2x + d2y * d2y);
            int n = seg_count(f_sqrt(dd) * 0.75f, 0.05f);
            for (int k = 1; k <= n; k++) {
                float u = (float)k / (float)n, v = 1 - u;
                float b0 = v * v * v, b1 = 3 * v * v * u, b2 = 3 * v * u * u, b3 = u * u * u;
                poly_add_pt(out, b0 * cx + b1 * a[0] + b2 * a[2] + b3 * a[4],
                                 b0 * cy + b1 * a[1] + b2 * a[3] + b3 * a[5]);
            }
            cx = a[4]; cy = a[5];
            break;
        }
        case C_CLOSE:
            if (open && out->nc > 0) out->closed[out->nc - 1] = 1;
            cx = sx; cy = sy;
            /* a following drawing command starts a new subpath at the start */
            if (i + 1 < p->ncmd && p->cmd[i + 1] != C_MOVE) {
                poly_begin(out, 0);
                poly_add_pt(out, cx, cy);
            }
            break;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Scanline polygon rasteriser (16 sub-scanlines, exact x coverage)    */
/* ------------------------------------------------------------------ */

typedef struct { float y0, y1, x0, dxdy; int dir; } edge_t;
typedef struct { float x; int dir; } cross_t;

static void sort_edges(edge_t *e, int n)
{
    static const int gaps[] = { 701, 301, 132, 57, 23, 10, 4, 1 };
    for (int g = 0; g < 8; g++) {
        int gap = gaps[g];
        if (gap >= n) continue;
        for (int i = gap; i < n; i++) {
            edge_t tmp = e[i];
            int j = i;
            while (j >= gap && e[j - gap].y0 > tmp.y0) { e[j] = e[j - gap]; j -= gap; }
            e[j] = tmp;
        }
    }
}

static void raster_poly(const zp_target_t *t, const poly_t *q, int evenodd,
                        const zp_paint_t *paint)
{
    if (q->np < 3 || q->nc < 1) return;
    int ne = 0;
    for (int c = 0; c < q->nc; c++) {
        int s = q->start[c], e = (c + 1 < q->nc) ? q->start[c + 1] : q->np;
        if (e - s >= 2) ne += e - s;
    }
    if (ne < 2) return;
    edge_t *edges = (edge_t *)malloc((size_t)ne * sizeof(edge_t));
    if (!edges) return;
    float minx = 1e30f, maxx = -1e30f, miny = 1e30f, maxy = -1e30f;
    int n = 0;
    for (int c = 0; c < q->nc; c++) {
        int s = q->start[c], e = (c + 1 < q->nc) ? q->start[c + 1] : q->np;
        if (e - s < 2) continue;
        for (int i = s; i < e; i++) {
            int j = (i + 1 < e) ? i + 1 : s;
            float ax = q->pts[i * 2], ay = q->pts[i * 2 + 1];
            float bx = q->pts[j * 2], by = q->pts[j * 2 + 1];
            minx = f_min(minx, ax); maxx = f_max(maxx, ax);
            miny = f_min(miny, ay); maxy = f_max(maxy, ay);
            if (ay == by) continue;
            edge_t *ed = &edges[n++];
            if (ay < by) { ed->y0 = ay; ed->y1 = by; ed->x0 = ax; ed->dir = 1; ed->dxdy = (bx - ax) / (by - ay); }
            else { ed->y0 = by; ed->y1 = ay; ed->x0 = bx; ed->dir = -1; ed->dxdy = (ax - bx) / (ay - by); }
        }
    }
    int xbase = i_max(t->clip_x0, f_floor_i(minx));
    int xend = i_min(t->clip_x1, f_ceil_i(maxx));
    int ya = i_max(t->clip_y0, f_floor_i(miny)), yb = i_min(t->clip_y1, f_ceil_i(maxy));
    int wid = xend - xbase;
    if (n < 2 || wid <= 0 || yb <= ya) { free(edges); return; }
    sort_edges(edges, n);

    size_t fsz = (size_t)(wid + 2) * sizeof(float);
    size_t total = fsz * 2 + (size_t)wid + 8 + (size_t)n * sizeof(int) + (size_t)n * sizeof(cross_t);
    uint8_t *blk = (uint8_t *)malloc(total);
    if (!blk) { free(edges); return; }
    float *acc = (float *)blk;
    float *diff = (float *)(blk + fsz);
    uint8_t *cov = blk + fsz * 2;
    int *active = (int *)(blk + fsz * 2 + (((size_t)wid + 8 + 3) & ~(size_t)3));
    cross_t *cr = (cross_t *)(active + n);
    memset(acc, 0, fsz * 2);

    int next = 0, na = 0;
    const float inv_ss = 1.0f / (float)ZP_SUBSCAN;
    for (int y = ya; y < yb; y++) {
        int rmin = wid, rmax = -1;
        for (int ss = 0; ss < ZP_SUBSCAN; ss++) {
            float sy = (float)y + ((float)ss + 0.5f) * inv_ss;
            while (next < n && edges[next].y0 <= sy) active[na++] = next++;
            int nk = 0, nc = 0;
            for (int k = 0; k < na; k++) {
                const edge_t *e = &edges[active[k]];
                if (e->y1 <= sy) continue;
                active[nk++] = active[k];
                float x = e->x0 + (sy - e->y0) * e->dxdy;
                int j = nc++;
                while (j > 0 && cr[j - 1].x > x) { cr[j] = cr[j - 1]; j--; }
                cr[j].x = x; cr[j].dir = e->dir;
            }
            na = nk;
            int wind = 0, in = 0;
            float xs = 0;
            for (int k = 0; k < nc; k++) {
                int now;
                if (evenodd) { wind++; now = wind & 1; }
                else { wind += cr[k].dir; now = wind != 0; }
                if (now && !in) { xs = cr[k].x; in = 1; continue; }
                if (now || !in) continue;
                in = 0;
                float xa_ = xs - (float)xbase, xb_ = cr[k].x - (float)xbase;
                if (xb_ <= 0 || xa_ >= (float)wid) continue;
                if (xa_ < 0) xa_ = 0;
                if (xb_ > (float)wid) xb_ = (float)wid;
                int ia = (int)xa_, ib = (int)xb_;
                if (ia < rmin) rmin = ia;
                if (ib > rmax) rmax = ib;
                if (ia == ib) acc[ia] += xb_ - xa_;
                else {
                    acc[ia] += (float)(ia + 1) - xa_;
                    acc[ib] += xb_ - (float)ib;
                    diff[ia + 1] += 1.0f;
                    diff[ib] -= 1.0f;
                }
            }
        }
        if (rmax >= 0) {
            int rc = rmax >= wid ? wid - 1 : rmax;
            float run = 0;
            const float scale = 255.0f * inv_ss;
            for (int i = 0; i < rmin; i++) run += diff[i];
            for (int i = rmin; i <= rmax; i++) {
                run += diff[i];
                if (i <= rc) {
                    float c = (acc[i] + run) * scale + 0.5f;
                    cov[i] = c >= 255.0f ? 255 : (c <= 0 ? 0 : (uint8_t)c);
                }
                acc[i] = 0; diff[i] = 0;
            }
            if (rc >= rmin) paint_row(t, paint, y, xbase + rmin, rc - rmin + 1, cov + rmin);
        }
    }
    free(blk);
    free(edges);
}

void zp_fill_path(zp_target_t *t, const zp_path_t *p, const zp_matrix_t *m,
                  int rule, const zp_paint_t *paint)
{
    zp_matrix_t id = zp_matrix_identity();
    poly_t q;
    memset(&q, 0, sizeof(q));
    if (!p->ncmd || !t->px) return;
    flatten(p, m ? m : &id, &q);
    if (!q.oom) raster_poly(t, &q, rule == ZP_EVENODD, paint);
    poly_free(&q);
}

/* ------------------------------------------------------------------ */
/* Stroker: union of per-segment quads, joins and caps (all positively */
/* oriented, filled nonzero)                                           */
/* ------------------------------------------------------------------ */

static void emit_poly(poly_t *o, const float *v, int n)
{
    float area = 0;
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        area += v[i * 2] * v[j * 2 + 1] - v[j * 2] * v[i * 2 + 1];
    }
    if (area == 0) return;
    poly_begin(o, 1);
    if (area > 0) for (int i = 0; i < n; i++) poly_add_pt(o, v[i * 2], v[i * 2 + 1]);
    else for (int i = n - 1; i >= 0; i--) poly_add_pt(o, v[i * 2], v[i * 2 + 1]);
}

static void emit_tri(poly_t *o, float ax, float ay, float bx, float by, float cx, float cy)
{
    float v[6] = { ax, ay, bx, by, cx, cy };
    emit_poly(o, v, 3);
}

static void emit_quad(poly_t *o, float ax, float ay, float bx, float by,
                      float cx, float cy, float dx, float dy)
{
    float v[8] = { ax, ay, bx, by, cx, cy, dx, dy };
    emit_poly(o, v, 4);
}

/* Fan of a circular sector around P: starts at P + hw*n0, rotated by total
 * angle `ang` (signed) in steps.  include_center adds P as first vertex. */
static void emit_arc_fan(poly_t *o, float px, float py, float hw, float n0x, float n0y,
                         float ang, int center)
{
    float step = 2.0f * f_sqrt(2.0f * 0.02f / f_max(hw, 0.05f));
    if (step > 1.0f) step = 1.0f;
    if (step < 0.08f) step = 0.08f;
    int steps = (int)(f_abs(ang) / step) + 1;
    if (steps > 64) steps = 64;
    float da = ang / (float)steps;
    float cs = zp_cosf(da), sn = zp_sinf(da);
    float v[2 * 70];
    int n = 0;
    if (center) { v[n++] = px; v[n++] = py; }
    float x = n0x, y = n0y;
    for (int i = 0; i <= steps; i++) {
        v[n++] = px + hw * x; v[n++] = py + hw * y;
        float nx = x * cs - y * sn, ny = x * sn + y * cs;
        x = nx; y = ny;
    }
    emit_poly(o, v, n / 2);
}

static void stroke_contour(poly_t *o, const float *pts, int np, int closed,
                           float hw, int cap, int join, float miter)
{
    /* de-duplicate consecutive points */
    float *p = (float *)malloc((size_t)np * 2 * sizeof(float));
    if (!p) { o->oom = 1; return; }
    int m = 0;
    for (int i = 0; i < np; i++) {
        float x = pts[i * 2], y = pts[i * 2 + 1];
        if (m > 0) {
            float dx = x - p[(m - 1) * 2], dy = y - p[(m - 1) * 2 + 1];
            if (dx * dx + dy * dy < 1e-8f) continue;
        }
        p[m * 2] = x; p[m * 2 + 1] = y; m++;
    }
    if (closed && m > 1) {
        float dx = p[0] - p[(m - 1) * 2], dy = p[1] - p[(m - 1) * 2 + 1];
        if (dx * dx + dy * dy < 1e-8f) m--;
    }
    if (m == 0) { free(p); return; }
    if (m == 1) {
        if (cap == ZP_CAP_ROUND) emit_arc_fan(o, p[0], p[1], hw, 1, 0, 2 * ZP_PI, 0);
        else if (cap == ZP_CAP_SQUARE)
            emit_quad(o, p[0] - hw, p[1] - hw, p[0] + hw, p[1] - hw, p[0] + hw, p[1] + hw, p[0] - hw, p[1] + hw);
        free(p);
        return;
    }
    int nseg = closed ? m : m - 1;
    float *dir = (float *)malloc((size_t)nseg * 2 * sizeof(float));
    if (!dir) { free(p); o->oom = 1; return; }
    for (int i = 0; i < nseg; i++) {
        int j = (i + 1) % m;
        float dx = p[j * 2] - p[i * 2], dy = p[j * 2 + 1] - p[i * 2 + 1];
        float l = f_sqrt(dx * dx + dy * dy);
        dir[i * 2] = dx / l; dir[i * 2 + 1] = dy / l;
    }
    for (int i = 0; i < nseg; i++) {
        int j = (i + 1) % m;
        float nx = -dir[i * 2 + 1] * hw, ny = dir[i * 2] * hw;
        emit_quad(o, p[i * 2] + nx, p[i * 2 + 1] + ny, p[j * 2] + nx, p[j * 2 + 1] + ny,
                     p[j * 2] - nx, p[j * 2 + 1] - ny, p[i * 2] - nx, p[i * 2 + 1] - ny);
    }
    int v0 = closed ? 0 : 1, v1 = closed ? m : m - 1;
    for (int i = v0; i < v1; i++) {
        int pi = closed ? (i + m - 1) % m : i - 1;
        float d0x = dir[pi * 2], d0y = dir[pi * 2 + 1], d1x = dir[(i % nseg) * 2], d1y = dir[(i % nseg) * 2 + 1];
        float cross = d0x * d1y - d0y * d1x, dot = d0x * d1x + d0y * d1y;
        if (f_abs(cross) < 1e-5f && dot > 0) continue;
        float sg = cross > 0 ? -1.0f : 1.0f;
        float n0x = -d0y * sg, n0y = d0x * sg, n1x = -d1y * sg, n1y = d1x * sg;
        float px = p[i * 2], py = p[i * 2 + 1];
        if (join == ZP_JOIN_ROUND && (1.0f - dot) >= 0.12f / f_max(hw, 0.05f)) {
            float ang = zp_atan2f(cross, dot);
            emit_arc_fan(o, px, py, hw, n0x, n0y, ang, 1);
            continue;
        }
        if (join == ZP_JOIN_MITER && dot > -0.999f && 2.0f / (1.0f + dot) <= miter * miter) {
            float k = hw / (1.0f + dot);
            emit_quad(o, px, py, px + hw * n0x, py + hw * n0y,
                         px + k * (n0x + n1x), py + k * (n0y + n1y), px + hw * n1x, py + hw * n1y);
            continue;
        }
        emit_tri(o, px, py, px + hw * n0x, py + hw * n0y, px + hw * n1x, py + hw * n1y);
    }
    if (!closed && cap != ZP_CAP_BUTT) {
        for (int e = 0; e < 2; e++) {
            float px, py, dx, dy;
            if (e == 0) { px = p[0]; py = p[1]; dx = -dir[0]; dy = -dir[1]; }
            else { px = p[(m - 1) * 2]; py = p[(m - 1) * 2 + 1]; dx = dir[(nseg - 1) * 2]; dy = dir[(nseg - 1) * 2 + 1]; }
            float nx = -dy, ny = dx;
            if (cap == ZP_CAP_SQUARE)
                emit_quad(o, px + hw * nx, py + hw * ny, px + hw * (nx + dx), py + hw * (ny + dy),
                             px + hw * (dx - nx), py + hw * (dy - ny), px - hw * nx, py - hw * ny);
            else
                emit_arc_fan(o, px, py, hw, nx, ny, -ZP_PI, 0);
        }
    }
    free(dir);
    free(p);
}

void zp_stroke_path(zp_target_t *t, const zp_path_t *p, const zp_matrix_t *m,
                    const zp_stroke_t *st, const zp_paint_t *paint)
{
    zp_matrix_t id = zp_matrix_identity();
    if (!m) m = &id;
    if (!p->ncmd || !t->px || st->width <= 0) return;
    float det = f_abs(m->a * m->d - m->b * m->c);
    float hw = st->width * f_sqrt(det) * 0.5f;
    if (hw <= 0) return;
    poly_t flat, out;
    memset(&flat, 0, sizeof(flat));
    memset(&out, 0, sizeof(out));
    flatten(p, m, &flat);
    float miter = st->miter_limit > 1.0f ? st->miter_limit : 4.0f;
    for (int c = 0; c < flat.nc && !flat.oom && !out.oom; c++) {
        int s = flat.start[c], e = (c + 1 < flat.nc) ? flat.start[c + 1] : flat.np;
        if (e - s < 1) continue;
        stroke_contour(&out, flat.pts + s * 2, e - s, flat.closed[c], hw, st->cap, st->join, miter);
    }
    if (!out.oom) raster_poly(t, &out, 0, paint);
    poly_free(&flat);
    poly_free(&out);
}

int zp_draw_svg_icon(zp_target_t *t, const char *d, float x, float y, float size,
                     uint32_t fill, uint32_t stroke, float stroke_w)
{
    zp_path_t path;
    zp_path_init(&path);
    int rc = zp_path_from_svg(&path, d);
    zp_matrix_t m = zp_matrix_scale_translate(size / 24.0f, x, y);
    zp_paint_t pa;
    if ((fill >> 24) != 0) {
        zp_paint_solid(&pa, fill);
        zp_fill_path(t, &path, &m, ZP_NONZERO, &pa);
    }
    if ((stroke >> 24) != 0 && stroke_w > 0) {
        zp_stroke_t st = { stroke_w, ZP_CAP_ROUND, ZP_JOIN_ROUND, 4.0f };
        zp_paint_solid(&pa, stroke);
        zp_stroke_path(t, &path, &m, &st, &pa);
    }
    zp_path_free(&path);
    return rc;
}
