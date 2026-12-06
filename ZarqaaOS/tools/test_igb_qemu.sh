#!/usr/bin/env bash
# Boot build/zarqaaos.iso with an emulated igb (82576) and e1000 NIC and check the serial logs.
#   tools/test_igb_qemu.sh            (run after tools/build_iso.sh; builds nothing)
set -uo pipefail
cd "$(dirname "$0")/.."

ISO=build/zarqaaos.iso
OUT=${OUT:-build/igb_test}
BOOT_SECONDS=${BOOT_SECONDS:-150}
[ -f "$ISO" ] || { echo "missing $ISO; run tools/build_iso.sh first"; exit 1; }
command -v qemu-system-x86_64 >/dev/null || { echo "missing qemu-system-x86_64"; exit 1; }

rm -rf "$OUT" && mkdir -p "$OUT"

qemu() {
    local log=$1; shift
    timeout "$BOOT_SECONDS" qemu-system-x86_64 -accel tcg -smp 2 -cpu max -m 2G -M q35 \
        -bios ovmf/OVMF.fd -device virtio-vga -display none -no-reboot \
        -cdrom "$ISO" -serial "file:$log" -netdev user,id=u1 "$@" >/dev/null 2>&1
}

qemu "$OUT/igb.log" -device igb,netdev=u1 &
qemu "$OUT/e1000.log" -device e1000,netdev=u1 &
qemu "$OUT/e1000e.log" -device e1000e,netdev=u1 &
wait

fail=0
check() {   # log, description, pattern
    if grep -aqE "$3" "$1"; then echo "  PASS  $2"; else echo "  FAIL  $2"; fail=1; fi
}
IRQ_LEASE="DHCP lease: 10\.0\.2\.15 .*NIC interrupts so far: [1-9]"
echo "igb:"; L=$OUT/igb.log
check "$L" "driver claimed 82576"            "\[IGB\] igb 10c9 ready"
check "$L" "MAC 52:54:00:12:34:56"           "\[IGB\].*MAC 52:54:00:12:34:56"
check "$L" "link up"                         "\[IGB\].*link=up"
check "$L" "lwIP selected igb"               "DHCP client started on Intel igb/igc"
check "$L" "interrupt-driven (MSI/MSI-X)"    "Intel igb/igc: interrupt-driven via MSI"
check "$L" "DHCP lease via NIC interrupts"   "$IRQ_LEASE"
echo "e1000 (82540EM, no MSI):"; L=$OUT/e1000.log
check "$L" "e1000 still ready"               "\[E1000\] Ready"
if grep -aq "\[IGB\] .* ready" "$L"; then echo "  FAIL  igb claimed the e1000"; fail=1; else echo "  PASS  igb did not claim e1000"; fi
check "$L" "falls back to polling"           "Intel E1000: polled"
check "$L" "DHCP lease 10.0.2.15"            "DHCP lease: 10\.0\.2\.15"
echo "e1000e (82574L):"; L=$OUT/e1000e.log
check "$L" "e1000 claimed 82574L"            "\[E1000\] Ready"
check "$L" "interrupt-driven (MSI)"          "Intel E1000: interrupt-driven via MSI"
check "$L" "DHCP lease via NIC interrupts"   "$IRQ_LEASE"
for L in "$OUT"/*.log; do
    if grep -aqiE "panic|page fault|\[IGB\].*(timed out|failed)" "$L"; then
        echo "  FAIL  errors in $(basename "$L")"; fail=1
    fi
done
exit $fail
