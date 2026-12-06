#!/usr/bin/env bash
# Build with RUMP=1, boot QEMU with an emulated AMD PCnet NIC and check that NetBSD's
# rump kernel boots, attaches pcn0 and gets a DHCP lease. Rebuilds the default ISO at the end.
#   tools/test_rump_qemu.sh           (needs tools/build_rump.sh output, see below)
#   RUMP_OUT=/tmp/rump/km tools/test_rump_qemu.sh     reuse an existing rump build
#   SKIP_BUILD=1 tools/test_rump_qemu.sh              boot the current RUMP=1 ISO as is
set -uo pipefail
cd "$(dirname "$0")/.."

ISO=build/zarqaaos.iso
OUT=${OUT:-build/rump_test}
LOG=$OUT/rump.log
BOOT_SECONDS=${BOOT_SECONDS:-200}
export RUMP_OUT=${RUMP_OUT:-build/rump}

command -v qemu-system-x86_64 >/dev/null || { echo "missing qemu-system-x86_64"; exit 1; }

if [ "${SKIP_BUILD:-0}" != 1 ]; then
    ./tools/build_rump.sh || { echo "rump libraries not available"; exit 1; }
    RUMP=1 ./tools/build_iso.sh --no-publish || { echo "RUMP=1 build failed"; exit 1; }
fi

rm -rf "$OUT" && mkdir -p "$OUT"   # after the build: a full clean wipes build/
timeout "$BOOT_SECONDS" qemu-system-x86_64 -accel tcg -smp 2 -cpu max -m 2G -M q35 \
    -bios ovmf/OVMF.fd -device virtio-vga -display none -no-reboot \
    -cdrom "$ISO" -serial "file:$LOG" -netdev user,id=u1 -device pcnet,netdev=u1 >/dev/null 2>&1 &
qpid=$!
# Stop early once the DHCP result is in the log
for _ in $(seq 1 "$BOOT_SECONDS"); do
    grep -aq "DHCP on pcn0 returned" "$LOG" 2>/dev/null && { sleep 3; break; }
    kill -0 "$qpid" 2>/dev/null || break
    sleep 1
done
pkill -P $$ qemu-system-x86_64 2>/dev/null; kill "$qpid" 2>/dev/null; wait "$qpid" 2>/dev/null

fail=0
check() {   # description, pattern
    if grep -aqE "$2" "$LOG"; then echo "  PASS  $1"; else echo "  FAIL  $1"; fail=1; fi
}
echo "rump kernel on pcnet:"
check "M1 rump_init() banner (NetBSD copyright)" "The NetBSD Foundation, Inc\.  All rights reserved"
check "M1 rump_init() returned 0"                "\[RUMP\] rump_init\(\) = 0"
check "M2 pcn0 attached by NetBSD driver"        "pcn0 at pci0"
check "M2 MAC 52:54:00:12:34:56"                 "pcn0: .*Ethernet address 52:54:00:12:34:56"
check "M3 rump DHCP returned 0"                  "\[RUMP\] DHCP on pcn0 returned 0"
check "M3 lease 10.0.2.15 logged"                "\[RUMP\] pcn0 address 10\.0\.2\.15"
if grep -aqiE "panic|page fault|EXCEPTION|USER-CRASH" "$LOG"; then
    echo "  FAIL  panic/page fault/exception in log"; grep -aiE "panic|page fault|EXCEPTION|USER-CRASH" "$LOG" | head -5; fail=1
else
    echo "  PASS  no panic/page fault/EXCEPTION"
fi
echo "log: $LOG"

if [ "${SKIP_BUILD:-0}" != 1 ] && [ "${KEEP_RUMP_ISO:-0}" != 1 ]; then
    echo "restoring the default (RUMP unset) ISO"
    env -u RUMP ./tools/build_iso.sh --no-publish >/dev/null || { echo "default rebuild failed"; fail=1; }
fi
exit $fail
