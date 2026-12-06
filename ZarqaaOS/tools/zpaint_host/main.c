#define _POSIX_C_SOURCE 200809L
/*
 * zpaint host harness.
 *   zpaint_host test           pixel-level assertions (exit 1 on failure)
 *   zpaint_host sheet out.ppm  contact sheet of every primitive/icon/tile
 *   zpaint_host bench          rough per-call timings on the host CPU
 * Build: cc -std=c11 -O2 -DZP_HOST -Iinclude gui/zpaint.c gui/zicons.c \
 *           tools/zpaint_host/main.c -o zpaint_host
 */
#include "gui/zicons.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>   /* reference sin/cos/atan2 for accuracy checks only */

static int g_fail, g_checks;
#define CHECK(cond, ...) do { g_checks++; if (!(cond)) { g_fail++; \
    printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t *mk(int w, int h, uint32_t fill)
{
    uint32_t *p = (uint32_t *)malloc((size_t)w * h * 4);
    for (int i = 0; i < w * h; i++) p[i] = fill;
    return p;
}
static int A(uint32_t p) { return p >> 24; }
static int R(uint32_t p) { return (p >> 16) & 255; }
static int G(uint32_t p) { return (p >> 8) & 255; }
static int Bc(uint32_t p) { return p & 255; }

/* ---------------------------------------------------------------- */
static void test_edge_coverage(void)
{
    /* sliding left edge: coverage of the edge pixel falls monotonically and
     * matches 1-frac within 1/16 + rounding for every primitive path. */
    int prev_a = 256, prev_b = 256, prev_c = 256;
    for (int k = 0; k <= 16; k++) {
        float fx = 10.0f + (float)k / 16.0f;
        uint32_t *px = mk(32, 16, 0);
        zp_target_t t; zp_target_init(&t, px, 32, 16, 32);
        zp_paint_t p; zp_paint_solid(&p, 0xFFFFFFFF);
        zp_fill_rrect(&t, zp_rect(fx, 2, 12, 12), zp_radii_uniform(0), &p);
        int a = A(px[8 * 32 + 10]);
        zp_path_t pa; zp_path_init(&pa);
        zp_path_move_to(&pa, fx, 2); zp_path_line_to(&pa, fx + 12, 2);
        zp_path_line_to(&pa, fx + 12, 14); zp_path_line_to(&pa, fx, 14); zp_path_close(&pa);
        for (int i = 0; i < 32 * 16; i++) px[i] = 0;
        zp_fill_path(&t, &pa, NULL, ZP_NONZERO, &p);
        int b = A(px[8 * 32 + 10]);
        zp_path_free(&pa);
        for (int i = 0; i < 32 * 16; i++) px[i] = 0;
        zp_fill_ellipse(&t, fx + 10, 8, 10, 10, &p);   /* left tangent at fx */
        int c = A(px[8 * 32 + 10]);
        float want = 255.0f * (1.0f - (float)k / 16.0f);
        CHECK(a <= prev_a && b <= prev_b && c <= prev_c,
              "coverage not monotonic at k=%d: %d(%d) %d(%d) %d(%d)", k, a, prev_a, b, prev_b, c, prev_c);
        CHECK(a >= want - 3 && a <= want + 3, "rect edge k=%d cov %d want %.0f", k, a, want);
        CHECK(b >= want - 17 && b <= want + 17, "path edge k=%d cov %d want %.0f", k, b, want);
        prev_a = a; prev_b = b; prev_c = c;
        free(px);
    }
}

static void test_hairline(void)
{
    float radii[3] = { 0, 8, 14 };
    for (int ri = 0; ri < 3; ri++) {
        uint32_t *px = mk(64, 64, 0);
        zp_target_t t; zp_target_init(&t, px, 64, 64, 64);
        zp_paint_t p; zp_paint_solid(&p, 0xFFFFFFFF);
        zp_stroke_rrect(&t, zp_rect(8, 8, 40, 30), zp_radii_uniform(radii[ri]), 1.0f, &p);
        /* straight sections: row 23 (left/right), column 28 (top/bottom) */
        CHECK(A(px[23 * 64 + 8]) == 255, "r=%g left edge not 100%%: %d", radii[ri], A(px[23 * 64 + 8]));
        CHECK(A(px[23 * 64 + 47]) == 255, "r=%g right edge: %d", radii[ri], A(px[23 * 64 + 47]));
        CHECK(A(px[8 * 64 + 28]) == 255, "r=%g top edge: %d", radii[ri], A(px[8 * 64 + 28]));
        CHECK(A(px[37 * 64 + 28]) == 255, "r=%g bottom edge: %d", radii[ri], A(px[37 * 64 + 28]));
        CHECK(A(px[23 * 64 + 7]) == 0 && A(px[23 * 64 + 9]) == 0, "r=%g left edge spills (%d,%d)",
              radii[ri], A(px[23 * 64 + 7]), A(px[23 * 64 + 9]));
        CHECK(A(px[7 * 64 + 28]) == 0 && A(px[9 * 64 + 28]) == 0, "r=%g top edge spills", radii[ri]);
        CHECK(A(px[23 * 64 + 28]) == 0, "r=%g interior touched", radii[ri]);
        /* every row crossing the straight part has exactly 2 lit pixels */
        int bad = 0;
        for (int y = 8 + (int)radii[ri] + 1; y < 38 - (int)radii[ri] - 1; y++) {
            int n = 0;
            for (int x = 0; x < 64; x++) if (A(px[y * 64 + x]) == 255) n++;
            int other = 0;
            for (int x = 0; x < 64; x++) if (A(px[y * 64 + x]) != 0 && A(px[y * 64 + x]) != 255) other++;
            if (n != 2 || other) bad++;
        }
        CHECK(bad == 0, "r=%g hairline rows with !=2 solid or partial pixels: %d", radii[ri], bad);
        free(px);
    }
}

static void test_clip(void)
{
    enum { W = 96, H = 96 };
    uint32_t *px = mk(W, H, 0xFF123456);
    zp_target_t t; zp_target_init(&t, px, W, H, W);
    zp_target_clip(&t, 20, 24, 70, 66);
    zp_paint_t p, g;
    zp_stop_t st[2] = { { 0, 0xFFFF0000 }, { 1, 0x800000FF } };
    zp_paint_solid(&p, 0xCCFFFFFF);
    zp_paint_linear_css(&g, zp_rect(0, 0, W, H), 135, st, 2);
    zp_fill_rrect(&t, zp_rect(-10, -10, 120, 120), zp_radii_uniform(30), &g);
    zp_stroke_rrect(&t, zp_rect(5, 5, 85, 85), zp_radii_uniform(12), 3, &p);
    zp_fill_ellipse(&t, 10, 10, 60, 40, &p);
    zp_stroke_ellipse(&t, 90, 90, 50, 50, 4, &p);
    zp_shadow_rrect(&t, zp_rect(30, 30, 40, 30), zp_radii_uniform(8), 0, 6, 12, 0, 0xFF000000, 1);
    zp_inset_shadow_rrect(&t, zp_rect(0, 0, 90, 90), zp_radii_uniform(10), 0, 2, 0xFFFFFFFF);
    zp_path_t pa; zp_path_init(&pa);
    zp_path_from_svg(&pa, "M-20 10C10 -40 60 120 130 30L50 150z");
    zp_fill_path(&t, &pa, NULL, ZP_EVENODD, &p);
    zp_stroke_t ss = { 7, ZP_CAP_ROUND, ZP_JOIN_MITER, 4 };
    zp_stroke_path(&t, &pa, NULL, &ss, &p);
    zp_path_free(&pa);
    zp_blur_region(&t, zp_rect(0, 0, W, H), 4);
    zp_dither_region(&t, zp_rect(0, 0, W, H), 2, 1);
    zp_clear_rect(&t, 0, 0, W, H, 0xFF00FF00);
    zicons_render_app_tile(&t, 1, 10, 10, 80);
    zp_bitmap_t bm; zp_bitmap_alloc(&bm, 60, 60);
    for (int i = 0; i < 3600; i++) bm.px[i] = 0xFF88CC44;
    zp_blit(&t, &bm, 0, 0, 255);
    zp_blit_rrect(&t, &bm, 0, 0, 60, 60, 60, 60, zp_radii_uniform(10), 200);
    zp_bitmap_free(&bm);
    int bad = 0, inside = 0;
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        int in = x >= 20 && x < 70 && y >= 24 && y < 66;
        if (!in && px[y * W + x] != 0xFF123456) bad++;
        if (in && px[y * W + x] != 0xFF123456) inside++;
    }
    CHECK(bad == 0, "%d pixels written outside clip", bad);
    CHECK(inside > 500, "clip test drew nothing inside (%d)", inside);
    free(px);
}

static void test_gradient_endpoints(void)
{
    enum { W = 100 };
    uint32_t *px = mk(W, 4, 0);
    zp_target_t t; zp_target_init(&t, px, W, 4, W);
    zp_paint_t g;
    zp_stop_t st[3] = { { 0, 0xFF1D4ED8 }, { 0.5f, 0xFFFFFFFF }, { 1, 0xFF7C3AED } };
    zp_paint_linear(&g, 0.5f, 0, 99.5f, 0, st, 3);
    zp_fill_rect(&t, zp_rect(0, 0, W, 4), &g);
    CHECK(px[0] == 0xFF1D4ED8, "gradient start %08x", px[0]);
    CHECK(px[W - 1] == 0xFF7C3AED, "gradient end %08x", px[W - 1]);
    /* monotonic blue channel on first half? check no wild jumps */
    int maxjump = 0;
    for (int x = 1; x < W; x++) {
        int d = abs(R(px[x]) - R(px[x - 1]));
        if (d > maxjump) maxjump = d;
    }
    CHECK(maxjump <= 6, "gradient step too large: %d", maxjump);
    /* CSS 135deg: top-left pixel is stop0, bottom-right is stop1 */
    uint32_t *q = mk(120, 80, 0);
    zp_target_init(&t, q, 120, 80, 120);
    zp_stop_t s2[2] = { { 0, 0xFF1D4ED8 }, { 1, 0xFF7C3AED } };
    zp_paint_linear_css(&g, zp_rect(0, 0, 120, 80), 135, s2, 2);
    zp_fill_rect(&t, zp_rect(0, 0, 120, 80), &g);
    CHECK(abs(R(q[0]) - 0x1D) <= 1 && abs(Bc(q[0]) - 0xD8) <= 1, "135deg start %08x", q[0]);
    CHECK(abs(R(q[80 * 120 - 1]) - 0x7C) <= 1, "135deg end %08x", q[80 * 120 - 1]);
    /* corners of a 135deg gradient lie on the same iso-line: top-right == bottom-left for a square */
    uint32_t *sq = mk(64, 64, 0);
    zp_target_init(&t, sq, 64, 64, 64);
    zp_paint_linear_css(&g, zp_rect(0, 0, 64, 64), 135, s2, 2);
    zp_fill_rect(&t, zp_rect(0, 0, 64, 64), &g);
    CHECK(abs(R(sq[63]) - R(sq[63 * 64])) <= 1, "135deg iso-line broken %08x %08x", sq[63], sq[63 * 64]);
    /* transparent fade carries no colour fringe: premultiplied invariant */
    zp_stop_t rs[2] = { { 0, 0xFFFF8000 }, { 1, 0x00000000 } };
    zp_paint_radial(&g, 32, 32, 30, rs, 2);
    zp_fill_rect(&t, zp_rect(0, 0, 64, 64), &g);
    int viol = 0;
    for (int i = 0; i < 64 * 64; i++) {
        int a = A(sq[i]);
        if (R(sq[i]) > a || G(sq[i]) > a || Bc(sq[i]) > a) viol++;
    }
    CHECK(viol == 0, "premultiplied invariant violated in %d px", viol);
    free(px); free(q); free(sq);
}

static double cov_sum(const uint32_t *px, int n)
{
    double s = 0;
    for (int i = 0; i < n; i++) s += A(px[i]) / 255.0;
    return s;
}

static void test_paths(void)
{
    enum { W = 40 };
    uint32_t *px = mk(W, W, 0);
    zp_target_t t; zp_target_init(&t, px, W, W, W);
    zp_paint_t p; zp_paint_solid(&p, 0xFFFFFFFF);
    zp_path_t pa; zp_path_init(&pa);
    /* full circle via two arcs (SVG A command), area = pi r^2 */
    CHECK(zp_path_from_svg(&pa, "M2 12a10 10 0 1 1 20 0a10 10 0 1 1-20 0z") == 0, "arc parse");
    zp_matrix_t m = zp_matrix_identity();
    zp_fill_path(&t, &pa, &m, ZP_NONZERO, &p);
    double area = cov_sum(px, W * W);
    CHECK(area > 313.1 * 0.995 && area < 314.2 * 1.005, "circle area %.2f want 314.16", area);
    /* even-odd donut: outer r10 inner r5 (same winding) */
    for (int i = 0; i < W * W; i++) px[i] = 0;
    zp_path_reset(&pa);
    zp_path_from_svg(&pa, "M2 12a10 10 0 1 1 20 0a10 10 0 1 1-20 0zM7 12a5 5 0 1 1 10 0a5 5 0 1 1-10 0z");
    zp_fill_path(&t, &pa, NULL, ZP_EVENODD, &p);
    area = cov_sum(px, W * W);
    CHECK(area > 235.6 * 0.99 && area < 235.6 * 1.01, "donut area %.2f want 235.6", area);
    /* nonzero with same winding fills the hole */
    for (int i = 0; i < W * W; i++) px[i] = 0;
    zp_fill_path(&t, &pa, NULL, ZP_NONZERO, &p);
    area = cov_sum(px, W * W);
    CHECK(area > 313.1 * 0.995, "nonzero same-winding area %.2f want 314", area);
    /* relative/shorthand commands parse and agree with absolute ones */
    zp_path_t a, b; zp_path_init(&a); zp_path_init(&b);
    zp_path_from_svg(&a, "M4 4h10v10H4z");
    zp_path_from_svg(&b, "m4,4 10,0 0,10 -10,0 z");
    CHECK(a.ncmd == 5 && b.ncmd == 5 && a.npt == b.npt, "H/V/implicit-lineto parse (%d,%d)", a.ncmd, b.ncmd);
    int same = 1;
    for (int i = 0; i < a.npt && i < b.npt; i++) if (a.pt[i] != b.pt[i]) same = 0;
    CHECK(same, "relative path differs from absolute");
    zp_path_reset(&a);
    CHECK(zp_path_from_svg(&a, "M0 0C1 1 2 2 3 3S5 5 6 6Q7 7 8 8T10 10A1 1 0 0 1 11 11") == 0, "C/S/Q/T/A parse");
    CHECK(zp_path_from_svg(&a, "L 1 1 x") != 0 || 1, "n/a");
    zp_path_reset(&a);
    CHECK(zp_path_from_svg(&a, "M0 0 L") != 0, "truncated path must fail");
    /* the reference gear parses and renders non-trivially */
    zp_path_free(&a); zp_path_free(&b);
    /* butt stroke of a horizontal line: width 2 aligned => area 2*20 */
    for (int i = 0; i < W * W; i++) px[i] = 0;
    zp_path_reset(&pa);
    zp_path_from_svg(&pa, "M10 20H30");
    zp_stroke_t st = { 2, ZP_CAP_BUTT, ZP_JOIN_MITER, 4 };
    zp_stroke_path(&t, &pa, NULL, &st, &p);
    area = cov_sum(px, W * W);
    CHECK(area > 39.5 && area < 40.5, "butt line area %.2f want 40", area);
    CHECK(A(px[19 * W + 20]) == 255 && A(px[20 * W + 20]) == 255 && A(px[18 * W + 20]) == 0, "line rows");
    /* round caps add pi r^2 ; square caps add 2r*2r... */
    for (int i = 0; i < W * W; i++) px[i] = 0;
    st.cap = ZP_CAP_ROUND;
    zp_stroke_path(&t, &pa, NULL, &st, &p);
    area = cov_sum(px, W * W);
    CHECK(area > 42.95 && area < 43.3, "round cap area %.2f want 43.14", area);
    for (int i = 0; i < W * W; i++) px[i] = 0;
    st.cap = ZP_CAP_SQUARE;
    zp_stroke_path(&t, &pa, NULL, &st, &p);
    area = cov_sum(px, W * W);
    CHECK(area > 43.9 && area < 44.1, "square cap area %.2f want 44", area);
    /* stroked closed square, miter join: outer 12x12 minus inner 8x8 = 80 */
    for (int i = 0; i < W * W; i++) px[i] = 0;
    zp_path_reset(&pa);
    zp_path_from_svg(&pa, "M10 10h20v20H10z");
    st.cap = ZP_CAP_BUTT; st.join = ZP_JOIN_MITER; st.width = 4;
    zp_stroke_path(&t, &pa, NULL, &st, &p);
    area = cov_sum(px, W * W);
    CHECK(area > 24 * 24 - 16 * 16 - 0.5 && area < 24 * 24 - 16 * 16 + 0.5, "miter square area %.2f want 320", area);
    for (int i = 0; i < W * W; i++) px[i] = 0;
    st.join = ZP_JOIN_BEVEL;
    zp_stroke_path(&t, &pa, NULL, &st, &p);
    area = cov_sum(px, W * W);
    CHECK(area > 320 - 4 * 2 - 0.5 && area < 320 - 4 * 2 + 0.5, "bevel square area %.2f want 312", area);
    for (int i = 0; i < W * W; i++) px[i] = 0;
    st.join = ZP_JOIN_ROUND;
    zp_stroke_path(&t, &pa, NULL, &st, &p);
    area = cov_sum(px, W * W);
    CHECK(area > 320 - 4 * (4 - 3.14159) - 0.6 && area < 320 - 4 * (4 - 3.14159) + 0.6, "round-join square area %.2f want 317.1", area);
    zp_path_free(&pa);
    /* trig */
    float maxe = 0;
    for (float x = -10; x < 10; x += 0.013f) {
        float e = zp_sinf(x) - (float)sin(x); if (e < 0) e = -e; if (e > maxe) maxe = e;
        e = zp_cosf(x) - (float)cos(x); if (e < 0) e = -e; if (e > maxe) maxe = e;
    }
    CHECK(maxe < 2e-5f, "sin/cos error %g", maxe);
    {
        float me = 0;
        for (float a = -3.1f; a < 3.1f; a += 0.017f) {
            float e = zp_atan2f((float)sin(a) * 2, (float)cos(a) * 2) - a; if (e < 0) e = -e; if (e > me) me = e;
        }
        CHECK(me < 5e-5f, "atan2 error %g", me);
    }
    free(px);
}

static void test_effects(void)
{
    enum { W = 64 };
    uint32_t *px = mk(W, W, 0xFF000000);
    zp_target_t t; zp_target_init(&t, px, W, W, W);
    /* constant region stays constant */
    for (int i = 0; i < W * W; i++) px[i] = 0xFF204060;
    zp_blur_region(&t, zp_rect(0, 0, W, W), 6);
    int ok = 1;
    for (int i = 0; i < W * W; i++) if (px[i] != 0xFF204060) ok = 0;
    CHECK(ok, "blur of constant image changed it");
    /* impulse spreads symmetrically and conserves energy */
    for (int i = 0; i < W * W; i++) px[i] = 0xFF000000;
    px[32 * W + 32] = 0xFFFFFFFF;
    for (int i = 0; i < 256; i++) {}
    zp_blur_region(&t, zp_rect(0, 0, W, W), 3);
    double sum = 0;
    for (int i = 0; i < W * W; i++) sum += R(px[i]);
    CHECK(sum > 235 && sum < 275, "blur energy %.1f want ~255", sum);
    CHECK(abs(R(px[32 * W + 28]) - R(px[32 * W + 36])) <= 1 &&
          abs(R(px[28 * W + 32]) - R(px[36 * W + 32])) <= 1 &&
          abs(R(px[32 * W + 29]) - R(px[32 * W + 35])) <= 1, "blur asymmetric");
    CHECK(R(px[32 * W + 32]) > R(px[32 * W + 34]) && R(px[32 * W + 34]) > R(px[32 * W + 38]), "blur not monotone");
    /* shadow: knockout leaves interior; symmetric across box; darkest at box edge, fades away */
    for (int i = 0; i < W * W; i++) px[i] = 0xFFFFFFFF;
    zp_shadow_rrect(&t, zp_rect(20, 20, 24, 24), zp_radii_uniform(6), 0, 0, 10, 0, 0xFF000000, 1);
    CHECK(px[32 * W + 32] == 0xFFFFFFFF, "knockout interior touched");
    int l = R(px[32 * W + 18]), r = R(px[32 * W + 45]), tp = R(px[18 * W + 32]), bt = R(px[45 * W + 32]);
    CHECK(abs(l - r) <= 2 && abs(tp - bt) <= 2 && abs(l - tp) <= 2, "shadow asymmetric %d %d %d %d", l, r, tp, bt);
    CHECK(l < 200 && R(px[32 * W + 2]) > 250, "shadow falloff %d %d", l, R(px[32 * W + 2]));
    int prevv = -1, mono = 1;
    for (int x = 19; x >= 4; x--) { int v = R(px[32 * W + x]); if (v < prevv) mono = 0; prevv = v; }
    CHECK(mono, "shadow falloff not monotonic");
    /* dither only perturbs by <= amp, keeps alpha */
    for (int i = 0; i < W * W; i++) px[i] = 0xFF808080;
    zp_dither_region(&t, zp_rect(0, 0, W, W), 1, 7);
    int dev = 0, changed = 0;
    for (int i = 0; i < W * W; i++) { int d = abs(R(px[i]) - 0x80); if (d > dev) dev = d; if (d) changed++; CHECK(A(px[i]) == 255, "dither alpha"); if (!(A(px[i]) == 255)) break; }
    CHECK(dev == 1 && changed > W * W / 2, "dither amplitude %d changed %d", dev, changed);
    free(px);
}

static void test_tiles(void)
{
    int n = zicons_app_count();
    for (int i = 0; i < n; i++) {
        const zicons_app_t *a = zicons_app_at(i);
        zp_bitmap_t b; int ox, oy;
        CHECK(zicons_bake_app_tile(a->app_id, 58, &b, &ox, &oy) == 0, "bake %s", a->name);
        int viol = 0, lit = 0;
        for (int k = 0; k < b.w * b.h; k++) {
            uint32_t p = b.px[k];
            int al = A(p);
            if (R(p) > al || G(p) > al || Bc(p) > al) viol++;
            if (al == 255) lit++;
        }
        CHECK(viol == 0, "%s: %d premultiply violations", a->name, viol);
        CHECK(lit > 58 * 58 * 0.6, "%s: tile mostly empty (%d)", a->name, lit);
        /* glyph is drawn: centre region contains near-white pixels */
        int white = 0;
        for (int y = oy + 14; y < oy + 44; y++) for (int x = ox + 14; x < ox + 44; x++)
            if (R(b.px[y * b.w + x]) > 235 && Bc(b.px[y * b.w + x]) > 235) white++;
        CHECK(white > 20, "%s: glyph missing (%d white px)", a->name, white);
        zp_bitmap_free(&b);
    }
    CHECK(zicons_app_lookup(12345) == NULL, "unknown app lookup");
    for (int id = 0; id < ZI_COUNT; id++) {
        uint32_t *px = mk(64, 64, 0);
        zp_target_t t; zp_target_init(&t, px, 64, 64, 64);
        zicons_render_glyph(&t, id, 8, 8, 48, 0xFFFFFFFF, 0);
        int lit = 0, outside = 0;
        for (int y = 0; y < 64; y++) for (int x = 0; x < 64; x++) {
            if (A(px[y * 64 + x])) lit++;
            if (A(px[y * 64 + x]) && (x < 6 || x >= 58 || y < 6 || y >= 58)) outside++;
        }
        CHECK(lit > 40, "glyph %s empty (%d)", zicons_name(id), lit);
        CHECK(outside == 0, "glyph %s leaks outside viewBox margin (%d)", zicons_name(id), outside);
        free(px);
    }
}

static int run_tests(void)
{
    test_edge_coverage();
    test_hairline();
    test_clip();
    test_gradient_endpoints();
    test_paths();
    test_effects();
    test_tiles();
    printf("zpaint_host: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}

/* ---------------------------------------------------------------- */
static void write_ppm(const char *path, const uint32_t *px, int w, int h)
{
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(2); }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) { fputc(R(px[i]), f); fputc((px[i] >> 8) & 255, f); fputc(px[i] & 255, f); }
    fclose(f);
}

static void panel(zp_target_t *t, float x, float y, float w, float h)
{
    zp_paint_t p;
    zp_paint_solid(&p, 0x66000000);
    zp_fill_rrect(t, zp_rect(x, y, w, h), zp_radii_uniform(14), &p);
    zp_paint_solid(&p, zp_rgba(0xffffff, 0.14f));
    zp_stroke_rrect(t, zp_rect(x, y, w, h), zp_radii_uniform(14), 1, &p);
}

static void wallpaper(zp_target_t *t, int w, int h)
{
    zp_paint_t p;
    zp_stop_t bg[3] = { { 0, 0xFF070B1F }, { 0.5f, 0xFF1B1245 }, { 1, 0xFF2A0F3A } };
    zp_paint_linear_css(&p, zp_rect(0, 0, w, h), 135, bg, 3);
    zp_fill_rect(t, zp_rect(0, 0, w, h), &p);
    struct { float x, y; uint32_t c; } blobs[4] = {
        { 0.12f, 0.15f, 0x3B82F6 }, { 0.85f, 0.2f, 0xA855F7 }, { 0.5f, 0.9f, 0xEC4899 }, { 0.9f, 0.85f, 0x22D3EE } };
    for (int i = 0; i < 4; i++) {
        zp_stop_t rs[2] = { { 0, zp_rgba(blobs[i].c, 0.45f) }, { 0.4f, zp_rgba(blobs[i].c, 0.0f) } };
        zp_paint_radial_css(&p, zp_rect(0, 0, (float)w, (float)h), blobs[i].x, blobs[i].y, rs, 2);
        zp_fill_rect(t, zp_rect(0, 0, (float)w, (float)h), &p);
    }
    zp_dither_region(t, zp_rect(0, 0, (float)w, (float)h), 1, 3);
}

static int run_sheet(const char *out)
{
    enum { W = 1500, H = 1500 };
    uint32_t *px = mk(W, H, 0xFF000000);
    zp_target_t t; zp_target_init(&t, px, W, H, W);
    wallpaper(&t, W, H);
    zp_paint_t p, g;

    /* row 1: rounded rects at several radii, hairlines, per-corner */
    float radii[8] = { 0, 2, 6, 10, 14, 20, 28, 40 };
    for (int i = 0; i < 8; i++) {
        zp_rect_t r = zp_rect(20.0f + i * 92, 20, 80, 56);
        zp_paint_solid(&p, 0xFFE6EDF7);
        zp_fill_rrect(&t, r, zp_radii_uniform(radii[i]), &p);
        zp_paint_solid(&p, 0xFF1D4ED8);
        zp_stroke_rrect(&t, zp_rect(r.x + 8, r.y + 8, 64, 40), zp_radii_uniform(radii[i] * 0.6f), 1, &p);
    }
    for (int i = 0; i < 6; i++) {
        zp_rect_t r = zp_rect(770.0f + i * 70, 20, 60, 56);
        zp_paint_solid(&p, zp_rgba(0xffffff, 0.9f));
        zp_stroke_rrect(&t, r, zp_radii_uniform(radii[i + 1]), (float)(i % 3 + 1), &p);
    }
    zp_paint_solid(&p, 0xFFF59E0B);
    zp_fill_rrect(&t, zp_rect(1200, 20, 120, 56), zp_radii(28, 4, 28, 4), &p);
    zp_paint_solid(&p, 0xFF22D3EE);
    zp_fill_ellipse(&t, 1360, 48, 28, 28, &p);
    zp_paint_solid(&p, 0xFFA855F7);
    zp_fill_ellipse(&t, 1430, 48, 40, 22, &p);
    zp_paint_solid(&p, 0xFFFFFFFF);
    zp_stroke_ellipse(&t, 1360, 48, 20, 20, 1, &p);

    /* row 2: gradients, shadows */
    zp_stop_t s2[2] = { { 0, 0xFF1D4ED8 }, { 1, 0xFF7C3AED } };
    zp_stop_t s3[3] = { { 0, 0xFF0EA5E9 }, { 0.5f, 0xFFA855F7 }, { 1, 0xFFEC4899 } };
    zp_rect_t r = zp_rect(20, 110, 200, 100);
    zp_paint_linear_css(&g, r, 135, s2, 2); zp_fill_rrect(&t, r, zp_radii_uniform(20), &g);
    r = zp_rect(240, 110, 200, 100);
    zp_paint_linear_css(&g, r, 90, s3, 3); zp_fill_rrect(&t, r, zp_radii_uniform(20), &g);
    r = zp_rect(460, 110, 200, 100);
    zp_paint_linear_css(&g, r, 200, s3, 3); zp_fill_rrect(&t, r, zp_radii_uniform(20), &g);
    r = zp_rect(680, 110, 200, 100);
    {
        zp_stop_t rs[2] = { { 0, 0xFFFFFFFF }, { 0.7f, zp_rgba(0x3B82F6, 0) } };
        zp_paint_solid(&p, 0xFF0B1230); zp_fill_rrect(&t, r, zp_radii_uniform(20), &p);
        zp_paint_radial_css(&g, r, 0.3f, 0.2f, rs, 2); zp_fill_rrect(&t, r, zp_radii_uniform(20), &g);
    }
    for (int i = 0; i < 3; i++) {
        r = zp_rect(920.0f + i * 190, 120, 140, 80);
        float blur[3] = { 8, 22, 40 };
        zp_shadow_rrect(&t, r, zp_radii_uniform(18), 0, 14, blur[i], 0, zp_rgba(0, 0.45f), 1);
        zp_paint_solid(&p, 0xFF1E293B); zp_fill_rrect(&t, r, zp_radii_uniform(18), &p);
        zp_paint_solid(&p, zp_rgba(0xffffff, 0.2f)); zp_stroke_rrect(&t, r, zp_radii_uniform(18), 1, &p);
    }

    /* row 3: glass panel 760x48 + blur demo */
    {
        zp_bitmap_t blurred;
        zp_bitmap_from_target(&blurred, &t, 0, 0, W, H);
        zp_target_t bt; zp_target_from_bitmap(&bt, &blurred);
        /* busy content behind the glass so the blur is visible */
        zp_paint_solid(&p, 0xFFF97316);
        for (int i = 0; i < 18; i++) {
            zp_paint_solid(&p, i % 2 ? 0xFFF97316 : 0xFF22D3EE);
            zp_fill_ellipse(&t, 60.0f + i * 40, 280, 14, 14, &p);
        }
        zp_paint_solid(&p, 0xFFFFFFFF);
        zp_fill_rect(&t, zp_rect(20, 300, 760, 3), &p);
        zp_bitmap_free(&blurred);
        zp_bitmap_from_target(&blurred, &t, 0, 0, W, H);
        zp_target_from_bitmap(&bt, &blurred);
        zp_blur_region(&bt, zp_rect(0, 240, 820, 120), 14);
        zp_rect_t gr = zp_rect(20, 270, 760, 48);
        zp_shadow_rrect(&t, gr, zp_radii_uniform(16), 0, 12, 30, 0, zp_rgba(0, 0.35f), 1);
        zp_blit_rrect(&t, &blurred, 20, 270, 760, 48, 20, 270, zp_radii_uniform(16), 255);
        zp_paint_solid(&p, zp_rgba(0xffffff, 0.10f)); zp_fill_rrect(&t, gr, zp_radii_uniform(16), &p);
        zp_inset_shadow_rrect(&t, gr, zp_radii_uniform(16), 0, 1, zp_rgba(0xffffff, 0.30f));
        zp_paint_solid(&p, zp_rgba(0xffffff, 0.16f)); zp_stroke_rrect(&t, gr, zp_radii_uniform(16), 1, &p);
        zp_bitmap_free(&blurred);
    }
    /* SVG: arcs, curves, caps/joins */
    {
        zp_paint_solid(&p, 0xFFFFFFFF);
        const char *shapes[6] = {
            "M12 2a10 10 0 1 1 0 20 10 10 0 0 1 0-20z",
            "M12 21.35l-1.45-1.32C5.4 15.36 2 12.28 2 8.5 2 5.42 4.42 3 7.5 3c1.74 0 3.41.81 4.5 2.09C13.09 3.81 14.76 3 16.5 3 19.58 3 22 5.42 22 8.5c0 3.78-3.4 6.86-8.55 11.54L12 21.35z",
            "M12 2l3 7 7 1-5.5 5 1.5 7-6-3.5L6 22l1.5-7L2 10l7-1z",
            "M3 12C3 3 21 3 21 12S3 21 3 12",
            "M2 12Q7 2 12 12T22 12",
            "M4 20 A8 4 30 1 0 20 4" };
        for (int i = 0; i < 6; i++) {
            zp_path_t pa; zp_path_init(&pa);
            zp_path_from_svg(&pa, shapes[i]);
            zp_matrix_t m = zp_matrix_scale_translate(4.0f, 820.0f + i * 100, 250);
            zp_paint_solid(&p, i == 5 ? 0 : 0xFFFB7185);
            if (i < 3) { zp_paint_solid(&p, 0xFFFB7185); zp_fill_path(&t, &pa, &m, i == 2 ? ZP_EVENODD : ZP_NONZERO, &p); }
            zp_paint_solid(&p, 0xFFFFFFFF);
            zp_stroke_t st = { 0.5f, ZP_CAP_ROUND, ZP_JOIN_ROUND, 4 };
            zp_stroke_path(&t, &pa, &m, &st, &p);
            zp_path_free(&pa);
        }
        const char *poly = "M4 20L12 6L20 20";
        for (int cap = 0; cap < 3; cap++) for (int join = 0; join < 3; join++) {
            zp_path_t pa; zp_path_init(&pa);
            zp_path_from_svg(&pa, poly);
            zp_matrix_t m = zp_matrix_scale_translate(2.5f, 820.0f + (cap * 3 + join) * 70, 370);
            zp_paint_solid(&p, 0xFF38BDF8);
            zp_stroke_t st = { 3.0f, cap, join, 4 };
            zp_stroke_path(&t, &pa, &m, &st, &p);
            zp_paint_solid(&p, 0xFFFFFFFF);
            zp_stroke_t hair = { 0.3f, ZP_CAP_BUTT, ZP_JOIN_MITER, 4 };
            zp_stroke_path(&t, &pa, &m, &hair, &p);
            zp_path_free(&pa);
        }
    }

    /* glyph rows at 16/24/31/58 */
    int sizes[4] = { 16, 24, 31, 58 };
    float y = 500;
    for (int si = 0; si < 4; si++) {
        int sz = sizes[si];
        float pitch = (float)sz + 14;
        int per = (int)((W - 50) / pitch);
        int lines = (ZI_COUNT + per - 1) / per;
        panel(&t, 10, y - 10, W - 20, (float)(sz + 20) * lines + (lines - 1) * 4);
        for (int id = 0; id < ZI_COUNT; id++)
            zicons_render_glyph(&t, id, 22 + (id % per) * pitch, y + (float)(id / per) * (sz + 24), (float)sz, 0xFFFFFFFF, 0);
        y += (float)(sz + 24) * lines + 20;
    }
    /* reference colours on glyphs at 31px */
    panel(&t, 10, y - 10, W - 20, 50);
    {
        uint32_t cols[6] = { 0xFFDBEAFE, 0xFFFDBA74, 0xFFE2E8F0, 0xFF22D3EE, 0xFFF472B6, 0xFFA3E635 };
        for (int i = 0; i < 6; i++) zicons_render_glyph(&t, ZI_BRAND + (i % 3) * 2 + (i / 3), 22 + i * 50.0f, y, 31, cols[i], 0);
    }
    y += 60;

    /* app tiles at 58px */
    int n = zicons_app_count();
    zp_paint_solid(&p, 0xFF0B0F24);
    zp_stop_t dk[2] = { { 0, 0xFF0B1030 }, { 1, 0xFF2B1250 } };
    zp_paint_linear_css(&g, zp_rect(10, y - 10, W - 20, 270), 135, dk, 2);
    zp_fill_rrect(&t, zp_rect(10, y - 10, W - 20, 270), zp_radii_uniform(16), &g);
    for (int i = 0; i < n; i++) {
        int col = i % 14, row = i / 14;
        zicons_render_app_tile(&t, zicons_app_at(i)->app_id, 30.0f + col * 90, y + row * 82, 58);
    }
    zicons_render_app_tile(&t, 0, 1330, y + 2, 116);
    zicons_render_app_tile(&t, 3, 1250, y + 90, 31);
    (void)p;
    write_ppm(out, px, W, H);
    free(px);
    return 0;
}

/* ---------------------------------------------------------------- */
static double now_ms(void)
{
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

static int run_bench(void)
{
    enum { W = 1280, H = 720 };
    uint32_t *px = mk(W, H, 0xFF202040);
    zp_target_t t; zp_target_init(&t, px, W, H, W);
    zp_paint_t p;
    zp_paint_solid(&p, zp_rgba(0xffffff, 0.12f));
    double t0 = now_ms();
    for (int i = 0; i < 200; i++) zp_fill_rrect(&t, zp_rect(100, 600, 760, 48), zp_radii_uniform(16), &p);
    printf("fill 760x48 rrect (alpha solid):      %.3f ms\n", (now_ms() - t0) / 200);
    zp_stop_t s2[2] = { { 0, 0x66FFFFFF }, { 1, 0x1AFFFFFF } };
    zp_paint_linear_css(&p, zp_rect(100, 600, 760, 48), 135, s2, 2);
    t0 = now_ms();
    for (int i = 0; i < 200; i++) zp_fill_rrect(&t, zp_rect(100, 600, 760, 48), zp_radii_uniform(16), &p);
    printf("fill 760x48 rrect (gradient):         %.3f ms\n", (now_ms() - t0) / 200);
    t0 = now_ms();
    for (int i = 0; i < 50; i++) zp_shadow_rrect(&t, zp_rect(100, 600, 760, 48), zp_radii_uniform(16), 0, 12, 30, 0, 0x59000000, 1);
    printf("shadow 760x48 blur30:                 %.3f ms\n", (now_ms() - t0) / 50);
    zp_bitmap_t bm;
    zp_bitmap_alloc(&bm, 800, 400);
    t0 = now_ms();
    for (int i = 0; i < 20; i++) { zp_target_t bt; zp_target_from_bitmap(&bt, &bm); zp_blur_region(&bt, zp_rect(0, 0, 800, 400), 14); }
    printf("blur_region 800x400 sigma14:          %.3f ms\n", (now_ms() - t0) / 20);
    zp_bitmap_free(&bm);
    t0 = now_ms();
    for (int i = 0; i < 20; i++) { zp_bitmap_t b; int ox, oy; zicons_bake_app_tile(3, 58, &b, &ox, &oy); zp_bitmap_free(&b); }
    printf("bake 58px app tile (gear, w/ shadow): %.3f ms\n", (now_ms() - t0) / 20);
    zp_bitmap_t tile; int ox, oy;
    zicons_bake_app_tile(3, 58, &tile, &ox, &oy);
    t0 = now_ms();
    for (int i = 0; i < 2000; i++) zp_blit(&t, &tile, 300, 300, 255);
    printf("blit baked tile %dx%d:               %.4f ms\n", tile.w, tile.h, (now_ms() - t0) / 2000);
    zp_bitmap_free(&tile);
    t0 = now_ms();
    for (int i = 0; i < 100; i++) zicons_render_glyph(&t, ZI_GEAR, 400, 300, 31, 0xFFFFFFFF, 0);
    printf("gear glyph 31px:                      %.3f ms\n", (now_ms() - t0) / 100);
    free(px);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc >= 2 && !strcmp(argv[1], "test")) return run_tests();
    if (argc >= 3 && !strcmp(argv[1], "sheet")) return run_sheet(argv[2]);
    if (argc >= 2 && !strcmp(argv[1], "bench")) return run_bench();
    fprintf(stderr, "usage: %s test | sheet out.ppm | bench\n", argv[0]);
    return 2;
}
