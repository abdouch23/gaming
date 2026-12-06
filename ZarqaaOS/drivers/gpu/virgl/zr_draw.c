/*
 * SPDX-License-Identifier: MIT
 *
 * ZR demo — the REFERENCE frame pattern for the whole OS:
 *   - ONE zr_cmd_begin / ONE zr_cmd_submit / ONE flush per frame.
 *   - Content upload happens only when pixels actually change.
 *   - win2 has STATIC content and a MOVING position: this is the window-drag
 *     case, and it costs ZERO uploads after the first frame.
 * Uses zr_texture_t directly so it does not depend on the compositor API.
 * Toggled with F12.
 */
#include "zr.h"
#include "drivers/pit.h"
#include "drivers/virtio_gpu.h"
#include "gui/dirty_rect.h"
#include "kernel/heap.h"
#include "zarqaa/string.h"

static bool          demo_on = false;
static zr_texture_t *demo_tex = NULL;
static zr_texture_t *win1 = NULL;   /* animated content, fixed position   */
static zr_texture_t *win2 = NULL;   /* STATIC content,   moving position  */
static bool          win2_uploaded = false;
static int           w1x, w1y, w2x, w2y;
static int           w2x_prev, w2y_prev;

static uint32_t zr_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

static bool demo_build_texture(void) {
    enum { S = 128 };
    uint32_t *px = (uint32_t *)kmalloc((uint32_t)S * S * 4u);
    if (!px) return false;
    for (int y = 0; y < S; y++) {
        for (int x = 0; x < S; x++) {
            bool top = (y < S / 2), left = (x < S / 2);
            uint32_t c;
            if (top && left)  c = zr_rgba(255, 0, 0, 255);
            else if (top)     c = zr_rgba(0, 255, 0, 255);
            else if (left)    c = zr_rgba(0, 0, 255, 255);
            else              c = zr_rgba(255, 255, 255, 255);
            if (((x / 8) + (y / 8)) & 1)
                c = (c & 0xFF000000u) | ((c >> 1) & 0x007F7F7Fu);
            px[y * S + x] = c;
        }
    }
    demo_tex = zr_texture_create(S, S, px);
    kfree(px);
    return demo_tex != NULL;
}

/* win1: content genuinely changes every frame -> upload is legitimate. */
static void win1_animate(void) {
    if (!win1) return;
    uint32_t W = win1->width, H = win1->height;
    uint32_t t = (uint32_t)pit_get_ticks();
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            uint32_t band = ((x + y + t) / 16u) & 7u;
            uint32_t c = zr_rgba((uint8_t)(band * 32u), 0x20,
                                 (uint8_t)(255u - band * 32u), 255);
            if (x < 2 || y < 2 || x >= W - 2 || y >= H - 2)
                c = zr_rgba(0xF0, 0xC0, 0x40, 255);
            win1->pixels[y * W + x] = c;
        }
    }
}

/* win2: built ONCE. Moving it never touches these pixels again. */
static void win2_build(void) {
    if (!win2) return;
    uint32_t W = win2->width, H = win2->height;
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            uint32_t c = zr_rgba(0x00, 0xFF, 0xFF, 255);
            if (x < 3 || y < 3 || x >= W - 3 || y >= H - 3)
                c = zr_rgba(0xFF, 0xFF, 0xFF, 255);
            win2->pixels[y * W + x] = c;
        }
    }
}

static void demo_rect(float *ox, float *oy, float *ow, float *oh) {
    *ow = 300.0f; *oh = 300.0f;
    *ox = ((float)zr_width()  - *ow) * 0.5f;
    *oy = ((float)zr_height() - *oh) * 0.5f;
}

static void bbox_add(int *x0, int *y0, int *x1, int *y1,
                     int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    if (x < *x0) *x0 = x;
    if (y < *y0) *y0 = y;
    if (x + w > *x1) *x1 = x + w;
    if (y + h > *y1) *y1 = y + h;
}

bool zr_demo_active(void) { return demo_on; }

void zr_demo_toggle(void) {
    if (!zr_ready()) { kprintf("ZR demo: 3D pipeline not available\n"); return; }
    if (!demo_on) {
        if (!demo_tex && !demo_build_texture()) {
            kprintf("ZR demo: texture creation failed\n"); return;
        }
        /* Texture creation submits internally -> MUST be outside a frame. */
        if (!win1) win1 = zr_texture_create(192, 144, NULL);
        if (!win2) win2 = zr_texture_create(160, 120, NULL);
        if (!win1 || !win2) { kprintf("ZR demo: window texture failed\n"); return; }
        win2_build();
        zr_texture_update(win2);        /* the ONLY upload win2 ever needs */
        win2_uploaded = true;
        w2x_prev = w2x = 0; w2y_prev = w2y = 0;
        demo_on = true;
    } else {
        demo_on = false;
        if (win1) {
            dirty_rect_add(w1x, w1y, (int)win1->width, (int)win1->height);
            zr_texture_destroy(win1); win1 = NULL;
        }
        if (win2) {
            dirty_rect_add(w2x, w2y, (int)win2->width, (int)win2->height);
            dirty_rect_add(w2x_prev, w2y_prev, (int)win2->width, (int)win2->height);
            zr_texture_destroy(win2); win2 = NULL;
        }
        win2_uploaded = false;
        dirty_rect_add((int)(zr_width()/2) - 200, (int)(zr_height()/2) - 200, 400, 400);
    }
    kprintf("ZR demo: %s\n", demo_on ? "ON" : "OFF");
}

void zr_demo_frame(void) {
    if (!demo_on || !zr_ready() || !demo_tex || !win1 || !win2) return;
    /* The demo draws into the shared framebuffer after present. Make sure the
     * previous frame's transfers are no longer reading those guest pages. */
    virtio_gpu_pipeline_wait_data();
    uint32_t w = zr_width(), h = zr_height();
    float qw, qh, qx, qy;
    demo_rect(&qx, &qy, &qw, &qh);
    uint32_t t = (uint32_t)pit_get_ticks();

    w1x = (int)w - (int)win1->width - 48;
    w1y = 48;
    int phase = (int)((t / 2u) % 160u);
    int slide = (phase < 80) ? phase : (160 - phase);
    w2x_prev = w2x; w2y_prev = w2y;
    w2x = w1x + 20 + slide;
    w2y = w1y + 52;

    /* PHASE 1: content uploads, only what changed (transfers; no arena touch). */
    win1_animate();
    zr_texture_update(win1);            /* content changed -> full upload */
    if (!win2_uploaded) {
        win2_build(); zr_texture_update(win2); win2_uploaded = true;
    }

    /* PHASE 2: ONE command buffer for the entire scene. */
    zr_cmd_t cmd;
    zr_cmd_begin(&cmd);

    zr_draw_rect(&cmd, demo_tex->view_handle, qx, qy, qw, qh, 0xFFFFFFFFu);
    zr_draw_rect(&cmd, demo_tex->view_handle,
                 qx + qw * 0.20f, qy + qh * 0.20f, qw * 0.60f, qh * 0.60f,
                 0x80FFFFFFu);
    float tri[15] = {
        (qx + qw*0.50f)/(float)w*2.0f-1.0f, (qy + qh*0.10f)/(float)h*2.0f-1.0f, 0,0,0,
        (qx + qw*0.15f)/(float)w*2.0f-1.0f, (qy + qh*0.85f)/(float)h*2.0f-1.0f, 0,0,0,
        (qx + qw*0.85f)/(float)w*2.0f-1.0f, (qy + qh*0.85f)/(float)h*2.0f-1.0f, 0,0,0,
    };
    zr_draw_solid(&cmd, tri, 3, 0xCCFF8800u);

    zr_draw_rect(&cmd, win1->view_handle, (float)w1x, (float)w1y,
                 (float)win1->width, (float)win1->height, 0xFFFFFFFFu);
    zr_draw_rect(&cmd, win2->view_handle, (float)w2x, (float)w2y,
                 (float)win2->width, (float)win2->height, 0xFFFFFFFFu);

    zr_cmd_submit(&cmd);                /* ONE vbuf transfer + ONE SUBMIT_3D */

    /* PHASE 3: ONE present over the damage union (include prev win2 rect). */
    int x0 = (int)w, y0 = (int)h, x1 = 0, y1 = 0;
    bbox_add(&x0,&y0,&x1,&y1, (int)qx-16, (int)qy-16, (int)qw+32, (int)qh+32);
    bbox_add(&x0,&y0,&x1,&y1, w1x, w1y, (int)win1->width, (int)win1->height);
    bbox_add(&x0,&y0,&x1,&y1, w2x, w2y, (int)win2->width, (int)win2->height);
    bbox_add(&x0,&y0,&x1,&y1, w2x_prev, w2y_prev, (int)win2->width, (int)win2->height);
    if (x1 > x0 && y1 > y0) zr_flush_rect(x0, y0, x1-x0, y1-y0);
}

void zr_demo_probe(void) {
    if (!demo_on || !zr_ready() || !demo_tex) { kprintf("ZR probe: off\n"); return; }
    float qw, qh, qx, qy; demo_rect(&qx,&qy,&qw,&qh);
    int px = (int)qx + 4, py = (int)qy + 8, pw = (int)qw - 8, ph = 8;
    if (!zr_readback(px, py, pw, ph)) { kprintf("ZR probe: readback failed\n"); return; }
    uint32_t *fb = zr_framebuffer_cpu();
    if (!fb) return;
    uint32_t stride = zr_width();
    int mid = px + pw/2, red_l=0, green_l=0, other_l=0, red_r=0, green_r=0, other_r=0;
    for (int y = py; y < py+ph; y++)
        for (int x = px; x < px+pw; x++) {
            uint32_t c = fb[y*stride+x];
            uint32_t r=(c>>16)&0xFF, g=(c>>8)&0xFF, b=c&0xFF;
            bool red   = (r>30)&&(r>g+20)&&(r>b+20);
            bool green = (g>30)&&(g>r+20)&&(g>b+20);
            if (x<mid) { if(red)red_l++; else if(green)green_l++; else other_l++; }
            else       { if(red)red_r++; else if(green)green_r++; else other_r++; }
        }
    kprintf("ZR probe: L red=%d green=%d other=%d | R red=%d green=%d other=%d\n",
            red_l, green_l, other_l, red_r, green_r, other_r);
    if (win2) {
        zr_readback(w2x, w2y, (int)win2->width, (int)win2->height);
        uint32_t border = fb[(w2y+1)*stride + w2x+1];
        uint32_t inside = fb[(w2y+(int)win2->height/2)*stride + w2x+(int)win2->width/2];
        kprintf("ZR probe: moving-window at %d,%d border=%08x center=%08x (zero uploads)\n",
                w2x, w2y, border, inside);
    }
}
