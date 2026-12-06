/*
 * Host-side regression test for the shared HID report descriptor parser.
 *
 * Build/run:
 *   clang -I include tools/test_hid_report.c -o build/hid_report_test.exe
 *   build/hid_report_test.exe
 *
 * On hosts that block freshly built PE executables, run the WebAssembly
 * variant instead: tools/test_hid_report_wasm.c + tools/run_hid_report_wasm.js
 */
#include <stdio.h>
#include <stdint.h>
#include "drivers/usb/hid_report.h"
#include "hid_test_vectors.h"

static int failures;

static void check(const char *name, int got, int want)
{
    if (got != want) {
        printf("FAIL %s: got %d, want %d\n", name, got, want);
        failures++;
    } else {
        printf("PASS %s\n", name);
    }
}

int main(void)
{
    struct hid_ptr p;

    hid_parse_report_desc(yichip_mouse, (int)sizeof(yichip_mouse), &p);
    check("yichip.rid", p.rid, 1);
    check("yichip.btn.off", p.btn.off, 8);
    check("yichip.btn.size", p.btn.size, 5);
    check("yichip.x.off", p.x.off, 16);
    check("yichip.x.size", p.x.size, 16);
    check("yichip.x.sgn", p.x.sgn, 1);
    check("yichip.x.rel", p.x.rel, 1);
    check("yichip.x.min", p.x.min, -2047);
    check("yichip.x.max", p.x.max, 2047);
    check("yichip.y.off", p.y.off, 32);
    check("yichip.y.size", p.y.size, 16);
    check("yichip.wheel.off", p.wheel.off, 48);
    check("yichip.wheel.size", p.wheel.size, 8);
    check("yichip.wheel.min", p.wheel.min, -127);

    /* Report ID 1: buttons=0x05, X=+11, Y=-11, wheel=-2. */
    static const uint8_t report[] = { 0x01, 0x05, 0x0B, 0x00, 0xF5, 0xFF, 0xFE, 0x00 };
    int len = (int)sizeof(report);
    check("yichip.decode.btn",
          hid_get_bits(report, len, p.btn.off, p.btn.size > 8 ? 8 : p.btn.size, false), 5);
    check("yichip.decode.x", hid_get_bits(report, len, p.x.off, p.x.size, p.x.sgn), 11);
    check("yichip.decode.y", hid_get_bits(report, len, p.y.off, p.y.size, p.y.sgn), -11);
    check("yichip.decode.wheel", hid_get_bits(report, len, p.wheel.off, p.wheel.size, true), -2);

    /* The old boot layout [buttons, x, y] reads X from byte 1 (buttons). */
    check("yichip.native_x_is_not_boot_x", p.x.off == 16 && p.x.off != 8, 1);

    hid_parse_report_desc(boot_mouse, (int)sizeof(boot_mouse), &p);
    check("boot.rid", p.rid, 0);
    check("boot.btn.off", p.btn.off, 0);
    check("boot.x.off", p.x.off, 8);
    check("boot.y.off", p.y.off, 16);
    check("boot.wheel.off", p.wheel.off, 24);
    static const uint8_t boot_report[] = { 0x05, 0x0A, 0xF6, 0xFF };
    len = (int)sizeof(boot_report);
    check("boot.decode.btn",
          hid_get_bits(boot_report, len, p.btn.off, p.btn.size > 8 ? 8 : p.btn.size, false), 5);
    check("boot.decode.x", hid_get_bits(boot_report, len, p.x.off, p.x.size, p.x.sgn), 10);
    check("boot.decode.y", hid_get_bits(boot_report, len, p.y.off, p.y.size, p.y.sgn), -10);
    check("boot.decode.wheel", hid_get_bits(boot_report, len, p.wheel.off, p.wheel.size, true), -1);

    if (failures) {
        printf("HID parser test FAILED: %d failure(s)\n", failures);
        return 1;
    }
    printf("HID parser test PASS (YICHIP 16-bit report + boot fallback)\n");
    return 0;
}
