#!/usr/bin/env python3
"""Contract check for the linuxcompat shim layer.

Confirms the shims that the verbatim i915 import actually references are
present in `drivers/gpu/linuxcompat/linuxcompat.h`, and that the thin
`linux/*.h` wrappers resolve to it. This is a fast source-contract check, not a
compilation.
"""
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
HEADER = ROOT / "drivers/gpu/linuxcompat/linuxcompat.h"
LINUX_DIR = ROOT / "drivers/gpu/linuxcompat/linux"

# Symbol -> the header text that must contain it.
REQUIRED = [
    # memory
    "kmalloc(size, flags)", "kfree(ptr)", "kzalloc(size, flags)",
    # bit / align
    "FIELD_PREP(mask, val)", "FIELD_GET(mask, reg)", "BIT(nr)", "GENMASK(h, l)",
    "ALIGN(x, a)", "IS_ALIGNED(x, a)", "PTR_ALIGN(p, a)", "offset_in_page(p)",
    "lower_32_bits(n)", "upper_32_bits(n)", "is_power_of_2(n)",
    # err
    "ERR_PTR(long error)", "PTR_ERR(const void *ptr)", "IS_ERR(const void *ptr)",
    "IS_ERR_OR_NULL", "#define ENOMEM",
    # list
    "struct list_head", "list_add", "list_add_tail", "list_del", "list_empty",
    "list_for_each_entry", "list_for_each_entry_safe", "container_of",
    # refcount
    "kref_read", "struct kref",
    # io
    "iowrite32", "ioread32", "wmb(void)",
    # time / spin
    "cpu_relax()", "ktime_get()", "spin_lock_irq(l)", "spin_unlock_irq(l)",
    # warn / assert
    "WARN_ON(cond)", "WARN_ON_ONCE(cond)", "GEM_BUG_ON(cond)", "GEM_WARN_ON(cond)",
    "drm_err", "drm_WARN_ON",
    # misc
    "ARRAY_SIZE(a)", "likely(x)", "unlikely(x)",
]

WRAPPERS = [
    "types.h", "bitops.h", "kernel.h", "list.h", "err.h", "io.h",
    "delay.h", "stop_machine.h",
]


def main() -> int:
    fail = 0
    if not HEADER.is_file():
        print(f"FAIL missing {HEADER.name}")
        return 1

    text = HEADER.read_text(errors="replace")
    for sym in REQUIRED:
        if sym in text:
            print(f"PASS linuxcompat: {sym}")
        else:
            print(f"FAIL linuxcompat: {sym} missing")
            fail += 1

    for name in WRAPPERS:
        p = LINUX_DIR / name
        if not p.is_file():
            print(f"FAIL linux/{name}: missing")
            fail += 1
            continue
        body = p.read_text(errors="replace")
        if "linuxcompat.h" not in body:
            print(f"FAIL linux/{name}: does not include linuxcompat.h")
            fail += 1
        else:
            print(f"PASS linux/{name}")

    print("linuxcompat checks: " + ("PASS" if fail == 0 else f"{fail} FAILED"))
    return 1 if fail else 0


if __name__ == "__main__":
    sys.exit(main())
