/*
 * SPDX-License-Identifier: MIT
 *
 * ZarqaaOS ZR software rasterizer. Mirrors the VirGL pipeline in zr.c:
 *   - clip space is GL-style; NDC y = -1 is the top screen row (zr_draw_rect)
 *   - viewport depth = z * 0.5 + 0.5, clear depth 1.0, MVP pipeline tests LESS
 *   - blend: straight alpha "over" (SRC_ALPHA, INV_SRC_ALPHA; alpha ONE, INV)
 *   - textured: bilinear, clamp-to-edge, multiplied by the tint constant
 * Triangles use edge functions with the top-left fill rule (no double blend
 * on shared edges), perspective-correct UVs and near-plane clipping.
 */

#include "zr_soft.h"
#include "kernel/pmm.h"
#include "gui/zml_smart_renderer.h"
#include "zarqaa/string.h"

extern uint64_t hhdm_offset;
extern void kprintf(const char *fmt, ...);
extern void *kmalloc(size_t size);
extern void kfree(void *ptr);
extern uint32_t *fb_get_backbuffer(void);
extern int fb_get_pitch(void);
extern void fb_present_rect(int x, int y, int w, int h);
extern void dirty_rect_add(int x, int y, int w, int h);
extern uint64_t pit_get_ticks(void);
extern uint32_t pit_get_frequency(void);

#define ZRS_MAX_VIEWS   256u
#define ZRS_VIEW_BASE   1000u
#define ZRS_PRIM_LINES  1u
#define ZRS_PRIM_TRIS   4u

typedef struct { float x, y, z, w, u, v; } cvert_t;        /* clip space */
typedef struct { float x, y, z, iw, uw, vw; } svert_t;     /* screen space */

static uint32_t *rt;            /* color target = 2D backbuffer (ARGB) */
static uint32_t  rt_stride;     /* in pixels */
static int       W, H;
static float    *depth;
static uint64_t  depth_phys;
static uint32_t  depth_pages;

static int       pipe = ZRS_PIPE_SOLID;
static uint32_t  zrs_rgba = 0xFFFFFFFFu;
static zr_texture_t *bound_tex;
static float     mvp[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
static int       sc_x0, sc_y0, sc_x1, sc_y1;
static zr_texture_t *views[ZRS_MAX_VIEWS];

static inline float fminf_(float a, float b) { return a < b ? a : b; }
static inline float fmaxf_(float a, float b) { return a > b ? a : b; }
static inline int ifloor(float f) { int i = (int)f; return (f < (float)i) ? i - 1 : i; }

bool zrs_init(uint32_t width, uint32_t height) {
    rt = fb_get_backbuffer();
    int pitch = fb_get_pitch();
    if (!rt || pitch < (int)(width * 4u) || (pitch & 3)) return false;
    rt_stride = (uint32_t)pitch / 4u;
    W = (int)width;
    H = (int)height;

    uint64_t bytes = (uint64_t)width * height * sizeof(float);
    depth_pages = (uint32_t)((bytes + PAGE_SIZE - 1) / PAGE_SIZE);
    depth_phys = pmm_alloc_blocks(depth_pages);
    if (!depth_phys) return false;
    depth = (float *)(depth_phys + hhdm_offset);
    for (uint64_t i = 0; i < (uint64_t)width * height; i++) depth[i] = 1.0f;

    sc_x0 = 0; sc_y0 = 0; sc_x1 = W; sc_y1 = H;
    kprintf("ZR: software rasterizer ready (%dx%d, CPU backend)\n", W, H);
    return true;
}

uint32_t *zrs_color_buffer(void) { return rt; }
uint32_t  zrs_stride(void) { return rt_stride; }

void zrs_bind(int pipeline) { pipe = pipeline; }
void zrs_set_color(uint32_t argb) { zrs_rgba = argb; }

void zrs_set_texture(uint32_t view_handle) {
    uint32_t i = view_handle - ZRS_VIEW_BASE;
    bound_tex = (view_handle >= ZRS_VIEW_BASE && i < ZRS_MAX_VIEWS) ? views[i] : NULL;
}

void zrs_set_scissor(int x0, int y0, int x1, int y1) {
    sc_x0 = x0 < 0 ? 0 : x0;  sc_y0 = y0 < 0 ? 0 : y0;
    sc_x1 = x1 > W ? W : x1;  sc_y1 = y1 > H ? H : y1;
}

void zrs_set_constants(uint32_t stage, uint32_t slot, const float *v, uint32_t nvec4) {
    /* Only the MVP vertex shader reads constants (CONST[0..3] = matrix rows). */
    if (stage != 0 || slot != 0 || nvec4 < 4) return;
    memcpy(mvp, v, sizeof(mvp));
}

void zrs_clear(uint32_t argb) {
    /* Like gallium's clear: whole target, ignores scissor. */
    for (int y = 0; y < H; y++) {
        uint32_t *row = rt + (size_t)y * rt_stride;
        for (int x = 0; x < W; x++) row[x] = argb;
    }
    for (size_t i = 0; i < (size_t)W * H; i++) depth[i] = 1.0f;
}

/* ── Shading ─────────────────────────────────────────────────────────── */

static inline uint32_t blend_over(uint32_t dst, uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
    if (a >= 255u) return 0xFF000000u | (r << 16) | (g << 8) | b;
    uint32_t ia = 255u - a;
    uint32_t dr = (dst >> 16) & 0xFF, dg = (dst >> 8) & 0xFF, db = dst & 0xFF, da = dst >> 24;
    uint32_t orr = (r * a + dr * ia + 127u) / 255u;
    uint32_t og = (g * a + dg * ia + 127u) / 255u;
    uint32_t ob = (b * a + db * ia + 127u) / 255u;
    uint32_t oa = a + (da * ia + 127u) / 255u;
    return (oa << 24) | (orr << 16) | (og << 8) | ob;
}

static uint32_t tex_fetch(const zr_texture_t *t, int x, int y) {
    if (x < 0) x = 0; else if (x >= (int)t->width) x = (int)t->width - 1;
    if (y < 0) y = 0; else if (y >= (int)t->height) y = (int)t->height - 1;
    return t->pixels[(size_t)y * t->width + x];
}

/* Bilinear, clamp-to-edge; returns ARGB. */
static uint32_t tex_sample(const zr_texture_t *t, float u, float v) {
    float fx = u * (float)t->width - 0.5f, fy = v * (float)t->height - 0.5f;
    int x0 = ifloor(fx), y0 = ifloor(fy);
    uint32_t wx = (uint32_t)((fx - (float)x0) * 256.0f), wy = (uint32_t)((fy - (float)y0) * 256.0f);
    if (wx > 256u) wx = 256u;
    if (wy > 256u) wy = 256u;
    uint32_t c00 = tex_fetch(t, x0, y0), c10 = tex_fetch(t, x0 + 1, y0);
    uint32_t c01 = tex_fetch(t, x0, y0 + 1), c11 = tex_fetch(t, x0 + 1, y0 + 1);
    uint32_t out = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        uint32_t a = (c00 >> sh) & 0xFF, b = (c10 >> sh) & 0xFF;
        uint32_t c = (c01 >> sh) & 0xFF, d = (c11 >> sh) & 0xFF;
        uint32_t top = a * (256u - wx) + b * wx, bot = c * (256u - wx) + d * wx;
        uint32_t val = (top * (256u - wy) + bot * wy + 32768u) >> 16;
        out |= (val > 255u ? 255u : val) << sh;
    }
    return out;
}

static inline void shade(int x, int y, float z, float u, float v) {
    size_t di = (size_t)y * W + x;
    if (pipe == ZRS_PIPE_MVP) {
        if (!(z < depth[di])) return;                  /* LESS */
        depth[di] = z;
    }
    uint32_t r = (zrs_rgba >> 16) & 0xFF, g = (zrs_rgba >> 8) & 0xFF;
    uint32_t b = zrs_rgba & 0xFF, a = zrs_rgba >> 24;
    if (pipe == ZRS_PIPE_TEXTURED) {
        if (!bound_tex) return;
        uint32_t t = tex_sample(bound_tex, u, v);
        r = (((t >> 16) & 0xFF) * r + 127u) / 255u;
        g = (((t >> 8) & 0xFF) * g + 127u) / 255u;
        b = ((t & 0xFF) * b + 127u) / 255u;
        a = ((t >> 24) * a + 127u) / 255u;
    }
    if (a == 0) return;
    uint32_t *px = rt + (size_t)y * rt_stride + x;
    *px = blend_over(*px, r, g, b, a);
}

/* ── Geometry ────────────────────────────────────────────────────────── */

static void transform(const float *in, cvert_t *o) {
    if (pipe == ZRS_PIPE_MVP) {
        const float *m = mvp;
        o->x = m[0] * in[0] + m[1] * in[1] + m[2] * in[2] + m[3];
        o->y = m[4] * in[0] + m[5] * in[1] + m[6] * in[2] + m[7];
        o->z = m[8] * in[0] + m[9] * in[1] + m[10] * in[2] + m[11];
        o->w = m[12] * in[0] + m[13] * in[1] + m[14] * in[2] + m[15];
    } else {
        o->x = in[0]; o->y = in[1]; o->z = in[2]; o->w = 1.0f;
    }
    o->u = in[3];
    o->v = in[4];
}

static void to_screen(const cvert_t *c, svert_t *s) {
    float iw = 1.0f / c->w;
    s->x = (c->x * iw + 1.0f) * 0.5f * (float)W;
    s->y = (c->y * iw + 1.0f) * 0.5f * (float)H;
    s->z = c->z * iw * 0.5f + 0.5f;
    s->iw = iw;
    s->uw = c->u * iw;
    s->vw = c->v * iw;
}

static cvert_t lerp_cv(const cvert_t *a, const cvert_t *b, float t) {
    cvert_t r;
    r.x = a->x + (b->x - a->x) * t; r.y = a->y + (b->y - a->y) * t;
    r.z = a->z + (b->z - a->z) * t; r.w = a->w + (b->w - a->w) * t;
    r.u = a->u + (b->u - a->u) * t; r.v = a->v + (b->v - a->v) * t;
    return r;
}

/* Sutherland-Hodgman against d(v) >= 0. */
static int clip_poly(const cvert_t *in, int n, cvert_t *out, int plane) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        const cvert_t *a = &in[i], *b = &in[(i + 1) % n];
        float da = plane ? a->w - 1e-5f : a->z + a->w;
        float db = plane ? b->w - 1e-5f : b->z + b->w;
        if (da >= 0.0f) out[m++] = *a;
        if ((da >= 0.0f) != (db >= 0.0f)) out[m++] = lerp_cv(a, b, da / (da - db));
    }
    return m;
}

static inline bool top_left(const svert_t *a, const svert_t *b) {
    float dx = b->x - a->x, dy = b->y - a->y;
    return dy < 0.0f || (dy == 0.0f && dx > 0.0f);
}

static void raster_tri(svert_t v0, svert_t v1, svert_t v2) {
    float area = (v1.x - v0.x) * (v2.y - v0.y) - (v1.y - v0.y) * (v2.x - v0.x);
    if (area == 0.0f) return;
    if (area < 0.0f) { svert_t t = v1; v1 = v2; v2 = t; area = -area; }

    int minx = ifloor(fminf_(v0.x, fminf_(v1.x, v2.x)));
    int maxx = ifloor(fmaxf_(v0.x, fmaxf_(v1.x, v2.x))) + 1;
    int miny = ifloor(fminf_(v0.y, fminf_(v1.y, v2.y)));
    int maxy = ifloor(fmaxf_(v0.y, fmaxf_(v1.y, v2.y))) + 1;
    if (minx < sc_x0) minx = sc_x0;
    if (miny < sc_y0) miny = sc_y0;
    if (maxx > sc_x1) maxx = sc_x1;
    if (maxy > sc_y1) maxy = sc_y1;
    if (minx >= maxx || miny >= maxy) return;

    /* Edge e_i is opposite vertex i: E(a,b,p) = (b-a) x (p-a). */
    const svert_t *ea[3] = { &v1, &v2, &v0 }, *eb[3] = { &v2, &v0, &v1 };
    float stepx[3], stepy[3], row[3];
    bool tl[3];
    float px = (float)minx + 0.5f, py = (float)miny + 0.5f;
    for (int i = 0; i < 3; i++) {
        float dx = eb[i]->x - ea[i]->x, dy = eb[i]->y - ea[i]->y;
        stepx[i] = -dy;
        stepy[i] = dx;
        row[i] = dx * (py - ea[i]->y) - dy * (px - ea[i]->x);
        tl[i] = top_left(ea[i], eb[i]);
    }
    float inv_area = 1.0f / area;
    bool textured = (pipe == ZRS_PIPE_TEXTURED);

    for (int y = miny; y < maxy; y++) {
        float w0 = row[0], w1 = row[1], w2 = row[2];
        for (int x = minx; x < maxx; x++) {
            bool in0 = w0 > 0.0f || (w0 == 0.0f && tl[0]);
            bool in1 = w1 > 0.0f || (w1 == 0.0f && tl[1]);
            bool in2 = w2 > 0.0f || (w2 == 0.0f && tl[2]);
            if (in0 && in1 && in2) {
                float l0 = w0 * inv_area, l1 = w1 * inv_area, l2 = 1.0f - l0 - l1;
                float z = l0 * v0.z + l1 * v1.z + l2 * v2.z;
                float u = 0.0f, v = 0.0f;
                if (textured) {
                    float iw = l0 * v0.iw + l1 * v1.iw + l2 * v2.iw;
                    float rw = 1.0f / iw;
                    u = (l0 * v0.uw + l1 * v1.uw + l2 * v2.uw) * rw;
                    v = (l0 * v0.vw + l1 * v1.vw + l2 * v2.vw) * rw;
                }
                shade(x, y, z, u, v);
            }
            w0 += stepx[0]; w1 += stepx[1]; w2 += stepx[2];
        }
        row[0] += stepy[0]; row[1] += stepy[1]; row[2] += stepy[2];
    }
}

static void draw_triangle(const float *a, const float *b, const float *c) {
    cvert_t poly[3], t1[8], t2[8];
    transform(a, &poly[0]);
    transform(b, &poly[1]);
    transform(c, &poly[2]);
    int n = clip_poly(poly, 3, t1, 0);      /* near: z >= -w */
    n = clip_poly(t1, n, t2, 1);            /* w > 0 */
    if (n < 3) return;
    svert_t s[8];
    for (int i = 0; i < n; i++) to_screen(&t2[i], &s[i]);
    for (int i = 1; i + 1 < n; i++) raster_tri(s[0], s[i], s[i + 1]);
}

static void draw_line(const float *a, const float *b) {
    cvert_t p, q;
    transform(a, &p);
    transform(b, &q);
    float dp = p.z + p.w, dq = q.z + q.w;
    if (dp < 0.0f && dq < 0.0f) return;
    if (dp < 0.0f) p = lerp_cv(&p, &q, dp / (dp - dq));
    else if (dq < 0.0f) q = lerp_cv(&q, &p, dq / (dq - dp));
    if (p.w <= 1e-5f || q.w <= 1e-5f) return;
    svert_t s0, s1;
    to_screen(&p, &s0);
    to_screen(&q, &s1);
    float dx = s1.x - s0.x, dy = s1.y - s0.y;
    float adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    int steps = (int)(adx > ady ? adx : ady) + 1;
    if (steps > 8 * (W + H)) steps = 8 * (W + H);
    for (int i = 0; i <= steps; i++) {
        float t = (float)i / (float)steps;
        int x = ifloor(s0.x + dx * t), y = ifloor(s0.y + dy * t);
        if (x < sc_x0 || x >= sc_x1 || y < sc_y0 || y >= sc_y1) continue;
        shade(x, y, s0.z + (s1.z - s0.z) * t, 0.0f, 0.0f);
    }
}

void zrs_draw(const float *verts, uint32_t count, uint32_t mode) {
    if (!rt || !verts) return;
    if (mode == ZRS_PRIM_TRIS) {
        for (uint32_t i = 0; i + 2 < count; i += 3)
            draw_triangle(verts + i * 5, verts + (i + 1) * 5, verts + (i + 2) * 5);
    } else if (mode == ZRS_PRIM_LINES) {
        for (uint32_t i = 0; i + 1 < count; i += 2)
            draw_line(verts + i * 5, verts + (i + 1) * 5);
    }
}

void zrs_present(int x, int y, int w, int h) {
    fb_present_rect(x, y, w, h);
}

/* ── Textures ────────────────────────────────────────────────────────── */

zr_texture_t *zrs_texture_create(uint32_t width, uint32_t height, const uint32_t *pixels) {
    uint32_t slot = ZRS_MAX_VIEWS;
    for (uint32_t i = 0; i < ZRS_MAX_VIEWS; i++) if (!views[i]) { slot = i; break; }
    if (slot == ZRS_MAX_VIEWS) return NULL;

    uint64_t bytes = (uint64_t)width * height * 4u;
    zr_texture_t *t = (zr_texture_t *)kmalloc(sizeof(*t));
    if (!t) return NULL;
    memset(t, 0, sizeof(*t));
    t->width = width;
    t->height = height;
    t->allocation_bytes = (uint32_t)bytes;
    t->allocation_pages = (uint32_t)((bytes + PAGE_SIZE - 1) / PAGE_SIZE);
    t->phys = pmm_alloc_blocks(t->allocation_pages);
    if (!t->phys) { kfree(t); return NULL; }
    t->pixels = (uint32_t *)(t->phys + hhdm_offset);
    if (pixels) memcpy(t->pixels, pixels, (size_t)bytes);
    else memset(t->pixels, 0, (size_t)bytes);
    t->view_handle = ZRS_VIEW_BASE + slot;
    views[slot] = t;
    return t;
}

void zrs_texture_destroy(zr_texture_t *t) {
    uint32_t i = t->view_handle - ZRS_VIEW_BASE;
    if (t->view_handle >= ZRS_VIEW_BASE && i < ZRS_MAX_VIEWS && views[i] == t) views[i] = NULL;
    if (bound_tex == t) bound_tex = NULL;
    if (t->phys) pmm_free_blocks(t->phys, t->allocation_pages);
    kfree(t);
}

/* ── Self test (F10 on the software path) ────────────────────────────── */

static uint32_t px_at(int x, int y) { return rt[(size_t)y * rt_stride + x]; }

static bool near_color(uint32_t got, uint32_t want, uint32_t tol) {
    for (int sh = 0; sh < 24; sh += 8) {
        int d = (int)((got >> sh) & 0xFF) - (int)((want >> sh) & 0xFF);
        if (d < 0) d = -d;
        if ((uint32_t)d > tol) return false;
    }
    return true;
}

static int check(const char *name, uint32_t got, uint32_t want, uint32_t tol) {
    bool ok = near_color(got, want, tol);
    kprintf("ZR soft selftest %s: %s got=%08x want=%08x\n", name, ok ? "PASS" : "FAIL", got, want);
    return ok ? 0 : 1;
}

void zrs_selftest(void) {
    if (!rt) { kprintf("ZR soft selftest: not initialized\n"); return; }
    int fails = 0;
    const float full[15] = { -1,-1,0,0,0,  3,-1,0,0,0,  -1,3,0,0,0 };
    int cx = W / 2, cy = H / 2;

    /* 1. clear */
    zrs_clear(0xFFFF00FFu);
    fails += check("clear", px_at(8, 8), 0xFFFF00FFu, 0);

    /* 2. solid full-screen triangle */
    zrs_bind(ZRS_PIPE_SOLID); zrs_set_color(0xFFFF8000u);
    zrs_draw(full, 3, ZRS_PRIM_TRIS);
    fails += check("solid", px_at(8, 8), 0xFFFF8000u, 0);

    /* 3. 50% alpha blend of white over black */
    zrs_clear(0xFF000000u);
    zrs_set_color(0x80FFFFFFu);
    zrs_draw(full, 3, ZRS_PRIM_TRIS);
    fails += check("blend", px_at(cx, cy), 0xFF808080u, 2);

    /* 4. texture orientation: v = 0 is the top row (red|green over blue|white) */
    uint32_t quad[4] = { 0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu, 0xFFFFFFFFu };
    zr_texture_t *t = zrs_texture_create(2, 2, quad);
    if (t) {
        const float q[30] = {
            -1,-1,0, 0,0,   1,-1,0, 1,0,   -1,1,0, 0,1,
             1,-1,0, 1,0,   1, 1,0, 1,1,   -1,1,0, 0,1 };
        zrs_bind(ZRS_PIPE_TEXTURED); zrs_set_color(0xFFFFFFFFu); zrs_set_texture(t->view_handle);
        zrs_draw(q, 6, ZRS_PRIM_TRIS);
        fails += check("tex-tl", px_at(W / 4, H / 4), 0xFFFF0000u, 4);
        fails += check("tex-tr", px_at(3 * W / 4, H / 4), 0xFF00FF00u, 4);
        fails += check("tex-bl", px_at(W / 4, 3 * H / 4), 0xFF0000FFu, 4);
        fails += check("tex-br", px_at(3 * W / 4, 3 * H / 4), 0xFFFFFFFFu, 4);
        zrs_texture_destroy(t);
    } else {
        fails++;
    }

    /* 5. depth: near green drawn first must survive a far red drawn later */
    zrs_clear(0xFF000000u);
    zrs_bind(ZRS_PIPE_MVP);
    const float ident[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    zrs_set_constants(0, 0, ident, 4);
    const float nearq[15] = { -1,-1,-0.5f,0,0,  3,-1,-0.5f,0,0,  -1,3,-0.5f,0,0 };
    const float farq[15]  = { -1,-1, 0.5f,0,0,  3,-1, 0.5f,0,0,  -1,3, 0.5f,0,0 };
    zrs_set_color(0xFF00FF00u); zrs_draw(nearq, 3, ZRS_PRIM_TRIS);
    zrs_set_color(0xFFFF0000u); zrs_draw(farq, 3, ZRS_PRIM_TRIS);
    fails += check("depth", px_at(cx, cy), 0xFF00FF00u, 0);

    /* 6. scissor: only the left half may be painted */
    zrs_clear(0xFF000000u);
    zrs_bind(ZRS_PIPE_SOLID); zrs_set_color(0xFFFFFFFFu);
    zrs_set_scissor(0, 0, W / 2, H);
    zrs_draw(full, 3, ZRS_PRIM_TRIS);
    zrs_set_scissor(0, 0, W, H);
    fails += check("scis-in", px_at(W / 4, cy), 0xFFFFFFFFu, 0);
    fails += check("scis-out", px_at(3 * W / 4, cy), 0xFF000000u, 0);

    /* 7. seam: two 50% triangles sharing a diagonal must not double-blend */
    zrs_clear(0xFF000000u);
    zrs_set_color(0x80FFFFFFu);
    const float two[30] = {
        -1,-1,0,0,0,  1,-1,0,0,0,  -1,1,0,0,0,
         1,-1,0,0,0,  1, 1,0,0,0,  -1,1,0,0,0 };
    zrs_draw(two, 6, ZRS_PRIM_TRIS);
    int seam_bad = 0;
    for (int i = 1; i < H - 1; i++) {
        int x = (int)((float)i * (float)W / (float)H);
        if (x >= 0 && x < W && !near_color(px_at(x, H - 1 - i), 0xFF808080u, 2)) seam_bad++;
    }
    kprintf("ZR soft selftest %s: %s (%d bad pixels on the shared edge)\n",
            "seam", seam_bad ? "FAIL" : "PASS", seam_bad);
    fails += seam_bad ? 1 : 0;

    /* 8. throughput: full-screen textured-free solid fills */
    uint64_t freq = pit_get_frequency(), t0 = pit_get_ticks();
    zrs_set_color(0xFF204060u);
    for (int i = 0; i < 20; i++) zrs_draw(full, 3, ZRS_PRIM_TRIS);
    uint64_t dt = pit_get_ticks() - t0;
    if (freq && dt)
        kprintf("ZR soft selftest fillrate ~%llu Mpix/s (%dx%d x20)\n",
                (unsigned long long)((uint64_t)W * H * 20u * freq / dt / 1000000u), W, H);

    zrs_bind(ZRS_PIPE_SOLID);
    kprintf("ZR soft selftest: %s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
    /* Let the desktop repaint over the test pattern. */
    dirty_rect_add(0, 0, W, H);
    zsr_request_full_redraw(zsr_get_desktop_compositor());
}
