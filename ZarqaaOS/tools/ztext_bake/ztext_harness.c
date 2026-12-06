/* Host harness for ztext. `ztext_harness render in.txt out.ppm W H` or `ztext_harness test`.
 * in.txt lines: font_id x baseline ls_x256 color_hex text */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gui/ztext.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static int do_render(const char *in, const char *out, int W, int H)
{
    uint32_t *px = malloc((size_t)W * H * 4);
    for (int i = 0; i < W * H; i++) px[i] = 0xFF0A1231;
    ztext_target_t t; ztext_target_init(&t, px, W, H, W * 4);
    FILE *f = fopen(in, "r");
    char line[1024];
    while (f && fgets(line, sizeof line, f)) {
        int font, x, y, ls; unsigned col; int n = 0;
        if (sscanf(line, "%d %d %d %d %x %n", &font, &x, &y, &ls, &col, &n) < 5) continue;
        line[strcspn(line, "\n")] = 0;
        ztext_draw(&t, font, x, y, line + n, 0xFF000000u | col, ls);
    }
    FILE *o = fopen(out, "wb");
    fprintf(o, "P6\n%d %d\n255\n", W, H);
    for (int i = 0; i < W * H; i++) { fputc(px[i] >> 16, o); fputc(px[i] >> 8, o); fputc(px[i], o); }
    fclose(o);
    return 0;
}

static int do_test(void)
{
    /* metrics: Inter 13px semibold "Archives" ~ 50px */
    int w = ztext_measure(ZTEXT_13_SEMIBOLD, "Archives", 0);
    printf("measure Archives 13sb = %d\n", w);
    CHECK(w >= 46 && w <= 56, "Archives width %d", w);
    CHECK(ztext_measure(ZTEXT_13_BOLD, "Archives", 0) >= w, "bold >= semibold");
    CHECK(ztext_measure(ZTEXT_13_REGULAR, "", 0) == 0, "empty width");
    int a = ztext_measure_x256(ZTEXT_13_REGULAR, "ABC", 0), b = ztext_measure_x256(ZTEXT_13_REGULAR, "ABC", 256);
    CHECK(b - a == 3 * 256, "letter spacing %d", b - a);
    CHECK(ztext_measure(ZTEXT_72_LIGHT, "04:06", 0) > 150, "clock width");
    CHECK(ztext_ascent(ZTEXT_16_REGULAR) > 10 && ztext_line_height(ZTEXT_16_REGULAR) >= ztext_ascent(ZTEXT_16_REGULAR) + ztext_descent(ZTEXT_16_REGULAR), "vmetrics");
    CHECK(ztext_measure(ZTEXT_13_REGULAR, "a\xC2\xB7" "b\xE2\x80\xA6", 0) > 0, "utf8");

    /* clip: draw into guarded buffer, nothing outside clip may change */
    enum { W = 200, H = 80, P = 220 };
    static uint32_t buf[P * H];
    for (int f = 0; f < ZTEXT_FONT_COUNT; f++) {
        for (int i = 0; i < P * H; i++) buf[i] = 0xFF112233;
        ztext_target_t t; ztext_target_init(&t, buf, W, H, P * 4);
        t.clip_x0 = 30; t.clip_y0 = 20; t.clip_x1 = 120; t.clip_y1 = 60;
        ztext_draw(&t, f, 25, 50, "Wgjy04:APM Orbit", 0xFFFFFFFF, 0);
        ztext_draw(&t, f, -10, 70, "Wgjy04:APM Orbit", 0x80FFFFFF, 256);
        ztext_draw_ellipsized(&t, f, 28, 40, "A very long string to ellipsize", 0xFFFFFFFF, 0, 60);
        int inside = 0, bad = 0;
        for (int y = 0; y < H; y++) for (int x = 0; x < P; x++) {
            int in = x >= 30 && x < 120 && y >= 20 && y < 60;
            if (buf[y * P + x] != 0xFF112233) { if (in) inside++; else bad++; }
        }
        CHECK(bad == 0, "font %d wrote %d pixels outside clip", f, bad);
        CHECK(inside > 0 || f == ZTEXT_72_LIGHT || f == ZTEXT_48_LIGHT, "font %d drew nothing", f);
    }
    /* ellipsized never exceeds max_width */
    for (int mw = 10; mw < 120; mw += 7) {
        for (int i = 0; i < W * H; i++) buf[i] = 0xFF112233;
        ztext_target_t t; ztext_target_init(&t, buf, W, H, W * 4);
        int dw = ztext_draw_ellipsized(&t, ZTEXT_13_REGULAR, 20, 40, "Quarterly report final v2.docx", 0xFFFFFFFF, 0, mw);
        CHECK(dw <= mw, "ellipsized %d > %d", dw, mw);
    }
    /* blending: opaque white text on black must produce grays, never exceed 255 / change alpha */
    for (int i = 0; i < W * H; i++) buf[i] = 0xFF000000;
    ztext_target_t t; ztext_target_init(&t, buf, W, H, W * 4);
    ztext_draw(&t, ZTEXT_16_REGULAR, 10, 40, "Hello", 0xFFFFFFFF, 0);
    int gray = 0;
    for (int i = 0; i < W * H; i++) { CHECK((buf[i] >> 24) == 0xFF, "alpha changed"); if ((buf[i] & 0xFF) > 0 && (buf[i] & 0xFF) < 255) gray++; }
    CHECK(gray > 20, "no antialiasing (%d)", gray);
    printf(fails ? "ztext: %d failures\n" : "ztext: ok\n", fails);
    return fails != 0;
}

int main(int argc, char **argv)
{
    if (argc >= 6 && !strcmp(argv[1], "render")) return do_render(argv[2], argv[3], atoi(argv[4]), atoi(argv[5]));
    return do_test();
}
