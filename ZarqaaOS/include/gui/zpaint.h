/*
 * zpaint - self-contained 2D vector paint library for ZarqaaOS.
 *
 * Software rasteriser with analytic/oversampled anti-aliasing, gradients,
 * SVG path data, strokes, soft shadows and blur.  No libm, no globals, no
 * recursion; C11, freestanding-safe (uses malloc/free through the kernel
 * compat headers, or the host libc when built with -DZP_HOST).
 *
 * Conventions
 * -----------
 *  - Pixels are 32-bit 0xAARRGGBB, stored PREMULTIPLIED in every zp_target_t
 *    and zp_bitmap_t.  Over an opaque destination (alpha 255), such as an
 *    XRGB framebuffer, premultiplied and straight are identical, so a
 *    framebuffer can be used as a target directly.
 *  - Colours passed to the API are STRAIGHT 0xAARRGGBB (like CSS rgba()).
 *  - Compositing is plain src-over in sRGB space (gamma agnostic), the same
 *    as a browser canvas.
 *  - Coordinates are floats in target pixels; pixel (i,j) covers
 *    [i,i+1) x [j,j+1) and its centre is (i+0.5, j+0.5).  A box whose edges
 *    fall on integer coordinates therefore covers pixels exactly.
 *  - Every drawing call is clipped to the target's clip rectangle
 *    (half-open [clip_x0,clip_x1) x [clip_y0,clip_y1)).
 *  - Per-call heap use is bounded by the clip/shape size; nothing is cached.
 *    Allocation failure makes the call a silent no-op.
 */
#ifndef GUI_ZPAINT_H
#define GUI_ZPAINT_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Basic types                                                         */
/* ------------------------------------------------------------------ */

typedef struct { float x, y, w, h; } zp_rect_t;

/* Destination surface.  px[y*stride_px + x]. */
typedef struct {
    uint32_t *px;
    int w, h, stride_px;
    int clip_x0, clip_y0, clip_x1, clip_y1;   /* exclusive max */
} zp_target_t;

/* Premultiplied ARGB image, tightly packed (stride == w) when allocated by
 * zp_bitmap_alloc(). */
typedef struct { uint32_t *px; int w, h, stride_px; } zp_bitmap_t;

/* Per-corner radii (top-left, top-right, bottom-right, bottom-left). */
typedef struct { float tl, tr, br, bl; } zp_radii_t;

/* Affine matrix: x' = a*x + c*y + e ; y' = b*x + d*y + f */
typedef struct { float a, b, c, d, e, f; } zp_matrix_t;

typedef struct { float pos; uint32_t color; } zp_stop_t;   /* pos in [0,1] */

enum { ZP_PAINT_SOLID = 0, ZP_PAINT_LINEAR = 1, ZP_PAINT_RADIAL = 2 };
enum { ZP_NONZERO = 0, ZP_EVENODD = 1 };
enum { ZP_CAP_BUTT = 0, ZP_CAP_ROUND = 1, ZP_CAP_SQUARE = 2 };
enum { ZP_JOIN_MITER = 0, ZP_JOIN_ROUND = 1, ZP_JOIN_BEVEL = 2 };

/* Opaque-ish paint.  Always build with the zp_paint_* constructors.
 * Contains a 256-entry colour ramp (about 1.1 KB); keep it on the stack. */
typedef struct {
    int kind;
    uint32_t solid;          /* premultiplied */
    uint32_t lut[256];       /* premultiplied ramp for gradients */
    float ox, oy, ax, ay;    /* linear: t = (x-ox)*ax + (y-oy)*ay */
    float cx, cy, inv_r;     /* radial: t = dist(x,y,cx,cy) * inv_r */
} zp_paint_t;

typedef struct {
    float width;             /* user units (scaled by sqrt|det| of matrix) */
    int cap, join;
    float miter_limit;       /* SVG default 4 */
} zp_stroke_t;

/* Growable vector path (commands + float coordinates). */
typedef struct {
    uint8_t *cmd;
    float *pt;
    int ncmd, npt, cap_cmd, cap_pt;
    float cx, cy, sx, sy;    /* current point / subpath start */
    int oom;                 /* set if an allocation failed */
} zp_path_t;

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

#define ZP_ARGB(a, r, g, b) \
    ((((uint32_t)(a) & 255u) << 24) | (((uint32_t)(r) & 255u) << 16) | \
     (((uint32_t)(g) & 255u) << 8) | ((uint32_t)(b) & 255u))

/* rgb 0xRRGGBB plus alpha 0..1 (CSS rgba(r,g,b,alpha)). */
uint32_t zp_rgba(uint32_t rgb, float alpha);

zp_rect_t   zp_rect(float x, float y, float w, float h);
zp_radii_t  zp_radii(float tl, float tr, float br, float bl);
zp_radii_t  zp_radii_uniform(float r);
zp_matrix_t zp_matrix_identity(void);
/* Uniform scale s then translate (tx,ty). */
zp_matrix_t zp_matrix_scale_translate(float s, float tx, float ty);

/* libm-free math (max error about 1e-5). */
float zp_sinf(float x);
float zp_cosf(float x);
float zp_atan2f(float y, float x);

/* ------------------------------------------------------------------ */
/* Targets and bitmaps                                                 */
/* ------------------------------------------------------------------ */

void zp_target_init(zp_target_t *t, uint32_t *px, int w, int h, int stride_px);
/* Intersects the current clip with [x0,x1) x [y0,y1). */
void zp_target_clip(zp_target_t *t, int x0, int y0, int x1, int y1);
void zp_target_reset_clip(zp_target_t *t);

int  zp_bitmap_alloc(zp_bitmap_t *b, int w, int h);   /* zeroed; 0 on success */
void zp_bitmap_free(zp_bitmap_t *b);
void zp_target_from_bitmap(zp_target_t *t, zp_bitmap_t *b);
/* Fast alpha blit.  opacity 0..255 multiplies the source. */
void zp_blit(zp_target_t *t, const zp_bitmap_t *src, int dx, int dy, int opacity);
void zp_blit_sub(zp_target_t *t, const zp_bitmap_t *src, int sx, int sy,
                 int sw, int sh, int dx, int dy, int opacity);
/* Blit clipped to a rounded rectangle with anti-aliased edges: the box is
 * (dx,dy,sw,sh) and takes source pixels from (sx,sy).  This is the glass
 * panel primitive: blit the pre-blurred wallpaper, then tint and border. */
void zp_blit_rrect(zp_target_t *t, const zp_bitmap_t *src, int sx, int sy,
                   int sw, int sh, int dx, int dy, zp_radii_t rad, int opacity);
/* Copies a rectangle of a target into a new bitmap (e.g. to blur a wallpaper
 * copy with zp_blur_region on a target made by zp_target_from_bitmap). */
int zp_bitmap_from_target(zp_bitmap_t *b, const zp_target_t *t, int x, int y, int w, int h);
/* Replace (no blending) a rectangle with a premultiplied colour. */
void zp_clear_rect(zp_target_t *t, int x, int y, int w, int h, uint32_t argb);

/* ------------------------------------------------------------------ */
/* Paints                                                              */
/* ------------------------------------------------------------------ */

void zp_paint_solid(zp_paint_t *p, uint32_t argb);
/* Gradient between two points in target pixels; stops: 2..8, ascending. */
void zp_paint_linear(zp_paint_t *p, float x0, float y0, float x1, float y1,
                     const zp_stop_t *stops, int n);
/* CSS linear-gradient(<deg>, ...) over box: 0deg points up, 90deg right,
 * 135deg towards bottom-right; gradient line length per the CSS spec. */
void zp_paint_linear_css(zp_paint_t *p, zp_rect_t box, float deg,
                         const zp_stop_t *stops, int n);
/* Radial gradient; stop.pos 1.0 is at distance r.  Premultiplied
 * interpolation, so "transparent" fades without a grey fringe. */
void zp_paint_radial(zp_paint_t *p, float cx, float cy, float r,
                     const zp_stop_t *stops, int n);
/* CSS radial-gradient(circle at xpct% ypct%, ...) with the default
 * farthest-corner size; pass xpct/ypct as fractions (0.3 = 30%). */
void zp_paint_radial_css(zp_paint_t *p, zp_rect_t box, float xpct, float ypct,
                         const zp_stop_t *stops, int n);

/* ------------------------------------------------------------------ */
/* Primitive shapes (analytic AA via signed distance)                  */
/* ------------------------------------------------------------------ */

void zp_fill_rect(zp_target_t *t, zp_rect_t r, const zp_paint_t *p);
void zp_fill_rrect(zp_target_t *t, zp_rect_t r, zp_radii_t rad, const zp_paint_t *p);
/* CSS "border": a ring of the given width lying INSIDE r, so a 1px border
 * on an integer-aligned box is exactly one pixel at 100% coverage. */
void zp_stroke_rrect(zp_target_t *t, zp_rect_t r, zp_radii_t rad, float width,
                     const zp_paint_t *p);
void zp_fill_ellipse(zp_target_t *t, float cx, float cy, float rx, float ry,
                     const zp_paint_t *p);
/* Border ring inside the ellipse (same convention as zp_stroke_rrect). */
void zp_stroke_ellipse(zp_target_t *t, float cx, float cy, float rx, float ry,
                       float width, const zp_paint_t *p);

/* ------------------------------------------------------------------ */
/* Effects                                                             */
/* ------------------------------------------------------------------ */

/* CSS box-shadow: <dx> <dy> <blur> <spread> <color> of a rounded box.
 * blur is the CSS blur radius (gaussian sigma = blur/2, approximated with
 * three box passes).  knockout!=0 leaves the box interior untouched, which
 * is what browsers do (the shadow is only visible outside the border box).
 * Allocates a mask of the visible shadow area (1 byte/pixel, x2). */
void zp_shadow_rrect(zp_target_t *t, zp_rect_t box, zp_radii_t rad,
                     float dx, float dy, float blur, float spread,
                     uint32_t color, int knockout);
/* CSS "inset <dx> <dy> 0 0 color" (sharp, no blur): lights the part of the
 * box not covered by the box shifted by (dx,dy), e.g. a 1px top highlight. */
void zp_inset_shadow_rrect(zp_target_t *t, zp_rect_t box, zp_radii_t rad,
                           float dx, float dy, uint32_t color);

/* In-place gaussian-like blur of a region (3 box passes, edge replicate).
 * sigma is in pixels (CSS blur(Npx) == sigma N).  Used to precompute a
 * blurred wallpaper for frosted glass.  Needs 2*max(w,h)*4 bytes scratch. */
void zp_blur_region(zp_target_t *t, zp_rect_t region, float sigma);

/* Add +-amp levels of deterministic noise to every opaque pixel of region
 * (same offset on R,G,B) to hide gradient banding.  amp 1 is enough. */
void zp_dither_region(zp_target_t *t, zp_rect_t region, int amp, uint32_t seed);

/* ------------------------------------------------------------------ */
/* Paths                                                               */
/* ------------------------------------------------------------------ */

void zp_path_init(zp_path_t *p);
void zp_path_free(zp_path_t *p);
void zp_path_reset(zp_path_t *p);
void zp_path_move_to(zp_path_t *p, float x, float y);
void zp_path_line_to(zp_path_t *p, float x, float y);
void zp_path_quad_to(zp_path_t *p, float x1, float y1, float x, float y);
void zp_path_cubic_to(zp_path_t *p, float x1, float y1, float x2, float y2,
                      float x, float y);
/* SVG elliptical arc (rotation in degrees). */
void zp_path_arc_to(zp_path_t *p, float rx, float ry, float rot_deg,
                    int large_arc, int sweep, float x, float y);
void zp_path_close(zp_path_t *p);
void zp_path_add_rrect(zp_path_t *p, zp_rect_t r, zp_radii_t rad);
void zp_path_add_ellipse(zp_path_t *p, float cx, float cy, float rx, float ry);

/* Appends SVG path data (M m L l H h V v C c S s Q q T t A a Z z).
 * Returns 0 on success, -1 on a syntax error (path keeps what parsed). */
int zp_path_from_svg(zp_path_t *p, const char *d);

void zp_fill_path(zp_target_t *t, const zp_path_t *p, const zp_matrix_t *m,
                  int rule, const zp_paint_t *paint);
/* Stroke centred on the path; join/cap per style.  Width scales with the
 * matrix (sqrt|det|). */
void zp_stroke_path(zp_target_t *t, const zp_path_t *p, const zp_matrix_t *m,
                    const zp_stroke_t *style, const zp_paint_t *paint);

/* Draws one SVG path (viewBox 0 0 24 24) scaled into the size x size box at
 * (x,y).  fill / stroke are straight ARGB, alpha 0 disables that part.
 * stroke_w is in viewBox units (like stroke-width); caps and joins are
 * round, as in the reference icons.  Returns 0, or -1 on bad path data. */
int zp_draw_svg_icon(zp_target_t *t, const char *d, float x, float y, float size,
                     uint32_t fill, uint32_t stroke, float stroke_w);

#ifdef __cplusplus
}
#endif
#endif /* GUI_ZPAINT_H */
