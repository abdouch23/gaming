/*
 * zicons - ZarqaaOS vector icon set + app tiles, built on zpaint.
 *
 * Glyphs are 24x24-viewBox stroke icons (Lucide/Feather style, round caps
 * and joins) taken from the reference design (dad.html) plus Lucide paths
 * for every app; see THIRD_PARTY_NOTICES.md.  Everything is drawn at
 * runtime with zpaint; bake into a zp_bitmap_t once and zp_blit() it.
 */
#ifndef GUI_ZICONS_H
#define GUI_ZICONS_H

#include "gui/zpaint.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    /* reference design glyphs */
    ZI_BRAND = 0,   /* 4-point star with centre dot */
    ZI_FOLDER, ZI_TERMINAL, ZI_GEAR, ZI_FILE, ZI_IMAGE,
    ZI_MINIMIZE, ZI_MAXIMIZE, ZI_CLOSE,
    /* app glyphs */
    ZI_PALETTE, ZI_EDIT, ZI_CODE, ZI_GLOBE, ZI_ACTIVITY, ZI_POWER, ZI_NETWORK,
    ZI_CPU, ZI_HARDDRIVE, ZI_LIST, ZI_INFO, ZI_CALCULATOR, ZI_CLOCK,
    ZI_CALENDAR, ZI_MUSIC, ZI_FILM, ZI_BUG, ZI_GRID, ZI_FLAG, ZI_GAUGE,
    ZI_SNAKE, ZI_FILE_TEXT, ZI_BOX, ZI_COMPASS, ZI_SEARCH, ZI_APPS,
    /* UI helpers */
    ZI_CHEVRON_RIGHT, ZI_CHEVRON_LEFT, ZI_CHEVRON_DOWN, ZI_PLUS, ZI_CHECK,
    ZI_COUNT
} zicon_id_t;

/* Per-app tile description.  app_id is the desktop.h APP_* value; the
 * special ZICONS_APP_VISION is the reference "Vision" assistant tile. */
#define ZICONS_APP_VISION 0x7fff
typedef struct {
    int app_id;
    const char *name;
    int icon;                 /* zicon_id_t */
    uint32_t c0, c1;          /* gradient 135deg, 0xAARRGGBB */
} zicons_app_t;

const char *zicons_name(int icon_id);
int zicons_app_count(void);
const zicons_app_t *zicons_app_at(int index);
/* NULL if unknown. */
const zicons_app_t *zicons_app_lookup(int app_id);

/* Draws icon centred in the size x size box at (x,y).  stroke_px is the
 * stroke width in pixels (<=0 selects the reference default 1.6/24*size).
 * Filled sub-shapes (dots) use the same colour. */
void zicons_render_glyph(zp_target_t *t, int icon_id, float x, float y, float size,
                         uint32_t color, float stroke_px);

/* Reference .object-icon tile: gradient squircle (radius 0.345*size), 1px
 * white 22% border, 1px inset top highlight white 25%, shadow
 * 0 14px 22px rgba(0,0,0,.18) and a white glyph of 0.53*size.  Everything
 * scales with size/58.  The shadow extends beyond the box. */
void zicons_render_tile(zp_target_t *t, int icon_id, uint32_t c0, uint32_t c1,
                        float x, float y, float size);
/* Unknown apps get a generic slate tile. */
void zicons_render_app_tile(zp_target_t *t, int app_id, float x, float y, float size);

/* Pixels needed around a size x size tile to hold its shadow. */
void zicons_tile_margins(int size, int *left, int *top, int *right, int *bottom);
/* Bakes an app tile (with shadow) into a new bitmap; the tile box starts at
 * (*ox,*oy) inside it.  Free with zp_bitmap_free().  Returns 0 on success. */
int zicons_bake_app_tile(int app_id, int size, zp_bitmap_t *out, int *ox, int *oy);

#ifdef __cplusplus
}
#endif
#endif
