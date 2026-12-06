/*
 * Zarqaa OS - minimal HID report descriptor parser
 *
 * Shared by the xHCI HID driver and host-side regression tests.  The parser
 * is intentionally small: it only needs the first relative/absolute pointer
 * report (buttons, X, Y, wheel), but it must handle the layouts used by
 * combo receivers: report IDs, 16-bit axes, padding and vendor collections.
 */
#ifndef ZARQAA_DRIVERS_USB_HID_REPORT_H
#define ZARQAA_DRIVERS_USB_HID_REPORT_H

#include <stdint.h>
#include <stdbool.h>

struct hid_field {
    int off;
    int size;
    int min, max;
    bool sgn, rel, valid;
};

struct hid_ptr {
    uint8_t rid;
    struct hid_field btn, x, y, wheel;
};

static inline void hid_ptr_reset(struct hid_ptr *out)
{
    uint8_t *p = (uint8_t *)out;
    for (unsigned i = 0; i < sizeof(*out); ++i) p[i] = 0;
}

static inline int32_t hid_get_bits(const uint8_t *buf, int len, int off,
                                   int size, bool sgn)
{
    if (size <= 0 || size > 32 || off < 0 || off + size > len * 8) return 0;
    uint32_t v = 0;
    for (int i = 0; i < size; i++)
        if (buf[(off + i) >> 3] & (1 << ((off + i) & 7))) v |= 1u << i;
    if (sgn && size < 32 && (v & (1u << (size - 1)))) v |= ~0u << size;
    return (int32_t)v;
}

/* Minimal HID report descriptor walk: finds buttons, X, Y and wheel input
 * fields.  Fields are recorded in report order, including the 8-bit report
 * ID prefix, so hid_get_bits() can decode the native report directly. */
static inline void hid_parse_report_desc(const uint8_t *d, int len,
                                         struct hid_ptr *out)
{
    int off_by_id[256] = {0};
    int usages[16], nusage = 0, umin = 0, umax = 0;
    int page = 0, rsize = 0, rcount = 0, lmin = 0, lmax = 0;
    uint8_t rid = 0;
    bool found = false;

    hid_ptr_reset(out);
    for (int i = 0; i < len;) {
        uint8_t pfx = d[i++];
        if (pfx == 0xFE) {
            if (i + 2 > len) break;
            uint8_t n = d[i];
            i += 2 + n;
            if (i > len) break;
            continue;
        }
        int sz = pfx & 3;
        if (sz == 3) sz = 4;
        int type = (pfx >> 2) & 3, tag = pfx >> 4;
        if (i + sz > len) break;
        uint32_t u = 0;
        for (int k = 0; k < sz; k++) u |= (uint32_t)d[i + k] << (8 * k);
        int32_t sv = sz == 1 ? (int8_t)u : sz == 2 ? (int16_t)u : (int32_t)u;
        i += sz;

        if (type == 1) { /* Global */
            switch (tag) {
            case 0: page = u; break;
            case 1: lmin = sv; break;
            case 2: lmax = lmin >= 0 ? (int)u : sv; break;
            case 7: rsize = u; break;
            case 8:
                rid = (uint8_t)u;
                if (rid && !off_by_id[rid]) off_by_id[rid] = 8;
                break;
            case 9: rcount = u; break;
            }
        } else if (type == 2) { /* Local */
            if (tag == 0 && nusage < 16) usages[nusage++] = u;
            else if (tag == 1) umin = u;
            else if (tag == 2) umax = u;
        } else if (type == 0) { /* Main */
            if (tag == 8) { /* Input */
                bool constant = u & 1, var = u & 2, rel = u & 4;
                int off = off_by_id[rid];
                bool mine = !found || out->rid == rid;
                if (!constant && var && mine) {
                    for (int n = 0; n < rcount; n++) {
                        int us = nusage ? usages[n < nusage ? n : nusage - 1]
                                        : (umin + n <= umax ? umin + n : -1);
                        struct hid_field f = {
                            off + n * rsize, rsize, lmin, lmax,
                            lmin < 0, rel, true
                        };
                        if (page == 9) {
                            if (!out->btn.valid) {
                                out->btn = f;
                                out->btn.size = rcount;
                                out->rid = rid;
                            }
                            break;
                        } else if (page == 1 && us == 0x30 && !out->x.valid) {
                            out->x = f;
                            out->rid = rid;
                        } else if (page == 1 && us == 0x31 && !out->y.valid) {
                            out->y = f;
                            out->rid = rid;
                        } else if (page == 1 && us == 0x38 && !out->wheel.valid) {
                            out->wheel = f;
                            out->rid = rid;
                        }
                    }
                    if (out->x.valid && out->y.valid) found = true;
                }
                off_by_id[rid] += rcount * rsize;
            }
            if (tag == 8 || tag == 9 || tag == 10 || tag == 11 || tag == 12) {
                nusage = 0;
                umin = umax = 0;
            }
        }
    }
    if (!(out->x.valid && out->y.valid)) {
        out->x.valid = out->y.valid = false;
        out->rid = 0;
    }
}

#endif /* ZARQAA_DRIVERS_USB_HID_REPORT_H */
