#!/usr/bin/env bash
# FAT write test: boots a throwaway ISO built with -DZARQAA_FAT_SELFTEST
# (creates, overwrites, extends, deletes files on /hd0), then checks the
# disk images on the host with tools/verify_fat_write.py.
#   fat32_nvme   FAT32 volume on NVMe
#   fat16_sata   FAT16 volume on SATA (fixed root directory region)
set -uo pipefail
cd "$(dirname "$0")/.."

ISO=build/zarqaaos.iso
OUT=${OUT:-build/fat_test}
BOOT_SECONDS=${BOOT_SECONDS:-150}
QEMU_BIN=${QEMU_BIN:-qemu-system-x86_64}
if [ ! -x "$QEMU_BIN" ] && [ -x "/c/Program Files/qemu/qemu-system-x86_64.exe" ]; then
    QEMU_BIN="/c/Program Files/qemu/qemu-system-x86_64.exe"
fi
[ -f "$ISO" ] || { echo "missing $ISO; run tools/build_iso.sh first"; exit 1; }
[ -x "$QEMU_BIN" ] || command -v "$QEMU_BIN" >/dev/null || { echo "missing $QEMU_BIN"; exit 1; }
for t in mkfs.fat mcopy mtype fsck.fat python3; do
    command -v "$t" >/dev/null || { echo "missing $t"; exit 1; }
done

rm -rf "$OUT" && mkdir -p "$OUT"
LIMINE=limine/limine; [ -x "$LIMINE" ] || LIMINE=limine/limine.exe
touch filesystem/fat.c
make -j"$(nproc)" LIMINE_TOOL="$LIMINE" ZARQAA_EXTRA_CFLAGS=-DZARQAA_FAT_SELFTEST=1 all >"$OUT/build.log" 2>&1 \
    || { echo "self-test build failed: $OUT/build.log"; exit 1; }
cp "$ISO" "$OUT/z.iso"
touch filesystem/fat.c
make -j"$(nproc)" LIMINE_TOOL="$LIMINE" all >>"$OUT/build.log" 2>&1 || { echo "restore build failed"; exit 1; }

echo "hello from disk" > "$OUT/DISK_OK.TXT"
mkfs.fat -F 32 -n FAT32VOL -C "$OUT/fat32.img" 65536 >/dev/null
mcopy -i "$OUT/fat32.img" "$OUT/DISK_OK.TXT" ::/
mkfs.fat -F 16 -n FAT16VOL -C "$OUT/fat16.img" 32768 >/dev/null
mcopy -i "$OUT/fat16.img" "$OUT/DISK_OK.TXT" ::/

qemu() {
    local log=$1; shift
    timeout "$BOOT_SECONDS" "$QEMU_BIN" -accel tcg -smp 2 -cpu max -m 2G -M q35 \
        -bios ovmf/OVMF.fd -device virtio-vga -display none -no-reboot \
        -cdrom "$OUT/z.iso" -serial "file:$log" "$@" >/dev/null 2>&1
}
qemu "$OUT/fat32_nvme.log" \
    -drive file="$OUT/fat32.img",if=none,id=n0,format=raw -device nvme,serial=ZQF32,drive=n0 &
qemu "$OUT/fat16_sata.log" \
    -drive file="$OUT/fat16.img",format=raw,media=disk,if=ide,index=0 &
wait

fail=0
for t in fat32_nvme:fat32 fat16_sata:fat16; do
    log=$OUT/${t%%:*}.log img=$OUT/${t##*:}.img
    echo "${t%%:*}:"
    if grep -aq "Mounted successfully to /hd0 (read-write)" "$log"; then echo "  PASS  mounted read-write"; else echo "  FAIL  mounted read-write"; fail=1; fi
    if grep -aq "\[FAT\] write selftest PASS" "$log"; then echo "  PASS  in-OS read-back"; else echo "  FAIL  in-OS read-back"; fail=1; fi
    if grep -aqiE "panic|page fault|EXCEPTION" "$log"; then echo "  FAIL  crash in log"; fail=1; fi
    ./tools/verify_fat_write.py "$img" || fail=1
done
exit $fail
