/*
 * WebAssembly variant of the HID parser regression test.
 *
 * Some Windows hosts lock freshly built PE files, so this test is compiled
 * freestanding to wasm32 and executed by tools/run_hid_report_wasm.js.
 */
#include <stdint.h>
#include "drivers/usb/hid_report.h"
#include "hid_test_vectors.h"

static int failures;

static void check(int got, int want)
{
    if (got != want) failures++;
}

int run_tests(void)
{
    struct hid_ptr p;

    hid_parse_report_desc(yichip_mouse, (int)sizeof(yichip_mouse), &p);
    check(p.rid, 1);
    check(p.btn.off, 8);
    check(p.btn.size, 5);
    check(p.x.off, 16);
    check(p.x.size, 16);
    check(p.x.sgn, 1);
    check(p.x.rel, 1);
    check(p.x.min, -2047);
    check(p.x.max, 2047);
    check(p.y.off, 32);
    check(p.y.size, 16);
    check(p.wheel.off, 48);
    check(p.wheel.size, 8);
    check(p.wheel.min, -127);

    /* Report ID 1: buttons=0x05, X=+11, Y=-11, wheel=-2. */
    static const uint8_t report[] = { 0x01, 0x05, 0x0B, 0x00, 0xF5, 0xFF, 0xFE, 0x00 };
    int len = (int)sizeof(report);
    check(hid_get_bits(report, len, p.btn.off, p.btn.size > 8 ? 8 : p.btn.size, false), 5);
    check(hid_get_bits(report, len, p.x.off, p.x.size, p.x.sgn), 11);
    check(hid_get_bits(report, len, p.y.off, p.y.size, p.y.sgn), -11);
    check(hid_get_bits(report, len, p.wheel.off, p.wheel.size, true), -2);

    /* The old boot layout [buttons, x, y] reads X from byte 1 (buttons). */
    check(p.x.off == 16 && p.x.off != 8, 1);

    hid_parse_report_desc(boot_mouse, (int)sizeof(boot_mouse), &p);
    check(p.rid, 0);
    check(p.btn.off, 0);
    check(p.x.off, 8);
    check(p.y.off, 16);
    check(p.wheel.off, 24);

    static const uint8_t boot_report[] = { 0x05, 0x0A, 0xF6, 0xFF };
    len = (int)sizeof(boot_report);
    check(hid_get_bits(boot_report, len, p.btn.off, p.btn.size > 8 ? 8 : p.btn.size, false), 5);
    check(hid_get_bits(boot_report, len, p.x.off, p.x.size, p.x.sgn), 10);
    check(hid_get_bits(boot_report, len, p.y.off, p.y.size, p.y.sgn), -10);
    check(hid_get_bits(boot_report, len, p.wheel.off, p.wheel.size, true), -1);

    return failures;
}
