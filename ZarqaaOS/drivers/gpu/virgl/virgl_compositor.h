/*
 * SPDX-License-Identifier: MIT
 *
 * ZarqaaOS Virgl Hardware Compositor Interface
 */

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "zr.h"

typedef struct virgl_surface {
    uint32_t resource_id;
    uint32_t width;
    uint32_t height;
    uint32_t stride_bytes;
    uint64_t phys_addr;
    uint32_t *pixels;
    zr_texture_t *zr_tex;
    /* False until the guest buffer's content has been uploaded at least once.
     * A brand new texture is all zeros (alpha 0), so drawing it before the
     * first upload lets the desktop show through. Callers force a full upload
     * while this is false. */
    bool has_content;
} virgl_surface_t;

/* ── Public Compositor Lifecycle & Engine ── */
bool virgl_compositor_init(uint32_t width, uint32_t height);
bool virgl_compositor_is_available(void);
/* A VirtIO device reset destroys the context and every 3D resource. Stop the
 * 3D path so later frames cannot submit commands against stale handles. */
void virgl_compositor_deactivate(void);

virgl_surface_t *virgl_compositor_create_surface(uint32_t width, uint32_t height);
void             virgl_compositor_destroy_surface(virgl_surface_t *surface);

void virgl_compositor_update_surface(virgl_surface_t *surface,
                                     const uint32_t *pixels,
                                     int x, int y, int width, int height);

/* Same, but with an explicit source stride so a sub-rectangle of a wider
 * buffer can be uploaded without shearing. */
void virgl_compositor_update_surface_stride(virgl_surface_t *surface,
                                            const uint32_t *pixels,
                                            int src_stride,
                                            int x, int y, int width, int height);

void virgl_compositor_clear(uint32_t argb_color);

void virgl_compositor_draw_window(virgl_surface_t *surface,
                                  int x, int y,
                                  uint8_t alpha);

/* Draw a window clipped to the given screen-space rect (e.g. the desktop work
 * area, so window content never covers the top bar or dock). */
void virgl_compositor_draw_window_clip(virgl_surface_t *surface,
                                       int x, int y, uint8_t alpha,
                                       int clip_x, int clip_y,
                                       int clip_w, int clip_h, bool do_flush);

void virgl_compositor_present(void);

/* Number of content uploads performed (diagnostics: should only grow when a
 * window's content actually changes). */
uint32_t virgl_compositor_upload_count(void);
/* Diagnostics for the guard + partial-upload path. */
uint32_t virgl_compositor_skip_count(void);    /* draws skipped inside a frame */
uint64_t virgl_compositor_upload_bytes(void);  /* bytes of window content sent */

/* Draw the mouse cursor as a GPU overlay on top of all window content. */
void virgl_compositor_draw_cursor(int x, int y, bool do_flush);

/* Batch many window/cursor draws into a single 3D submit (one virtqueue
 * round-trip per frame instead of one per window). */
void virgl_compositor_composite_begin(void);
void virgl_compositor_composite_end(bool flush);

/* Create GPU surfaces/objects before the frame batch (creation submits
 * internally, so it must not run inside composite_begin/end). */
void virgl_compositor_prepare_window(const uint32_t *pixels, int w, int h);
void virgl_compositor_prepare_cursor(void);

/* Upload window content without drawing it. Upload exactly once per frame,
 * with the sub-rectangle that actually changed (dx=dy=0, dw=dh=0 means whole
 * window). Drawing afterwards uses virgl_compositor_blit_window(..., false, ...). */
void virgl_compositor_upload_window(const uint32_t *pixels, int width, int height,
                                    int dx, int dy, int dw, int dh);

/* Composite a guest window's pixels through the GPU: the content is uploaded
 * to a cached surface and drawn as a textured quad at (x, y), clipped to the
 * given rect. */
void virgl_compositor_blit_window(int x, int y, int width, int height,
                                  const uint32_t *pixels, bool content_dirty,
                                  int clip_x, int clip_y, int clip_w, int clip_h,
                                  bool do_flush);

/* Partial upload: only (dx,dy,dw,dh) of the window's content is new. This turns
 * a one-line terminal update from a whole-window upload into a few KB. */
void virgl_compositor_blit_window_rect(int x, int y, int width, int height,
                                       const uint32_t *pixels,
                                       int dx, int dy, int dw, int dh,
                                       int clip_x, int clip_y,
                                       int clip_w, int clip_h, bool do_flush);
