/*
 * SPDX-License-Identifier: MIT
 *
 * ZarqaaOS Virgl Hardware Compositor Implementation
 * Creator: Abdelhak Chabbi & AI
 *
 * Owns the 3D device lifecycle (context + scanout) and exposes the surface
 * helpers. All command encoding lives in zr.c; this file only wires the
 * device up and falls back to the plain 2D VirtIO-GPU path when Virgl is
 * unavailable.
 */

#include "virgl_compositor.h"
#include "zr.h"
#include "virgl_hw.h"
#include "virgl_protocol.h"
#include "drivers/virtio_gpu.h"
#include "kernel/pmm.h"
#include "kernel/heap.h"
#include "zarqaa/string.h"

extern uint64_t hhdm_offset;

#define VIRGL_CTX_ID       1
#define VIRGL_RES_SCANOUT  10

static bool virgl_active = false;
static uint32_t comp_width = 1280;
static uint32_t comp_height = 720;

bool virgl_compositor_is_available(void) {
    return virgl_active;
}

void virgl_compositor_deactivate(void) {
    if (!virgl_active) return;
    virgl_active = false;
    zr_deactivate();
    kprintf("Virgl Compositor: deactivated after device reset; 2D path only.\n");
}

bool virgl_compositor_init(uint32_t width, uint32_t height) {
    if (!virtio_gpu_is_active()) {
        kprintf("Virgl Compositor: VirtIO-GPU base driver not active, skipping 3D.\n");
        return false;
    }
    if (!virtio_gpu_has_virgl()) {
        kprintf("Virgl Compositor: Host did not advertise VIRTIO_GPU_F_VIRGL; staying on 2D.\n");
        return false;
    }

    comp_width = width;
    comp_height = height;

    kprintf("Virgl Compositor: Probing Virgl 3D acceleration...\n");

    /* 1. Create Virgl 3D context 1. */
    if (!virtio_gpu_ctx_create(VIRGL_CTX_ID, "ZarqaaCompositor")) {
        kprintf("Virgl Compositor: Host does not support Virgl 3D (ctx_create failed). Falling back to 2D.\n");
        return false;
    }

    /* 2. Create a 3D scanout resource backed by the existing framebuffer pages. */
    uint64_t fb_phys = virtio_gpu_framebuffer_phys();
    uint32_t fb_bytes = virtio_gpu_framebuffer_bytes();
    if (!fb_phys || !fb_bytes) {
        kprintf("Virgl Compositor: No framebuffer backing available.\n");
        return false;
    }

    uint32_t bind = PIPE_BIND_RENDER_TARGET | PIPE_BIND_SCANOUT | PIPE_BIND_DISPLAY_TARGET;
    if (!virtio_gpu_create_3d_resource_with_backing(VIRGL_RES_SCANOUT, PIPE_TEXTURE_2D,
                                                    VIRGL_FORMAT_B8G8R8A8_UNORM, bind,
                                                    width, height, fb_phys, fb_bytes)) {
        kprintf("Virgl Compositor: Failed to create 3D scanout resource.\n");
        return false;
    }

    /* 3. Attach the scanout resource to context 1. */
    if (!virtio_gpu_ctx_attach_resource(VIRGL_CTX_ID, VIRGL_RES_SCANOUT)) {
        kprintf("Virgl Compositor: Failed to attach scanout resource to context.\n");
        return false;
    }

    /* 4. Test the 3D transfer path before switching the live scanout. */
    virtio_gpu_transfer_3d(VIRGL_RES_SCANOUT, 0, 0, (int)width, (int)height);
    virtio_gpu_resource_flush_t test_flush = {0};
    test_flush.hdr.type = VIRTIO_GPU_CMD_RESOURCE_FLUSH;
    test_flush.resource_id = VIRGL_RES_SCANOUT;
    test_flush.r.x = 0;
    test_flush.r.y = 0;
    test_flush.r.width = width;
    test_flush.r.height = height;
    virtio_gpu_ctrl_hdr_t test_resp = {0};
    if (!virtio_gpu_submit_cmd(&test_flush, sizeof(test_flush), &test_resp, sizeof(test_resp))) {
        kprintf("Virgl Compositor: 3D transfer/flush test failed (resp=0x%x); staying on 2D.\n", test_resp.type);
        return false;
    }

    /* 5. Switch the live scanout to the 3D resource. */
    if (!virtio_gpu_switch_scanout_3d(VIRGL_RES_SCANOUT, width, height)) {
        kprintf("Virgl Compositor: Failed to switch scanout to 3D resource.\n");
        virtio_gpu_set_scanout_res(1, width, height);
        return false;
    }

    virgl_active = true;

    /* 6. Build the static PSO and prime the render target. */
    if (!zr_init(VIRGL_RES_SCANOUT, width, height)) {
        kprintf("Virgl Compositor: ZR pipeline init failed; reverting to 2D.\n");
        virgl_active = false;
        virtio_gpu_set_scanout_res(1, width, height);
        return false;
    }

    kprintf("Virgl Compositor: Hardware 3D Acceleration ACTIVE (%ux%u)\n", width, height);
    virgl_compositor_clear(0xFF0A0F1A);
    return true;
}

virgl_surface_t *virgl_compositor_create_surface(uint32_t width, uint32_t height) {
    if (!virgl_active || width == 0 || height == 0) return NULL;

    zr_texture_t *tex = zr_texture_create(width, height, NULL);
    if (!tex) return NULL;

    virgl_surface_t *surf = (virgl_surface_t *)kmalloc(sizeof(virgl_surface_t));
    if (!surf) {
        zr_texture_destroy(tex);
        return NULL;
    }

    surf->resource_id = tex->res_id;
    surf->width = width;
    surf->height = height;
    surf->stride_bytes = width * 4;
    surf->phys_addr = tex->phys;
    surf->pixels = tex->pixels;
    surf->zr_tex = tex;
    surf->has_content = false;   /* nothing uploaded yet */
    return surf;
}

void virgl_compositor_destroy_surface(virgl_surface_t *surface) {
    if (!surface) return;
    if (surface->zr_tex) zr_texture_destroy(surface->zr_tex);
    kfree(surface);
}

void virgl_compositor_update_surface_stride(virgl_surface_t *surface,
                                            const uint32_t *pixels,
                                            int src_stride,
                                            int x, int y, int width, int height) {
    if (!virgl_active || !surface || !surface->zr_tex || width <= 0 || height <= 0) return;
    if (src_stride <= 0) src_stride = width;

    /* Destination rect and the matching source origin. Both start at the same
     * (x, y) — a partial rect uploads rows y..y+h of the SOURCE buffer, not rows
     * 0..h. Forgetting that was the "line appears in the wrong place / old text
     * duplicated" artefact: it copied the first rows of the window over the
     * changed band. */
    int dst_x = x, dst_y = y, w = width, h = height;
    int src_x = x, src_y = y;

    if (dst_x < 0) { src_x -= dst_x; w += dst_x; dst_x = 0; }
    if (dst_y < 0) { src_y -= dst_y; h += dst_y; dst_y = 0; }
    if (dst_x >= (int)surface->width || dst_y >= (int)surface->height) return;
    if (w > (int)surface->width - dst_x)  w = (int)surface->width - dst_x;
    if (h > (int)surface->height - dst_y) h = (int)surface->height - dst_y;
    if (w <= 0 || h <= 0) return;

    if (pixels && pixels != surface->pixels) {
        int dst_stride = surface->stride_bytes / 4;
        for (int r = 0; r < h; r++) {
            uint32_t *dst_line = surface->pixels + (size_t)(dst_y + r) * dst_stride + dst_x;
            const uint32_t *src_line = pixels + (size_t)(src_y + r) * src_stride + src_x;
            memcpy(dst_line, src_line, (size_t)w * sizeof(uint32_t));
        }
    }

    zr_texture_update_rect(surface->zr_tex, dst_x, dst_y, w, h);
}

/* Legacy form: the source pointer is one packed rect (stride == width). */
void virgl_compositor_update_surface(virgl_surface_t *surface,
                                     const uint32_t *pixels,
                                     int x, int y, int width, int height) {
    virgl_compositor_update_surface_stride(surface, pixels, width, x, y, width, height);
}

void virgl_compositor_clear(uint32_t argb_color) {
    if (!virgl_active || !zr_ready()) return;
    /* Never open a nested command buffer: this clear issues its own submit. */
    if (zr_cmd_is_recording()) return;

    zr_cmd_t cmd;
    zr_cmd_begin(&cmd);
    zr_clear(&cmd, argb_color);
    zr_cmd_submit(&cmd);
    zr_flush_rect(0, 0, (int)comp_width, (int)comp_height);
}

/* Single-window entry point. It deliberately delegates to the batched clip
 * path instead of opening its own command buffer: if a composite frame is
 * already open it joins that submit (no nested cmd_begin), and when none is
 * open it degrades to exactly one begin+submit+flush. */
void virgl_compositor_draw_window(virgl_surface_t *surface,
                                  int x, int y,
                                  uint8_t alpha) {
    if (!virgl_active || !surface || !surface->zr_tex) return;

    virgl_compositor_draw_window_clip(surface, x, y, alpha,
                                      x, y, (int)surface->width,
                                      (int)surface->height, true);
}

static zr_cmd_t g_batch;
static bool g_batch_open = false;

void virgl_compositor_draw_window_clip(virgl_surface_t *surface,
                                       int x, int y, uint8_t alpha,
                                       int clip_x, int clip_y,
                                       int clip_w, int clip_h, bool do_flush) {
    if (!virgl_active || !surface || !surface->zr_tex) return;
    if (clip_w <= 0 || clip_h <= 0) return;

    zr_cmd_t local;
    bool batched = g_batch_open;
    zr_cmd_t *cmd = batched ? &g_batch : &local;
    if (!batched) zr_cmd_begin(cmd);
    zr_set_scissor(cmd, clip_x, clip_y, clip_w, clip_h);
    zr_draw_rect(cmd, surface->zr_tex->view_handle,
                 (float)x, (float)y,
                 (float)surface->width, (float)surface->height,
                 ((uint32_t)alpha << 24) | 0x00FFFFFFu);
    if (!batched) {
        /* Restore the full-target scissor so later draws are not clipped. */
        zr_set_scissor(cmd, 0, 0, (int)comp_width, (int)comp_height);
        zr_cmd_submit(cmd);
        if (do_flush) zr_flush_rect(clip_x, clip_y, clip_w, clip_h);
    }
}

/* ── Batched composite: one 3D submit for many window/cursor draws ── */

void virgl_compositor_composite_begin(void) {
    if (!virgl_active) return;
    zr_cmd_begin(&g_batch);
    g_batch_open = true;
}

void virgl_compositor_composite_end(bool flush) {
    if (!g_batch_open) return;
    zr_set_scissor(&g_batch, 0, 0, (int)comp_width, (int)comp_height);
    zr_cmd_submit(&g_batch);
    g_batch_open = false;
    if (flush) zr_flush_rect(0, 0, (int)comp_width, (int)comp_height);
}

void virgl_compositor_present(void) {
    if (!virgl_active) return;
    zr_flush_rect(0, 0, (int)comp_width, (int)comp_height);
}

/* ── Mouse cursor (GPU-composited overlay) ──
 * Drawn last (after window content) so it is never covered. The arrow is
 * baked into a tiny alpha texture once and composited as a textured quad. */
static virgl_surface_t *g_cursor = NULL;

static bool cur_in_tri(int px, int py, int ax, int ay, int bx, int by, int cx, int cy) {
    int d1 = (px - bx) * (ay - by) - (ax - bx) * (py - by);
    int d2 = (px - cx) * (by - cy) - (bx - cx) * (py - cy);
    int d3 = (px - ax) * (cy - ay) - (cx - ax) * (py - ay);
    bool neg = (d1 < 0) || (d2 < 0) || (d3 < 0);
    bool pos = (d1 > 0) || (d2 > 0) || (d3 > 0);
    return !(neg && pos);
}

static void cur_build(void) {
    g_cursor = virgl_compositor_create_surface(32, 32);
    if (!g_cursor) return;
    uint32_t W = g_cursor->width, H = g_cursor->height;
    uint32_t *px = g_cursor->pixels;
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++) px[y * W + x] = 0u;      /* transparent */
    for (int y = 0; y < 20; y++) {
        for (int x = 0; x < 16; x++) {
            if (cur_in_tri(x, y, 0, 0, 13, 13, 0, 18))
                px[y * W + x] = 0xFF000000u;                       /* black outline */
            if (cur_in_tri(x, y, 1, 2, 10, 11, 1, 15))
                px[y * W + x] = 0xFFFFFFFFu;                       /* white fill */
        }
    }
    virgl_compositor_update_surface(g_cursor, NULL, 0, 0, (int)W, (int)H);
}

void virgl_compositor_draw_cursor(int x, int y, bool do_flush) {
    if (!virgl_active || x < 0 || y < 0) return;
    if (!g_cursor) {
        /* Creation submits internally -> only allowed outside a frame. */
        if (zr_cmd_is_recording()) return;
        cur_build();
    }
    if (!g_cursor) return;
    virgl_compositor_draw_window_clip(g_cursor, x, y, 255,
                                      x, y, 32, 32, do_flush);
}

/* ── Guest window compositing ──
 * The window manager hands us the pixels of a window and where it belongs on
 * screen. We keep one cached GPU surface, re-upload it whenever the guest
 * says the content changed, and draw it as a textured quad over the scanout.
 */
static uint32_t g_win_upload_count = 0;
static uint32_t g_win_skip_count = 0;
static uint64_t g_win_upload_bytes = 0;

uint32_t virgl_compositor_upload_count(void) { return g_win_upload_count; }
uint32_t virgl_compositor_skip_count(void)   { return g_win_skip_count; }
uint64_t virgl_compositor_upload_bytes(void) { return g_win_upload_bytes; }

/* One cached surface per window (keyed by its content buffer), so windows of
 * the same size never share/overwrite each other's texture. Sized for the
 * 16-slot window list the renderer records per frame (ZSR_POS_SLOTS). */
#define WIN_CACHE_SLOTS 16
typedef struct { const uint32_t *px; virgl_surface_t *surf; } win_cache_t;
static win_cache_t g_win_cache[WIN_CACHE_SLOTS];
static int g_win_cache_next = 0;

static virgl_surface_t *win_surface_for(const uint32_t *px, int w, int h, bool *fresh) {
    for (int i = 0; i < WIN_CACHE_SLOTS; i++) {
        if (g_win_cache[i].px == px && g_win_cache[i].surf) {
            if (g_win_cache[i].surf->width == (uint32_t)w &&
                g_win_cache[i].surf->height == (uint32_t)h) {
                if (fresh) *fresh = !g_win_cache[i].surf->has_content;
                return g_win_cache[i].surf;
            }
            /* Resize replaces the surface; creation submits internally. */
            if (zr_cmd_is_recording()) { g_win_skip_count++; return NULL; }
            virgl_compositor_destroy_surface(g_win_cache[i].surf);
            g_win_cache[i].surf = virgl_compositor_create_surface((uint32_t)w, (uint32_t)h);
            if (fresh) *fresh = true;
            return g_win_cache[i].surf;
        }
    }
    /* NEVER create a surface inside an open frame: surface creation submits
     * internally (sampler view) and that nested submit would wipe the frame's
     * vertex stream. The prepare pass runs before composite_begin for exactly
     * this reason; if a window still arrives here, skip it for one frame. */
    if (zr_cmd_is_recording()) { g_win_skip_count++; return NULL; }
    int slot = g_win_cache_next;
    g_win_cache_next = (g_win_cache_next + 1) % WIN_CACHE_SLOTS;
    if (g_win_cache[slot].surf) virgl_compositor_destroy_surface(g_win_cache[slot].surf);
    g_win_cache[slot].px = px;
    g_win_cache[slot].surf = virgl_compositor_create_surface((uint32_t)w, (uint32_t)h);
    if (fresh) *fresh = true;
    return g_win_cache[slot].surf;
}

/* Ensure a window's GPU surface exists. MUST be called outside the 3D frame
 * batch, because surface/view creation submits internally and would be a
 * nested command buffer (which the ZR guard refuses). */
void virgl_compositor_prepare_window(const uint32_t *pixels, int w, int h) {
    if (!virgl_active || !pixels || w <= 0 || h <= 0) return;
    (void)win_surface_for(pixels, w, h, NULL);
}

/* Same for the cursor overlay. */
void virgl_compositor_prepare_cursor(void) {
    if (!virgl_active) return;
    if (!g_cursor) cur_build();
}

/* Upload only the rectangle that actually changed (dx,dy,dw,dh) instead of the
 * whole window. `pixels` is the full window buffer, so the source stride is the
 * window width — passing the rect width instead would shear every row. */
void virgl_compositor_blit_window_rect(int x, int y, int width, int height,
                                       const uint32_t *pixels,
                                       int dx, int dy, int dw, int dh,
                                       int clip_x, int clip_y,
                                       int clip_w, int clip_h, bool do_flush) {
    if (!virgl_active || !pixels || width <= 0 || height <= 0) return;
    if (clip_w <= 0 || clip_h <= 0) return;

    bool fresh = false;
    virgl_surface_t *surf = win_surface_for(pixels, width, height, &fresh);
    if (!surf) { g_win_skip_count++; return; }

    if (fresh || !surf->has_content) {
        /* New surface: it holds nothing yet, so the whole window is the dirty
         * rectangle regardless of what the caller says. */
        virgl_compositor_update_surface_stride(surf, pixels, width, 0, 0, width, height);
        surf->has_content = true;
        g_win_upload_count++;
        g_win_upload_bytes += (uint64_t)width * height * 4u;
    } else if (dw > 0 && dh > 0) {
        virgl_compositor_update_surface_stride(surf, pixels, width, dx, dy, dw, dh);
        g_win_upload_count++;
        g_win_upload_bytes += (uint64_t)dw * dh * 4u;
    }

    virgl_compositor_draw_window_clip(surf, x, y, 255,
                                      clip_x, clip_y, clip_w, clip_h, do_flush);
}

void virgl_compositor_blit_window(int x, int y, int width, int height,
                                  const uint32_t *pixels, bool content_dirty,
                                  int clip_x, int clip_y, int clip_w, int clip_h,
                                  bool do_flush) {
    virgl_compositor_blit_window_rect(x, y, width, height, pixels,
                                      0, 0,
                                      content_dirty ? width : 0,
                                      content_dirty ? height : 0,
                                      clip_x, clip_y, clip_w, clip_h, do_flush);
}

/* Upload the changed sub-rectangle (or the whole surface when dx/dw are 0)
 * without drawing. Keeping upload and draw separate guarantees one upload per
 * window per frame and lets apps report a terminal-line-sized dirty rect. */
void virgl_compositor_upload_window(const uint32_t *pixels, int width, int height,
                                    int dx, int dy, int dw, int dh) {
    if (!virgl_active || !pixels || width <= 0 || height <= 0) return;

    bool fresh = false;
    virgl_surface_t *surf = win_surface_for(pixels, width, height, &fresh);
    if (!surf) { g_win_skip_count++; return; }

    if (fresh || !surf->has_content) {
        virgl_compositor_update_surface_stride(surf, pixels, width, 0, 0, width, height);
        surf->has_content = true;
        g_win_upload_count++;
        g_win_upload_bytes += (uint64_t)width * height * 4u;
        return;
    }

    if (dw <= 0 || dh <= 0) return;
    if (dx < 0) { dw += dx; dx = 0; }
    if (dy < 0) { dh += dy; dy = 0; }
    if (dx + dw > width) dw = width - dx;
    if (dy + dh > height) dh = height - dy;
    if (dw <= 0 || dh <= 0) return;

    virgl_compositor_update_surface_stride(surf, pixels, width, dx, dy, dw, dh);
    g_win_upload_count++;
    g_win_upload_bytes += (uint64_t)dw * dh * 4u;
}
