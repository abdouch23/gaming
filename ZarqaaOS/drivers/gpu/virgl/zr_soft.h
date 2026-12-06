/*
 * SPDX-License-Identifier: MIT
 *
 * ZarqaaOS ZR software backend: the same ZR pipeline (solid / textured /
 * MVP + depth, alpha blend, scissor, bilinear sampling) rasterized on the
 * CPU into the 2D framebuffer. Used whenever VirGL is unavailable, i.e. on
 * real hardware, so ZR programs run everywhere (like WARP on Windows).
 * Internal to zr.c; applications keep using the zr_* API.
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "zr.h"

enum { ZRS_PIPE_SOLID = 0, ZRS_PIPE_TEXTURED = 1, ZRS_PIPE_MVP = 2 };

bool zrs_init(uint32_t width, uint32_t height);
void zrs_bind(int pipeline);
void zrs_set_color(uint32_t argb);
void zrs_set_texture(uint32_t view_handle);
void zrs_set_scissor(int x0, int y0, int x1, int y1);
void zrs_set_constants(uint32_t stage, uint32_t slot, const float *v, uint32_t nvec4);
void zrs_clear(uint32_t argb);
/* mode: 4 = triangles, 1 = lines (Gallium PIPE_PRIM values) */
void zrs_draw(const float *verts, uint32_t count, uint32_t mode);
void zrs_present(int x, int y, int w, int h);
uint32_t *zrs_color_buffer(void);
uint32_t  zrs_stride(void);

zr_texture_t *zrs_texture_create(uint32_t width, uint32_t height, const uint32_t *pixels);
void          zrs_texture_destroy(zr_texture_t *tex);

void zrs_selftest(void);
