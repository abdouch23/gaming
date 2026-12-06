/* zicons - vector icon set and app tiles.  See include/gui/zicons.h.
 *
 * Glyph geometry: reference design (dad.html) paths, plus Lucide icon
 * paths (ISC licence, see THIRD_PARTY_NOTICES.md) for the app glyphs. */
#include "gui/zicons.h"

#ifdef ZP_HOST
/* Mirrors include/desktop/desktop.h; tools/verify_zpaint.py checks that the
 * values stay in sync. */
#define APP_FILE_MANAGER 0
#define APP_TERMINAL 1
#define APP_TEXT_EDITOR 2
#define APP_SETTINGS 3
#define APP_TASK_MANAGER 4
#define APP_POWER 5
#define APP_WIFI 6
#define APP_CALCULATOR 7
#define APP_HTML_VIEWER 8
#define APP_QUANTUM_VIEWER 9
#define APP_PYTHON_IDE 10
#define APP_PAINT 116
#define APP_DEBUG_CONSOLE 12
#define APP_BOOT_LOGGER 14
#define APP_DEVICE_MANAGER 15
#define APP_IMAGE_VIEWER 16
#define APP_BENCHMARK 17
#define APP_SNAKE 18
#define APP_CLOCK 19
#define APP_CALENDAR 20
#define APP_SYSINFO 21
#define APP_WORD 30
#define APP_GAME2048 22
#define APP_MINESWEEPER 23
#define APP_AUDIO_PLAYER 24
#define APP_LAUNCHPAD 25
#define APP_STORAGE_DETECTOR 26
#define APP_VIDEO_PLAYER 27
#define APP_SEARCH 28
#define APP_VECTOR_BROWSER 31
#else
#include "desktop/desktop.h"
#endif

enum { EL_PATH, EL_CIRCLE, EL_RECT };
typedef struct {
    uint8_t kind;
    uint8_t fill;            /* 1: fill only (no stroke) */
    const char *d;
    float a, b, c, e, f;     /* circle: cx cy r ; rect: x y w h rx */
} zi_el_t;

#define P(s)            { EL_PATH, 0, s, 0, 0, 0, 0, 0 }
#define PF(s)           { EL_PATH, 1, s, 0, 0, 0, 0, 0 }
#define CI(x, y, r)     { EL_CIRCLE, 0, 0, x, y, r, 0, 0 }
#define CF(x, y, r)     { EL_CIRCLE, 1, 0, x, y, r, 0, 0 }
#define RE(x, y, w, h, rx) { EL_RECT, 0, 0, x, y, w, h, rx }

/* Reference icons (dad.html) */
static const zi_el_t G_BRAND[] = {
    P("M12 1.8L14.8 9.2L22.2 12L14.8 14.8L12 22.2L9.2 14.8L1.8 12L9.2 9.2L12 1.8Z"),
    CF(12, 12, 2.2) };
static const zi_el_t G_FOLDER[] = {
    P("M20 6h-8l-2-2H4a2 2 0 0 0-2 2v12a2 2 0 0 0 2 2h16a2 2 0 0 0 2-2V8a2 2 0 0 0-2-2Z") };
static const zi_el_t G_TERMINAL[] = { P("m5 7 5 5-5 5"), P("M12 17h7") };
static const zi_el_t G_GEAR[] = {
    CI(12, 12, 3),
    P("M19.4 15a1.7 1.7 0 0 0 .34 1.87l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.7 1.7 0 0 0-1.87-.34 1.7 1.7 0 0 0-1.04 1.56V21a2 2 0 1 1-4 0v-.09A1.7 1.7 0 0 0 9 19.35a1.7 1.7 0 0 0-1.87.34l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06A1.7 1.7 0 0 0 4.65 15 1.7 1.7 0 0 0 3.09 14H3a2 2 0 1 1 0-4h.09A1.7 1.7 0 0 0 4.65 9a1.7 1.7 0 0 0-.34-1.87l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06A1.7 1.7 0 0 0 9 4.65h.05A1.7 1.7 0 0 0 10 3.09V3a2 2 0 1 1 4 0v.09A1.7 1.7 0 0 0 15 4.65a1.7 1.7 0 0 0 1.87-.34l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06A1.7 1.7 0 0 0 19.35 9v.05A1.7 1.7 0 0 0 20.91 10H21a2 2 0 1 1 0 4h-.09A1.7 1.7 0 0 0 19.4 15Z") };
static const zi_el_t G_FILE[] = {
    P("M6 3h8l4 4v14H6z"), P("M14 3v5h5"), P("M9 13h6M9 16h5") };
static const zi_el_t G_IMAGE[] = {
    RE(3, 4, 18, 16, 2), CI(8.5, 9, 1.3), P("m4 18 5.5-5 3.5 3 2.5-2.3L20 18") };
static const zi_el_t G_MINIMIZE[] = { P("M5 12h14") };
static const zi_el_t G_MAXIMIZE[] = { RE(6, 6, 12, 12, 1) };
static const zi_el_t G_CLOSE[] = { P("M6 6l12 12M18 6 6 18") };

/* Lucide-style app glyphs */
static const zi_el_t G_PALETTE[] = {
    CF(13.5, 6.5, 1.1), CF(17.5, 10.5, 1.1), CF(8.5, 7.5, 1.1), CF(6.5, 12.5, 1.1),
    P("M12 2C6.5 2 2 6.5 2 12s4.5 10 10 10c.926 0 1.648-.746 1.648-1.688 0-.437-.18-.835-.437-1.125-.29-.289-.438-.652-.438-1.125a1.64 1.64 0 0 1 1.668-1.668h1.996c3.051 0 5.555-2.503 5.555-5.554C21.965 6.012 17.461 2 12 2z") };
static const zi_el_t G_EDIT[] = {
    P("M12 20h9"), P("M16.5 3.5a2.12 2.12 0 0 1 3 3L7 19l-4 1 1-4z") };
static const zi_el_t G_CODE[] = { P("m16 18 6-6-6-6"), P("m8 6-6 6 6 6") };
static const zi_el_t G_GLOBE[] = {
    CI(12, 12, 10), P("M2 12h20"),
    P("M12 2a15.3 15.3 0 0 1 4 10 15.3 15.3 0 0 1-4 10 15.3 15.3 0 0 1-4-10 15.3 15.3 0 0 1 4-10z") };
static const zi_el_t G_ACTIVITY[] = {
    P("M22 12h-2.48a2 2 0 0 0-1.93 1.46l-2.35 8.36a.25.25 0 0 1-.48 0L9.24 2.18a.25.25 0 0 0-.48 0l-2.35 8.36A2 2 0 0 1 4.49 12H2") };
static const zi_el_t G_POWER[] = { P("M12 2v10"), P("M18.4 6.6a9 9 0 1 1-12.77.04") };
static const zi_el_t G_NETWORK[] = {
    RE(16, 16, 6, 6, 1), RE(2, 16, 6, 6, 1), RE(9, 2, 6, 6, 1),
    P("M5 16v-3a1 1 0 0 1 1-1h12a1 1 0 0 1 1 1v3"), P("M12 12V8") };
static const zi_el_t G_CPU[] = {
    RE(4, 4, 16, 16, 2), RE(9, 9, 6, 6, 0.5f),
    P("M15 2v2M15 20v2M2 15h2M2 9h2M20 15h2M20 9h2M9 2v2M9 20v2") };
static const zi_el_t G_HARDDRIVE[] = {
    P("M22 12H2"),
    P("M5.45 5.11 2 12v6a2 2 0 0 0 2 2h16a2 2 0 0 0 2-2v-6l-3.45-6.89A2 2 0 0 0 16.76 4H7.24a2 2 0 0 0-1.79 1.11z"),
    P("M6 16h.01"), P("M10 16h.01") };
static const zi_el_t G_LIST[] = {
    P("M8 6h13M8 12h13M8 18h13"), P("M3 6h.01M3 12h.01M3 18h.01") };
static const zi_el_t G_INFO[] = { CI(12, 12, 10), P("M12 16v-4"), P("M12 8h.01") };
static const zi_el_t G_CALCULATOR[] = {
    RE(4, 2, 16, 20, 2), P("M8 6h8"), P("M16 14v4"),
    P("M8 10h.01M12 10h.01M16 10h.01M8 14h.01M12 14h.01M8 18h.01M12 18h.01") };
static const zi_el_t G_CLOCK[] = { CI(12, 12, 10), P("M12 6v6l4 2") };
static const zi_el_t G_CALENDAR[] = {
    RE(3, 4, 18, 18, 2), P("M16 2v4M8 2v4M3 10h18") };
static const zi_el_t G_MUSIC[] = { P("M9 18V5l12-2v13"), CI(6, 18, 3), CI(18, 16, 3) };
static const zi_el_t G_FILM[] = {
    RE(2, 2, 20, 20, 2.2f), P("M7 2v20M17 2v20M2 12h20M2 7h5M2 17h5M17 17h5M17 7h5") };
static const zi_el_t G_BUG[] = {
    P("m8 2 1.88 1.88"), P("M14.12 3.88 16 2"), P("M9 7.13v-1a3.003 3.003 0 1 1 6 0v1"),
    P("M12 20c-3.3 0-6-2.7-6-6v-3a4 4 0 0 1 4-4h4a4 4 0 0 1 4 4v3c0 3.3-2.7 6-6 6"),
    P("M12 20v-9"), P("M6.53 9C4.6 8.8 3 7.1 3 5"), P("M6 13H2"),
    P("M3 21c0-2.1 1.7-3.9 3.8-4"), P("M20.97 5c0 2.1-1.6 3.8-3.5 4"), P("M22 13h-4"),
    P("M17.2 17c2.1.1 3.8 1.9 3.8 4") };
static const zi_el_t G_GRID[] = {
    RE(3, 3, 7, 7, 1), RE(14, 3, 7, 7, 1), RE(14, 14, 7, 7, 1), RE(3, 14, 7, 7, 1) };
static const zi_el_t G_FLAG[] = {
    P("M4 15s1-1 4-1 5 2 8 2 4-1 4-1V3s-1 1-4 1-5-2-8-2-4 1-4 1z"), P("M4 22v-7") };
static const zi_el_t G_GAUGE[] = { P("m12 14 4-4"), P("M3.34 19a10 10 0 1 1 17.32 0") };
static const zi_el_t G_SNAKE[] = {
    P("M19 5H9a3 3 0 0 0 0 6h6a3 3 0 0 1 0 6H5"), CF(19, 5, 1.3) };
static const zi_el_t G_FILE_TEXT[] = {
    P("M15 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V7z"),
    P("M14 2v4a2 2 0 0 0 2 2h4"), P("M10 9H8"), P("M16 13H8"), P("M16 17H8") };
static const zi_el_t G_BOX[] = {
    P("M21 8a2 2 0 0 0-1-1.73l-7-4a2 2 0 0 0-2 0l-7 4A2 2 0 0 0 3 8v8a2 2 0 0 0 1 1.73l7 4a2 2 0 0 0 2 0l7-4A2 2 0 0 0 21 16Z"),
    P("m3.3 7 8.7 5 8.7-5"), P("M12 22V12") };
static const zi_el_t G_COMPASS[] = {
    CI(12, 12, 10),
    P("m16.24 7.76-1.804 5.411a2 2 0 0 1-1.265 1.265L7.76 16.24l1.804-5.411a2 2 0 0 1 1.265-1.265z") };
static const zi_el_t G_SEARCH[] = { CI(11, 11, 8), P("m21 21-4.3-4.3") };
static const zi_el_t G_APPS[] = {
    CF(5, 5, 1.7), CF(12, 5, 1.7), CF(19, 5, 1.7),
    CF(5, 12, 1.7), CF(12, 12, 1.7), CF(19, 12, 1.7),
    CF(5, 19, 1.7), CF(12, 19, 1.7), CF(19, 19, 1.7) };
static const zi_el_t G_CHEV_R[] = { P("m9 18 6-6-6-6") };
static const zi_el_t G_CHEV_L[] = { P("m15 18-6-6 6-6") };
static const zi_el_t G_CHEV_D[] = { P("m6 9 6 6 6-6") };
static const zi_el_t G_PLUS[] = { P("M12 5v14M5 12h14") };
static const zi_el_t G_CHECK[] = { P("M20 6 9 17l-5-5") };

typedef struct { const char *name; const zi_el_t *el; int n; } zi_glyph_t;
#define GL(nm, arr) { nm, arr, (int)(sizeof(arr) / sizeof(arr[0])) }

/* Order must match zicon_id_t. */
static const zi_glyph_t GLYPHS[ZI_COUNT] = {
    GL("brand", G_BRAND), GL("folder", G_FOLDER), GL("terminal", G_TERMINAL),
    GL("gear", G_GEAR), GL("file", G_FILE), GL("image", G_IMAGE),
    GL("minimize", G_MINIMIZE), GL("maximize", G_MAXIMIZE), GL("close", G_CLOSE),
    GL("palette", G_PALETTE), GL("edit", G_EDIT), GL("code", G_CODE),
    GL("globe", G_GLOBE), GL("activity", G_ACTIVITY), GL("power", G_POWER),
    GL("network", G_NETWORK), GL("cpu", G_CPU), GL("harddrive", G_HARDDRIVE),
    GL("list", G_LIST), GL("info", G_INFO), GL("calculator", G_CALCULATOR),
    GL("clock", G_CLOCK), GL("calendar", G_CALENDAR), GL("music", G_MUSIC),
    GL("film", G_FILM), GL("bug", G_BUG), GL("grid", G_GRID), GL("flag", G_FLAG),
    GL("gauge", G_GAUGE), GL("snake", G_SNAKE), GL("file-text", G_FILE_TEXT),
    GL("box", G_BOX), GL("compass", G_COMPASS), GL("search", G_SEARCH),
    GL("apps", G_APPS), GL("chevron-right", G_CHEV_R), GL("chevron-left", G_CHEV_L),
    GL("chevron-down", G_CHEV_D), GL("plus", G_PLUS), GL("check", G_CHECK),
};

const char *zicons_name(int id)
{
    return (id >= 0 && id < ZI_COUNT) ? GLYPHS[id].name : "?";
}

void zicons_render_glyph(zp_target_t *t, int id, float x, float y, float size,
                         uint32_t color, float stroke_px)
{
    if (id < 0 || id >= ZI_COUNT || size <= 0 || (color >> 24) == 0) return;
    const zi_glyph_t *g = &GLYPHS[id];
    float s = size / 24.0f;
    float sw = stroke_px > 0 ? stroke_px / s : 1.6f;
    zp_matrix_t m = zp_matrix_scale_translate(s, x, y);
    zp_stroke_t st = { sw, ZP_CAP_ROUND, ZP_JOIN_ROUND, 4.0f };
    zp_paint_t paint;
    zp_paint_solid(&paint, color);
    zp_path_t path;
    zp_path_init(&path);
    for (int i = 0; i < g->n; i++) {
        const zi_el_t *e = &g->el[i];
        zp_path_reset(&path);
        if (e->kind == EL_PATH) zp_path_from_svg(&path, e->d);
        else if (e->kind == EL_CIRCLE) zp_path_add_ellipse(&path, e->a, e->b, e->c, e->c);
        else zp_path_add_rrect(&path, zp_rect(e->a, e->b, e->c, e->e), zp_radii_uniform(e->f));
        if (e->fill) zp_fill_path(t, &path, &m, ZP_NONZERO, &paint);
        else zp_stroke_path(t, &path, &m, &st, &paint);
    }
    zp_path_free(&path);
}

/* ------------------------------------------------------------------ */
/* App registry: one entry per desktop.h APP_* plus the reference      */
/* "Vision" tile.  Gradients follow the reference palette.             */
/* ------------------------------------------------------------------ */

static const zicons_app_t APPS[] = {
    { ZICONS_APP_VISION,   "Vision",           ZI_BRAND,     0xFF1D4ED8, 0xFF7C3AED },
    { APP_FILE_MANAGER,    "Files",            ZI_FOLDER,    0xFF0284C7, 0xFF0EA5E9 },
    { APP_TERMINAL,        "Terminal",         ZI_TERMINAL,  0xFFB45309, 0xFFF97316 },
    { APP_SETTINGS,        "Settings",         ZI_GEAR,      0xFF475569, 0xFF94A3B8 },
    { APP_PAINT,           "Studio",           ZI_PALETTE,   0xFFBE185D, 0xFFEC4899 },
    { APP_TEXT_EDITOR,     "Notepad+",         ZI_EDIT,      0xFF0369A1, 0xFF38BDF8 },
    { APP_PYTHON_IDE,      "Python IDE",       ZI_CODE,      0xFFA16207, 0xFFFBBF24 },
    { APP_HTML_VIEWER,     "Browser",          ZI_GLOBE,     0xFF0E7490, 0xFF06B6D4 },
    { APP_QUANTUM_VIEWER,  "Quantum Viewer",   ZI_BOX,       0xFF0891B2, 0xFF67E8F9 },
    { APP_VECTOR_BROWSER,  "Vector Browser",   ZI_COMPASS,   0xFF2563EB, 0xFF22D3EE },
    { APP_WORD,            "Word",             ZI_FILE_TEXT, 0xFF1D4ED8, 0xFF38BDF8 },
    { APP_SEARCH,          "Search",           ZI_SEARCH,    0xFF0E7490, 0xFF22D3EE },
    { APP_LAUNCHPAD,       "Launchpad",        ZI_APPS,      0xFF4F46E5, 0xFF8B5CF6 },
    { APP_TASK_MANAGER,    "Task Manager",     ZI_ACTIVITY,  0xFF6D28D9, 0xFFA78BFA },
    { APP_WIFI,            "Ethernet",         ZI_NETWORK,   0xFF15803D, 0xFF4ADE80 },
    { APP_DEVICE_MANAGER,  "Devices",          ZI_CPU,       0xFFC2410C, 0xFFFB923C },
    { APP_STORAGE_DETECTOR,"Storage",          ZI_HARDDRIVE, 0xFF0891B2, 0xFF22D3EE },
    { APP_BOOT_LOGGER,     "Boot Log",         ZI_LIST,      0xFF4338CA, 0xFF818CF8 },
    { APP_SYSINFO,         "About",            ZI_INFO,      0xFF1D4ED8, 0xFF60A5FA },
    { APP_DEBUG_CONSOLE,   "Debug Console",    ZI_BUG,       0xFF4D7C0F, 0xFFA3E635 },
    { APP_POWER,           "Power",            ZI_POWER,     0xFFBE123C, 0xFFFB7185 },
    { APP_CALCULATOR,      "Calculator",       ZI_CALCULATOR,0xFF0F766E, 0xFF2DD4BF },
    { APP_CLOCK,           "Clock",            ZI_CLOCK,     0xFFA16207, 0xFFEAB308 },
    { APP_CALENDAR,        "Calendar",         ZI_CALENDAR,  0xFF7E22CE, 0xFFC084FC },
    { APP_IMAGE_VIEWER,    "Gallery",          ZI_IMAGE,     0xFFBE185D, 0xFFF472B6 },
    { APP_AUDIO_PLAYER,    "Z-Player",         ZI_MUSIC,     0xFF15803D, 0xFF22C55E },
    { APP_VIDEO_PLAYER,    "Video Player",     ZI_FILM,      0xFF0E7490, 0xFF22D3EE },
    { APP_GAME2048,        "2048",             ZI_GRID,      0xFFB45309, 0xFFFBBF24 },
    { APP_MINESWEEPER,     "Minesweeper",      ZI_FLAG,      0xFFB91C1C, 0xFFF87171 },
    { APP_BENCHMARK,       "Benchmark",        ZI_GAUGE,     0xFFA21CAF, 0xFFE879F9 },
    { APP_SNAKE,           "Snake",            ZI_SNAKE,     0xFF15803D, 0xFFA3E635 },
};
#define NAPPS ((int)(sizeof(APPS) / sizeof(APPS[0])))

int zicons_app_count(void) { return NAPPS; }
const zicons_app_t *zicons_app_at(int i) { return (i >= 0 && i < NAPPS) ? &APPS[i] : NULL; }

const zicons_app_t *zicons_app_lookup(int app_id)
{
    for (int i = 0; i < NAPPS; i++)
        if (APPS[i].app_id == app_id) return &APPS[i];
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Tiles                                                               */
/* ------------------------------------------------------------------ */

void zicons_render_tile(zp_target_t *t, int icon_id, uint32_t c0, uint32_t c1,
                        float x, float y, float size)
{
    float s = size / 58.0f;
    float rad = 0.345f * size;
    zp_rect_t box = zp_rect(x, y, size, size);
    zp_radii_t rr = zp_radii_uniform(rad);
    zp_paint_t p;
    zp_stop_t stops[2] = { { 0.0f, c0 }, { 1.0f, c1 } };

    zp_shadow_rrect(t, box, rr, 0, 14.0f * s, 22.0f * s, 0, zp_rgba(0, 0.18f), 1);
    zp_paint_linear_css(&p, box, 135.0f, stops, 2);
    zp_fill_rrect(t, box, rr, &p);
    /* inset 0 1px 0 white 25% lives inside the 1px border */
    zp_inset_shadow_rrect(t, zp_rect(x + 1, y + 1, size - 2, size - 2),
                          zp_radii_uniform(rad - 1), 0, 1, zp_rgba(0xffffff, 0.25f));
    zp_paint_solid(&p, zp_rgba(0xffffff, 0.22f));
    zp_stroke_rrect(t, box, rr, 1.0f, &p);

    float g = 0.53f * size;
    zicons_render_glyph(t, icon_id, x + (size - g) * 0.5f, y + (size - g) * 0.5f, g,
                        0xFFFFFFFF, 1.6f * g / 24.0f);
}

void zicons_render_app_tile(zp_target_t *t, int app_id, float x, float y, float size)
{
    const zicons_app_t *a = zicons_app_lookup(app_id);
    if (a) zicons_render_tile(t, a->icon, a->c0, a->c1, x, y, size);
    else zicons_render_tile(t, ZI_APPS, 0xFF475569, 0xFF94A3B8, x, y, size);
}

void zicons_tile_margins(int size, int *l, int *tp, int *r, int *b)
{
    float s = (float)size / 58.0f;
    if (l) *l = (int)(22.0f * s) + 2;
    if (r) *r = (int)(22.0f * s) + 2;
    if (tp) *tp = (int)(8.0f * s) + 2;
    if (b) *b = (int)(36.0f * s) + 2;
}

int zicons_bake_app_tile(int app_id, int size, zp_bitmap_t *out, int *ox, int *oy)
{
    int l, tp, r, b;
    zicons_tile_margins(size, &l, &tp, &r, &b);
    if (zp_bitmap_alloc(out, size + l + r, size + tp + b)) return -1;
    zp_target_t t;
    zp_target_from_bitmap(&t, out);
    zicons_render_app_tile(&t, app_id, (float)l, (float)tp, (float)size);
    if (ox) *ox = l;
    if (oy) *oy = tp;
    return 0;
}
