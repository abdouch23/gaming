/*
 * SPDX-License-Identifier: MIT
 *
 * Virgl Hardware & Gallium Definitions
 * Based on Mesa / virglrenderer (MIT License)
 * Adapted for ZarqaaOS Hardware Accelerated Compositor
 */

#pragma once

#include <stdint.h>

/* ── Pipe Texture Targets ── */
enum pipe_texture_target {
    PIPE_BUFFER           = 0,
    PIPE_TEXTURE_1D       = 1,
    PIPE_TEXTURE_2D       = 2,
    PIPE_TEXTURE_3D       = 3,
    PIPE_TEXTURE_CUBE     = 4,
    PIPE_TEXTURE_RECT     = 5,
    PIPE_TEXTURE_1D_ARRAY = 6,
    PIPE_TEXTURE_2D_ARRAY = 7,
    PIPE_MAX_TEXTURE_TYPES
};

/* ── Pipe Resource Bind Flags ── */
#define PIPE_BIND_DEPTH_STENCIL   (1 << 0)
#define PIPE_BIND_RENDER_TARGET   (1 << 1)
#define PIPE_BIND_SAMPLER_VIEW    (1 << 3)
#define PIPE_BIND_VERTEX_BUFFER   (1 << 4)
#define PIPE_BIND_INDEX_BUFFER    (1 << 5)
#define PIPE_BIND_CONSTANT_BUFFER (1 << 6)
#define PIPE_BIND_DISPLAY_TARGET  (1 << 7)
#define PIPE_BIND_SCANOUT         (1 << 14)
#define PIPE_BIND_CURSOR          (1 << 15)
#define PIPE_BIND_CUSTOM          (1 << 16)

/* ── Virgl Formats ── */
enum virgl_formats {
    VIRGL_FORMAT_NONE               = 0,
    VIRGL_FORMAT_B8G8R8A8_UNORM     = 1,
    VIRGL_FORMAT_B8G8R8X8_UNORM     = 2,
    VIRGL_FORMAT_A8R8G8B8_UNORM     = 3,
    VIRGL_FORMAT_X8R8G8B8_UNORM     = 4,
    VIRGL_FORMAT_B5G5R5A1_UNORM     = 5,
    VIRGL_FORMAT_B4G4R4A4_UNORM     = 6,
    VIRGL_FORMAT_B5G6R5_UNORM       = 7,
    VIRGL_FORMAT_Z16_UNORM          = 16,
    VIRGL_FORMAT_Z32_UNORM          = 17,
    VIRGL_FORMAT_Z32_FLOAT          = 18,
    VIRGL_FORMAT_Z24_UNORM_S8_UINT  = 19,
    VIRGL_FORMAT_S8_UINT_Z24_UNORM  = 20,
    VIRGL_FORMAT_Z24X8_UNORM        = 21,
    VIRGL_FORMAT_X8Z24_UNORM        = 22,
    VIRGL_FORMAT_S8_UINT            = 23,
    VIRGL_FORMAT_R16_UNORM          = 8,
    VIRGL_FORMAT_R8G8B8A8_UNORM     = 67,
    VIRGL_FORMAT_R8G8B8X8_UNORM     = 68,
    VIRGL_FORMAT_MAX
};

/* ── Clear Buffers (gallium pipe_clear masks) ── */
#define PIPE_CLEAR_DEPTH       (1 << 0)
#define PIPE_CLEAR_STENCIL     (1 << 1)
#define PIPE_CLEAR_COLOR0      (1 << 2)
#define PIPE_CLEAR_COLOR1      (1 << 3)
#define PIPE_CLEAR_COLOR2      (1 << 4)
#define PIPE_CLEAR_COLOR3      (1 << 5)
#define PIPE_CLEAR_COLOR       (PIPE_CLEAR_COLOR0)
#define PIPE_CLEAR_DEPTHSTENCIL (PIPE_CLEAR_DEPTH | PIPE_CLEAR_STENCIL)

/* ── Primitive Types ── */
enum pipe_prim_type {
    PIPE_PRIM_POINTS         = 0,
    PIPE_PRIM_LINES          = 1,
    PIPE_PRIM_LINE_LOOP      = 2,
    PIPE_PRIM_LINE_STRIP     = 3,
    PIPE_PRIM_TRIANGLES      = 4,
    PIPE_PRIM_TRIANGLE_STRIP = 5,
    PIPE_PRIM_TRIANGLE_FAN   = 6,
    PIPE_PRIM_QUADS          = 7,
    PIPE_PRIM_QUAD_STRIP     = 8,
    PIPE_PRIM_POLYGON        = 9,
    PIPE_PRIM_MAX
};

/* ── Shader Types ── */
#define PIPE_SHADER_VERTEX   0
#define PIPE_SHADER_FRAGMENT 1
#define PIPE_SHADER_GEOMETRY 2
#define PIPE_SHADER_TESS_CTRL 3
#define PIPE_SHADER_TESS_EVAL 4
#define PIPE_SHADER_COMPUTE  5
#define PIPE_SHADER_TYPES    6
