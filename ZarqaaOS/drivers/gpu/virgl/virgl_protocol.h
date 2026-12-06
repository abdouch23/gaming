/*
 * SPDX-License-Identifier: MIT
 *
 * Virgl Protocol Definitions
 * Based on Mesa / virglrenderer (MIT License)
 * Adapted for ZarqaaOS Hardware Accelerated Compositor
 */

#pragma once

#include <stdint.h>
#include "virgl_hw.h"

/* ── Virgl Channel Protocol Commands ── */
enum virgl_context_cmd {
    VIRGL_CCMD_NOP                     = 0,
    VIRGL_CCMD_CREATE_OBJECT           = 1,
    VIRGL_CCMD_BIND_OBJECT             = 2,
    VIRGL_CCMD_DESTROY_OBJECT          = 3,
    VIRGL_CCMD_SET_VIEWPORT_STATE      = 4,
    VIRGL_CCMD_SET_FRAMEBUFFER_STATE   = 5,
    VIRGL_CCMD_SET_VERTEX_BUFFERS      = 6,
    VIRGL_CCMD_CLEAR                   = 7,
    VIRGL_CCMD_DRAW_VBO                = 8,
    VIRGL_CCMD_RESOURCE_INLINE_WRITE   = 9,
    VIRGL_CCMD_SET_SAMPLER_VIEWS       = 10,
    VIRGL_CCMD_SET_INDEX_BUFFER        = 11,
    VIRGL_CCMD_SET_CONSTANT_BUFFER     = 12,
    VIRGL_CCMD_SET_STENCIL_REF         = 13,
    VIRGL_CCMD_SET_BLEND_COLOR         = 14,
    VIRGL_CCMD_SET_SCISSOR_STATE       = 15,
    VIRGL_CCMD_BLIT                    = 16,
    VIRGL_CCMD_RESOURCE_COPY_REGION    = 17,
    VIRGL_CCMD_BIND_SAMPLER_STATES     = 18,
    VIRGL_CCMD_BEGIN_QUERY             = 19,
    VIRGL_CCMD_END_QUERY               = 20,
    VIRGL_CCMD_GET_QUERY_RESULT        = 21,
    VIRGL_CCMD_SET_POLYGON_STIPPLE     = 22,
    VIRGL_CCMD_SET_CLIP_STATE          = 23,
    VIRGL_CCMD_SET_SAMPLE_MASK         = 24,
    VIRGL_CCMD_SET_STREAMOUT_TARGETS   = 25,
    VIRGL_CCMD_SET_RENDER_CONDITION    = 26,
    VIRGL_CCMD_SET_UNIFORM_BUFFER      = 27,
    VIRGL_CCMD_SET_SUB_CTX             = 28,
    VIRGL_CCMD_CREATE_SUB_CTX          = 29,
    VIRGL_CCMD_DESTROY_SUB_CTX         = 30,
    VIRGL_CCMD_BIND_SHADER             = 31
};

/* ── Object Types for CREATE / BIND ── */
enum virgl_object_type {
    VIRGL_OBJECT_NULL                  = 0,
    VIRGL_OBJECT_BLEND                 = 1,
    VIRGL_OBJECT_RASTERIZER            = 2,
    VIRGL_OBJECT_DSA                   = 3,
    VIRGL_OBJECT_SHADER                = 4,
    VIRGL_OBJECT_VERTEX_ELEMENTS       = 5,
    VIRGL_OBJECT_SAMPLER_VIEW          = 6,
    VIRGL_OBJECT_SAMPLER_STATE         = 7,
    VIRGL_OBJECT_SURFACE               = 8,
    VIRGL_OBJECT_QUERY                 = 9,
    VIRGL_OBJECT_STREAMOUT_TARGET      = 10,
    VIRGL_OBJECT_MSAA_SURFACE          = 11,
    VIRGL_MAX_OBJECTS
};

/* Command Header Builder: encodes (cmd | obj << 8 | dwords_len << 16) */
#define VIRGL_CMD0(cmd, obj, len) \
    ((uint32_t)(cmd) | ((uint32_t)(obj) << 8) | ((uint32_t)(len) << 16))

/* ── Virgl 3D Box for Transfers ── */
typedef struct {
    uint32_t x;
    uint32_t y;
    uint32_t z;
    uint32_t width;
    uint32_t height;
    uint32_t depth;
} __attribute__((packed)) virgl_box_t;
