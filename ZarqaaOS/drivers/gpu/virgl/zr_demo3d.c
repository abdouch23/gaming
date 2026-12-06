/*
 * SPDX-License-Identifier: MIT
 *
 * ZR 3D demo: rotating lit cube + perspective grid floor with hardware depth,
 * recorded into ONE
 * command buffer and submitted ONCE per frame (real 3D, not just quads).
 * Toggle with F4. Toggle-off repaints the desktop.
 */
#include "zr.h"
#include "virgl_hw.h"
#include "drivers/pit.h"
#include "gui/dirty_rect.h"
#include "gui/zml_smart_renderer.h"
#include "zarqaa/string.h"

#define PRIM_TRIANGLES 4u
#define PRIM_LINES     1u
#define SPIN_Y 0.015f
#define SPIN_X 0.011f

static bool on = false;

/* ── tiny math (kernel has no libm) ── */
static float msin(float x) {
    const float PI = 3.14159265f, TAU = 6.28318530f;
    x -= TAU * (float)((int)(x / TAU));
    if (x >  PI) x -= TAU;
    if (x < -PI) x += TAU;
    float x2 = x * x, t = x, s = x;
    t *= x2; s -= t / 6.0f;
    t *= x2; s += t / 120.0f;
    t *= x2; s -= t / 5040.0f;
    t *= x2; s += t / 362880.0f;
    return s;
}
static float mcos(float x) { return msin(x + 1.57079633f); }
static float msqrt(float x) {
    if (x <= 0.0f) return 0.0f;
    float g = x;
    for (int i = 0; i < 8; i++) g = 0.5f * (g + x / g);
    return g;
}

/* row-major 4x4: m[r*4+c]; clip = M.pos matches VS DP4 rows */
static void m_ident(float *m) { memset(m, 0, 16 * sizeof(float)); m[0]=m[5]=m[10]=m[15]=1.0f; }
static void m_mul(float *o, const float *a, const float *b) {
    float t[16];
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a[r*4+k] * b[k*4+c];
            t[r*4+c] = s;
        }
    memcpy(o, t, sizeof(t));
}
static void m_rotX(float *m, float a) { m_ident(m); float c=mcos(a),s=msin(a); m[5]=c; m[6]=-s; m[9]=s; m[10]=c; }
static void m_rotY(float *m, float a) { m_ident(m); float c=mcos(a),s=msin(a); m[0]=c; m[2]=s; m[8]=-s; m[10]=c; }
static void m_trans(float *m, float x, float y, float z) { m_ident(m); m[3]=x; m[7]=y; m[11]=z; }
static void m_persp(float *m, float f, float asp, float n, float fr) {
    memset(m, 0, 16 * sizeof(float));
    m[0]=f/asp; m[5]=f; m[10]=(fr+n)/(n-fr); m[11]=(2.0f*fr*n)/(n-fr); m[14]=-1.0f;
}
static void xform_n(const float *m, const float n[3], float o[3]) {
    o[0]=m[0]*n[0]+m[1]*n[1]+m[2]*n[2];
    o[1]=m[4]*n[0]+m[5]*n[1]+m[6]*n[2];
    o[2]=m[8]*n[0]+m[9]*n[1]+m[10]*n[2];
}
static float dot3(const float a[3], const float b[3]) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }

/* ── cube mesh ── */
static const float CV[8][3] = {
    {-1,-1,-1},{1,-1,-1},{1,1,-1},{-1,1,-1},
    {-1,-1, 1},{1,-1, 1},{1,1, 1},{-1,1, 1}
};
static const int FI[6][4] = {
    {4,5,6,7},{1,0,3,2},{5,1,2,6},{0,4,7,3},{7,6,2,3},{0,1,5,4}
};
static const float FN[6][3] = {
    {0,0,1},{0,0,-1},{1,0,0},{-1,0,0},{0,1,0},{0,-1,0}
};
static const uint32_t FC[6] = {
    0x00E86A5Cu, 0x005CB8E8u, 0x007CE85Cu, 0x00E8C85Cu, 0x00B05CE8u, 0x00E85C9Eu
};

void zr_demo3d_toggle(void) {
    if (!zr_ready()) { kprintf("ZR 3D: pipeline not available\n"); return; }
    on = !on;
    if (!on) {
        dirty_rect_add(0, 0, (int)zr_width(), (int)zr_height());
        /* The desktop renderer tracks its own damage; make it repaint everything. */
        zsr_request_full_redraw(zsr_get_desktop_compositor());
    }
    kprintf("ZR 3D demo: %s\n", on ? "ON" : "OFF");
}
bool zr_demo3d_active(void) { return on; }

void zr_demo3d_frame(void) {
    if (!on || !zr_ready()) return;
    float W = (float)zr_width(), H = (float)zr_height();
    float t = (float)pit_get_ticks();

    /* model = rotY·rotX ; view = translate(0,0,-6) ; proj = perspective */
    float rx[16], ry[16], M[16], V[16], VM[16], P[16], MVP[16];
    m_rotX(rx, t * SPIN_X);
    m_rotY(ry, t * SPIN_Y);
    m_mul(M, ry, rx);
    m_trans(V, 0.0f, 0.0f, -6.0f);
    m_mul(VM, V, M);
    m_persp(P, 1.7320508f, W / H, 0.1f, 100.0f);   /* fov ~60 deg */
    m_mul(MVP, P, VM);
    for (int c = 0; c < 4; c++) MVP[4 + c] *= -1.0f; /* host is bottom-up */

    /* view-space light dir */
    float L[3] = {0.4f, 0.7f, 0.6f};
    float ll = msqrt(dot3(L, L)); L[0]/=ll; L[1]/=ll; L[2]/=ll;

    /* Per-face lighting only. Visibility is resolved by the GPU depth buffer;
     * this deliberately renders every face rather than painter-sorting them. */
    uint32_t face_colors[6];
    for (int f = 0; f < 6; f++) {
        float nv[3];
        xform_n(M, FN[f], nv);
        float diff = dot3(nv, L);
        if (diff < 0.0f) diff = 0.0f;
        float inten = 0.25f + 0.75f * diff;
        uint32_t b = FC[f];
        uint32_t r = (uint32_t)(((b >> 16) & 0xFFu) * inten);
        uint32_t g = (uint32_t)(((b >> 8) & 0xFFu) * inten);
        uint32_t bl = (uint32_t)((b & 0xFFu) * inten);
        if (r > 255u) r = 255u;
        if (g > 255u) g = 255u;
        if (bl > 255u) bl = 255u;
        face_colors[f] = 0xFF000000u | (r << 16) | (g << 8) | bl;
    }

    /* ── ONE command buffer for the whole scene ── */
    zr_cmd_t cmd;
    zr_cmd_begin(&cmd);
    zr_clear(&cmd, 0xFF101820u);
    zr_bind_mvp(&cmd);
    zr_set_constants(&cmd, PIPE_SHADER_VERTEX, 0, MVP, 4);

    /* grid floor at y=-1.6 (drawn first; it sits below the cube) */
    float grid[26 * 2 * 5]; int gv = 0;
    for (int i = -6; i <= 6; i++) {
        float a[3] = {(float)i, -1.6f, -6.0f}, b[3] = {(float)i, -1.6f, 6.0f};
        float c[3] = {-6.0f, -1.6f, (float)i}, d[3] = {6.0f, -1.6f, (float)i};
        grid[gv++]=a[0];grid[gv++]=a[1];grid[gv++]=a[2];grid[gv++]=0;grid[gv++]=0;
        grid[gv++]=b[0];grid[gv++]=b[1];grid[gv++]=b[2];grid[gv++]=0;grid[gv++]=0;
        grid[gv++]=c[0];grid[gv++]=c[1];grid[gv++]=c[2];grid[gv++]=0;grid[gv++]=0;
        grid[gv++]=d[0];grid[gv++]=d[1];grid[gv++]=d[2];grid[gv++]=0;grid[gv++]=0;
    }
    zr_set_color(&cmd, 0xFF2A3A55u);
    zr_draw_vertices(&cmd, grid, (uint32_t)gv / 5u, PRIM_LINES);

    /* All faces are submitted; the attached Z24X8 buffer determines visibility. */
    for (int f = 0; f < 6; f++) {
        float v[30]; int p = 0;
        const int order[6] = {0, 1, 2, 0, 2, 3};
        for (int k = 0; k < 6; k++) {
            const float *pt = CV[FI[f][order[k]]];
            v[p++]=pt[0]; v[p++]=pt[1]; v[p++]=pt[2]; v[p++]=0; v[p++]=0;
        }
        zr_set_color(&cmd, face_colors[f]);
        zr_draw_vertices(&cmd, v, 6, PRIM_TRIANGLES);
    }

    zr_cmd_submit(&cmd);                    /* ONE submit for everything */
    zr_flush_rect(0, 0, (int)W, (int)H);    /* ONE present */
}

void zr_demo3d_probe(void) {
    if (!on || !zr_ready()) { kprintf("ZR 3D probe: off\n"); return; }
    uint32_t *fb = zr_framebuffer_cpu();
    if (!fb) return;
    int cx = (int)zr_width() / 2, cy = (int)zr_height() / 2;
    zr_readback(cx - 2, cy - 2, 4, 4);
    kprintf("ZR 3D probe: center=%08x (expect lit cube color)\n",
            fb[cy * zr_width() + cx]);
}
