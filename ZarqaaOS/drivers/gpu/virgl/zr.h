/*
 * SPDX-License-Identifier: MIT
 *
 * ZarqaaOS ZR - thin Vulkan/DX12-style layer over the virgl command channel.
 *
 * Four layers only:
 *   1. device    : context + 3D scanout (owned by virgl_compositor.c)
 *   2. command   : dword stream -> SUBMIT_3D (this file)
 *   3. pipeline  : baked TGSI PSO + descriptor sets (constant buffer, sampler)
 *   4. draws     : clear / triangles / textured quads
 *
 * Shaders are baked TGSI text shipped in the kernel image; the host parses
 * them once when the PSO is created at boot, never per frame.
 */

#pragma once

#include <stdint.h>
#include <stdbool.h>

#define ZR_CMD_CAPACITY 4096u

/* Layer 2: a command buffer is just a dword array that is handed to the
 * device in one SUBMIT_3D. Overflow is sticky: the frame is dropped instead
 * of emitting a truncated stream. */
typedef struct {
    uint32_t *base;
    uint32_t *ptr;
    uint32_t  capacity;
    bool      overflow;
} zr_cmd_t;

/* A sampled 2D resource plus the virgl sampler view object that describes it. */
typedef struct {
    uint32_t  res_id;
    uint32_t  view_handle;
    uint32_t  width;
    uint32_t  height;
    uint32_t  allocation_pages;
    uint32_t  allocation_bytes;
    uint64_t  phys;
    uint32_t *pixels;
} zr_texture_t;

/* Layer 1: device / swapchain */
bool     zr_init(uint32_t scanout_res, uint32_t width, uint32_t height);
/* CPU fallback when VirGL is absent (real hardware): same API, drawn into
 * the 2D framebuffer by zr_soft.c. */
bool     zr_init_software(uint32_t width, uint32_t height);
bool     zr_is_software(void);
bool     zr_ready(void);
void     zr_deactivate(void);
uint32_t zr_width(void);
uint32_t zr_height(void);

/* Layer 2: command buffer */
/* A command buffer owns the shared vertex stream from zr_cmd_begin() until
 * zr_cmd_submit(). zr_cmd_submit() flushes and resets that stream, so never
 * perform another submit while a buffer is being built, or its vertices are
 * lost. */
void zr_cmd_begin(zr_cmd_t *cmd);
bool zr_cmd_submit(zr_cmd_t *cmd);
/* True while a command buffer is open. Resource/surface creation submits
 * internally (sampler view creation), so it must NOT run inside a frame; callers
 * use this to defer creation to the prepare phase instead of nesting a begin. */
bool zr_cmd_is_recording(void);

/* Layer 3: PSO + descriptor sets */
void zr_bind_solid(zr_cmd_t *cmd);
void zr_bind_textured(zr_cmd_t *cmd);
void zr_set_color(zr_cmd_t *cmd, uint32_t argb);
void zr_set_tint(zr_cmd_t *cmd, uint32_t argb);
void zr_set_texture(zr_cmd_t *cmd, uint32_t view_handle);
/* Clip subsequent draws to the given screen-space rect (persisted until reset). */
void zr_set_scissor(zr_cmd_t *cmd, int x, int y, int w, int h);

/* Layer 4: draws (vertices are 5 floats: x, y, z, u, v in NDC) */
void zr_clear(zr_cmd_t *cmd, uint32_t argb);
void zr_draw_solid(zr_cmd_t *cmd, const float *verts, uint32_t vertex_count, uint32_t argb);
/* Real 3D: MVP vertex transform (CONST[0..3]) + raw vertex stream draw. */
void zr_set_constants(zr_cmd_t *cmd, uint32_t stage, uint32_t slot,
                      const float *v, uint32_t nvec4);
void zr_bind_mvp(zr_cmd_t *cmd);
void zr_draw_vertices(zr_cmd_t *cmd, const float *verts, uint32_t count, uint32_t mode);
void zr_draw_textured(zr_cmd_t *cmd, uint32_t view_handle,
                      const float *verts, uint32_t vertex_count, uint32_t tint);
/* Axis-aligned screen-space rect; corners are converted to NDC here. */
void zr_draw_rect(zr_cmd_t *cmd, uint32_t view_handle,
                  float x, float y, float w, float h, uint32_t tint);

/* Presentation: tell the host the 3D resource changed. */
void zr_flush_rect(int x, int y, int w, int h);

/* Verification: copy a rendered box back from the host into the scanout
 * backing so the CPU can inspect it. Returns the backing pointer. */
uint32_t *zr_framebuffer_cpu(void);
bool      zr_readback(int x, int y, int w, int h);
void      zr_selftest(void);

/* Textures (sampler views over host-visible 3D resources) */
zr_texture_t *zr_texture_create(uint32_t width, uint32_t height, const uint32_t *pixels);
void          zr_texture_update(zr_texture_t *tex);
void          zr_texture_update_rect(zr_texture_t *tex, int x, int y, int w, int h);
void          zr_texture_destroy(zr_texture_t *tex);
uint32_t      zr_sampler_view_create(uint32_t res_id);
