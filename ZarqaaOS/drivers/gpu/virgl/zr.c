/*
 * SPDX-License-Identifier: MIT
 *
 * ZarqaaOS ZR - virgl device, baked PSO and command encoder.
 *
 * Everything that is constant (shaders, rasterizer, blend, depth/stencil,
 * vertex layout, framebuffer, viewport, sampler state) is uploaded once at
 * boot. A frame then only writes vertices, constants, sampler views and the
 * draw itself into a 4096-dword command buffer.
 */

#include "zr.h"
#include "zr_soft.h"
#include "virgl_hw.h"
#include "virgl_protocol.h"
#include "drivers/virtio_gpu.h"
#include "kernel/pmm.h"
#include "kernel/heap.h"
#include "zarqaa/string.h"

extern uint64_t hhdm_offset;

#define ZR_CTX_ID           1u
#define ZR_SCANOUT_RES      10u

/* virgl object handles (one namespace per object type) */
#define ZR_SURFACE_HANDLE   20u
#define ZR_VS_HANDLE        21u
#define ZR_FS_SOLID_HANDLE  22u
#define ZR_FS_TEX_HANDLE    23u
#define ZR_VS_MVP_HANDLE    40u
#define ZR_VE_HANDLE        24u
#define ZR_RS_HANDLE        25u
#define ZR_BLEND_HANDLE     26u
#define ZR_DSA_HANDLE       27u
#define ZR_SAMPLER_HANDLE   28u
#define ZR_DEPTH_SURFACE_HANDLE 29u

#define ZR_VBUF_RES         30u
#define ZR_DEPTH_RES        31u
#define ZR_DSA_3D_HANDLE    32u
#define ZR_VBUF_BYTES       (64u * 1024u)
#define ZR_VERTEX_STRIDE    20u          /* x,y,z,u,v floats */
#define ZR_VERTEX_FLOATS    5u

#define ZR_TEX_RES_BASE     200u
#define ZR_VIEW_HANDLE_BASE 1000u

/* Gallium constants not worth pulling a full header for */
#define ZR_PIPE_BUFFER             0
#define ZR_PIPE_TEXTURE_2D         2
#define ZR_PIPE_BIND_DEPTH_STENCIL (1u << 0)
#define ZR_PIPE_BIND_SAMPLER_VIEW  (1u << 3)
#define ZR_PIPE_BIND_VERTEX_BUFFER (1u << 4)
#define ZR_PIPE_PRIM_LINES        1
#define ZR_PIPE_PRIM_TRIANGLES     4
#define ZR_PIPE_PRIM_TRIANGLE_STRIP 5

#define ZR_FORMAT_BGRA8        VIRGL_FORMAT_B8G8R8A8_UNORM
#define ZR_FORMAT_Z24X8        VIRGL_FORMAT_Z24X8_UNORM
#define ZR_FORMAT_R32G32B32_F  30
#define ZR_FORMAT_R32G32_F     29

/* Packed PIPE_SWIZZLE identity: X,Y,Z,W = 0,1,2,3 in 3-bit fields. */
#define ZR_SWIZZLE_IDENTITY    (0u | (1u << 3) | (2u << 6) | (3u << 9))
#define ZR_MAX_TEXTURE_DIM     16384u
#define ZR_MAX_RESOURCE_BYTES  (256u * 1024u * 1024u)
#define ZR_PIPE_FUNC_LESS      1u /* Gallium PIPE_FUNC_LESS */

/* PIPE_BLENDFACTOR_* */
#define ZR_BLEND_ONE           1u
#define ZR_BLEND_SRC_ALPHA     3u
#define ZR_BLEND_INV_SRC_ALPHA 0x13u

/* ── Layer 1: device state ── */
static bool     zr_active = false;
static bool     zr_soft = false;       /* CPU rasterizer instead of VirGL */
static uint32_t zr_w = 0;
static uint32_t zr_h = 0;
static uint32_t zr_scanout_res = ZR_SCANOUT_RES;

/* ── Vertex stream ── */
static uint64_t zr_vbuf_phys = 0;
static uint8_t *zr_vbuf_cpu = NULL;
static uint32_t zr_vbuf_used = 0;
static uint64_t zr_depth_phys = 0;
static uint32_t zr_depth_pages = 0;
static uint32_t zr_depth_bytes = 0;
static bool zr_vbuf_created = false;
static bool zr_vbuf_attached = false;
static bool zr_depth_created = false;
static bool zr_depth_attached = false;

/* ── Resource / handle allocators ── */
static uint32_t zr_next_tex_res = ZR_TEX_RES_BASE;
static uint32_t zr_next_view = ZR_VIEW_HANDLE_BASE;

/* One command buffer at a time; it is a static 16 KiB scratch area. */
static uint32_t zr_cmd_storage[ZR_CMD_CAPACITY];
/* Exactly one command buffer may be open at a time. zr_cmd_storage is a single
 * shared buffer and zr_cmd_submit resets the shared vertex stream, so a nested
 * zr_cmd_begin would silently wipe the outer frame's vertices. This pointer
 * makes that structural bug impossible: nested begins are refused loudly. */
static zr_cmd_t *zr_rec_cmd = NULL;

/* ── Baked TGSI shaders (host parses these once, at PSO creation) ── */
static const char zr_vs_text[] =
    "VERT\n"
    "DCL IN[0]\n"
    "DCL IN[1]\n"
    "DCL OUT[0], POSITION\n"
    "DCL OUT[1], GENERIC[0]\n"
    "MOV OUT[0], IN[0]\n"
    "MOV OUT[1], IN[1]\n"
    "END\n";

/* MVP transform vertex shader: clip = CONST[0..3] (rows) . position.
 * Used by the rotating-lit-cube demo to prove real 3D (perspective). */
static const char zr_vs_mvp_text[] =
    "VERT\n"
    "DCL IN[0]\n"
    "DCL IN[1]\n"
    "DCL OUT[0], POSITION\n"
    "DCL OUT[1], GENERIC[0]\n"
    "DCL CONST[0..3]\n"
    "DCL TEMP[0]\n"
    "DP4 TEMP[0].x, IN[0], CONST[0]\n"
    "DP4 TEMP[0].y, IN[0], CONST[1]\n"
    "DP4 TEMP[0].z, IN[0], CONST[2]\n"
    "DP4 TEMP[0].w, IN[0], CONST[3]\n"
    "MOV OUT[0], TEMP[0]\n"
    "MOV OUT[1], IN[1]\n"
    "END\n";

static const char zr_fs_solid_text[] =
    "FRAG\n"
    "DCL OUT[0], COLOR\n"
    "DCL CONST[0]\n"
    "MOV OUT[0], CONST[0]\n"
    "END\n";

static const char zr_fs_tex_text[] =
    "FRAG\n"
    "DCL IN[0], GENERIC[0], PERSPECTIVE\n"
    "DCL OUT[0], COLOR\n"
    "DCL CONST[0]\n"
    "DCL SAMP[0]\n"
    "DCL SVIEW[0], 2D, FLOAT\n"
    "DCL TEMP[0]\n"
    "TEX TEMP[0], IN[0], SAMP[0], 2D\n"
    "MUL OUT[0], TEMP[0], CONST[0]\n"
    "END\n";

/* ── Encoder helpers ── */

static bool zr_reserve(zr_cmd_t *cmd, uint32_t dwords) {
    if (!cmd) return false;
    if (zr_rec_cmd != cmd || !cmd->base || !cmd->ptr || cmd->overflow) {
        cmd->overflow = true;
        return false;
    }
    uint32_t used = (uint32_t)(cmd->ptr - cmd->base);
    if (used > cmd->capacity || dwords > cmd->capacity - used) {
        cmd->overflow = true;
        return false;
    }
    return true;
}

static void zr_cmd_hdr(zr_cmd_t *cmd, uint32_t code, uint32_t obj, uint32_t len) {
    if (!zr_reserve(cmd, 1 + len)) return;
    *cmd->ptr++ = VIRGL_CMD0(code, obj, len);
}

static void zr_dw(zr_cmd_t *cmd, uint32_t v) {
    if (!zr_reserve(cmd, 1)) return;
    *cmd->ptr++ = v;
}

static void zr_flt(zr_cmd_t *cmd, float f) {
    uint32_t bits;
    memcpy(&bits, &f, 4);
    zr_dw(cmd, bits);
}

static void zr_emit_shader(zr_cmd_t *cmd, uint32_t handle, uint32_t type, const char *text) {
    uint32_t raw_len = (uint32_t)strlen(text) + 1;      /* include NUL */
    uint8_t padded[512];
    if (raw_len > sizeof(padded)) {
        cmd->overflow = true;                           /* refuse oversized shader */
        return;
    }
    uint32_t text_dwords = (raw_len + 3u) / 4u;

    zr_cmd_hdr(cmd, VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_SHADER, 5u + text_dwords);
    zr_dw(cmd, handle);
    zr_dw(cmd, type);
    zr_dw(cmd, raw_len);          /* OFFLEN: full shader text length */
    zr_dw(cmd, 256);              /* token budget for the host parser */
    zr_dw(cmd, 0);                /* stream-output count */

    memset(padded, 0, sizeof(padded));
    memcpy(padded, text, raw_len);
    for (uint32_t i = 0; i < text_dwords; i++) {
        uint32_t v;
        memcpy(&v, padded + i * 4, 4);
        zr_dw(cmd, v);
    }
}

static void zr_bind_object(zr_cmd_t *cmd, uint32_t obj, uint32_t handle) {
    zr_cmd_hdr(cmd, VIRGL_CCMD_BIND_OBJECT, obj, 1);
    zr_dw(cmd, handle);
}

static void zr_bind_shader(zr_cmd_t *cmd, uint32_t handle, uint32_t type) {
    zr_cmd_hdr(cmd, VIRGL_CCMD_BIND_SHADER, 0, 2);
    zr_dw(cmd, handle);
    zr_dw(cmd, type);
}

/* ── Layer 1: PSO creation ── */

static bool zr_build_pso(void) {
    zr_cmd_t cmd;
    zr_cmd_begin(&cmd);

    /* Shaders: created once, rebound per pipeline switch. */
    zr_emit_shader(&cmd, ZR_VS_HANDLE, PIPE_SHADER_VERTEX, zr_vs_text);
    zr_emit_shader(&cmd, ZR_FS_SOLID_HANDLE, PIPE_SHADER_FRAGMENT, zr_fs_solid_text);
    zr_emit_shader(&cmd, ZR_FS_TEX_HANDLE, PIPE_SHADER_FRAGMENT, zr_fs_tex_text);
    zr_emit_shader(&cmd, ZR_VS_MVP_HANDLE, PIPE_SHADER_VERTEX, zr_vs_mvp_text);

    /* Rasterizer: no culling, solid fill, half-pixel center (D3D/Vulkan-like). */
    zr_cmd_hdr(&cmd, VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_RASTERIZER, 9);
    zr_dw(&cmd, ZR_RS_HANDLE);
    zr_dw(&cmd, (1u << 1) | (1u << 14) | (1u << 29)); /* DEPTH_CLIP | SCISSOR | HALF_PIXEL_CENTER */
    zr_flt(&cmd, 1.0f);                    /* point size */
    zr_dw(&cmd, 0);                        /* sprite coord enable */
    zr_dw(&cmd, 0);                        /* line stipple / clip planes */
    zr_flt(&cmd, 1.0f);                    /* line width */
    zr_flt(&cmd, 0.0f);                    /* offset units */
    zr_flt(&cmd, 0.0f);                    /* offset scale */
    zr_flt(&cmd, 0.0f);                    /* offset clamp */

    /* Blend: standard straight-alpha over, color mask on RT0. */
    uint32_t s2 = (1u << 0)                              /* blend enable */
                | ((0u & 0x7u) << 1)                     /* ADD */
                | ((ZR_BLEND_SRC_ALPHA & 0x1Fu) << 4)
                | ((ZR_BLEND_INV_SRC_ALPHA & 0x1Fu) << 9)
                | ((0u & 0x7u) << 14)                    /* alpha ADD */
                | ((ZR_BLEND_ONE & 0x1Fu) << 17)
                | ((ZR_BLEND_INV_SRC_ALPHA & 0x1Fu) << 22)
                | ((0xFu & 0xFu) << 27);
    zr_cmd_hdr(&cmd, VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_BLEND, 11);
    zr_dw(&cmd, ZR_BLEND_HANDLE);
    zr_dw(&cmd, 0);                        /* independent blend / logicop off */
    zr_dw(&cmd, 0);                        /* logicop func */
    zr_dw(&cmd, s2);
    for (int i = 1; i < 8; i++) zr_dw(&cmd, 0);

    /* 2D state: depth test disabled, but keep the depth write mask set so
     * depth clears are not accidentally masked by host GL state. */
    zr_cmd_hdr(&cmd, VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_DSA, 5);
    zr_dw(&cmd, ZR_DSA_HANDLE);
    zr_dw(&cmd, (1u << 1)); /* depth disabled, depth writemask enabled */
    zr_dw(&cmd, 0); zr_dw(&cmd, 0); zr_dw(&cmd, 0);

    /* 3D state: depth test + write enabled, compare LESS. */
    zr_cmd_hdr(&cmd, VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_DSA, 5);
    zr_dw(&cmd, ZR_DSA_3D_HANDLE);
    zr_dw(&cmd, (1u << 0) | (1u << 1) | (ZR_PIPE_FUNC_LESS << 2));
    zr_dw(&cmd, 0); zr_dw(&cmd, 0); zr_dw(&cmd, 0);

    /* Vertex layout: position (3 floats) + texcoord (2 floats). */
    zr_cmd_hdr(&cmd, VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_VERTEX_ELEMENTS, 9);
    zr_dw(&cmd, ZR_VE_HANDLE);
    zr_dw(&cmd, 0);                        /* src_offset */
    zr_dw(&cmd, 0);                        /* instance_divisor */
    zr_dw(&cmd, 0);                        /* vertex_buffer_index */
    zr_dw(&cmd, ZR_FORMAT_R32G32B32_F);
    zr_dw(&cmd, 12);                       /* src_offset: after position */
    zr_dw(&cmd, 0);                        /* instance_divisor */
    zr_dw(&cmd, 0);                        /* vertex_buffer_index */
    zr_dw(&cmd, ZR_FORMAT_R32G32_F);

    /* Bind the static pipeline once. */
    zr_bind_object(&cmd, VIRGL_OBJECT_RASTERIZER, ZR_RS_HANDLE);
    zr_bind_object(&cmd, VIRGL_OBJECT_BLEND, ZR_BLEND_HANDLE);
    zr_bind_object(&cmd, VIRGL_OBJECT_DSA, ZR_DSA_HANDLE);
    zr_bind_object(&cmd, VIRGL_OBJECT_VERTEX_ELEMENTS, ZR_VE_HANDLE);

    /* Surface over the 3D scanout resource. */
    zr_cmd_hdr(&cmd, VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_SURFACE, 5);
    zr_dw(&cmd, ZR_SURFACE_HANDLE);
    zr_dw(&cmd, zr_scanout_res);
    zr_dw(&cmd, ZR_FORMAT_BGRA8);          /* surfaces carry no target bits */
    zr_dw(&cmd, 0);                        /* level */
    zr_dw(&cmd, 0);                        /* first|last layer */

    /* Real depth surface attached to the per-framebuffer Z24X8 resource. */
    zr_cmd_hdr(&cmd, VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_SURFACE, 5);
    zr_dw(&cmd, ZR_DEPTH_SURFACE_HANDLE);
    zr_dw(&cmd, ZR_DEPTH_RES);
    zr_dw(&cmd, ZR_FORMAT_Z24X8);
    zr_dw(&cmd, 0);                        /* level */
    zr_dw(&cmd, 0);                        /* first|last layer */

    /* Render pass: one color attachment plus a depth attachment. */
    zr_cmd_hdr(&cmd, VIRGL_CCMD_SET_FRAMEBUFFER_STATE, 0, 3);
    zr_dw(&cmd, 1);                        /* nr_cbufs */
    zr_dw(&cmd, ZR_DEPTH_SURFACE_HANDLE);
    zr_dw(&cmd, ZR_SURFACE_HANDLE);

    /* Viewport: start slot + scale/translate, set once (state is persistent). */
    zr_cmd_hdr(&cmd, VIRGL_CCMD_SET_VIEWPORT_STATE, 0, 7);
    zr_dw(&cmd, 0);
    zr_flt(&cmd, (float)zr_w / 2.0f);
    zr_flt(&cmd, (float)zr_h / 2.0f);
    zr_flt(&cmd, 0.5f);
    zr_flt(&cmd, (float)zr_w / 2.0f);
    zr_flt(&cmd, (float)zr_h / 2.0f);
    zr_flt(&cmd, 0.5f);

    /* Scissor is enabled in the rasterizer, so prime it to the full target;
     * otherwise the zeroed default would clip every draw away. */
    zr_set_scissor(&cmd, 0, 0, (int)zr_w, (int)zr_h);

    /* Sampler: clamp-to-edge, bilinear, no mipmaps. */
    uint32_t wrap = 2u;                    /* CLAMP_TO_EDGE */
    uint32_t samp_s0 = (wrap << 0) | (wrap << 3) | (wrap << 6)
                     | (1u << 9)          /* min linear */
                     | (0u << 11)         /* no mip filter */
                     | (1u << 13);        /* mag linear */
    zr_cmd_hdr(&cmd, VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_SAMPLER_STATE, 9);
    zr_dw(&cmd, ZR_SAMPLER_HANDLE);
    zr_dw(&cmd, samp_s0);
    zr_flt(&cmd, 0.0f);                    /* lod bias */
    zr_flt(&cmd, 0.0f);                    /* min lod */
    zr_flt(&cmd, 1000.0f);                 /* max lod */
    zr_flt(&cmd, 0.0f); zr_flt(&cmd, 0.0f); zr_flt(&cmd, 0.0f); zr_flt(&cmd, 0.0f);

    zr_cmd_hdr(&cmd, VIRGL_CCMD_BIND_SAMPLER_STATES, 0, 3);
    zr_dw(&cmd, PIPE_SHADER_FRAGMENT);
    zr_dw(&cmd, 0);                        /* start slot */
    zr_dw(&cmd, ZR_SAMPLER_HANDLE);

    bool ok = zr_cmd_submit(&cmd);
    kprintf("ZR: PSO built (%u dwords) ok=%d\n",
            (uint32_t)(cmd.ptr - cmd.base), ok);
    return ok;
}

bool zr_init(uint32_t scanout_res, uint32_t width, uint32_t height) {
    if (zr_active || width == 0 || height == 0 ||
        width > ZR_MAX_TEXTURE_DIM || height > ZR_MAX_TEXTURE_DIM) return false;
    if (!virtio_gpu_is_active() || !virtio_gpu_has_virgl()) return false;

    uint64_t depth_bytes64 = (uint64_t)width * (uint64_t)height * 4u;
    if (depth_bytes64 == 0 || depth_bytes64 > ZR_MAX_RESOURCE_BYTES ||
        depth_bytes64 > 0xFFFFFFFFu) return false;

    zr_scanout_res = scanout_res ? scanout_res : ZR_SCANOUT_RES;
    zr_w = width;
    zr_h = height;
    zr_vbuf_used = 0;
    zr_rec_cmd = NULL;

    const uint32_t vbuf_pages = (ZR_VBUF_BYTES + PAGE_SIZE - 1u) / PAGE_SIZE;
    zr_vbuf_phys = pmm_alloc_blocks(vbuf_pages);
    if (!zr_vbuf_phys) {
        kprintf("ZR: out of memory for the vertex stream\n");
        goto fail;
    }
    zr_vbuf_cpu = (uint8_t *)(zr_vbuf_phys + hhdm_offset);
    memset(zr_vbuf_cpu, 0, ZR_VBUF_BYTES);

    if (!virtio_gpu_create_3d_resource_with_backing(ZR_VBUF_RES, ZR_PIPE_BUFFER, 0,
                                                    ZR_PIPE_BIND_VERTEX_BUFFER,
                                                    ZR_VBUF_BYTES, 1,
                                                    zr_vbuf_phys, ZR_VBUF_BYTES)) {
        kprintf("ZR: failed to create vertex stream resource\n");
        goto fail;
    }
    zr_vbuf_created = true;
    if (!virtio_gpu_ctx_attach_resource(ZR_CTX_ID, ZR_VBUF_RES)) {
        kprintf("ZR: failed to attach vertex stream resource\n");
        virtio_gpu_resource_unref(ZR_VBUF_RES);
        zr_vbuf_created = false;
        goto fail;
    }
    zr_vbuf_attached = true;

    zr_depth_bytes = (uint32_t)depth_bytes64;
    zr_depth_pages = (uint32_t)((depth_bytes64 + PAGE_SIZE - 1u) / PAGE_SIZE);
    zr_depth_phys = pmm_alloc_blocks(zr_depth_pages);
    if (!zr_depth_phys) {
        kprintf("ZR: out of memory for the depth buffer\n");
        goto fail;
    }
    memset((void *)(zr_depth_phys + hhdm_offset), 0, zr_depth_bytes);

    if (!virtio_gpu_create_3d_resource_with_backing(ZR_DEPTH_RES,
                                                    ZR_PIPE_TEXTURE_2D,
                                                    ZR_FORMAT_Z24X8,
                                                    ZR_PIPE_BIND_DEPTH_STENCIL,
                                                    width, height,
                                                    zr_depth_phys, zr_depth_bytes)) {
        kprintf("ZR: failed to create Z24X8 depth resource\n");
        goto fail;
    }
    zr_depth_created = true;
    if (!virtio_gpu_ctx_attach_resource(ZR_CTX_ID, ZR_DEPTH_RES)) {
        kprintf("ZR: failed to attach depth resource\n");
        virtio_gpu_resource_unref(ZR_DEPTH_RES);
        zr_depth_created = false;
        goto fail;
    }
    zr_depth_attached = true;

    zr_active = true;
    if (!zr_build_pso()) {
        kprintf("ZR: pipeline creation failed\n");
        zr_active = false;
        goto fail;
    }

    kprintf("ZR: device ready (%ux%u), depth buffer enabled, PSO cached, %u KiB vertex stream\n",
            zr_w, zr_h, ZR_VBUF_BYTES / 1024);
    return true;

fail:
    zr_active = false;
    zr_rec_cmd = NULL;
    zr_vbuf_used = 0;
    if (zr_depth_attached) virtio_gpu_ctx_detach_resource(ZR_CTX_ID, ZR_DEPTH_RES);
    if (zr_depth_created) virtio_gpu_resource_unref(ZR_DEPTH_RES);
    zr_depth_attached = false;
    zr_depth_created = false;
    if (zr_depth_phys) pmm_free_blocks(zr_depth_phys, zr_depth_pages);
    zr_depth_phys = 0;
    zr_depth_pages = 0;
    zr_depth_bytes = 0;

    if (zr_vbuf_attached) virtio_gpu_ctx_detach_resource(ZR_CTX_ID, ZR_VBUF_RES);
    if (zr_vbuf_created) virtio_gpu_resource_unref(ZR_VBUF_RES);
    zr_vbuf_attached = false;
    zr_vbuf_created = false;
    if (zr_vbuf_phys) pmm_free_blocks(zr_vbuf_phys, vbuf_pages);
    zr_vbuf_phys = 0;
    zr_vbuf_cpu = NULL;
    zr_w = zr_h = 0;
    return false;
}

bool zr_ready(void) { return zr_active; }
uint32_t zr_width(void) { return zr_w; }
uint32_t zr_height(void) { return zr_h; }

/* Device reset invalidates every host-side resource/context the ZR layer owns.
 * Stop issuing VirGL commands until a future re-init rebuilds the pipeline. */
void zr_deactivate(void) {
    zr_active = false;
    zr_rec_cmd = NULL;
    zr_vbuf_used = 0;
}

/* CPU backend: same API, rasterized into the 2D framebuffer (no VirGL). */
bool zr_init_software(uint32_t width, uint32_t height) {
    if (zr_active || width == 0 || height == 0) return false;
    if (!zrs_init(width, height)) return false;
    zr_w = width;
    zr_h = height;
    zr_rec_cmd = NULL;
    zr_soft = true;
    zr_active = true;
    return true;
}

bool zr_is_software(void) { return zr_soft; }

/* ── Layer 2: command buffer ── */

void zr_cmd_begin(zr_cmd_t *cmd) {
    if (!cmd) return;
    if (zr_rec_cmd) {
        /* Refuse nesting: recording into the shared buffer now would corrupt
         * the command buffer that is already open. Drop the (inner) frame. */
        kprintf("ZR: nested cmd_begin REFUSED (would wipe vertex stream)\n");
        cmd->base = cmd->ptr = zr_cmd_storage;
        cmd->capacity = ZR_CMD_CAPACITY;
        cmd->overflow = true;
        return;
    }
    cmd->base = zr_cmd_storage;
    cmd->ptr = zr_cmd_storage;
    cmd->capacity = ZR_CMD_CAPACITY;
    cmd->overflow = false;
    zr_vbuf_used = 0;
    zr_rec_cmd = cmd;
}

bool zr_cmd_submit(zr_cmd_t *cmd) {
    if (!cmd || zr_rec_cmd != cmd) return false;
    zr_rec_cmd = NULL;                         /* close recording first */
    if (!zr_active) { zr_vbuf_used = 0; return false; }
    if (zr_soft) return !cmd->overflow;        /* draws already rasterized */
    if (cmd->overflow) {
        zr_vbuf_used = 0;
        kprintf("ZR: invalid/overflowed command buffer, frame dropped\n");
        return false;
    }

    /* Upload the vertices this frame appended before the GPU reads them. */
    if (zr_vbuf_used) {
        virtio_gpu_transfer_3d_box(ZR_VBUF_RES, 0, 0, 0, zr_vbuf_used, 1, 1);
        zr_vbuf_used = 0;
    }

    uint32_t dwords = (uint32_t)(cmd->ptr - cmd->base);
    if (dwords == 0) return true;

    bool ok = virtio_gpu_submit_3d_stream(ZR_CTX_ID, cmd->base, dwords);
    if (!ok) {
        kprintf("ZR: SUBMIT_3D failed (%u dwords)\n", dwords);
    }
    return ok;
}

bool zr_cmd_is_recording(void) { return zr_rec_cmd != NULL; }

/* ── Layer 3: pipeline + descriptors ── */

void zr_bind_solid(zr_cmd_t *cmd) {
    if (!zr_active || !cmd) return;
    if (zr_soft) { zrs_bind(ZRS_PIPE_SOLID); return; }
    zr_bind_object(cmd, VIRGL_OBJECT_DSA, ZR_DSA_HANDLE);
    zr_bind_shader(cmd, ZR_VS_HANDLE, PIPE_SHADER_VERTEX);
    zr_bind_shader(cmd, ZR_FS_SOLID_HANDLE, PIPE_SHADER_FRAGMENT);
}

void zr_bind_textured(zr_cmd_t *cmd) {
    if (!zr_active || !cmd) return;
    if (zr_soft) { zrs_bind(ZRS_PIPE_TEXTURED); return; }
    zr_bind_object(cmd, VIRGL_OBJECT_DSA, ZR_DSA_HANDLE);
    zr_bind_shader(cmd, ZR_VS_HANDLE, PIPE_SHADER_VERTEX);
    zr_bind_shader(cmd, ZR_FS_TEX_HANDLE, PIPE_SHADER_FRAGMENT);
}

void zr_set_color(zr_cmd_t *cmd, uint32_t argb) {
    if (zr_soft) { zrs_set_color(argb); return; }
    zr_cmd_hdr(cmd, VIRGL_CCMD_SET_CONSTANT_BUFFER, 0, 6);
    zr_dw(cmd, PIPE_SHADER_FRAGMENT);
    zr_dw(cmd, 0);                          /* constant slot */
    zr_flt(cmd, ((argb >> 16) & 0xFF) / 255.0f);
    zr_flt(cmd, ((argb >> 8) & 0xFF) / 255.0f);
    zr_flt(cmd, (argb & 0xFF) / 255.0f);
    zr_flt(cmd, ((argb >> 24) & 0xFF) / 255.0f);
}

void zr_set_tint(zr_cmd_t *cmd, uint32_t argb) {
    zr_set_color(cmd, argb);                /* same FS constant slot */
}

void zr_set_texture(zr_cmd_t *cmd, uint32_t view_handle) {
    if (zr_soft) { zrs_set_texture(view_handle); return; }
    zr_cmd_hdr(cmd, VIRGL_CCMD_SET_SAMPLER_VIEWS, 0, 3);
    zr_dw(cmd, PIPE_SHADER_FRAGMENT);
    zr_dw(cmd, 0);                          /* start slot */
    zr_dw(cmd, view_handle);
}

void zr_set_scissor(zr_cmd_t *cmd, int x, int y, int w, int h) {
    if (!zr_active || !cmd || zr_rec_cmd != cmd) return;

    /* Clip using 64-bit intermediates; protocol coordinates are 16-bit. */
    int64_t x0 = x, y0 = y, x1 = (int64_t)x + w, y1 = (int64_t)y + h;
    if (w < 0 || h < 0) { x1 = x0; y1 = y0; }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x0 > zr_w) x0 = zr_w;
    if (y0 > zr_h) y0 = zr_h;
    if (x1 > zr_w) x1 = zr_w;
    if (y1 > zr_h) y1 = zr_h;
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;

    if (zr_soft) { zrs_set_scissor((int)x0, (int)y0, (int)x1, (int)y1); return; }
    zr_cmd_hdr(cmd, VIRGL_CCMD_SET_SCISSOR_STATE, 0, 3);
    zr_dw(cmd, 0);                          /* start slot */
    zr_dw(cmd, ((uint32_t)x0 & 0xFFFFu) | (((uint32_t)y0 & 0xFFFFu) << 16));
    zr_dw(cmd, ((uint32_t)x1 & 0xFFFFu) | (((uint32_t)y1 & 0xFFFFu) << 16));
}

/* ── Layer 4: draws ── */

void zr_clear(zr_cmd_t *cmd, uint32_t argb) {
    if (!cmd) return;
    if (zr_soft) { if (zr_rec_cmd == cmd) zrs_clear(argb); return; }
    zr_cmd_hdr(cmd, VIRGL_CCMD_CLEAR, 0, 8);
    zr_dw(cmd, PIPE_CLEAR_COLOR0 | PIPE_CLEAR_DEPTH);
    zr_flt(cmd, ((argb >> 16) & 0xFF) / 255.0f);
    zr_flt(cmd, ((argb >> 8) & 0xFF) / 255.0f);
    zr_flt(cmd, (argb & 0xFF) / 255.0f);
    zr_flt(cmd, ((argb >> 24) & 0xFF) / 255.0f);
    zr_dw(cmd, 0x00000000u); zr_dw(cmd, 0x3FF00000u); /* double 1.0 */
    zr_dw(cmd, 0);                          /* stencil */
}

static uint32_t zr_append_vertices(const float *verts, uint32_t count) {
    if (!verts || count == 0 || count > ZR_VBUF_BYTES / ZR_VERTEX_STRIDE)
        return 0xFFFFFFFFu;
    uint32_t bytes = count * ZR_VERTEX_STRIDE;
    if (zr_vbuf_used > ZR_VBUF_BYTES || bytes > ZR_VBUF_BYTES - zr_vbuf_used)
        return 0xFFFFFFFFu;
    memcpy(zr_vbuf_cpu + zr_vbuf_used, verts, bytes);
    uint32_t offset = zr_vbuf_used;
    zr_vbuf_used += bytes;
    return offset;
}

static void zr_emit_draw(zr_cmd_t *cmd, uint32_t mode, uint32_t count) {
    zr_cmd_hdr(cmd, VIRGL_CCMD_DRAW_VBO, 0, 12);
    zr_dw(cmd, 0);                          /* start */
    zr_dw(cmd, count);
    zr_dw(cmd, mode);
    zr_dw(cmd, 0);                          /* indexed */
    zr_dw(cmd, 1);                          /* instance count */
    zr_dw(cmd, 0);                          /* index bias */
    zr_dw(cmd, 0);                          /* start instance */
    zr_dw(cmd, 0);                          /* primitive restart */
    zr_dw(cmd, 0);                          /* restart index */
    zr_dw(cmd, 0);                          /* min index */
    zr_dw(cmd, 0xFFFFFFFFu);                /* max index */
    zr_dw(cmd, 0);                          /* count from SO */
}

static bool zr_draw_stream(zr_cmd_t *cmd, const float *verts, uint32_t count,
                           uint32_t mode) {
    if (!cmd || zr_rec_cmd != cmd || !verts || count == 0) return false;
    if (zr_soft) {
        if (!cmd->overflow) zrs_draw(verts, count, mode);
        return true;
    }
    uint32_t offset = zr_append_vertices(verts, count);
    if (offset == 0xFFFFFFFFu) {
        cmd->overflow = true;
        kprintf("ZR: vertex stream full/invalid draw; frame dropped\n");
        return false;
    }

    zr_cmd_hdr(cmd, VIRGL_CCMD_SET_VERTEX_BUFFERS, 0, 3);
    zr_dw(cmd, ZR_VERTEX_STRIDE);
    zr_dw(cmd, offset);
    zr_dw(cmd, ZR_VBUF_RES);

    zr_emit_draw(cmd, mode, count);
    return true;
}

void zr_draw_solid(zr_cmd_t *cmd, const float *verts, uint32_t vertex_count, uint32_t argb) {
    if (!zr_active || !verts || vertex_count == 0) return;
    zr_bind_solid(cmd);
    zr_set_color(cmd, argb);
    zr_draw_stream(cmd, verts, vertex_count, ZR_PIPE_PRIM_TRIANGLES);
}

void zr_draw_textured(zr_cmd_t *cmd, uint32_t view_handle,
                      const float *verts, uint32_t vertex_count, uint32_t tint) {
    if (!zr_active || !verts || vertex_count == 0 || !view_handle) return;
    zr_bind_textured(cmd);
    zr_set_tint(cmd, tint);
    zr_set_texture(cmd, view_handle);
    zr_draw_stream(cmd, verts, vertex_count, ZR_PIPE_PRIM_TRIANGLES);
}

void zr_draw_rect(zr_cmd_t *cmd, uint32_t view_handle,
                  float x, float y, float w, float h, uint32_t tint) {
    if (!zr_active || !view_handle || w <= 0.0f || h <= 0.0f) return;

    /* Screen pixels -> clip space. The host presents the scanout bottom-up,
     * so screen row r maps to NDC y = r/h*2 - 1 (row 0 is the top of the
     * image and lands on NDC -1). */
    float x0 = (x / (float)zr_w) * 2.0f - 1.0f;
    float x1 = ((x + w) / (float)zr_w) * 2.0f - 1.0f;
    float y0 = (y / (float)zr_h) * 2.0f - 1.0f;
    float y1 = ((y + h) / (float)zr_h) * 2.0f - 1.0f;

    /* Guest images are stored top-down, and v=0 samples the texture's first
     * row, so the top edge of the quad carries v=0. */
    const float verts[30] = {
        x0, y0, 0.0f, 0.0f, 0.0f,
        x1, y0, 0.0f, 1.0f, 0.0f,
        x0, y1, 0.0f, 0.0f, 1.0f,

        x1, y0, 0.0f, 1.0f, 0.0f,
        x1, y1, 0.0f, 1.0f, 1.0f,
        x0, y1, 0.0f, 0.0f, 1.0f,
    };

    zr_draw_textured(cmd, view_handle, verts, 6, tint);
}

/* ── Presentation ── */

void zr_flush_rect(int x, int y, int w, int h) {
    if (!zr_active || w <= 0 || h <= 0) return;
    int64_t x0 = x, y0 = y, x1 = (int64_t)x + w, y1 = (int64_t)y + h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > zr_w) x1 = zr_w;
    if (y1 > zr_h) y1 = zr_h;
    if (x1 <= x0 || y1 <= y0) return;
    if (zr_soft) { zrs_present((int)x0, (int)y0, (int)(x1 - x0), (int)(y1 - y0)); return; }

    virtio_gpu_resource_flush_t flush = {0};
    flush.hdr.type = VIRTIO_GPU_CMD_RESOURCE_FLUSH;
    flush.resource_id = zr_scanout_res;
    flush.r.x = (uint32_t)x0;
    flush.r.y = (uint32_t)y0;
    flush.r.width = (uint32_t)(x1 - x0);
    flush.r.height = (uint32_t)(y1 - y0);

    virtio_gpu_ctrl_hdr_t resp = {0};
    virtio_gpu_submit_cmd(&flush, sizeof(flush), &resp, sizeof(resp));
}

/* ── Verification ── */
uint32_t *zr_framebuffer_cpu(void) {
    if (zr_soft) return zrs_color_buffer();   /* row stride: zrs_stride() pixels */
    uint64_t phys = virtio_gpu_framebuffer_phys();
    if (!phys) return NULL;
    return (uint32_t *)(phys + hhdm_offset);
}

bool zr_readback(int x, int y, int w, int h) {
    if (!zr_active || w <= 0 || h <= 0 || x < 0 || y < 0) return false;
    if ((uint64_t)(uint32_t)x + (uint64_t)(uint32_t)w > zr_w ||
        (uint64_t)(uint32_t)y + (uint64_t)(uint32_t)h > zr_h) return false;
    if (zr_soft) return true;                 /* pixels already live in RAM */

    virtio_gpu_transfer_3d_from_host(zr_scanout_res, (uint32_t)x, (uint32_t)y,
                                     (uint32_t)w, (uint32_t)h, zr_w * 4u);
    return true;
}

/* ── Textures / sampler views ── */
uint32_t zr_sampler_view_create(uint32_t res_id) {
    if (zr_soft) return 0;                    /* views come from zr_texture_create */
    if (!zr_active || !res_id || zr_cmd_is_recording() ||
        zr_next_view == 0 || zr_next_view == 0xFFFFFFFFu) return 0;

    uint32_t handle = zr_next_view++;

    zr_cmd_t cmd;
    zr_cmd_begin(&cmd);
    zr_cmd_hdr(&cmd, VIRGL_CCMD_CREATE_OBJECT, VIRGL_OBJECT_SAMPLER_VIEW, 6);
    zr_dw(&cmd, handle);
    zr_dw(&cmd, res_id);
    /* The texture target lives in the top byte of the format dword. */
    zr_dw(&cmd, ZR_FORMAT_BGRA8 | (ZR_PIPE_TEXTURE_2D << 24));
    zr_dw(&cmd, 0);                         /* first layer */
    zr_dw(&cmd, 0);                         /* last layer */
    /* Identity swizzle X,Y,Z,W. Zero means (X,X,X,X), which makes every
     * channel read the same component (and vrend remaps X through the
     * format's BGRA swizzle, so the whole sample comes out blue). */
    zr_dw(&cmd, ZR_SWIZZLE_IDENTITY);
    if (!zr_cmd_submit(&cmd)) return 0;
    return handle;
}

zr_texture_t *zr_texture_create(uint32_t width, uint32_t height, const uint32_t *pixels) {
    if (zr_soft) {
        if (zr_cmd_is_recording() || width == 0 || height == 0 ||
            width > ZR_MAX_TEXTURE_DIM || height > ZR_MAX_TEXTURE_DIM ||
            (uint64_t)width * height * 4u > ZR_MAX_RESOURCE_BYTES) return NULL;
        return zrs_texture_create(width, height, pixels);
    }
    if (!zr_active || zr_cmd_is_recording() || width == 0 || height == 0 ||
        width > ZR_MAX_TEXTURE_DIM || height > ZR_MAX_TEXTURE_DIM ||
        zr_next_tex_res == 0 || zr_next_tex_res == 0xFFFFFFFFu) return NULL;

    uint64_t bytes64 = (uint64_t)width * (uint64_t)height * 4u;
    if (bytes64 == 0 || bytes64 > ZR_MAX_RESOURCE_BYTES || bytes64 > 0xFFFFFFFFu)
        return NULL;
    uint32_t bytes = (uint32_t)bytes64;
    uint32_t pages = (uint32_t)((bytes64 + PAGE_SIZE - 1u) / PAGE_SIZE);

    zr_texture_t *tex = (zr_texture_t *)kmalloc(sizeof(zr_texture_t));
    if (!tex) return NULL;
    memset(tex, 0, sizeof(*tex));

    tex->res_id = zr_next_tex_res++;
    tex->width = width;
    tex->height = height;
    tex->allocation_pages = pages;
    tex->allocation_bytes = bytes;
    tex->phys = pmm_alloc_blocks(pages);
    if (!tex->phys) {
        kfree(tex);
        return NULL;
    }
    tex->pixels = (uint32_t *)(tex->phys + hhdm_offset);
    memset(tex->pixels, 0, bytes);
    if (pixels) memcpy(tex->pixels, pixels, bytes);

    if (!virtio_gpu_create_3d_resource_with_backing(tex->res_id, ZR_PIPE_TEXTURE_2D,
                                                    ZR_FORMAT_BGRA8,
                                                    ZR_PIPE_BIND_SAMPLER_VIEW,
                                                    width, height,
                                                    tex->phys, bytes)) {
        kprintf("ZR: texture %ux%u creation failed\n", width, height);
        tex->res_id = 0; /* resource was never created on the host */
        zr_texture_destroy(tex);
        return NULL;
    }
    if (!virtio_gpu_ctx_attach_resource(ZR_CTX_ID, tex->res_id)) {
        virtio_gpu_resource_unref(tex->res_id);
        tex->res_id = 0;
        zr_texture_destroy(tex);
        return NULL;
    }

    /* Upload before creating its sampler view so the host sees initialized data. */
    zr_texture_update(tex);
    tex->view_handle = zr_sampler_view_create(tex->res_id);
    if (!tex->view_handle) {
        zr_texture_destroy(tex);
        return NULL;
    }
    return tex;
}

void zr_texture_update(zr_texture_t *tex) {
    if (!zr_active || !tex || !tex->pixels || zr_soft) return;   /* CPU samples pixels directly */
    virtio_gpu_transfer_3d_stride(tex->res_id, 0, 0,
                                  (int)tex->width, (int)tex->height,
                                  tex->width * 4u);
}

void zr_texture_update_rect(zr_texture_t *tex, int x, int y, int w, int h) {
    if (!zr_active || !tex || !tex->pixels || w <= 0 || h <= 0 || zr_soft) return;
    int64_t x0 = x, y0 = y, x1 = (int64_t)x + w, y1 = (int64_t)y + h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > tex->width) x1 = tex->width;
    if (y1 > tex->height) y1 = tex->height;
    if (x1 <= x0 || y1 <= y0) return;
    virtio_gpu_transfer_3d_stride(tex->res_id, (int)x0, (int)y0,
                                  (int)(x1 - x0), (int)(y1 - y0), tex->width * 4u);
}

void zr_texture_destroy(zr_texture_t *tex) {
    if (!tex) return;
    if (zr_cmd_is_recording()) {
        kprintf("ZR: texture destroy deferred/rejected while a frame is recording\n");
        return;
    }
    if (zr_soft) { zrs_texture_destroy(tex); return; }

    /* Release the sampler view object first, then detach and drop the host
     * resource, then hand the backing pages back to the allocator. */
    if (zr_active && tex->view_handle) {
        zr_cmd_t cmd;
        zr_cmd_begin(&cmd);
        zr_cmd_hdr(&cmd, VIRGL_CCMD_DESTROY_OBJECT, VIRGL_OBJECT_SAMPLER_VIEW, 1);
        zr_dw(&cmd, tex->view_handle);
        zr_cmd_submit(&cmd);
    }

    if (tex->res_id) {
        virtio_gpu_ctx_detach_resource(ZR_CTX_ID, tex->res_id);
        virtio_gpu_resource_unref(tex->res_id);
    }

    if (tex->phys && tex->allocation_pages) {
        pmm_free_blocks(tex->phys, tex->allocation_pages);
    }

    kfree(tex);
}

/* ── Stage-by-stage self test ──
 * Each stage renders, reads the host texture back, and prints one pixel so a
 * failing layer is obvious from the serial log alone. */
void zr_selftest(void) {
    if (zr_soft) { zrs_selftest(); return; }
    if (!zr_active) {
        kprintf("ZR selftest: pipeline inactive\n");
        return;
    }

    uint32_t *fb = zr_framebuffer_cpu();
    if (!fb) {
        kprintf("ZR selftest: no framebuffer backing\n");
        return;
    }

    zr_cmd_t cmd;

    /* Stage 0: write a sentinel into the backing, then read the same box back
     * from the host. If the sentinel survives, the readback is a no-op. */
    fb[100 * zr_w + 100] = 0xDEADBEEFu;
    zr_readback(100, 100, 4, 4);
    kprintf("ZR selftest 0 readback: pixel=%08x (sentinel %08x)\n",
            fb[100 * zr_w + 100], 0xDEADBEEFu);

    /* Stage 1: clear the whole target to magenta. */
    zr_cmd_begin(&cmd);
    zr_clear(&cmd, 0xFFFF00FFu);
    bool ok = zr_cmd_submit(&cmd);
    zr_readback(8, 8, 8, 8);
    kprintf("ZR selftest 1 clear: submit=%d pixel=%08x\n", ok, fb[8 * zr_w + 8]);

    /* Stage 2: solid triangle covering the whole target. */
    const float tri[15] = {
        -1.0f, -1.0f, 0.0f, 0.0f, 0.0f,
         3.0f, -1.0f, 0.0f, 0.0f, 0.0f,
        -1.0f,  3.0f, 0.0f, 0.0f, 0.0f,
    };
    zr_cmd_begin(&cmd);
    zr_draw_solid(&cmd, tri, 3, 0xFFFF8000u);
    ok = zr_cmd_submit(&cmd);
    zr_readback(8, 8, 8, 8);
    kprintf("ZR selftest 2 solid: submit=%d pixel=%08x\n", ok, fb[8 * zr_w + 8]);

    /* Stage 3: 2x2 texture, full-screen quad. Quadrant centres must read
     * red / green / blue / white and reveal the vertical orientation. */
    uint32_t quad_px[4] = { 0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu, 0xFFFFFFFFu };
    zr_texture_t *tex = zr_texture_create(2, 2, quad_px);
    if (!tex) {
        kprintf("ZR selftest 3 texture: creation failed\n");
        return;
    }

    zr_cmd_begin(&cmd);
    zr_draw_rect(&cmd, tex->view_handle, 0.0f, 0.0f,
                 (float)zr_w, (float)zr_h, 0xFFFFFFFFu);
    ok = zr_cmd_submit(&cmd);

    zr_readback(0, 0, (int)zr_w, (int)zr_h);

    uint32_t q1 = fb[(zr_h / 4) * zr_w + zr_w / 4];
    uint32_t q2 = fb[(zr_h / 4) * zr_w + (zr_w * 3) / 4];
    uint32_t q3 = fb[((zr_h * 3) / 4) * zr_w + zr_w / 4];
    uint32_t q4 = fb[((zr_h * 3) / 4) * zr_w + (zr_w * 3) / 4];
    kprintf("ZR selftest 3 quad: submit=%d tl=%08x tr=%08x bl=%08x br=%08x\n",
            ok, q1, q2, q3, q4);
    zr_texture_destroy(tex);

    /* Stage 4: scissor. Clear green, then draw a full-screen red triangle that
     * is scissored to a 50x50 box. Inside must be red, outside must stay green. */
    zr_cmd_begin(&cmd);
    zr_clear(&cmd, 0xFF00FF00u);
    zr_set_scissor(&cmd, 100, 100, 50, 50);
    const float big[15] = {
        -1.0f, -1.0f, 0.0f, 0.0f, 0.0f,
         3.0f, -1.0f, 0.0f, 0.0f, 0.0f,
        -1.0f,  3.0f, 0.0f, 0.0f, 0.0f,
    };
    zr_draw_solid(&cmd, big, 3, 0xFFFF0000u);
    zr_set_scissor(&cmd, 0, 0, (int)zr_w, (int)zr_h);
    ok = zr_cmd_submit(&cmd);
    zr_readback(0, 0, (int)zr_w, (int)zr_h);
    uint32_t in  = fb[120 * zr_w + 120];
    uint32_t out = fb[300 * zr_w + 600];
    kprintf("ZR selftest 4 scissor: submit=%d inside=%08x outside=%08x\n",
            ok, in, out);

    /* Stage 5: resource lifetime. Create and destroy textures repeatedly; the
     * page allocator's used count must return to where it started. */
    uint64_t used_before = pmm_get_used();
    for (int i = 0; i < 8; i++) {
        zr_texture_t *t = zr_texture_create(64, 64, NULL);
        if (t) zr_texture_destroy(t);
    }
    uint64_t used_after = pmm_get_used();
    kprintf("ZR selftest 5 cleanup: before=%u after=%u delta=%d (%s)\n",
            (unsigned)used_before, (unsigned)used_after,
            (int)(used_after - used_before),
            (used_after == used_before) ? "OK" : "LEAK");
}

/* ── Public wrappers over the static encoder (used by the 3D demo) ── */

void zr_set_constants(zr_cmd_t *cmd, uint32_t stage, uint32_t slot,
                      const float *v, uint32_t nvec4) {
    if (!zr_active || !cmd || zr_rec_cmd != cmd || !v || nvec4 == 0 ||
        nvec4 > (ZR_CMD_CAPACITY - 2u) / 4u) return;
    if (zr_soft) { zrs_set_constants(stage, slot, v, nvec4); return; }
    zr_cmd_hdr(cmd, VIRGL_CCMD_SET_CONSTANT_BUFFER, 0, 2u + 4u * nvec4);
    zr_dw(cmd, stage);
    zr_dw(cmd, slot);
    for (uint32_t i = 0; i < 4u * nvec4; i++) zr_flt(cmd, v[i]);
}

void zr_bind_mvp(zr_cmd_t *cmd) {
    if (!zr_active || !cmd) return;
    if (zr_soft) { zrs_bind(ZRS_PIPE_MVP); return; }
    zr_bind_object(cmd, VIRGL_OBJECT_DSA, ZR_DSA_3D_HANDLE);
    zr_bind_shader(cmd, ZR_VS_MVP_HANDLE, PIPE_SHADER_VERTEX);
    zr_bind_shader(cmd, ZR_FS_SOLID_HANDLE, PIPE_SHADER_FRAGMENT);
}

void zr_draw_vertices(zr_cmd_t *cmd, const float *verts,
                      uint32_t count, uint32_t mode) {
    if (!zr_active || !cmd || zr_rec_cmd != cmd || !verts || count == 0) return;
    if ((mode == ZR_PIPE_PRIM_TRIANGLES && (count % 3u) != 0) ||
        (mode == ZR_PIPE_PRIM_LINES && (count % 2u) != 0) ||
        (mode != ZR_PIPE_PRIM_TRIANGLES && mode != ZR_PIPE_PRIM_LINES)) {
        cmd->overflow = true;
        return;
    }
    zr_draw_stream(cmd, verts, count, mode);
}
