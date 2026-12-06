# Gen7 3D shader binaries

This directory holds the first assembled Gen7 (Ivy Bridge / Haswell) 3D
shaders used by the RCS bring-up:

- `vs_passthrough.g7a`: vertex shader, passes the input position (`g1`) to the
  VUE output register and writes a 5-register VUE via the URB.
- `ps_white.g7a`: fragment shader, writes opaque white to render target
  binding 0 with a SIMD16 render-target write.
- `gen_header.py`: converts the assembler's C-array output into
  `drivers/gpu/intel_gen7/gen7_3d_shaders.h`.

## Toolchain

Installed in MSYS2:

```sh
pacman -Sy --needed bison flex gcc make
```

`intel-gen4asm` comes from `intel-gpu-tools`:

```sh
git clone --depth 1 --filter=blob:none --sparse \
  https://github.com/vsyrjala/intel-gpu-tools.git build/intel-gpu-tools
cd build/intel-gpu-tools
git sparse-checkout set assembler shaders/ps
cd assembler
bison -d -o gram.c gram.y
flex -o lex.c lex.l
gcc -O2 -fcommon -I. -o intel-gen4asm \
  brw_context.c brw_disasm.c brw_eu.c brw_eu_compact.c brw_eu_debug.c \
  brw_eu_emit.c brw_eu_util.c gram.c lex.c main.c ralloc.c -lm
```

`-fcommon` is required with modern GCC for the old assembler sources.

## Assemble and regenerate

```sh
A=build/intel-gpu-tools/assembler/intel-gen4asm
$A -g 7 -o build/vs_passthrough.g7b tools/gen7_shaders/vs_passthrough.g7a
$A -g 7 -o build/ps_white.g7b    tools/gen7_shaders/ps_white.g7a
python3 tools/gen7_shaders/gen_header.py \
  build/vs_passthrough.g7b build/ps_white.g7b \
  drivers/gpu/intel_gen7/gen7_3d_shaders.h
```

## Scope

The binaries only cover the shader stage. The 3D state batch, binding table,
vertex buffer and `3DPRIMITIVE` are still required before a triangle can be
rendered. `tools/verify_gen7_shaders.py` checks instruction counts and the
expected first/last encodings in `make check`.
