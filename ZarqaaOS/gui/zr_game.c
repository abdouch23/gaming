/*
 * ZR Runner — a software-rendered 3D endless runner for ZarqaaOS.
 *
 * The "ZR" GPU path is virgl-only, so it disappears on the 2D/VGA machines
 * (the default run_os.bat). This module therefore rasterises a small
 * perspective scene straight into the compositor backbuffer: sky gradient,
 * neon grid floor, shaded platform boxes and a jumping player cube. It runs
 * everywhere the desktop runs, and it is composited by the same present.
 *
 * Controls: A / D lane   SPACE or W jump   R restart   ESC exit
 */

#include "zarqaa/types.h"
#include "drivers/framebuffer.h"
#include "drivers/pit.h"
#include "graphics/graphics_api.h"
#include "gui/zml_smart_renderer.h"

#define GR_MAX_OBS   9
#define GR_LANES     3
#define GR_PLAYER_Z  6.0f
#define GR_CAM_Y     1.55f

struct gr_obs {
    bool  active;
    int   lane;
    float z;
    int   type;
};

static bool  g_on = false;
static float g_time = 0.0f;
static float g_travel = 0.0f;      /* floor scroll accumulator */
static int   g_lane = 1;           /* 0..2 target lane */
static float g_px = 0.0f;          /* smoothed player x */
static float g_py = 0.0f;          /* jump height above ground */
static float g_vy = 0.0f;
static bool  g_air = false;
static float g_speed = 11.0f;
static int   g_score = 0;
static int   g_best = 0;
static float g_flash = 0.0f;
static float g_shake = 0.0f;
static struct gr_obs g_obs[GR_MAX_OBS];
static float g_spawn = 1.2f;
static uint32_t g_last_ms = 0;

/* ── tiny math ─────────────────────────────────────────────────── */
static float gr_sqrt(float v) {
    if (v <= 0.0f) return 0.0f;
    float x = v > 1.0f ? v : 1.0f;
    for (int i = 0; i < 12; ++i) x = 0.5f * (x + v / x);
    return x;
}
static float gr_sin(float x) {
    /* Bhaskara-style approximation on [-pi, pi]. */
    const float PI = 3.14159265f;
    while (x > PI)  x -= 2.0f * PI;
    while (x < -PI) x += 2.0f * PI;
    float b = 4.0f / PI, c = -4.0f / (PI * PI);
    float y = b * x + c * x * (x < 0.0f ? -x : x);
    return 0.775f * y + 0.225f * y * (y < 0.0f ? -y : y);
}
static float gr_cos(float x) { return gr_sin(x + 1.5707963f); }

/* ── raw pixel helpers (backbuffer direct) ─────────────────────── */
static void gr_fill(uint32_t *px, int w, int h, int pitch,
                    int x, int y, int rw, int rh, uint32_t c) {
    if (rw <= 0 || rh <= 0) return;
    if (x < 0) { rw += x; x = 0; }
    if (y < 0) { rh += y; y = 0; }
    if (x + rw > w) rw = w - x;
    if (y + rh > h) rh = h - y;
    if (rw <= 0 || rh <= 0) return;
    int stride = pitch / 4;
    for (int j = 0; j < rh; ++j) {
        uint32_t *row = px + (size_t)(y + j) * stride + x;
        for (int i = 0; i < rw; ++i) row[i] = c | 0xFF000000u;
    }
}

static inline uint32_t gr_blend(uint32_t dst, uint32_t c, int a) {
    if (a <= 0) return dst;
    if (a >= 255) return c | 0xFF000000u;
    uint32_t bg = dst, ia = (uint32_t)(255 - a);
    uint32_t rb = (((c & 0x00FF00FFu) * (uint32_t)a + (bg & 0x00FF00FFu) * ia + 0x00800080u) >> 8) & 0x00FF00FFu;
    uint32_t g  = (((c & 0x0000FF00u) * (uint32_t)a + (bg & 0x0000FF00u) * ia + 0x00008000u) >> 8) & 0x0000FF00u;
    return 0xFF000000u | rb | g;
}

static void gr_fill_a(uint32_t *px, int w, int h, int pitch,
                      int x, int y, int rw, int rh, uint32_t c, int a) {
    if (rw <= 0 || rh <= 0 || a <= 0) return;
    if (x < 0) { rw += x; x = 0; }
    if (y < 0) { rh += y; y = 0; }
    if (x + rw > w) rw = w - x;
    if (y + rh > h) rh = h - y;
    if (rw <= 0 || rh <= 0) return;
    int stride = pitch / 4;
    for (int j = 0; j < rh; ++j) {
        uint32_t *row = px + (size_t)(y + j) * stride + x;
        for (int i = 0; i < rw; ++i) row[i] = gr_blend(row[i], c, a);
    }
}

/* Scanline fill of a convex quad, alpha > 0 enables blending. */
static void gr_quad(uint32_t *px, int w, int h, int pitch,
                    const float p[4][2], uint32_t c, int alpha) {
    float ymin = p[0][1], ymax = p[0][1];
    for (int i = 1; i < 4; ++i) {
        if (p[i][1] < ymin) ymin = p[i][1];
        if (p[i][1] > ymax) ymax = p[i][1];
    }
    int y0 = (int)ymin, y1 = (int)ymax + 1;
    if (y0 < 0) y0 = 0;
    if (y1 > h) y1 = h;
    int stride = pitch / 4;
    for (int y = y0; y < y1; ++y) {
        float sy = (float)y + 0.5f;
        float xs[4];
        int n = 0;
        for (int e = 0; e < 4; ++e) {
            float ax = p[e][0], ay = p[e][1];
            float bx = p[(e + 1) & 3][0], by = p[(e + 1) & 3][1];
            if ((ay <= sy && by > sy) || (by <= sy && ay > sy)) {
                float t = (sy - ay) / (by - ay);
                if (n < 4) xs[n++] = ax + (bx - ax) * t;
            }
        }
        if (n < 2) continue;
        float xmin = xs[0], xmax = xs[0];
        for (int i = 1; i < n; ++i) {
            if (xs[i] < xmin) xmin = xs[i];
            if (xs[i] > xmax) xmax = xs[i];
        }
        int px0 = (int)xmin, px1 = (int)xmax;
        if (px0 < 0) px0 = 0;
        if (px1 >= w) px1 = w - 1;
        if (px1 < px0) continue;
        uint32_t *row = px + (size_t)y * stride;
        if (alpha >= 255) {
            for (int x = px0; x <= px1; ++x) row[x] = c | 0xFF000000u;
        } else {
            for (int x = px0; x <= px1; ++x) row[x] = gr_blend(row[x], c, alpha);
        }
    }
}

static void gr_circle(uint32_t *px, int w, int h, int pitch,
                      float cx, float cy, float r, uint32_t c, int alpha) {
    int y0 = (int)(cy - r), y1 = (int)(cy + r) + 1;
    if (y0 < 0) y0 = 0;
    if (y1 > h) y1 = h;
    int stride = pitch / 4;
    for (int y = y0; y < y1; ++y) {
        float dy = (float)y + 0.5f - cy;
        float d2 = r * r - dy * dy;
        if (d2 < 0.0f) continue;
        int half = (int)gr_sqrt(d2);
        int x0 = (int)cx - half, x1 = (int)cx + half;
        if (x0 < 0) x0 = 0;
        if (x1 >= w) x1 = w - 1;
        if (x1 < x0) continue;
        uint32_t *row = px + (size_t)y * stride;
        if (alpha >= 255) {
            for (int x = x0; x <= x1; ++x) row[x] = c | 0xFF000000u;
        } else {
            for (int x = x0; x <= x1; ++x) row[x] = gr_blend(row[x], c, alpha);
        }
    }
}

/* Direct Bresenham line: fb_draw_line() goes through the deferred graphics
 * queue, which flushes after the game and paints the floor grid on top of the
 * cubes. Game geometry must hit the backbuffer immediately. */
static void gr_line(uint32_t *px, int w, int h, int pitch,
                    int x0, int y0, int x1, int y1, uint32_t c, int alpha) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int sx = x0 < x1 ? 1 : -1;
    int dy = (y1 > y0) ? (y0 - y1) : (y1 - y0);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    int stride = pitch / 4;
    for (;;) {
        if (x0 >= 0 && x0 < w && y0 >= 0 && y0 < h) {
            uint32_t *p = px + (size_t)y0 * stride + x0;
            *p = (alpha >= 255) ? (c | 0xFF000000u) : gr_blend(*p, c, alpha);
        }
        if (x0 == x1 && y0 == y1) break;
        int e2 = err * 2;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

/* ── projection ────────────────────────────────────────────────── */
static int   g_w, g_h, g_pitch;
static float g_focal;
static float g_shx, g_shy;

static void gr_project(float x, float y, float z, float *sx, float *sy) {
    if (z < 0.35f) z = 0.35f;
    float s = g_focal / z;
    *sx = (float)g_w * 0.5f + x * s + g_shx;
    *sy = (float)g_h * 0.44f - (y - GR_CAM_Y) * s + g_shy;
}

static uint32_t gr_shade(uint32_t base, float k) {
    if (k < 0.0f) k = 0.0f;
    if (k > 1.6f) k = 1.6f;
    uint32_t r = (uint32_t)(((base >> 16) & 0xFF) * k);
    uint32_t g = (uint32_t)(((base >> 8) & 0xFF) * k);
    uint32_t b = (uint32_t)((base & 0xFF) * k);
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return (r << 16) | (g << 8) | b;
}

/* Box drawn as 6 shaded quads, painter-sorted far to near. */
static void gr_box(uint32_t *px, int w, int h, int pitch,
                   float cx, float cy, float cz,
                   float half, float hy, uint32_t color, float yaw,
                   bool outline, uint32_t edge_color) {
    float c = gr_cos(yaw), s = gr_sin(yaw);
    float vx[8], vy[8], vz[8];
    for (int i = 0; i < 8; ++i) {
        float ox = (i & 1) ? half : -half;
        float oy = (i & 2) ? hy : -hy;
        float oz = (i & 4) ? half : -half;
        vx[i] = cx + ox * c - oz * s;
        vy[i] = cy + oy;
        vz[i] = cz + ox * s + oz * c;
    }
    static const int F[6][4] = {
        {4,5,7,6}, {1,0,2,3}, {0,4,6,2},
        {5,1,3,7}, {2,6,7,3}, {0,1,5,4}
    };
    static const float N[6][3] = {
        {0,0,-1}, {0,0,1}, {-1,0,0}, {1,0,0}, {0,1,0}, {0,-1,0}
    };
    float order[6];
    int idx[6] = {0,1,2,3,4,5};
    for (int f = 0; f < 6; ++f) {
        float zsum = 0.0f;
        for (int k = 0; k < 4; ++k) zsum += vz[F[f][k]];
        order[f] = zsum * 0.25f;
    }
    /* insertion sort, far (larger z) first */
    for (int i = 1; i < 6; ++i) {
        int j = i;
        while (j > 0 && order[idx[j - 1]] < order[idx[j]]) {
            int t = idx[j]; idx[j] = idx[j - 1]; idx[j - 1] = t;
            j--;
        }
    }
    float lx = 0.38f, ly = 0.82f, lz = -0.42f;
    float ll = gr_sqrt(lx * lx + ly * ly + lz * lz);
    lx /= ll; ly /= ll; lz /= ll;
    for (int i = 0; i < 6; ++i) {
        int f = idx[i];
        float nx = N[f][0], ny = N[f][1], nz = N[f][2];
        float rx = nx * c - nz * s;
        float rz = nx * s + nz * c;
        /* Back-face cull against the camera position: painter's order alone
         * cannot separate coincident top/bottom faces, which made a dark
         * hidden face bleed through the platform tops. */
        float fcx = 0.0f, fcy = 0.0f, fcz = 0.0f;
        for (int k2 = 0; k2 < 4; ++k2) {
            fcx += vx[F[f][k2]]; fcy += vy[F[f][k2]]; fcz += vz[F[f][k2]];
        }
        fcx *= 0.25f; fcy *= 0.25f; fcz *= 0.25f;
        float facing = rx * (0.0f - fcx) + ny * (GR_CAM_Y - fcy) + rz * (0.0f - fcz);
        if (facing <= 0.0f) continue;
        float dot = rx * lx + ny * ly + rz * lz;
        float k = 0.52f + 0.62f * (dot > 0.0f ? dot : 0.0f);
        float q[4][2];
        for (int k2 = 0; k2 < 4; ++k2) {
            gr_project(vx[F[f][k2]], vy[F[f][k2]], vz[F[f][k2]], &q[k2][0], &q[k2][1]);
        }
        gr_quad(px, w, h, pitch, q, gr_shade(color, k), 255);
    }

    if (outline) {
        static const int E[12][2] = {
            {0,1},{1,3},{3,2},{2,0},
            {4,5},{5,7},{7,6},{6,4},
            {0,4},{1,5},{2,6},{3,7}
        };
        int sx[8], sy[8];
        for (int i = 0; i < 8; ++i) {
            float fx, fy;
            gr_project(vx[i], vy[i], vz[i], &fx, &fy);
            sx[i] = (int)fx; sy[i] = (int)fy;
        }
        for (int i = 0; i < 12; ++i) {
            gr_line(px, w, h, pitch, sx[E[i][0]], sy[E[i][0]],
                    sx[E[i][1]], sy[E[i][1]], edge_color, 255);
        }
    }
}

/* ── scene pieces ──────────────────────────────────────────────── */
static const uint32_t GR_OB_COLOR[3] = { 0xFFFFB648, 0xFFFF5FA2, 0xFF9B6BFF };

static void gr_spawn(int i) {
    struct gr_obs *o = &g_obs[i];
    o->active = true;
    o->type = (i + g_score) % 3;
    o->z = 62.0f + (float)((i * 7 + g_score * 3) % 11) * 2.5f;

    /* Choose a lane that is not already blocked within a jump-sized window,
     * so the player never gets an impossible same-lane wall. */
    int want = (i * 5 + g_score * 2) % GR_LANES;
    int lane = want;
    for (int t = 0; t < GR_LANES; ++t) {
        int cand = (want + t) % GR_LANES;
        bool clear = true;
        for (int k = 0; k < GR_MAX_OBS; ++k) {
            if (k == i || !g_obs[k].active) continue;
            if (g_obs[k].lane == cand &&
                g_obs[k].z > o->z - 6.0f && g_obs[k].z < o->z + 6.0f) {
                clear = false;
                break;
            }
        }
        if (clear) { lane = cand; break; }
    }
    o->lane = lane;
}

static void gr_reset_world(void) {
    for (int i = 0; i < GR_MAX_OBS; ++i) {
        g_obs[i].active = false;
        gr_spawn(i);
        g_obs[i].z = 12.0f + (float)i * 8.0f;
    }
    g_spawn = 1.0f;
}

static int gr_score_len(int v) {
    int n = 1;
    while (v >= 10) { v /= 10; ++n; }
    return n;
}

static void gr_num(char *dst, int v, int pad) {
    int n = gr_score_len(v);
    if (n < pad) n = pad;
    dst[n] = '\0';
    for (int i = n - 1; i >= 0; --i) {
        dst[i] = (char)('0' + (v % 10));
        v /= 10;
    }
}

void zr_game_toggle(void) {
    g_on = !g_on;
    g_last_ms = pit_get_ms();
    if (g_on) {
        g_time = 0.0f;
        g_score = 0;
        g_flash = 0.0f;
        g_shake = 0.0f;
        g_air = false;
        g_py = 0.0f;
        g_vy = 0.0f;
        g_lane = 1;
        g_px = 0.0f;
        gr_reset_world();
        kprintf("ZR Runner: ON\n");
    } else {
        /* The compositor drops frames with no damage; without this the last
         * game frame would stay frozen on screen after Esc. */
        zsr_compositor_t *c = zsr_get_desktop_compositor();
        if (c) zsr_request_full_redraw(c);
        kprintf("ZR Runner: OFF score=%d best=%d\n", g_score, g_best);
    }
}

bool zr_game_active(void) { return g_on; }

void zr_game_key(char c, uint8_t scancode) {
    if (!g_on) return;
    if (c >= 'A' && c <= 'Z') c = (char)(c + 32);

    if (scancode == 0x01) {              /* Esc */
        zr_game_toggle();
        return;
    }
    if (scancode == 0x13) {              /* R */
        gr_reset_world();
        g_score = 0;
        g_flash = 0.0f;
        g_shake = 0.0f;
        return;
    }
    if (scancode == 0x1E || c == 'a') {  /* A */
        if (g_lane > 0) g_lane--;
        return;
    }
    if (scancode == 0x20 || c == 'd') {  /* D */
        if (g_lane < GR_LANES - 1) g_lane++;
        return;
    }
    if (scancode == 0x39 || scancode == 0x11 || c == ' ' || c == 'w') {
        if (!g_air) { g_air = true; g_vy = 7.2f; }
        return;
    }
}

static void gr_draw_background(uint32_t *px, int w, int h, int pitch) {
    /* Sky gradient in 6px bands. */
    uint32_t top = 0xFF050A1C, bot = 0xFF17376E;
    int horizon = (int)((float)h * 0.44f);
    for (int y = 0; y < horizon; y += 6) {
        int t = y * 255 / (horizon > 0 ? horizon : 1);
        uint32_t r = ((top >> 16) & 0xFF) + ((((bot >> 16) & 0xFF) - ((top >> 16) & 0xFF)) * t) / 255;
        uint32_t g = ((top >> 8) & 0xFF) + ((((bot >> 8) & 0xFF) - ((top >> 8) & 0xFF)) * t) / 255;
        uint32_t b = (top & 0xFF) + (((bot & 0xFF) - (top & 0xFF)) * t) / 255;
        gr_fill(px, w, h, pitch, 0, y, w, 6, (r << 16) | (g << 8) | b);
    }
    /* Floor gradient. */
    uint32_t ft = 0xFF11284F, fb = 0xFF040812;
    for (int y = horizon; y < h; y += 6) {
        int t = (y - horizon) * 255 / (h - horizon > 0 ? h - horizon : 1);
        uint32_t r = ((ft >> 16) & 0xFF) + ((((fb >> 16) & 0xFF) - ((ft >> 16) & 0xFF)) * t) / 255;
        uint32_t g = ((ft >> 8) & 0xFF) + ((((fb >> 8) & 0xFF) - ((ft >> 8) & 0xFF)) * t) / 255;
        uint32_t b = (ft & 0xFF) + (((fb & 0xFF) - (ft & 0xFF)) * t) / 255;
        gr_fill(px, w, h, pitch, 0, y, w, 6, (r << 16) | (g << 8) | b);
    }
    /* Sun disc + glow on the horizon. */
    float sunx = (float)w * 0.66f, suny = (float)horizon - 12.0f;
    gr_circle(px, w, h, pitch, sunx, suny, 90.0f, 0xFF2F6BD8, 34);
    gr_circle(px, w, h, pitch, sunx, suny, 58.0f, 0xFF5B9CFF, 52);
    gr_circle(px, w, h, pitch, sunx, suny, 32.0f, 0xFFCFE6FF, 220);
    /* Horizon neon line. */
    gr_fill_a(px, w, h, pitch, 0, horizon - 1, w, 2, 0xFF59B7FF, 150);
    gr_fill_a(px, w, h, pitch, 0, horizon + 1, w, 1, 0xFF2D6CB5, 90);
}

static void gr_draw_stars(uint32_t *px, int w, int h, int pitch) {
    uint32_t seed = 0x1234ABCDu;
    int horizon = (int)((float)h * 0.44f);
    for (int i = 0; i < 46; ++i) {
        seed = seed * 1664525u + 1013904223u;
        int x = (int)(seed % (uint32_t)(w > 1 ? w : 1));
        seed = seed * 1664525u + 1013904223u;
        int y = (int)(seed % (uint32_t)(horizon > 1 ? horizon : 1));
        float tw = 0.55f + 0.45f * gr_sin(g_time * 1.7f + (float)i * 0.9f);
        int a = (int)(120.0f * tw);
        gr_fill_a(px, w, h, pitch, x, y, 2, 2, 0xFFE8F3FF, a);
    }
}

static void gr_draw_floor(uint32_t *px, int w, int h, int pitch, float travel) {
    (void)px; (void)pitch;
    /* Receding horizontal rungs: they scroll toward the camera. */
    float step = 2.6f;
    float phase = travel;
    while (phase > step) phase -= step;
    for (int i = 0; i < 22; ++i) {
        float z = 2.0f + (float)i * step - phase;
        if (z < 1.2f) continue;
        float a, b;
        gr_project(-14.0f, 0.0f, z, &a, &b);
        float c, d2;
        gr_project(14.0f, 0.0f, z, &c, &d2);
        int alpha = 110 - i * 4;
        if (alpha < 20) alpha = 20;
        int y = (int)b;
        if (y < 0 || y >= h) continue;
        gr_fill_a(px, w, h, pitch, 0, y, w, 1, 0xFF4E9BFF, alpha);
    }
    /* Converging rails. */
    for (int i = -7; i <= 7; ++i) {
        float x = (float)i * 2.2f;
        float ax, ay, bx, by;
        gr_project(x, 0.0f, 2.0f, &ax, &ay);
        gr_project(x, 0.0f, 60.0f, &bx, &by);
        gr_line(px, w, h, pitch, (int)ax, (int)ay, (int)bx, (int)by, 0xFF12294D, 255);
    }
    /* Lane markers under the player. */
    for (int i = -1; i <= 1; ++i) {
        float x = (float)i * 2.2f;
        float ax, ay, bx, by;
        gr_project(x, 0.0f, 2.0f, &ax, &ay);
        gr_project(x, 0.0f, 14.0f, &bx, &by);
        gr_line(px, w, h, pitch, (int)ax, (int)ay, (int)bx, (int)by, 0xFF2B5F9E, 255);
    }
}

static void gr_draw_obstacle_group(uint32_t *px, int width, int height, int pitch,
                                   const int *order, int n, float zmin, float zmax)
{
    for (int i = 0; i < n; ++i) {
        struct gr_obs *o = &g_obs[order[i]];
        if (o->z < zmin || o->z >= zmax) continue;
        float x = ((float)o->lane - 1.0f) * 2.2f;
        float half = 0.86f;
        /* Neon halo on the floor under the platform. */
        float qh[4][2];
        gr_project(x - 1.35f, 0.02f, o->z + 0.9f, &qh[0][0], &qh[0][1]);
        gr_project(x + 1.35f, 0.02f, o->z + 0.9f, &qh[1][0], &qh[1][1]);
        gr_project(x + 1.35f, 0.02f, o->z - 0.9f, &qh[2][0], &qh[2][1]);
        gr_project(x - 1.35f, 0.02f, o->z - 0.9f, &qh[3][0], &qh[3][1]);
        gr_quad(px, width, height, pitch, qh, GR_OB_COLOR[o->type], 46);
        gr_box(px, width, height, pitch, x, 0.55f, o->z, half, 0.55f,
               GR_OB_COLOR[o->type], 0.0f, true,
               gr_shade(GR_OB_COLOR[o->type], 1.35f));
    }
}

void zr_game_frame(uint32_t *pixels, int width, int height, int pitch) {
    if (!g_on || !pixels) return;

    uint32_t now = pit_get_ms();
    float dt = (float)(now - g_last_ms) * 0.001f;
    g_last_ms = now;
    if (dt < 0.0f) dt = 0.0f;
    if (dt > 0.05f) dt = 0.05f;
    g_time += dt;

    /* Difficulty and floor scroll. */
    g_speed = 11.0f + (float)(g_score / 5) * 0.8f;
    if (g_speed > 26.0f) g_speed = 26.0f;
    g_travel += g_speed * dt;

    /* Player lane smoothing + jump physics. */
    float target_x = ((float)g_lane - 1.0f) * 2.2f;
    g_px += (target_x - g_px) * (dt * 12.0f > 1.0f ? 1.0f : dt * 12.0f);
    if (g_air) {
        g_vy -= 22.0f * dt;
        g_py += g_vy * dt;
        if (g_py <= 0.0f) { g_py = 0.0f; g_vy = 0.0f; g_air = false; }
    }

    /* Obstacles. */
    for (int i = 0; i < GR_MAX_OBS; ++i) {
        struct gr_obs *o = &g_obs[i];
        if (!o->active) continue;
        o->z -= g_speed * dt;
        if (o->z < 5.2f) {
            o->active = false;
            g_score++;
            if (g_score > g_best) g_best = g_score;
            gr_spawn(i);
            continue;
        }
        /* Collision at the player plane. */
        if (o->z < GR_PLAYER_Z + 0.55f && o->z > GR_PLAYER_Z - 0.55f &&
            o->lane == g_lane && g_py < 0.62f && g_flash <= 0.0f) {
            g_flash = 1.0f;
            g_shake = 16.0f;
            if (g_score > g_best) g_best = g_score;
            g_score = 0;
            g_speed = 11.0f;
            /* Clear the road ahead so the restart is fair. */
            for (int k = 0; k < GR_MAX_OBS; ++k) {
                g_obs[k].active = false;
                gr_spawn(k);
                g_obs[k].z = 16.0f + (float)k * 9.0f;
            }
            break;
        }
    }
    if (g_flash > 0.0f) g_flash -= dt * 2.2f;
    if (g_shake > 0.0f) g_shake -= dt * 40.0f;

    g_w = width;
    g_h = height;
    g_pitch = pitch;
    g_focal = (float)height * 0.86f;
    g_shx = (g_shake > 0.0f) ? gr_sin(g_time * 70.0f) * g_shake : 0.0f;
    g_shy = (g_shake > 0.0f) ? gr_cos(g_time * 61.0f) * g_shake * 0.6f : 0.0f;

    /* HUD text at the end renders through the framebuffer API, which uses the
     * current render target. Bind the backbuffer explicitly. */
    fb_set_render_target(pixels, width, height, pitch);

    gr_draw_background(pixels, width, height, pitch);
    gr_draw_stars(pixels, width, height, pitch);
    gr_draw_floor(pixels, width, height, pitch, g_travel);

    /* Draw obstacles far → near. */
    int order[GR_MAX_OBS];
    int n = 0;
    for (int i = 0; i < GR_MAX_OBS; ++i)
        if (g_obs[i].active && g_obs[i].z > 2.2f) order[n++] = i;
    for (int i = 1; i < n; ++i) {
        int j = i;
        while (j > 0 && g_obs[order[j - 1]].z < g_obs[order[j]].z) {
            int t = order[j]; order[j] = order[j - 1]; order[j - 1] = t;
            j--;
        }
    }
    /* Obstacles farther than the player first; the player then paints over
     * that group. Closer obstacles (already passed us) go on top, so depth is
     * correct at the moment of a jump-over. */
    gr_draw_obstacle_group(pixels, width, height, pitch, order, n, GR_PLAYER_Z, 1.0e9f);

    /* Player cube. */
    float yaw = gr_sin(g_time * 1.4f) * 0.42f;
    /* soft shadow under the cube */
    if (g_py < 2.5f) {
        float a = 90;
        float qh[4][2];
        gr_project(g_px - 0.62f, 0.02f, GR_PLAYER_Z + 0.62f, &qh[0][0], &qh[0][1]);
        gr_project(g_px + 0.62f, 0.02f, GR_PLAYER_Z + 0.62f, &qh[1][0], &qh[1][1]);
        gr_project(g_px + 0.62f, 0.02f, GR_PLAYER_Z - 0.62f, &qh[2][0], &qh[2][1]);
        gr_project(g_px - 0.62f, 0.02f, GR_PLAYER_Z - 0.62f, &qh[3][0], &qh[3][1]);
        gr_quad(pixels, width, height, pitch, qh, 0x000000, (int)a);
    }
    gr_box(pixels, width, height, pitch, g_px, 0.86f + g_py, GR_PLAYER_Z,
           0.44f, 0.44f, 0xFF35E6FF, yaw, true, 0xFFD4FBFF);

    gr_draw_obstacle_group(pixels, width, height, pitch, order, n, 0.0f, GR_PLAYER_Z);

    /* Speed vignette. */
    gr_fill_a(pixels, width, height, pitch, 0, 0, width, 36, 0x02050F, 110);
    gr_fill_a(pixels, width, height, pitch, 0, height - 46, width, 46, 0x02050F, 130);

    if (g_flash > 0.0f) {
        int a = (int)(90.0f * g_flash);
        gr_fill_a(pixels, width, height, pitch, 0, 0, width, height, 0xFF2A4D, a);
    }

    /* ── HUD ── */
    gapi_set_immediate(true);

    fb_draw_string_transparent(28, 22, "ZR RUNNER", 0xFF8FE9FF);
    fb_draw_string_transparent(28, 42, "3D endless runner", 0xFF5C7FB8);

    char score[16], best[16], line[64];
    gr_num(score, g_score, 4);
    gr_num(best, g_best, 4);
    int n2 = 0;
    const char *p1 = "SCORE ";
    while (*p1) line[n2++] = *p1++;
    for (int i = 0; score[i]; ++i) line[n2++] = score[i];
    const char *p2 = "   BEST ";
    while (*p2) line[n2++] = *p2++;
    for (int i = 0; best[i]; ++i) line[n2++] = best[i];
    line[n2] = '\0';

    int tw = 0;
    while (line[tw]) tw++;
    fb_draw_string_transparent(width - 28 - tw * 8, 22, line, 0xFFE6F1FF);

    const char *hint = "A / D  move lane     SPACE  jump     R  restart     ESC  exit";
    int hw = 0;
    while (hint[hw]) hw++;
    fb_draw_string_transparent((width - hw * 8) / 2, height - 34, hint, 0xFF89A6D4);

    gapi_set_immediate(false);
    fb_reset_render_target();
}
