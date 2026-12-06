#!/bin/sh
# Build the NetBSD rump kernel components (via rumprun) used by `make RUMP=1`.
# Output: $RUMP_OUT/dest/rumprun-x86_64/lib/rumprun-hw/*.a and $RUMP_OUT/obj/lib/libbmk_*
#
# Env:
#   RUMP_OUT  output dir (default: build/rump)
#   RUMP_SRC  existing rumprun checkout with submodules (default: clone into $RUMP_OUT/rumprun)
#   RUMP_JOBS make jobs (default 2)
#   FORCE=1   rebuild even if the archives exist (incremental)
# Needs gcc-9 (NetBSD 2016 sources do not build with newer gcc), git, make, zlib headers.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
RUMP_OUT=${RUMP_OUT:-$ROOT/build/rump}
case $RUMP_OUT in /*) ;; *) RUMP_OUT=$ROOT/$RUMP_OUT ;; esac
RUMP_SRC=${RUMP_SRC:-$RUMP_OUT/rumprun}
RUMP_JOBS=${RUMP_JOBS:-2}
GCC9=${GCC9:-gcc-9}
GXX9=${GXX9:-g++-9}
RUMPRUN_REV=b04d422

LIBDIR=$RUMP_OUT/dest/rumprun-x86_64/lib/rumprun-hw
if [ "${FORCE:-0}" != 1 ] && [ -f "$LIBDIR/librump.a" ] && [ -f "$RUMP_OUT/obj/lib/libbmk_core/libbmk_core.a" ]; then
	echo "rump already built in $RUMP_OUT"
	exit 0
fi

command -v "$GCC9" >/dev/null 2>&1 || { echo "gcc-9 required (set GCC9=)"; exit 1; }
mkdir -p "$RUMP_OUT/bin"
for n in cc gcc; do ln -sf "$(command -v "$GCC9")" "$RUMP_OUT/bin/$n"; done
for n in c++ g++; do ln -sf "$(command -v "$GXX9")" "$RUMP_OUT/bin/$n"; done

if [ ! -d "$RUMP_SRC/src-netbsd/sys" ]; then
	git clone https://github.com/rumpkernel/rumprun "$RUMP_SRC"
	git -C "$RUMP_SRC" checkout "$RUMPRUN_REV"
	git -C "$RUMP_SRC" submodule update --init --recursive
fi

# QEMU quirk: pcn reads the MAC from the APROM byte-wise, which QEMU answers with 0xff in 32-bit I/O mode.
PATCH="$ROOT/tools/rump/pcn-qemu-mac.patch"
if patch -d "$RUMP_SRC/src-netbsd" -p1 -N -s --dry-run < "$PATCH" >/dev/null 2>&1; then
	patch -d "$RUMP_SRC/src-netbsd" -p1 -N -s < "$PATCH"
fi

# -mcmodel=kernel: ZarqaaOS is linked in the top 2 GiB, small-model R_X86_64_32 cannot reach it.
cd "$RUMP_SRC"
PATH="$RUMP_OUT/bin:$PATH" CC="$GCC9" ./build-rr.sh -d "$RUMP_OUT/dest" -o "$RUMP_OUT/obj" -j "$RUMP_JOBS" hw -- \
	-F CFLAGS=-Wno-error -F CWARNFLAGS=-Wno-error -F ACFLAGS=-Wno-error \
	-F ACFLAGS="-fno-pie -mcmodel=kernel" -F LDFLAGS=-no-pie
echo "rump built: $LIBDIR"
