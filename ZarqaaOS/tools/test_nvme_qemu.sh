#!/usr/bin/env bash
# Boot the ISO in QEMU with NVMe and SATA disks and check the serial log.
#   tools/test_nvme_qemu.sh            (run after tools/build_iso.sh)
# Builds a throwaway ISO with the destructive disk self-tests compiled in,
# then restores the normal build. Scenarios:
#   nvme_only      FAT volume on NVMe only, MSI-X completions
#   nvme_plus_sata blank NVMe + FAT image on SATA (AHCI write self-test)
#   nvme_4k        4 KiB-logical-block NVMe namespace (read-modify-write)
set -uo pipefail
cd "$(dirname "$0")/.."

ISO=build/zarqaaos.iso
OUT=${OUT:-build/nvme_test}
BOOT_SECONDS=${BOOT_SECONDS:-150}
[ -f "$ISO" ] || { echo "missing $ISO; run tools/build_iso.sh first"; exit 1; }
for t in qemu-system-x86_64 mkfs.fat mcopy; do
    command -v "$t" >/dev/null || { echo "missing $t"; exit 1; }
done

rm -rf "$OUT" && mkdir -p "$OUT"
LIMINE=limine/limine; [ -x "$LIMINE" ] || LIMINE=limine/limine.exe
touch drivers/storage/nvme.c drivers/storage/ahci.c
make -j"$(nproc)" LIMINE_TOOL="$LIMINE" \
    ZARQAA_EXTRA_CFLAGS="-DZARQAA_NVME_SELFTEST=1 -DZARQAA_AHCI_SELFTEST=1" all >"$OUT/build.log" 2>&1 \
    || { echo "self-test build failed: $OUT/build.log"; exit 1; }
cp "$ISO" "$OUT/z.iso"
touch drivers/storage/nvme.c drivers/storage/ahci.c
make -j"$(nproc)" LIMINE_TOOL="$LIMINE" all >>"$OUT/build.log" 2>&1 || { echo "restore build failed"; exit 1; }

echo "hello from disk" > "$OUT/DISK_OK.TXT"
mkfs.fat -F 32 -n NVMEDISK -C "$OUT/nvme.img" 65536 >/dev/null
mcopy -i "$OUT/nvme.img" "$OUT/DISK_OK.TXT" ::/
mkfs.fat -F 32 -n SATADISK -C "$OUT/sata.img" 65536 >/dev/null
mcopy -i "$OUT/sata.img" "$OUT/DISK_OK.TXT" ::/
truncate -s 64M "$OUT/blank.img"
truncate -s 64M "$OUT/k4.img"

qemu() {
    local log=$1; shift
    timeout "$BOOT_SECONDS" qemu-system-x86_64 -accel tcg -smp 2 -cpu max -m 2G -M q35 \
        -bios ovmf/OVMF.fd -device virtio-vga -display none -no-reboot \
        -cdrom "$OUT/z.iso" -serial "file:$log" "$@" >/dev/null 2>&1
}

qemu "$OUT/nvme_only.log" \
    -drive file="$OUT/nvme.img",if=none,id=n0,format=raw -device nvme,serial=ZQ0001,drive=n0 &
qemu "$OUT/nvme_plus_sata.log" \
    -drive file="$OUT/sata.img",format=raw,media=disk,if=ide,index=0 \
    -drive file="$OUT/blank.img",if=none,id=n1,format=raw -device nvme,serial=ZQ0002,drive=n1 &
qemu "$OUT/nvme_4k.log" \
    -drive file="$OUT/k4.img",if=none,id=n2,format=raw \
    -device nvme,serial=ZQ0003,drive=n2,logical_block_size=4096,physical_block_size=4096 &
wait

fail=0
check() {   # log, description, pattern
    if grep -aqE "$3" "$1"; then echo "  PASS  $2"; else echo "  FAIL  $2"; fail=1; fi
}
echo "nvme_only:";      L=$OUT/nvme_only.log
check "$L" "controller online"             "\[NVMe\] 'QEMU NVMe Ctrl' SN=ZQ0001"
check "$L" "completions via MSI-X"         "SN=ZQ0001.*irq=MSI-X"
check "$L" "write/read-back, interrupts"   "NVMe\] selftest PASS.*512-byte blocks, [1-9][0-9]* interrupts"
check "$L" "FAT mounted from NVMe"         "Probing NVMe disk"
check "$L" "mounted /hd0"                  "Mounted successfully to /hd0"
echo "nvme_plus_sata:"; L=$OUT/nvme_plus_sata.log
check "$L" "NVMe controller online"        "SN=ZQ0002"
check "$L" "SATA write/flush/read-back"    "AHCI\] selftest PASS"
check "$L" "falls through to SATA"         "Probing AHCI disk"
check "$L" "mounted /hd0"                  "Mounted successfully to /hd0"
echo "nvme_4k:";        L=$OUT/nvme_4k.log
check "$L" "4096-byte namespace detected"  "SN=ZQ0003.*x 4096-byte blocks"
check "$L" "read-modify-write, 4 KiB"      "NVMe\] selftest PASS.*4096-byte"
for L in "$OUT"/*.log; do
    if grep -aqiE "panic|page fault|EXCEPTION|(NVMe|AHCI)\].*(timed out|failed)" "$L"; then
        echo "  FAIL  errors in $(basename "$L")"; fail=1
    fi
done
rm -f "$OUT"/*.img "$OUT/z.iso"
exit $fail
